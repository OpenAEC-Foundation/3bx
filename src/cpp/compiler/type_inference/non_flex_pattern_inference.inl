[[gnu::noinline]] static bool inferNonFlexPatternCall(
	Expression *expr, InferenceContext &context, const BindingFrameStack &flexBindingFrameStack,
	const PatternCallResolution &resolution
) {
	PatternDefinition *def = resolution.definition;
	Section *matchedSection = def->section;
	// Non-flex function: infer body per-instantiation
	// Build parameter bindings and argTypes in nodesPassed order (must match codegen's paramBindings order)
	std::vector<std::pair<std::string, Expression *>> paramBindings;
	collectPatternCallBindingPairs(expr, def, paramBindings);
	std::vector<DataType> argTypes;
	for (auto &[parameterName, argumentExpression] : paramBindings) {
		ArgumentTypeInferenceResult argTypeResult =
			ensureArgumentTypeForPatternCall(argumentExpression, context, flexBindingFrameStack);
		DataType argType = argTypeResult.type;
		if (!argType.isDeduced()) {
			if (argTypeResult.deferred && context.currentInstantiation)
				return false;
			if (context.trial) {
				context.setConfiguredTypeFailure(expr->range, "undeduced argument type in trial inference");
				DefinitionPatternElement *parameterElement = findParameterElement(def->patternElements, parameterName);
				if (parameterElement && parameterElement->promotedFromVariableLike && argumentExpression &&
					argumentExpression->kind == Expression::Kind::Variable && argumentExpression->variable &&
					argumentExpression->variable->name == parameterName) {
					appendImplicitPromotionTrace(context.typeFailureRelatedInfo, def, parameterName);
				}
				return false;
			}
			requireCompilerInvariant(
				argType.isDeduced(), "Undeduced argument type encountered during non-flex pattern-call inference"
			);
		}
		argTypes.push_back(argType);
	}
	std::unordered_set<std::string> explicitCompileTimeParameters = collectExplicitCompileTimeParameters(
		def, paramBindings, resolution.pathIndex, argTypes, resolution.argumentConstraints
	);
	auto evaluateParameterValue = [&](Expression *argumentExpression) {
		(void)flexBindingFrameStack;
		if (!argumentExpression)
			crashCompilerBug("missing non-flex argument while building inference instantiation key");
		return context.lookupExpressionValue(argumentExpression);
	};
	InstantiationKey instantiationKey = getOrCreateNonFlexInstantiationKey(
		matchedSection, paramBindings, argTypes, explicitCompileTimeParameters, evaluateParameterValue
	);
	if (context.trial && context.trialJournal)
		context.trialJournal->recordSectionInstantiationWrite(matchedSection, instantiationKey);
	Instantiation &inst = matchedSection->instantiations[instantiationKey];
	inst.invokedDefinition = def;
	auto storageScope = context.parseContext.storageScopeForInstantiation(matchedSection, instantiationKey);
	inst.storageScope = storageScope;
	context.recordBodyRead(*matchedSection, storageScope);
	expr->selectedInstantiation = &inst;
	if (inst.argumentTypes.empty()) {
		inst.argumentTypes = argTypes;
	} else {
		requireCompilerInvariant(inst.argumentTypes == argTypes, "Instantiation argumentTypes diverged from map key");
	}
	bool knownCallArguments = false;
	std::vector<std::pair<std::string, CompileTimeValue>> knownValues;
	if (context.parseContext.reuseInferredInstantiation || inst.inferenceReusedFromCache) {
		std::vector<std::pair<std::string, Expression *>> knownBindings;
		knownCallArguments = collectKnownCallArgumentValues(expr, def, [&](Expression *argumentExpression) {
			return resolveStoredCompileTimeValue(argumentExpression, flexBindingFrameStack, &context);
		}, knownBindings, knownValues);
	}
	std::vector<CompileTimeValue> argumentValues =
		knownCallArguments ? compileTimeArgumentValueVector(knownValues) : std::vector<CompileTimeValue>{};
	bool unavailable = context.parseContext.inferenceProducts && !inst.inferring &&
					   !inferenceInstanceAvailable(context.parseContext, inst.storageScope, &context);
	if ((!inst.returnType.isDeduced() || (inst.inferenceReusedFromCache && unavailable)) &&
		context.parseContext.reuseInferredInstantiation) {
		seedInstantiationParameterTypes(inst, paramBindings, argTypes);
		bool prepared = context.parseContext.reuseInferredInstantiation(
			matchedSection, instantiationKey, inst,
			knownCallArguments ? ParseContext::InferenceReuseUse::ConstantCall : ParseContext::InferenceReuseUse::RuntimeCall,
			&context, knownCallArguments ? &argumentValues : nullptr
		);
		if (!prepared && unavailable) {
			inst.failure.reset();
			inst.needsReinfer = true;
		}
	} else if (inst.inferenceReusedFromCache && !knownCallArguments && !inst.needsReinfer &&
			   !inst.pureReturnValuesByArguments.empty() && context.parseContext.reuseInferredInstantiation) {
		bool prepared = context.parseContext.reuseInferredInstantiation(
			matchedSection, instantiationKey, inst, ParseContext::InferenceReuseUse::RuntimeCall, &context, nullptr
		);
		requireCompilerInvariant(prepared, "cached pure observations changed before runtime use");
	}
	if (context.parseContext.inferenceProducts && inst.valid && inst.returnType.isDeduced() && !inst.inferring &&
		!supportsGroupingQuery(inst, &context))
		inst.needsReinfer = true;
	if (inst.failure) {
		if (context.parseContext.inferenceProducts && !inst.groupingProduct->providedInstances.empty())
			recordInferenceInstance(context, inst.storageScope, false);
		replayInferenceFailure(context, *inst.failure);
		return true;
	}
	if (knownCallArguments && inst.inferenceReusedFromCache && inst.purity == InstantiationPurity::Pure &&
		inst.returnType.kind != DataType::Kind::Void) {
		if (inst.pureReturnValuesByArguments.contains(argumentValues))
			context.parseContext.pureValueSummaryHits++;
		else if (!inst.bodyInferred && (!context.parseContext.restoreInferredBody ||
										!context.parseContext.restoreInferredBody(matchedSection, inst, &context)))
			inst.needsReinfer = true;
	}
	std::optional<InstantiationKey> refinedInstantiationKey;
	bool hasReusableInstantiation = inst.valid && inst.returnType.isDeduced() && !inst.needsReinfer &&
									(!context.parseContext.inferenceProducts ||
									 inferenceInstanceAvailable(context.parseContext, inst.storageScope, &context));
	if (!inst.inferring && hasReusableInstantiation) {
		observeGroupingResult(inst, context);
		publishDeferredInferenceDiagnostics(context, inst);
	}
	if (!inst.inferring && !hasReusableInstantiation) {
		int failureBase = static_cast<int>(context.diagnosticTraceDepth());
		if (!context.parseContext.matchBodyOnDemand(matchedSection)) {
			context.fail(context.parseContext.failedBodyMatches.at(matchedSection).front(), 2, false);
			return true;
		}
		ScopedSectionLocalVariableState calleeVariableState(context.parseContext, matchedSection);
		if (context.trial)
			inst.body = context.cloneSectionBody(matchedSection, nullptr, storageScope);
		Instantiation *savedInst = context.currentInstantiation;
		size_t callerMemoryFlexBase = context.memoryFlexBase;
		auto callerKnownConstants = context.currentVariableValues;
		auto callerAddressState = context.currentAddressState;
		InferenceContext::SubjectState callerSubject = context.currentSubject;
		bool instantiationFallsThrough = true;
		bool inferenceSucceeded = runInstantiationReinferenceLoop(
			context, inst, def, expr->range, (std::string)def->range.subString, savedInst != nullptr, [&]() -> bool {
			seedInstantiationParameterTypes(inst, paramBindings, argTypes);
			beginParameterOutputReinference(inst);
			inst.accessedGlobalReferences.clear();
			inst.writtenGlobalReferences.clear();
			inst.finalGlobalConstantValues.clear();
			inst.finalGlobalAddressProvenance.clear();
			inst.addressTakenGlobalReferences.clear();
			inst.externallyEscapedGlobalProvenance = {};
			inst.returnAddressProvenance = {};
			inst.memoryViolation.reset();
			inst.hasReturnAddressProvenance = false;
			inst.returnPointerStorageParameterName.reset();
			inst.returnPointerStorageAmbiguous = false;
			inst.writesThroughUnknownAddress = false;
			inst.externallyEscapesUnknownAddress = false;
			inst.requiredCompileTimeParameters = explicitCompileTimeParameters;
			inst.purity = InstantiationPurity::Pure;
			inst.pureReturnValuesByArguments.clear();
			seedInstantiationCompileTimeParameters(
				inst, paramBindings, argTypes, inst.requiredCompileTimeParameters, [&](Expression *argumentExpression) {
				return context.lookupStoredExpressionValue(argumentExpression);
			}
			);
			inst.needsReinfer = false;
			inst.inferring = true;
			context.currentInstantiation = &inst;
			context.memoryFlexBase = context.activeFlexCallStack.size();
			// A cached instantiation serves every future call site, so its
			// inference must not consume the calling context's tracked
			// constants: the only entries visible inside the callee are
			// globals, and their values differ per call. Parameter
			// constants arrive through the instantiation key instead.
			context.currentVariableValues.clear();
			context.currentAddressState = {};
			context.currentSubject = {};
			bool savedReinferSuppression = context.suppressReinferPassDiagnostics;
			context.suppressReinferPassDiagnostics = true;
			if (!inst.body)
				inst.body = context.cloneSectionBody(matchedSection, nullptr, storageScope);
			context.parseContext.functionBodyInferencePasses++;
			bool passSucceeded =
				inferSection(matchedSection, inst.body.get(), nullptr, context, {}, &instantiationFallsThrough);
			finishParameterOutputReinference(context, inst, passSucceeded);
			inst.fallsThrough = instantiationFallsThrough;
			inst.finalGlobalConstantValues.clear();
			for (VariableReference *reference : inst.writtenGlobalReferences) {
				const KnownConstantStorage &knownConstants = context.currentVariableValues.read();
				auto knownIt = knownConstants.find({reference, nullptr});
				if (knownIt != knownConstants.end() && isCompileTimeKnown(knownIt->second))
					inst.finalGlobalConstantValues[reference] = knownIt->second;
				const VariableAddressProvenance &variables = context.currentAddressState.read().variables;
				auto provenance = variables.find({reference, nullptr});
				inst.finalGlobalAddressProvenance[reference] =
					provenance != variables.end() ? provenance->second : AddressProvenance{.mayTargets = {}, .unknown = true};
			}
			for (const VariableStorageKey &reference : context.currentAddressState.read().addressTakenVariables) {
				Variable *variable = variableForAddressTarget(reference);
				if (variable && variable->isGlobal)
					inst.addressTakenGlobalReferences.insert(reference.definition);
			}
			for (const VariableStorageKey &reference : context.currentAddressState.read().externallyEscaped.mayTargets) {
				Variable *variable = variableForAddressTarget(reference);
				if (variable && variable->isGlobal)
					inst.externallyEscapedGlobalProvenance.mayTargets.insert(reference);
			}
			context.suppressReinferPassDiagnostics = savedReinferSuppression;
			inst.inferring = false;
			return passSucceeded;
		}
		);
		if (inferenceSucceeded && !inst.needsReinfer)
			inferenceSucceeded = validateLocalVariableTypes(matchedSection, *inst.body, context);
		if (!inferenceSucceeded && !inst.needsReinfer)
			inst.failure = captureInferenceFailure(context, failureBase);
		context.currentVariableValues = std::move(callerKnownConstants);
		context.currentAddressState = std::move(callerAddressState);
		context.currentSubject = callerSubject;
		context.currentInstantiation = savedInst;
		context.memoryFlexBase = callerMemoryFlexBase;
		inst.valid = inferenceSucceeded;
		inst.bodyInferred = inst.valid && !inst.needsReinfer;
		if (inferenceSucceeded && inst.needsReinfer)
			propagateUnresolvedRecursiveDependencyToCaller(context, savedInst);
		refinedInstantiationKey =
			buildInstantiationKey(inst.requiredCompileTimeParameters, paramBindings, argTypes, evaluateParameterValue);
	} else if (inst.returnType.isDeduced()) {
		expr->type = inst.returnType;
	} else {
		observeUnresolvedRecursiveDependency(context);
	}
	if (!inst.valid) {
		if (!inst.inferring)
			noteInferenceProduct(inst, context);
		context.typesValid = false;
		return true;
	}
	if (!context.typesValid)
		return true;
	expr->inferredPointerStorage = nullptr;
	if (!inst.returnPointerStorageAmbiguous && inst.returnPointerStorageParameterName) {
		auto storageBinding = std::ranges::find_if(paramBindings, [&](const auto &entry) {
			return entry.first == *inst.returnPointerStorageParameterName;
		});
		if (storageBinding != paramBindings.end())
			expr->inferredPointerStorage = storageBinding->second;
	}
	// A recursive call can update the same output map as it propagates writes.
	for (const auto &[parameterName, argument] : paramBindings) {
		auto output = inst.parameterOutputTypesByName.find(parameterName);
		if (output == inst.parameterOutputTypesByName.end())
			continue;
		if (output->second != inst.parameterTypesByName.at(parameterName))
			refineStorageExpressionType(argument, output->second, context, flexBindingFrameStack);
		if (inst.purity == InstantiationPurity::Impure) {
			auto place = inferLValueAddressProvenance(argument, context, flexBindingFrameStack, false);
			if (place)
				invalidateAddressTargets(context, *place, false);
		}
	}
	mergeCalleeGlobalEffectsIntoCaller(context, inst);
	mergeInstantiationPurityIntoCaller(context, inst);
	AddressProvenance callArgumentProvenance;
	for (const auto &[parameterName, argumentExpression] : paramBindings) {
		(void)parameterName;
		joinAddressProvenance(
			callArgumentProvenance, inferAddressProvenance(argumentExpression, context, flexBindingFrameStack)
		);
	}
	if (inst.purity == InstantiationPurity::Impure) {
		invalidateAddressTargets(context, callArgumentProvenance, true);
	}
	if (inst.writesThroughUnknownAddress)
		invalidateAddressTargets(context, {.mayTargets = {}, .unknown = true}, true);
	if (inst.externallyEscapesUnknownAddress) {
		callArgumentProvenance.unknown = true;
		retainExternalAddress(context, callArgumentProvenance);
	}

	if (!validateDefinitionReturnContract(matchedSection, def, inst.returnType, context))
		return true;
	CompileTimeValue inferredReturnValue;
	if (inst.returnType.isDeduced()) {
		expr->type = inst.returnType;
		inferredReturnValue =
			evaluatePureFunctionCallReturnValue(expr, def, matchedSection, inst, context, flexBindingFrameStack);
		if (!context.typesValid)
			return true;
		refineDirectMinimumSignedLiteralType(expr, inferredReturnValue);
		context.setExpressionValue(expr, inferredReturnValue);
	}
	if (refinedInstantiationKey && *refinedInstantiationKey != instantiationKey) {
		retargetTrialSectionInstantiationWriteOrCrash(
			context, matchedSection, instantiationKey, *refinedInstantiationKey, "trial inference"
		);
		auto instIt = matchedSection->instantiations.find(instantiationKey);
		requireCompilerInvariant(instIt != matchedSection->instantiations.end(), "Missing provisional instantiation to refine");
		auto node = matchedSection->instantiations.extract(instIt);
		node.key() = *refinedInstantiationKey;
		auto insertResult = matchedSection->instantiations.insert(std::move(node));
		requireCompilerInvariant(insertResult.inserted, "Refined instantiation key collided with existing entry");
		context.parseContext.refineInstantiationStorageScope(matchedSection, instantiationKey, *refinedInstantiationKey);
	}
	context.setExpressionValue(expr, context.lookupExpressionValue(expr));
	if (!inst.inferring)
		noteInferenceProduct(inst, context);
	return true;
}
