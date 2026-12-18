#include "llvm/IR/Module.h"

#include "compile_time_numeric_token.inl"
#include "function_inference_integer_evaluation.inl"
#include "function_inference_type_merging.inl"
#include "numericLiteral.h"

#include "intrinsic_constant_evaluation.inl"

static CompileTimeValue
inferIntrinsicCompileTimeValue(Expression *expr, InferenceContext &context, const BindingFrameStack &bindingFrameStack) {
	(void)bindingFrameStack;
	if (!expr)
		return {};
	if (intrinsicKind(expr->intrinsicName) == IntrinsicKind::Return && expr->arguments.size() > 1)
		return context.lookupExpressionValue(expr->arguments[1]);
	if (intrinsicKind(expr->intrinsicName) == IntrinsicKind::Subject && expr->subjectSetter) {
		if (Expression *place = expr->subjectSetter->subjectPlace)
			return place->kind == Expression::Kind::Variable ? context.lookupKnownConstant(variableStorageKey(place))
															 : CompileTimeValue{};
		return context.lookupStoredExpressionValue(expr->subjectSetter->arguments.back());
	}
	return evaluatePureIntrinsicCompileTimeValue(expr, context.parseContext, [&](Expression *argumentExpression) {
		return context.lookupExpressionValue(argumentExpression);
	}, [&](Expression *expression) {
		return context.lookupExpressionValue(expression);
	});
}

static Variable *findExecutionSectionVariable(Section *section, const std::string &name) {
	if (!section)
		return nullptr;
	auto it = section->variables.find(name);
	return it != section->variables.end() ? it->second : nullptr;
}

static CopyOnWrite<Expression::SectionOutcome> sectionOutcomeForIntrinsic(
	IntrinsicKind kind, const CompileTimeValue &conditionValue = {}, const DataType &conditionType = {}
) {
	Expression::SectionOutcome outcome;
	outcome.conditionType = conditionType;
	switch (kind) {
	case IntrinsicKind::If:
		outcome.kind = Expression::SectionOutcome::Kind::Conditional;
		outcome.conditionValue = conditionValue;
		break;
	case IntrinsicKind::ElseIf:
		outcome.kind = Expression::SectionOutcome::Kind::AlternativeConditional;
		outcome.conditionValue = conditionValue;
		break;
	case IntrinsicKind::Else:
		outcome.kind = Expression::SectionOutcome::Kind::Alternative;
		break;
	case IntrinsicKind::LoopWhile:
		outcome.kind = Expression::SectionOutcome::Kind::Loop;
		outcome.conditionValue = conditionValue;
		break;
	case IntrinsicKind::Switch:
		outcome.kind = Expression::SectionOutcome::Kind::Switch;
		outcome.conditionValue = conditionValue;
		break;
	case IntrinsicKind::Case:
		outcome.kind = Expression::SectionOutcome::Kind::Case;
		outcome.conditionValue = conditionValue;
		break;
	case IntrinsicKind::DefaultCase:
		outcome.kind = Expression::SectionOutcome::Kind::DefaultCase;
		break;
	case IntrinsicKind::Return:
		outcome.kind = Expression::SectionOutcome::Kind::FunctionReturn;
		break;
	default:
		return {};
	}
	return CopyOnWrite<Expression::SectionOutcome>(std::move(outcome));
}

struct PureExpressionExecutionResult {
	CompileTimeValue value;
	bool returned = false;
	CopyOnWrite<Expression::SectionOutcome> sectionOutcome;
};

struct PureSectionFlexBodyExecutionFrame {
	Section *definitionSection{};
	InstantiatedSectionBody *definitionBody{};
	Section *bodySection{};
	InstantiatedSectionBody *instantiatedBody{};
	BindingFrameStack callerBindings;
	Expression::SectionBodyExecution bodyExecution = Expression::SectionBodyExecution::None;
};

struct PureExecutionState {
	ParseContext &parseContext;
	InferenceContext &inferenceContext;
	size_t steps = 0;
	size_t depth = 0;
	std::vector<InstantiatedSectionBody *> activeBodies;
	std::vector<PureSectionFlexBodyExecutionFrame> sectionFlexBodyFrames;
	std::vector<Section *> activeFlexDefinitionStack;
	std::vector<Section *> flexCallSiteSectionStack;
	std::vector<InferenceReadOwner> valueReadOwners;

	PureExecutionState(ParseContext &context, InferenceContext &inference)
		: parseContext(context), inferenceContext(inference) {}
	void
	recordValueRead(const Section &section, const std::optional<std::shared_ptr<const VariableStorageScope>> &scope) const {
		if (valueReadOwners.empty()) {
			inferenceContext.recordBodyRead(section, scope);
			return;
		}
		if (const auto &record = parseContext.recordInferenceDependency) {
			record(valueReadOwners.back(), section, scope);
			if (inferenceContext.dependencyReads.constraintProbe)
				record(
					{.section = nullptr, .scope = {}, .constraintProbe = inferenceContext.dependencyReads.constraintProbe},
					section, scope
				);
		}
	}
};

struct ScopedPureValueReads {
	PureExecutionState &state;
	ScopedPureValueReads(
		PureExecutionState &state, const Section *section, const std::shared_ptr<const VariableStorageScope> &scope
	)
		: state(state) {
		state.valueReadOwners.push_back({.section = section, .scope = scope, .constraintProbe = {}});
	}
	~ScopedPureValueReads() { state.valueReadOwners.pop_back(); }
};

// Unknown control flow and resource exhaustion unwind the entire evaluator.
// A local unknown result could let a caller continue and cache a partial result.
struct PureExecutionStopped {
	const char *detail = nullptr;
};

struct ScopedPureExecution {
	PureExecutionState &state;

	ScopedPureExecution(PureExecutionState &executionState) : state(executionState) {
		constexpr size_t maxSteps = 1000000;
		constexpr size_t maxDepth = 256;
		if (state.steps >= maxSteps)
			throw PureExecutionStopped{"Compile-time evaluation exceeded the step limit"};
		if (state.depth >= maxDepth)
			throw PureExecutionStopped{"Compile-time evaluation exceeded the nesting limit"};
		state.steps++;
		state.depth++;
	}

	~ScopedPureExecution() {
		requireCompilerInvariant(state.depth != 0, "pure execution depth underflowed");
		state.depth--;
	}
};

struct PureExecutionFrame {
	Instantiation *instantiation{};
	std::map<VariableStorageKey, CompileTimeValue> localValues;
	std::unordered_map<Expression *, CompileTimeValue> subjectValues;
};

static Expression *resolvePureExecutionBinding(
	Expression *expr, const BindingFrameStack &bindingFrameStack, BindingFrameStack *outBindingFrameStack = nullptr
) {
	ResolvedBindingLayers resolved = resolveExpressionBindingWithCallerScope(expr, bindingFrameStack);
	if (outBindingFrameStack)
		*outBindingFrameStack = std::move(resolved.bindingFrameStack);
	return resolved.expression;
}

static PatternDefinition *selectedDefinitionForPureExecution(Expression *expr, const Instantiation *) {
	if (!expr || expr->kind != Expression::Kind::PatternCall)
		return nullptr;
	return expr->selectedPatternDefinition;
}

static void setPureExecutionLocalValue(PureExecutionFrame &frame, VariableStorageKey storage, const CompileTimeValue &value) {
	frame.localValues[storage] = value;
}

static bool
lookupPureExecutionLocalValue(const PureExecutionFrame &frame, VariableStorageKey storage, CompileTimeValue &outValue) {
	auto it = frame.localValues.find(storage);
	if (it == frame.localValues.end())
		return false;
	outValue = it->second;
	return true;
}

template <typename ReadArgumentValueFn>
static bool collectKnownCallArgumentValues(
	Expression *expr, PatternDefinition *definition, ReadArgumentValueFn &&readArgumentValue,
	std::vector<std::pair<std::string, Expression *>> &outBindings,
	std::vector<std::pair<std::string, CompileTimeValue>> &outValues
) {
	outBindings.clear();
	outValues.clear();
	collectPatternCallBindingPairs(expr, definition, outBindings);
	outValues.reserve(outBindings.size());
	for (const auto &[parameterName, argumentExpression] : outBindings) {
		CompileTimeValue argumentValue = readArgumentValue(argumentExpression);
		if (!isCompileTimeKnown(argumentValue))
			return false;
		outValues.push_back({parameterName, argumentValue});
	}
	return true;
}

static std::vector<CompileTimeValue>
compileTimeArgumentValueVector(const std::vector<std::pair<std::string, CompileTimeValue>> &argumentValues) {
	std::vector<CompileTimeValue> values;
	values.reserve(argumentValues.size());
	for (const auto &[name, value] : argumentValues) {
		(void)name;
		values.push_back(value);
	}
	return values;
}

static PureExpressionExecutionResult evaluatePureExpression(
	Expression *expr, PureExecutionState &state, PureExecutionFrame &frame, const BindingFrameStack &bindingFrameStack
);

static PureExpressionExecutionResult executePureSection(
	PureExecutionState &state, PureExecutionFrame &frame, Section *section, InstantiatedSectionBody *body,
	Expression *openingExpression, const BindingFrameStack &bindingFrameStack
);

#include "function_inference_pure_flex.inl"

static CompileTimeValue pureExecutionImmediateValue(Expression *expr) {
	if (!expr)
		return {};
	switch (expr->kind) {
	case Expression::Kind::Variable:
		if (expr->variable) {
			if (std::optional<CompileTimeValue> numericLiteral = parseCompileTimeNumericToken(expr->variable->name))
				return *numericLiteral;
		}
		return {};
	case Expression::Kind::Pending:
		if (expr->patternReference) {
			auto &elements = expr->patternReference->patternElements;
			if (elements.empty())
				elements = getPatternElements(expr->patternReference->pattern.text);
			if (elements.size() == 1 && (elements[0].type == PatternElement::Type::Variable ||
										 elements[0].type == PatternElement::Type::VariableLike)) {
				if (std::optional<CompileTimeValue> numericLiteral = parseCompileTimeNumericToken(elements[0].text))
					return *numericLiteral;
			}
		}
		return {};
	default:
		return {};
	}
}

static CompileTimeValue pureExecutionStoredValue(Expression *expr, const PureExecutionState &state) {
	return state.inferenceContext.lookupExpressionValue(expr);
}

#include "pure_execution_body.inl"

static CompileTimeValue executePureInstantiationReturnValue(
	PureExecutionState &state, Section *section, Instantiation &instantiation,
	const std::vector<std::pair<std::string, CompileTimeValue>> &argumentValues
) {
	if (!section || instantiation.purity != InstantiationPurity::Pure || instantiation.inferring ||
		instantiation.needsReinfer || !instantiation.valid || !instantiation.returnType.isDeduced() ||
		instantiation.returnType.kind == DataType::Kind::Void)
		return {};
	requireCompilerInvariant(
		static_cast<bool>(instantiation.storageScope), "pure execution encountered an instantiation without a unit scope"
	);
	state.recordValueRead(*section, instantiation.storageScope);
	std::vector<CompileTimeValue> argumentValueKey = compileTimeArgumentValueVector(argumentValues);
	std::optional<InferenceReadOwner> valueOwner;
	if (!state.valueReadOwners.empty())
		valueOwner = state.valueReadOwners.back();
	auto observe = [&](const CompileTimeValue &value) {
		if (const auto &record = state.parseContext.recordInferenceValue) {
			auto emit = [&](const InferenceReadOwner &owner) {
				record(owner, *section, instantiation.storageScope, argumentValueKey, value);
			};
			if (valueOwner)
				emit(*valueOwner);
			else
				state.inferenceContext.recordDependencyRead(emit);
		}
	};
	// An evaluation that cannot produce a portable result still consumes the
	// body. Keep that dependency even if execution stops before returning.
	observe({});
	auto cachedIt = instantiation.pureReturnValuesByArguments.find(argumentValueKey);
	if (cachedIt != instantiation.pureReturnValuesByArguments.end()) {
		observe(cachedIt->second);
		return cachedIt->second;
	}
	if (!ensurePureExecutionBody(state, section, instantiation, argumentValues))
		return {};
	PureExecutionFrame frame;
	frame.instantiation = &instantiation;
	requireCompilerInvariant(
		instantiation.body->sourceSection == section, "pure execution encountered an instantiation body for another section"
	);
	ScopedPureValueReads valueReads(state, section, instantiation.storageScope);
	for (const auto &[parameterName, value] : argumentValues) {
		Variable *parameterVariable = findExecutionSectionVariable(section, parameterName);
		if (!parameterVariable || !parameterVariable->definition)
			continue;
		setPureExecutionLocalValue(frame, variableStorageKey(parameterVariable->definition, instantiation.body.get()), value);
	}
	PureExpressionExecutionResult executionResult{};
	bool hasImplicitDefinitionValue = false;
	section->forEachDefinitionBodySection([&](Section *bodySection) {
		InstantiatedSectionBody *activeBody =
			bodySection == section ? instantiation.body.get() : instantiation.body->bodyForChild(bodySection);
		requireCompilerInvariant(activeBody, "pure execution could not find the inferred definition body");
		executionResult = executePureSection(state, frame, bodySection, activeBody, nullptr, {});
		hasImplicitDefinitionValue = !executionResult.returned &&
									 (bodySection->type == SectionType::Get || bodySection->type == SectionType::Replacement) &&
									 isCompileTimeKnown(executionResult.value);
		return !executionResult.returned;
	});
	if ((!executionResult.returned && !hasImplicitDefinitionValue) || !isCompileTimeKnown(executionResult.value))
		return {};
	if (state.inferenceContext.trial && state.inferenceContext.trialJournal)
		state.inferenceContext.trialJournal->recordInstantiationWrite(&instantiation);
	observe(executionResult.value);
	instantiation.pureReturnValuesByArguments.emplace(std::move(argumentValueKey), executionResult.value);
	instantiation.valueSummaryChanged = true;
	return executionResult.value;
}

static PureExpressionExecutionResult evaluatePureExpression(
	Expression *expr, PureExecutionState &state, PureExecutionFrame &frame, const BindingFrameStack &bindingFrameStack
) {
	if (!expr)
		return {};
	ScopedPureExecution execution(state);
	BindingFrameStack resolvedBindingFrameStack;
	Expression *resolvedExpression = resolvePureExecutionBinding(expr, bindingFrameStack, &resolvedBindingFrameStack);
	if (resolvedExpression && resolvedExpression != expr)
		return evaluatePureExpression(resolvedExpression, state, frame, resolvedBindingFrameStack);

	CompileTimeValue immediateValue = pureExecutionImmediateValue(expr);
	if (isCompileTimeKnown(immediateValue))
		return {immediateValue, false, {}};

	switch (expr->kind) {
	case Expression::Kind::Literal: {
		CompileTimeValue value = pureExecutionStoredValue(expr, state);
		requireCompilerInvariant(isCompileTimeKnown(value), "pure execution lost an inferred literal value");
		return {value, false, {}};
	}
	case Expression::Kind::TypedPlaceholder:
	case Expression::Kind::Pending:
	case Expression::Kind::ArrayLiteral:
	case Expression::Kind::ArgumentPack:
		return {pureExecutionStoredValue(expr, state), false, {}};

	case Expression::Kind::Variable: {
		CompileTimeValue localValue{};
		if (lookupPureExecutionLocalValue(frame, variableStorageKey(expr), localValue))
			return {localValue, false, {}};
		return {pureExecutionStoredValue(expr, state), false, {}};
	}

	case Expression::Kind::IntrinsicCall: {
		IntrinsicKind kind = intrinsicKind(expr->intrinsicName);
		if (kind == IntrinsicKind::SetSubject) {
			auto value = evaluatePureExpression(expr->arguments[1], state, frame, bindingFrameStack);
			requireCompilerInvariant(!value.returned, "subject value returned during pure evaluation");
			frame.subjectValues[expr] = std::move(value.value);
			return {};
		}
		if (kind == IntrinsicKind::Subject) {
			Expression *place = expr->subjectSetter->subjectPlace;
			if (place) {
				// The pure interpreter tracks variable slots but cannot load an indirect address.
				if (place->kind != Expression::Kind::Variable)
					return {};

				CompileTimeValue value;
				if (lookupPureExecutionLocalValue(frame, variableStorageKey(place), value))
					return {value, false, {}};
			}
			auto value = frame.subjectValues.find(expr->subjectSetter);
			requireCompilerInvariant(value != frame.subjectValues.end(), "pure subject read has no executed assignment");
			return {value->second, false, {}};
		}
		if (isTypeQueryIntrinsicKind(kind))

			return {pureExecutionStoredValue(expr, state), false, {}};
		if (kind == IntrinsicKind::ExecuteBody)
			return executePureSectionFlexCallerBody(expr, state, frame);
		if (kind == IntrinsicKind::Discard) {
			auto argument = evaluatePureExpression(expr->arguments[1], state, frame, bindingFrameStack);
			if (argument.returned)
				return argument;
			return {};
		}
		if (kind == IntrinsicKind::Return) {
			if (expr->arguments.size() <= 1)
				return {{}, true, {}};
			PureExpressionExecutionResult valueResult =
				evaluatePureExpression(expr->arguments[1], state, frame, bindingFrameStack);
			valueResult.returned = true;
			return valueResult;
		}
		if (isVariableStoreIntrinsic(kind)) {
			if (expr->arguments.size() <= 2)
				crashCompilerBug("store intrinsic missing destination or value during pure execution");
			Expression *destinationExpression =
				resolveThroughBindingLayers(expr->arguments[1], bindingFrameStack, selectedFlexBindingExpansion).expression;
			PureExpressionExecutionResult valueResult =
				evaluatePureExpression(expr->arguments[2], state, frame, bindingFrameStack);
			if (valueResult.returned)
				crashCompilerBug("store value evaluation returned unexpectedly during pure execution");
			if (kind == IntrinsicKind::Assign)
				frame.subjectValues[expr] = valueResult.value;
			if (destinationExpression && destinationExpression->subjectSetter)
				destinationExpression = destinationExpression->subjectSetter->subjectPlace;
			if (!destinationExpression || destinationExpression->kind != Expression::Kind::Variable ||
				!destinationExpression->variable) {
				return {};
			}
			setPureExecutionLocalValue(frame, variableStorageKey(destinationExpression), valueResult.value);
			return {};
		}

		if (auto conditional = conditionalOperands(kind); conditional && !expr->type.isMetaType()) {
			auto conditionResult = evaluatePureExpression(expr->arguments[1], state, frame, bindingFrameStack);
			if (conditionResult.returned)
				return conditionResult;
			const bool *condition = std::get_if<bool>(&conditionResult.value);
			if (!condition)
				throw PureExecutionStopped{};
			size_t selected = conditional->selected(*condition);
			return selected ? evaluatePureExpression(expr->arguments[selected], state, frame, bindingFrameStack)
							: PureExpressionExecutionResult{*condition, false, {}};
		}

		std::unordered_map<Expression *, CompileTimeValue> argumentValues;
		for (size_t i = 1; i < expr->arguments.size(); i++) {
			PureExpressionExecutionResult argumentResult =
				evaluatePureExpression(expr->arguments[i], state, frame, bindingFrameStack);
			if (argumentResult.returned)
				crashCompilerBug("intrinsic argument evaluation returned unexpectedly during pure execution");
			argumentValues[expr->arguments[i]] = argumentResult.value;
		}
		PureExpressionExecutionResult result{
			evaluatePureIntrinsicCompileTimeValue(
				expr, state.parseContext,
				[&](Expression *argumentExpression) {
			auto it = argumentValues.find(argumentExpression);
			return it != argumentValues.end() ? it->second : CompileTimeValue{};
		},
				[&](Expression *expression) {
			return pureExecutionStoredValue(expression, state);
		}
			),
			false,
			{},
		};
		CompileTimeValue conditionValue;
		DataType conditionType;
		if ((kind == IntrinsicKind::If || kind == IntrinsicKind::ElseIf || kind == IntrinsicKind::LoopWhile ||
			 kind == IntrinsicKind::Switch || kind == IntrinsicKind::Case) &&
			expr->arguments.size() > 1) {
			conditionValue = argumentValues[expr->arguments[1]];
			conditionType = expr->arguments[1]->type;
		}
		result.sectionOutcome = sectionOutcomeForIntrinsic(kind, conditionValue, conditionType);
		return result;
	}

	case Expression::Kind::PatternCall: {
		PatternDefinition *selectedDefinition = selectedDefinitionForPureExecution(expr, frame.instantiation);
		if (!selectedDefinition || !selectedDefinition->section)
			crashCompilerBug("pure execution encountered a pattern call without a selected definition");
		Section *matchedSection = selectedDefinition->section;
		if (matchedSection->type == SectionType::Class && !matchedSection->isFlex)
			return {pureExecutionStoredValue(expr, state), false, {}};
		if (matchedSection->isFlex)
			return executePureFlexCall(expr, selectedDefinition, state, frame, bindingFrameStack);
		std::vector<std::pair<std::string, Expression *>> parameterBindings;
		std::vector<std::pair<std::string, CompileTimeValue>> argumentValues;
		if (!collectKnownCallArgumentValues(expr, selectedDefinition, [&](Expression *argumentExpression) {
			return evaluatePureExpression(argumentExpression, state, frame, bindingFrameStack).value;
		}, parameterBindings, argumentValues)) {
			return {};
		}
		Instantiation *selectedInstantiation = expr->selectedInstantiation;
		if (!selectedInstantiation)
			crashCompilerBug("pure execution encountered a non-flex call without its selected instantiation");
		return {executePureInstantiationReturnValue(state, matchedSection, *selectedInstantiation, argumentValues), false, {}};
	}
	}

	crashCompilerBug("unhandled expression kind during pure execution");
}

static PureExpressionExecutionResult executePureSectionBodyOnce(
	PureExecutionState &state, PureExecutionFrame &frame, Section *section, InstantiatedSectionBody *body,
	const BindingFrameStack &bindingFrameStack
) {
	requireCompilerInvariant(body && body->sourceSection == section, "pure execution received the wrong inferred section body");
	ScopedPureActiveBody activeBody(state, body);
	auto executeOpenedSection = [&](CodeLine *line, Expression *lineExpression) -> PureExpressionExecutionResult {
		if (!line || !line->sectionOpening || !line->sectionOpening->runsInEnclosingBody())
			return {};
		if (lineExpression && lineExpression->sectionBodyExecution != Expression::SectionBodyExecution::None)
			return {};
		InstantiatedSectionBody *openedBody = body->bodyForChild(line->sectionOpening);
		requireCompilerInvariant(openedBody, "pure execution could not find an inferred child section body");
		return executePureSection(state, frame, line->sectionOpening, openedBody, lineExpression, bindingFrameStack);
	};

	PureExpressionExecutionResult lastResult{};
	for (size_t i = 0; i < section->codeLines.size(); i++) {
		CodeLine *line = section->codeLines[i];
		Expression *lineExpression = body->lineExpression(i);
		if (lineExpression && line->sectionOpening && line->sectionOpening->runsInEnclosingBody() &&
			lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Conditional) {
			size_t chainEnd = i;
			while (chainEnd + 1 < section->codeLines.size()) {
				CodeLine *next = section->codeLines[chainEnd + 1];
				if (!next->sectionOpening || !next->sectionOpening->runsInEnclosingBody())
					break;
				Expression *nextExpression = body->lineExpression(chainEnd + 1);
				if (!nextExpression)
					break;
				Expression::SectionOutcome::Kind nextKind = nextExpression->sectionOutcome.read().kind;
				if (nextKind != Expression::SectionOutcome::Kind::AlternativeConditional &&
					nextKind != Expression::SectionOutcome::Kind::Alternative) {
					break;
				}
				chainEnd++;
			}

			std::optional<size_t> selectedBranch;
			for (size_t k = i; k <= chainEnd; k++) {
				Expression *branchExpression = body->lineExpression(k);
				PureExpressionExecutionResult headerResult =
					evaluatePureExpression(branchExpression, state, frame, bindingFrameStack);
				if (headerResult.returned)
					crashCompilerBug("branch header returned unexpectedly during pure execution");
				Expression::SectionOutcome::Kind branchKind = headerResult.sectionOutcome.read().kind;
				if (branchKind == Expression::SectionOutcome::Kind::Alternative) {
					selectedBranch = k;
					break;
				}
				requireCompilerInvariant(
					branchKind == (k == i ? Expression::SectionOutcome::Kind::Conditional
										  : Expression::SectionOutcome::Kind::AlternativeConditional),
					"pure branch execution encountered invalid section-outcome metadata"
				);
				auto *condition = std::get_if<bool>(&headerResult.sectionOutcome.read().conditionValue);
				if (!condition)
					throw PureExecutionStopped{};
				if (*condition) {
					selectedBranch = k;
					break;
				}
			}
			if (selectedBranch.has_value()) {
				PureExpressionExecutionResult branchResult =
					executeOpenedSection(section->codeLines[*selectedBranch], body->lineExpression(*selectedBranch));
				if (branchResult.returned)
					return branchResult;
			}
			i = chainEnd;
			continue;
		}

		if (lineExpression) {
			PureExpressionExecutionResult lineResult = evaluatePureExpression(lineExpression, state, frame, bindingFrameStack);
			if (lineResult.returned)
				return lineResult;
			lastResult = lineResult;
		}

		PureExpressionExecutionResult openedSectionResult = executeOpenedSection(line, lineExpression);
		if (openedSectionResult.returned)
			return openedSectionResult;
	}
	return lastResult;
}

static PureExpressionExecutionResult executePureSection(
	PureExecutionState &state, PureExecutionFrame &frame, Section *section, InstantiatedSectionBody *body,
	Expression *openingExpression, const BindingFrameStack &bindingFrameStack
) {
	if (!section)
		return {};
	requireCompilerInvariant(body && body->sourceSection == section, "pure execution received the wrong inferred section body");
	ScopedPureExecution execution(state);
	if (openingExpression && openingExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Switch) {
		PureExpressionExecutionResult headerResult = evaluatePureExpression(openingExpression, state, frame, bindingFrameStack);
		if (headerResult.returned)
			crashCompilerBug("switch selector evaluation returned unexpectedly during pure execution");
		DataType selectorType = headerResult.sectionOutcome.read().conditionType;
		requireCompilerInvariant(selectorType.isInteger(), "pure switch selector has no integer type");
		auto selector =
			getCompileTimeIntegerBits(headerResult.sectionOutcome.read().conditionValue, selectorType.numericSize * 8);
		if (!selector)
			throw PureExecutionStopped{};
		ScopedPureActiveBody activeBody(state, body);
		std::optional<size_t> defaultLineIndex;
		for (size_t index = 0; index < section->codeLines.size(); index++) {
			Expression *caseExpression = body->lineExpression(index);
			PureExpressionExecutionResult caseResult = evaluatePureExpression(caseExpression, state, frame, bindingFrameStack);
			if (caseResult.returned)
				crashCompilerBug("switch case evaluation returned unexpectedly during pure execution");
			if (caseResult.sectionOutcome.read().kind == Expression::SectionOutcome::Kind::DefaultCase) {
				defaultLineIndex = index;
				continue;
			}
			requireCompilerInvariant(
				caseResult.sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Case,
				"pure switch execution encountered invalid case metadata"
			);
			auto caseValue =
				getCompileTimeIntegerBits(caseResult.sectionOutcome.read().conditionValue, selectorType.numericSize * 8);
			if (!caseValue)
				throw PureExecutionStopped{};
			if (caseValue != selector)
				continue;
			CodeLine *caseLine = section->codeLines[index];
			InstantiatedSectionBody *caseBody = body->bodyForChild(caseLine->sectionOpening);
			return executePureSection(state, frame, caseLine->sectionOpening, caseBody, caseExpression, bindingFrameStack);
		}
		if (!defaultLineIndex)
			return {};
		CodeLine *defaultLine = section->codeLines[*defaultLineIndex];
		InstantiatedSectionBody *defaultBody = body->bodyForChild(defaultLine->sectionOpening);
		return executePureSection(
			state, frame, defaultLine->sectionOpening, defaultBody, body->lineExpression(*defaultLineIndex), bindingFrameStack
		);
	}
	if (!openingExpression || openingExpression->sectionOutcome.read().kind != Expression::SectionOutcome::Kind::Loop)
		return executePureSectionBodyOnce(state, frame, section, body, bindingFrameStack);
	if (openingExpression->staticLoopBodies) {
		for (const auto &iteration : *openingExpression->staticLoopBodies) {
			auto result = executePureSectionBodyOnce(state, frame, section, iteration.get(), bindingFrameStack);
			if (result.returned)
				return result;
		}
		return {};
	}
	while (true) {
		PureExpressionExecutionResult headerResult = evaluatePureExpression(openingExpression, state, frame, bindingFrameStack);
		if (headerResult.returned)
			crashCompilerBug("loop condition evaluation returned unexpectedly during pure execution");
		requireCompilerInvariant(
			headerResult.sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Loop,
			"pure loop execution encountered invalid section-outcome metadata"
		);
		auto *condition = std::get_if<bool>(&headerResult.sectionOutcome.read().conditionValue);
		if (!condition)
			throw PureExecutionStopped{};
		if (!*condition)
			return {};
		PureExpressionExecutionResult bodyResult = executePureSectionBodyOnce(state, frame, section, body, bindingFrameStack);
		if (bodyResult.returned)
			return bodyResult;
	}
}

static CompileTimeValue evaluatePureFunctionCallReturnValue(
	Expression *expr, PatternDefinition *definition, Section *section, Instantiation &instantiation, InferenceContext &context,
	const BindingFrameStack &bindingFrameStack
) {
	if (!expr || !definition || !section || instantiation.purity != InstantiationPurity::Pure || instantiation.inferring ||
		!instantiation.valid || instantiation.needsReinfer || !instantiation.returnType.isDeduced())
		return {};
	std::vector<std::pair<std::string, Expression *>> parameterBindings;
	std::vector<std::pair<std::string, CompileTimeValue>> argumentValues;
	if (!collectKnownCallArgumentValues(expr, definition, [&](Expression *argumentExpression) {
		return resolveStoredCompileTimeValue(argumentExpression, bindingFrameStack, &context);
	}, parameterBindings, argumentValues)) {
		return {};
	}
	PureExecutionState executionState{context.parseContext, context};
	try {
		return executePureInstantiationReturnValue(executionState, section, instantiation, argumentValues);
	} catch (const PureExecutionStopped &stopped) {
		if (stopped.detail)
			context.fail(buildFailureDetailDiagnostic(expr->range, stopped.detail), 0);
		return {};
	}
}

static Instantiation *ensureCallableFunctionInstantiationInferred(
	const CallableFunctionMatch &match, InferenceContext &context, const Range &referenceRange
) {
	PatternDefinition *definition = match.definition;
	if (!definition || !definition->section || definition->section->type != SectionType::Function ||
		definition->section->isFlex) {
		context.setTypeFailure("function reference requires a non-flex function");
		return nullptr;
	}
	if (context.parseContext.options.emitSPIRV) {
		context.setTypeFailure("function references are unavailable for SPIR-V targets");
		return nullptr;
	}
	std::vector<CallableFunctionParameter> parameters;
	collectCallableFunctionParameters(match, parameters);
	std::vector<std::unique_ptr<Expression>> ownedArguments;
	std::vector<std::pair<std::string, Expression *>> parameterBindings;
	std::vector<DataType> argumentTypes;
	ownedArguments.reserve(parameters.size());
	parameterBindings.reserve(parameters.size());
	argumentTypes.reserve(parameters.size());
	for (const CallableFunctionParameter &parameter : parameters) {
		const std::string &parameterName = parameter.name;
		const DataType &parameterType = parameter.type;
		if (parameter.requiresCompileTimeValue || parameterType.isMetaType()) {
			context.setTypeFailure("function reference cannot bind fixed parameter '" + parameterName + "'");
			return nullptr;
		}
		if (!parameterType.isConcrete()) {
			context.setTypeFailure("function reference requires a concrete type for parameter '" + parameterName + "'");
			return nullptr;
		}
		if (parameterType.isMetaType() || parameterType.kind == DataType::Kind::Void) {
			context.setTypeFailure("function reference parameter '" + parameterName + "' is not a runtime value");
			return nullptr;
		}
		auto argument = std::make_unique<Expression>();
		argument->kind = Expression::Kind::TypedPlaceholder;
		argument->type = parameterType;
		argument->range = referenceRange;
		parameterBindings.push_back({parameterName, argument.get()});
		argumentTypes.push_back(parameterType);
		ownedArguments.push_back(std::move(argument));
	}
	if (!ensureSectionInstantiationInferred(
			context.parseContext, definition->section, definition, parameterBindings, argumentTypes, {},
			context.currentInstantiation, &context
		)) {
		return nullptr;
	}
	InstantiationKey key{.argumentTypes = argumentTypes, .compileTimeParameters = {}};
	auto instantiation = definition->section->instantiations.find(key);
	requireCompilerInvariant(
		instantiation != definition->section->instantiations.end(),
		"callable inference did not retain its selected instantiation"
	);
	if (context.trial) {
		if (context.groupingTrialJournal)
			context.groupingTrialJournal->recordCallableInstantiationWrite(context.trialCallableInstantiations, definition);
		context.trialCallableInstantiations[definition] = &instantiation->second;
	} else
		definition->callableInstantiation = &instantiation->second;
	return &instantiation->second;
}

void recordInferenceRestoration(InferenceContext *context, Section *section, const InstantiationKey &key) {
	if (context && context->trial && context->trialJournal)
		context->trialJournal->recordSectionInstantiationWrite(section, key);
}

void recordInferenceClassRestoration(InferenceContext *context, ClassDefinition *definition) {
	if (context && context->trial && context->trialJournal)
		context->trialJournal->recordClassInstantiationAppend(definition);
}

void recordInferenceClassRequestRestoration(InferenceContext *context, ClassDefinition *definition, const std::string &key) {
	if (context && context->trial && context->trialJournal)
		context->trialJournal->classRequestInsertions.emplace_back(definition, key);
}

static CompileTimeValue
inferVariableCompileTimeValue(Expression *expr, InferenceContext &context, const BindingFrameStack &flexBindingFrameStack) {
	if (!expr || !expr->variable)
		return {};
	CompileTimeValue computedValue{};
	ResolvedBindingLayers resolved = resolveVariableBindingWithCallerScope(expr, flexBindingFrameStack);
	Expression *boundExpression = resolved.expression;
	if (boundExpression && boundExpression != expr) {
		computedValue = resolveStoredCompileTimeValue(boundExpression, resolved.bindingFrameStack, &context);
		if (isCompileTimeKnown(computedValue)) {
			context.setExpressionValue(boundExpression, computedValue);
		}
		if (!isCompileTimeKnown(computedValue) && boundExpression->kind == Expression::Kind::Variable &&
			boundExpression->variable) {
			Section *boundSection = boundExpression->range.line ? boundExpression->range.line->section : nullptr;
			Variable *boundVariable = boundSection ? boundSection->findVariable(boundExpression->variable) : nullptr;
			if (!boundVariable) {
				computedValue = boundExpression->variable->name;
				context.setExpressionValue(boundExpression, computedValue);
			}
		}
	}
	if (!isCompileTimeKnown(computedValue))
		computedValue = context.lookupKnownConstant(variableStorageKey(expr));
	if (!isCompileTimeKnown(computedValue) && context.currentInstantiation) {
		if (variableReferenceIsCurrentInstantiationParameter(context, expr->variable) &&
			context.currentInstantiation->requiredCompileTimeParameters.contains(expr->variable->name)) {
			auto it = context.currentInstantiation->constantParameterValues.find(expr->variable->name);
			if (it != context.currentInstantiation->constantParameterValues.end())
				computedValue = it->second;
		}
	}
	if (!isCompileTimeKnown(computedValue)) {
		if (std::optional<CompileTimeValue> numericToken = parseCompileTimeNumericToken(expr->variable->name))
			computedValue = *numericToken;
	}
	if (!isCompileTimeKnown(computedValue) && expr->type.kind == DataType::Kind::Type)
		computedValue = TypeReferenceValue::exact(expr->type);
	return computedValue;
}

#include "variable_flow.inl"

#include "intrinsics/store_inference.inl"
#include "return_inference.inl"
