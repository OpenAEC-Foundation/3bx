#pragma once

static void joinAddressProvenance(AddressProvenance &destination, const AddressProvenance &source) {
	destination.mayTargets.insert(source.mayTargets.begin(), source.mayTargets.end());
	destination.mayBeNull = destination.mayBeNull || source.mayBeNull;
	destination.unknown = destination.unknown || source.unknown;
	destination.mayBeStatic = destination.mayBeStatic || source.mayBeStatic;
}

static AddressInferenceState mergeAddressInferenceStates(const std::vector<AddressInferenceState> &states) {
	requireCompilerInvariant(!states.empty(), "address inference state merge requires a reachable path");
	AddressInferenceState merged;
	AddressInferenceStorage &mergedStorage = merged.write();
	VariableStorageSet references;
	for (const AddressInferenceState &state : states) {
		const AddressInferenceStorage &storage = state.read();
		for (const auto &[reference, provenance] : storage.variables) {
			(void)provenance;
			references.insert(reference);
		}
		mergedStorage.addressTakenVariables.insert(storage.addressTakenVariables.begin(), storage.addressTakenVariables.end());
		joinAddressProvenance(mergedStorage.externallyEscaped, storage.externallyEscaped);
	}
	for (const VariableStorageKey &reference : references) {
		AddressProvenance provenance;
		for (const AddressInferenceState &state : states) {
			const VariableAddressProvenance &variables = state.read().variables;
			auto value = variables.find(reference);
			if (value == variables.end())
				provenance.unknown = true;
			else
				joinAddressProvenance(provenance, value->second);
		}
		mergedStorage.variables.emplace(reference, std::move(provenance));
	}
	return merged;
}

static AddressProvenance
inferAddressProvenance(Expression *expression, InferenceContext &context, const BindingFrameStack &bindingFrameStack);

static bool typeMayContainAddresses(const DataType &type);

static AddressProvenance dereferenceAddressProvenance(AddressProvenance address, int depth, InferenceContext &context) {
	for (int level = 0; level < depth; level++) {
		AddressProvenance value{.mayTargets = {}, .unknown = address.unknown || address.mayBeNull || address.mayBeStatic};
		for (const VariableStorageKey &target : address.mayTargets)
			joinAddressProvenance(value, context.lookupAddressProvenance(target));
		address = std::move(value);
	}
	return address;
}

static std::optional<AddressProvenance> inferLValueAddressProvenance(
	Expression *expression, InferenceContext &context, const BindingFrameStack &bindingFrameStack,
	bool recordAddressTaken = true
) {
	ResolvedBindingLayers resolvedBinding = resolveInferenceBindingLayers(expression, bindingFrameStack, &context);
	Expression *resolvedExpression = resolvedBinding.expression;
	BindingFrameStack resolvedBindingFrameStack = std::move(resolvedBinding.bindingFrameStack);
	if (!resolvedExpression)
		crashCompilerBug("lvalue address provenance inference lost its expression while resolving bindings");

	if (resolvedExpression->subjectSetter) {
		Expression *setter = resolvedExpression->subjectSetter;
		if (!setter->subjectPlace)
			return std::nullopt;
		if (setter->subjectPlace->kind != Expression::Kind::Variable) {
			const auto &address = *resolvedExpression->subjectAddress;
			if (recordAddressTaken) {
				auto &taken = context.currentAddressState.write().addressTakenVariables;
				taken.insert(address.mayTargets.begin(), address.mayTargets.end());
			}
			return address;
		}
		resolvedExpression = setter->subjectPlace;
	}
	if (resolvedExpression->kind == Expression::Kind::Variable && resolvedExpression->variable) {
		Variable *variable = findVariableForExpression(resolvedExpression);
		if (variable->dataInitializer || variableIsFixedParameter(context, variable))
			return std::nullopt;
		VariableStorageKey target = variableStorageKey(resolvedExpression);
		if (recordAddressTaken)
			context.currentAddressState.write().addressTakenVariables.insert(target);
		return AddressProvenance{
			.mayTargets = {target}, .unknown = variableReferenceIsCurrentInstantiationParameter(context, target.definition)
		};
	}

	if (resolvedExpression->kind != Expression::Kind::IntrinsicCall)
		return std::nullopt;

	IntrinsicKind kind = intrinsicKind(resolvedExpression->intrinsicName);
	if (kind == IntrinsicKind::Dereference) {
		if (resolvedExpression->arguments.size() <= 1)
			crashCompilerBug("dereference lvalue address provenance is missing its pointer argument");
		return inferAddressProvenance(resolvedExpression->arguments[1], context, resolvedBindingFrameStack);
	}
	if (kind != IntrinsicKind::Property)
		return std::nullopt;
	if (resolvedExpression->arguments.size() <= 2)
		crashCompilerBug("property lvalue address provenance is missing an owner or field name");

	Expression *ownerExpression = resolvedExpression->arguments[1];
	DataType ownerType = resolveKnownExpressionType(ownerExpression, resolvedBindingFrameStack);
	bool ownerIsClassPointer = ownerType.kind == DataType::Kind::Class && ownerType.isPointer();
	DataType classType = ownerType.propertyOwnerType();
	if (classType.kind != DataType::Kind::Class || classType.isPointer() || !classType.classDefinition ||
		classType.classInstIndex < 0)
		return std::nullopt;

	CompileTimeValue fieldValue =
		resolveStoredCompileTimeValue(resolvedExpression->arguments[2], resolvedBindingFrameStack, &context);
	std::string fieldName;
	if (const auto *propertyName = std::get_if<std::string>(&fieldValue))
		fieldName = *propertyName;
	if (fieldName.empty()) {
		Expression *fieldExpression =
			resolveInferenceBindingLayers(resolvedExpression->arguments[2], resolvedBindingFrameStack, &context).expression;
		fieldName = extractFieldName(fieldExpression);
	}
	bool fieldExists = std::ranges::any_of(classType.classDefinition->fields, [&](const FieldDefinition &field) {
		return field.name == fieldName;
	});
	if (!fieldExists)
		return std::nullopt;

	if (ownerIsClassPointer)
		return dereferenceAddressProvenance(
			inferAddressProvenance(ownerExpression, context, resolvedBindingFrameStack), ownerType.pointerDepth - 1, context
		);
	return inferLValueAddressProvenance(ownerExpression, context, resolvedBindingFrameStack, recordAddressTaken);
}

static AddressProvenance
inferAddressProvenance(Expression *expression, InferenceContext &context, const BindingFrameStack &bindingFrameStack) {
	if (!expression)
		crashCompilerBug("address provenance inference received a null expression");
	ResolvedBindingLayers resolvedBinding = resolveInferenceBindingLayers(expression, bindingFrameStack, &context);
	Expression *resolvedExpression = resolvedBinding.expression;
	BindingFrameStack resolvedBindingFrameStack = std::move(resolvedBinding.bindingFrameStack);
	if (!resolvedExpression)
		crashCompilerBug("address provenance inference lost its expression while resolving bindings");
	if (resolvedExpression->type.isMetaType())
		return {};
	if (resolvedExpression->type.isPointer()) {
		CompileTimeValue value = resolveStoredCompileTimeValue(resolvedExpression, resolvedBindingFrameStack, &context);
		if (const auto *pointer = std::get_if<CompileTimePointer>(&value); pointer && pointer->address == 0)
			return {.mayTargets = {}, .mayBeNull = true};
	}
	if (resolvedExpression->kind == Expression::Kind::Variable && resolvedExpression->variable)
		return context.lookupAddressProvenance(variableStorageKey(resolvedExpression));
	if (resolvedExpression->kind == Expression::Kind::Literal)
		return {.mayTargets = {}, .mayBeStatic = resolvedExpression->type.isPointer()};
	if (resolvedExpression->kind == Expression::Kind::ArrayLiteral) {
		AddressProvenance provenance;
		for (Expression *element : resolvedExpression->arguments)
			joinAddressProvenance(provenance, inferAddressProvenance(element, context, resolvedBindingFrameStack));
		return provenance;
	}
	if (resolvedExpression->kind == Expression::Kind::PatternCall) {
		AddressProvenance provenance;
		if (resolvedExpression->selectedInstantiation &&
			resolvedExpression->selectedInstantiation->hasReturnAddressProvenance) {
			provenance = resolvedExpression->selectedInstantiation->returnAddressProvenance;
		} else {
			provenance.unknown = true;
		}
		for (Expression *argument : resolvedExpression->arguments)
			if (argument)
				joinAddressProvenance(provenance, inferAddressProvenance(argument, context, resolvedBindingFrameStack));
		return provenance;
	}
	if (resolvedExpression->kind != Expression::Kind::IntrinsicCall)
		return resolvedExpression->type.isPointer() ? AddressProvenance{.mayTargets = {}, .unknown = true}
													: AddressProvenance{};

	IntrinsicKind kind = intrinsicKind(resolvedExpression->intrinsicName);
	if (kind == IntrinsicKind::Subject) {
		if (!typeMayContainAddresses(resolvedExpression->type))
			return {};
		Expression *setter = resolvedExpression->subjectSetter;
		if (!setter)
			return {.mayTargets = {}, .unknown = true};
		if (setter->subjectPlace && setter->subjectPlace->kind == Expression::Kind::Variable)
			return context.lookupAddressProvenance(variableStorageKey(setter->subjectPlace));
		if (!resolvedExpression->subjectAddress)
			return {};
		const auto &address = *resolvedExpression->subjectAddress;
		return setter->subjectPlace ? dereferenceAddressProvenance(address, 1, context) : address;
	}
	if (kind == IntrinsicKind::StaticReference)
		return {.mayTargets = {}, .mayBeStatic = true};
	if (kind == IntrinsicKind::AddressOf) {
		std::optional<AddressProvenance> provenance =
			inferLValueAddressProvenance(resolvedExpression->arguments[1], context, resolvedBindingFrameStack);
		return provenance.value_or(AddressProvenance{.mayTargets = {}, .unknown = true});
	}
	if (kind == IntrinsicKind::Cast && resolvedExpression->arguments.size() > 2) {
		if (resolvedExpression->type.isPointer()) {
			CompileTimeValue sourceValue =
				resolveStoredCompileTimeValue(resolvedExpression->arguments[1], resolvedBindingFrameStack, &context);
			if (std::optional<std::uint64_t> integer = getCompileTimeUnsignedIntegerValue(sourceValue);
				integer && *integer == 0)
				return {.mayTargets = {}, .mayBeNull = true};
		}
		AddressProvenance source = inferAddressProvenance(resolvedExpression->arguments[1], context, resolvedBindingFrameStack);
		if (resolvedExpression->arguments[1]->type.isPointer() || !source.mayTargets.empty() || source.mayBeNull ||
			source.mayBeStatic || source.unknown) {
			// Pointer casts preserve addresses. Numeric conversions can lose
			// address bits, so their possible origins do not prove storage.
			if (!resolvedExpression->type.isPointer() || !resolvedExpression->arguments[1]->type.isPointer())
				source.unknown = true;
			return source;
		}
		return resolvedExpression->type.isPointer() ? AddressProvenance{.mayTargets = {}, .unknown = true}
													: AddressProvenance{};
	}
	if (kind == IntrinsicKind::Select && resolvedExpression->arguments.size() > 3) {
		CompileTimeValue condition =
			resolveStoredCompileTimeValue(resolvedExpression->arguments[1], resolvedBindingFrameStack, &context);
		if (const auto *selected = std::get_if<bool>(&condition)) {
			return inferAddressProvenance(resolvedExpression->arguments[*selected ? 2 : 3], context, resolvedBindingFrameStack);
		}
		AddressProvenance provenance =
			inferAddressProvenance(resolvedExpression->arguments[2], context, resolvedBindingFrameStack);
		joinAddressProvenance(
			provenance, inferAddressProvenance(resolvedExpression->arguments[3], context, resolvedBindingFrameStack)
		);
		return provenance;
	}
	if (kind == IntrinsicKind::Property && resolvedExpression->arguments.size() > 2) {
		// Aggregate provenance describes its contained pointers, not numeric
		// fields. A numeric field cast back to a pointer has an unknown origin.
		if (!typeMayContainAddresses(resolvedExpression->type))
			return {};
		AddressProvenance owner = inferAddressProvenance(resolvedExpression->arguments[1], context, resolvedBindingFrameStack);
		const DataType &ownerType = resolvedExpression->arguments[1]->type;
		if (!ownerType.isPointer() || ownerType.kind != DataType::Kind::Class)
			return owner;
		return dereferenceAddressProvenance(std::move(owner), ownerType.pointerDepth, context);
	}
	if (kind == IntrinsicKind::Dereference) {
		AddressProvenance pointerStorage =
			inferAddressProvenance(resolvedExpression->arguments[1], context, resolvedBindingFrameStack);
		return dereferenceAddressProvenance(std::move(pointerStorage), 1, context);
	}
	if (kind == IntrinsicKind::Construct && resolvedExpression->arguments.size() == 2 &&
		typeMayContainAddresses(resolvedExpression->type))
		return {.mayTargets = {}, .mayBeNull = true};
	if ((kind == IntrinsicKind::Add || kind == IntrinsicKind::Subtract) && resolvedExpression->type.isPointer() &&
		resolvedExpression->arguments.size() > 2) {
		int arrayOperandIndex = decayingArrayOperandIndex(
			arithmeticIntrinsicKind(resolvedExpression->intrinsicName), resolvedExpression->arguments[1]->type,
			resolvedExpression->arguments[2]->type
		);
		if (arrayOperandIndex != 0) {
			std::optional<AddressProvenance> arrayStorage = inferLValueAddressProvenance(
				resolvedExpression->arguments[arrayOperandIndex], context, resolvedBindingFrameStack
			);
			if (!arrayStorage)
				crashCompilerBug("inferred fixed-array decay lost its addressable array storage");
			return *arrayStorage;
		}
		AddressProvenance provenance;
		for (size_t argumentIndex = 1; argumentIndex <= 2; argumentIndex++) {
			AddressProvenance argument =
				inferAddressProvenance(resolvedExpression->arguments[argumentIndex], context, resolvedBindingFrameStack);
			if (resolvedExpression->arguments[argumentIndex]->type.isPointer() || !argument.mayTargets.empty() ||
				argument.mayBeNull || argument.mayBeStatic || argument.unknown)
				joinAddressProvenance(provenance, argument);
		}
		if (provenance.mayBeNull) {
			size_t pointerOperandIndex = resolvedExpression->arguments[1]->type.isPointer() ? 1 : 2;
			size_t offsetOperandIndex = 3 - pointerOperandIndex;
			CompileTimeValue offsetValue = resolveStoredCompileTimeValue(
				resolvedExpression->arguments[offsetOperandIndex], resolvedBindingFrameStack, &context
			);
			std::optional<std::uint64_t> offset = getCompileTimeUnsignedIntegerValue(offsetValue);
			if (!offset || *offset != 0) {
				provenance.unknown = true;
				if (offset)
					provenance.mayBeNull = false;
			}
		}
		if (!provenance.mayTargets.empty() || provenance.mayBeNull || provenance.mayBeStatic || provenance.unknown)
			return provenance;
	}
	AddressProvenance provenance;
	size_t runtimeArgumentStart = isExternalCallIntrinsicKind(kind) ? externalCallRuntimeArgumentStart(kind) : 1;
	for (size_t argumentIndex = runtimeArgumentStart; argumentIndex < resolvedExpression->arguments.size(); argumentIndex++) {
		Expression *argument = resolvedExpression->arguments[argumentIndex];
		if (argument)
			joinAddressProvenance(provenance, inferAddressProvenance(argument, context, resolvedBindingFrameStack));
	}
	if (isExternalCallIntrinsicKind(kind))
		provenance.unknown = true;
	else if (!typeMayContainAddresses(resolvedExpression->type) &&
			 (!provenance.mayTargets.empty() || provenance.mayBeNull || provenance.mayBeStatic))
		// Scalar operations can change an encoded address's representation.
		// Retain possible origins for aliasing, but do not prove its storage.
		provenance.unknown = true;
	else if (resolvedExpression->type.isPointer() && provenance.mayTargets.empty() && !provenance.mayBeNull &&
			 !provenance.mayBeStatic)
		provenance.unknown = true;
	return provenance;
}

static Variable *variableForAddressTarget(const VariableStorageKey &target) {
	VariableReference *reference = target.definition;
	if (!reference || !reference->range.line || !reference->range.line->section)
		return nullptr;
	return reference->range.line->section->findVariable(reference);
}

static bool typeMayContainAddresses(const DataType &type) {
	if (type.isPointer())
		return true;
	if (type.kind == DataType::Kind::Array && type.arrayElementType)
		return typeMayContainAddresses(*type.arrayElementType);
	if (type.kind != DataType::Kind::Class || !type.classDefinition || type.classInstIndex < 0)
		return false;
	const auto &fieldTypes = type.classDefinition->instantiations[type.classInstIndex].fieldTypes;
	return std::ranges::any_of(fieldTypes, [](const DataType &fieldType) {
		return typeMayContainAddresses(fieldType);
	});
}

static void noteUnknownAddressWrite(InferenceContext &context) {
	if (!context.currentInstantiation || context.currentInstantiation->writesThroughUnknownAddress)
		return;
	if (context.trial) {
		requireCompilerInvariant(context.trialJournal, "trial unknown-address write requires a rollback journal");
		context.trialJournal->recordInstantiationWrite(context.currentInstantiation);
	}
	context.currentInstantiation->writesThroughUnknownAddress = true;
}

static void noteUnknownExternalEscape(InferenceContext &context) {
	if (!context.currentInstantiation || context.currentInstantiation->externallyEscapesUnknownAddress)
		return;
	if (context.trial) {
		requireCompilerInvariant(context.trialJournal, "trial unknown external escape requires a rollback journal");
		context.trialJournal->recordInstantiationWrite(context.currentInstantiation);
	}
	context.currentInstantiation->externallyEscapesUnknownAddress = true;
}

static void noteAddressTargetWrite(InferenceContext &context, const VariableStorageKey &target) {
	Variable *variable = variableForAddressTarget(target);
	if (variable && variable->isGlobal)
		context.noteWrittenGlobalReference(target.definition);
	else if (variable)
		recordParameterOutputType(context, variable, true);
}

static void addUnknownAddressUniverse(InferenceContext &context, VariableStorageSet &targets) {
	const VariableStorageSet &addressTakenVariables = context.currentAddressState.read().addressTakenVariables;
	targets.insert(addressTakenVariables.begin(), addressTakenVariables.end());
}

static VariableStorageSet possibleAddressTargets(InferenceContext &context, const AddressProvenance &provenance) {
	VariableStorageSet targets = provenance.mayTargets;
	if (provenance.unknown)
		addUnknownAddressUniverse(context, targets);
	return targets;
}

static void collectTransitiveAddressTargets(
	InferenceContext &context, const AddressProvenance &provenance, VariableStorageSet &targets, bool &unknown
) {
	unknown = unknown || provenance.unknown;
	for (const VariableStorageKey &target : provenance.mayTargets) {
		if (!targets.insert(target).second)
			continue;
		Variable *variable = variableForAddressTarget(target);
		const VariableAddressProvenance &variables = context.currentAddressState.read().variables;
		auto stored = variables.find(target);
		if (stored == variables.end()) {
			if (variable && typeMayContainAddresses(variable->type))
				unknown = true;
			continue;
		}
		if (!stored->second.mayTargets.empty() || stored->second.unknown)
			collectTransitiveAddressTargets(context, stored->second, targets, unknown);
	}
}

static void invalidateAddressTargets(InferenceContext &context, const AddressProvenance &provenance, bool transitive) {
	VariableStorageSet targets;
	bool unknown = provenance.unknown;
	if (transitive)
		collectTransitiveAddressTargets(context, provenance, targets, unknown);
	else
		targets = provenance.mayTargets;
	if (unknown) {
		noteUnknownAddressWrite(context);
		addUnknownAddressUniverse(context, targets);
		if (transitive) {
			std::vector<VariableStorageKey> addressTaken(targets.begin(), targets.end());
			for (const VariableStorageKey &target : addressTaken) {
				const VariableAddressProvenance &variables = context.currentAddressState.read().variables;
				auto stored = variables.find(target);
				if (stored == variables.end())
					continue;
				bool nestedUnknown = false;
				collectTransitiveAddressTargets(context, stored->second, targets, nestedUnknown);
			}
		}
	}
	for (const VariableStorageKey &target : targets) {
		noteAddressTargetWrite(context, target);
		context.setKnownConstant(target, {});
		Variable *variable = variableForAddressTarget(target);
		if (context.currentAddressState.read().variables.contains(target) ||
			(variable && typeMayContainAddresses(variable->type)))
			context.setAddressProvenance(target, {.mayTargets = {}, .unknown = true});
	}
}

static void applyStoreThroughAddress(
	InferenceContext &context, const AddressProvenance &destination, Expression *assignedExpression,
	const BindingFrameStack &bindingFrameStack
) {
	VariableStorageSet targets = possibleAddressTargets(context, destination);
	if (destination.unknown)
		noteUnknownAddressWrite(context);
	if (targets.empty())
		return;
	bool definiteTarget = !destination.unknown && !destination.mayBeNull && !destination.mayBeStatic && targets.size() == 1;
	CompileTimeValue assignedValue =
		assignedExpression ? context.lookupExpressionValue(assignedExpression) : CompileTimeValue{};
	AddressProvenance assignedProvenance = assignedExpression
											   ? inferAddressProvenance(assignedExpression, context, bindingFrameStack)
											   : AddressProvenance{.mayTargets = {}, .unknown = true};
	for (const VariableStorageKey &target : targets) {
		noteAddressTargetWrite(context, target);
		CompileTimeValue previousValue = context.lookupKnownConstant(target);
		context.setKnownConstant(target, definiteTarget || previousValue == assignedValue ? assignedValue : CompileTimeValue{});
		if (definiteTarget) {
			context.setAddressProvenance(target, assignedProvenance);
		} else {
			AddressProvenance possibleProvenance = context.lookupAddressProvenance(target);
			joinAddressProvenance(possibleProvenance, assignedProvenance);
			context.setAddressProvenance(target, std::move(possibleProvenance));
		}
	}
}

static void retainExternalAddress(InferenceContext &context, const AddressProvenance &provenance) {
	joinAddressProvenance(context.currentAddressState.write().externallyEscaped, provenance);
	if (provenance.unknown)
		noteUnknownExternalEscape(context);
}

static void invalidateExternalCallWrites(InferenceContext &context) {
	AddressProvenance externallyEscaped = context.currentAddressState.read().externallyEscaped;
	invalidateAddressTargets(context, externallyEscaped, true);
}
