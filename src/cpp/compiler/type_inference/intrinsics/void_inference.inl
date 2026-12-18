void ExpressionInferenceSupport::inferVoidIntrinsic(IntrinsicKind kind) {
	if (kind == IntrinsicKind::Discard) {
		auto withoutExpansion = [](Expression *) -> std::optional<FlexBindingExpansion> {
			return std::nullopt;
		};
		Expression *argument =
			resolveThroughBindingLayers(expr->arguments[1], flexBindingFrameStack, withoutExpansion).expression;
		if (argument->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::FunctionReturn)
			expr->sectionOutcome = argument->sectionOutcome;
		else
			expr->sectionOutcome.reset();
		expr->type = {DataType::Kind::Void};
		return;
	}
	if (kind == IntrinsicKind::CheckDeallocation &&
		!ensureExpressionType(expr->arguments[1], context, flexBindingFrameStack).isPointer()) {
		failIntrinsicArgumentRequirement(1, "a pointer");
		return;
	}
	if (kind == IntrinsicKind::RequireCompileTime) {
		CompileTimeValue required = resolveStoredCompileTimeValue(expr->arguments[1], flexBindingFrameStack, &context);
		CompileTimeValue explanation = resolveStoredCompileTimeValue(expr->arguments[2], flexBindingFrameStack, &context);
		auto *condition = std::get_if<bool>(&required);
		auto *message = std::get_if<std::string>(&explanation);
		if (!condition || !isStructurallyCompileTimeConstant(expr->arguments[1], flexBindingFrameStack, context)) {
			failIntrinsicArgumentRequirement(1, "a compile-time boolean");
			return;
		}
		if (!message || !isStructurallyCompileTimeConstant(expr->arguments[2], flexBindingFrameStack, context)) {
			failIntrinsicArgumentRequirement(2, "a compile-time C string");
			return;
		}
		if (!*condition) {
			Range at = expr->range;
			for (Expression *call : context.activeFlexCallStack | std::views::reverse) {
				if (call->range.line->sourceFile != expr->range.line->sourceFile) {
					at = call->range;
					break;
				}
			}
			failConfigured(at, "compile time requirement failed", "message", {{"detail", *message}});
			return;
		}
	}
	CompileTimeValue conditionValue;
	DataType sectionConditionType;
	if (kind == IntrinsicKind::Return) {
		if (context.currentInstantiation) {
			if (context.trial) {
				requireCompilerInvariant(context.trialJournal, "trial return inference requires a rollback journal");
				context.trialJournal->recordInstantiationWrite(context.currentInstantiation);
			}
			context.currentInstantiation->hasReturnIntrinsic = true;
		}
		Expression *returnValueExpression = expr->arguments.size() > 1 ? expr->arguments[1] : nullptr;
		ResolvedBindingLayers resolvedReturnValue =
			returnValueExpression ? resolveExpressionBindingWithCallerScope(returnValueExpression, flexBindingFrameStack)
								  : ResolvedBindingLayers{nullptr, flexBindingFrameStack};
		Expression *sourceReturnValueExpression = resolvedReturnValue.expression;
		ScopedRecursiveInferenceObservation returnValueObservation(context, context.currentInstantiation);
		DataType retType = returnValueExpression ? ensureExpressionType(returnValueExpression, context, flexBindingFrameStack)
												 : DataType{DataType::Kind::Void};
		if (!retType.isDeduced()) {
			if (returnValueObservation.ownerObserved() && context.currentInstantiation) {
				expr->type = {DataType::Kind::Void};
				return;
			}
			context.setTypeFailure("return value type is unresolved");
			return;
		}
		if (context.currentInstantiation) {
			if (!reconcileFunctionReturnType(
					context, expr, sourceReturnValueExpression, retType, resolvedReturnValue.bindingFrameStack
				))
				return;
		} else if (retType.kind != DataType::Kind::Void) {
			Range returnRange = context.activeFlexCallStack.empty() ? expr->range : context.activeFlexCallStack.back()->range;
			DataType programReturnType{DataType::Kind::Int, 4};
			if (!DataType::supportsRuntimeConversion(retType, programReturnType)) {
				failConfigured(
					returnRange, "program return value invalid", "message", {{"value_type", typeToUserName(retType)}}
				);
				return;
			}
		}
		if (expr->arguments.size() <= 1)
			context.setExpressionValue(expr, {});
		else
			context.setExpressionValue(expr, context.lookupExpressionValue(expr->arguments[1]));
		if (context.currentInstantiation) {
			if (context.trial) {
				requireCompilerInvariant(context.trialJournal, "trial return provenance requires a rollback journal");
				context.trialJournal->recordInstantiationWrite(context.currentInstantiation);
			}
			AddressProvenance returnProvenance =
				returnValueExpression ? inferAddressProvenance(returnValueExpression, context, flexBindingFrameStack)
									  : AddressProvenance{};
			joinAddressProvenance(context.currentInstantiation->returnAddressProvenance, returnProvenance);
			context.currentInstantiation->hasReturnAddressProvenance = true;
			bool returnsPointer = returnValueExpression && effectiveInferredExpressionType(returnValueExpression).isPointer();
			if (returnsPointer && !context.currentInstantiation->returnPointerStorageAmbiguous) {
				std::optional<std::string> pointerStorageParameter =
					pointerStorageParameterName(returnValueExpression, context, flexBindingFrameStack);
				if (!pointerStorageParameter) {
					context.currentInstantiation->returnPointerStorageParameterName.reset();
					context.currentInstantiation->returnPointerStorageAmbiguous = true;
				} else if (!context.currentInstantiation->returnPointerStorageParameterName) {
					context.currentInstantiation->returnPointerStorageParameterName = std::move(pointerStorageParameter);
				} else if (*context.currentInstantiation->returnPointerStorageParameterName != *pointerStorageParameter) {
					context.currentInstantiation->returnPointerStorageParameterName.reset();
					context.currentInstantiation->returnPointerStorageAmbiguous = true;
				}
			}
		}
		if (!context.typesValid)
			return;
	}
	if ((kind == IntrinsicKind::If || kind == IntrinsicKind::ElseIf || kind == IntrinsicKind::LoopWhile) &&
		expr->arguments.size() > 1) {
		ScopedRecursiveInferenceObservation conditionObservation(context, context.currentInstantiation);
		DataType operandType = ensureExpressionType(expr->arguments[1], context, flexBindingFrameStack);
		if (!operandType.isDeduced() && conditionObservation.ownerObserved()) {
			// Keep traversing the body so a later return can resolve this
			// recursive condition. The owning pass retries its type check.
			expr->sectionOutcome = sectionOutcomeForIntrinsic(kind);
			expr->type = {DataType::Kind::Void};
			return;
		}
		if (!isLogicalOperandType(operandType)) {
			std::string operatorLabel = kind == IntrinsicKind::If		? "if condition"
										: kind == IntrinsicKind::ElseIf ? "else if condition"
																		: "loop while condition";
			setConfiguredTypeFailure(
				expr->range, "logical operator operand invalid", "message",
				{{"operator", operatorLabel}, {"value_type", typeToUserName(operandType)}}
			);
			return;
		}
		conditionValue = resolveStoredCompileTimeValue(expr->arguments[1], flexBindingFrameStack, &context);
		sectionConditionType = operandType;
	}
	if ((kind == IntrinsicKind::Switch || kind == IntrinsicKind::Case) && expr->arguments.size() > 1) {
		DataType valueType = ensureExpressionType(expr->arguments[1], context, flexBindingFrameStack);
		if (!valueType.isInteger()) {
			failConfigured(
				expr->arguments[1]->range,
				kind == IntrinsicKind::Switch ? "switch requires integer" : "case value must be constant integer"
			);
			return;
		}
		conditionValue = resolveStoredCompileTimeValue(expr->arguments[1], flexBindingFrameStack, &context);
		sectionConditionType = valueType;
		if (kind == IntrinsicKind::Case &&
			(!getCompileTimeIntegerBits(conditionValue, valueType.numericSize * 8) ||
			 !isStructurallyCompileTimeConstant(expr->arguments[1], flexBindingFrameStack, context))) {
			failConfigured(expr->arguments[1]->range, "case value must be constant integer");
			return;
		}
	}
	if (context.typesValid)
		expr->sectionOutcome = sectionOutcomeForIntrinsic(kind, conditionValue, sectionConditionType);
	ScopedRecursiveInferenceObservation subjectObservation(context, context.currentInstantiation);
	if (isVariableStoreIntrinsic(kind)) {
		inferStoreEffects(expr, context, flexBindingFrameStack);
		if (!context.typesValid)
			return;
	}
	if ((kind == IntrinsicKind::StoreAt || kind == IntrinsicKind::InitializeAt) &&
		!inferPointerStoreEffects(
			expr->arguments[1], flexBindingFrameStack, expr->arguments[2], flexBindingFrameStack, expr->range, context
		))
		return;
	if (kind == IntrinsicKind::ExecuteBody && !inferSectionFlexCallerBody(expr, context))
		return;
	if (kind == IntrinsicKind::SetSubject || kind == IntrinsicKind::Assign) {
		DataType valueType = kind == IntrinsicKind::Assign
								 ? expr->arguments[1]->type
								 : ensureExpressionType(expr->arguments[1], context, flexBindingFrameStack);
		if (!valueType.isDeduced() && subjectObservation.ownerObserved() && context.currentInstantiation) {
			context.currentSubject = InferenceContext::SubjectState::assigned(expr);
			expr->type = {DataType::Kind::Void};
			return;
		}
		if (!valueType.isDeduced() || valueType.kind == DataType::Kind::Void) {
			failWithDetail(expr->arguments[1]->range, "the subject must have a value");
			return;
		}
		auto subject = InferenceContext::SubjectState::assigned(expr);
		subject.address = captureSubjectPlace(expr, valueType, context, flexBindingFrameStack);
		// Code generation uses the managed owners of indirect places to extend their lifetimes.
		if (expr->subjectPlace && subject.address) {
			AddressProvenance owners;
			for (const auto &target : possibleAddressTargets(context, *subject.address)) {
				Variable *variable = variableForAddressTarget(target);
				if (variable && !variable->isGlobal && typeHasManagedLifecycle(variable->type))
					owners.mayTargets.insert(target);
			}
			if (!owners.mayTargets.empty())
				expr->subjectAddress = std::make_shared<AddressProvenance>(std::move(owners));
		}
		context.currentSubject = std::move(subject);
		recordSubjectTypeSource(expr, valueType, context, flexBindingFrameStack);
	}
	if (kind == IntrinsicKind::ShaderOutput) {
		DataType outputType = ensureExpressionType(expr->arguments[1], context, flexBindingFrameStack);
		DataType shaderVector{DataType::Kind::Vector};
		shaderVector.arraySize = 4;
		shaderVector.arrayElementType = std::make_shared<DataType>(DataType::Kind::Float, 4);
		if (!DataType::supportsRuntimeConversion(outputType, shaderVector)) {
			setConfiguredTypeFailure(
				expr->range, "shader output requires four numbers", "message", {{"value_type", typeToUserName(outputType)}}
			);
			return;
		}
	}
	expr->type = {DataType::Kind::Void};
}
