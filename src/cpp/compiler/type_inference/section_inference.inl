#pragma once

#include "numberScopeRules.h"
#include "operand_reordering.inl"
#include "scopeRulesSection.h"
#include "section_inference_helpers.inl"
#include <chrono>
#include <unordered_set>

static bool inferStaticLoopIterations(
	Section *section, InstantiatedSectionBody *body, Expression *openingExpression, InferenceContext &context,
	const BindingFrameStack &bindings, size_t startLineIndex, bool &fallsThrough
);

static bool inferSectionLineRange(
	Section *section, InstantiatedSectionBody *body, Expression *openingExpression, InferenceContext &context,
	const BindingFrameStack &bindingFrameStack, size_t startLineIndex, bool initializeSection, bool *fallsThrough,
	bool stabilizeLoop = true
) {
	requireCompilerInvariant(!body || body->sourceSection == section, "active instantiated body does not match section");
	if (!context.parseContext.matchExecutionOnDemand(section)) {
		context.fail(context.parseContext.failedBodyMatches.at(section).front(), 2, false);
		context.typesValid = false;
		return false;
	}
	if (body && body->awaitingExecutionMatches)
		context.parseContext.materializeExecutionBody(*body);
	InstantiatedSectionBody *savedInstantiatedBody = context.currentInstantiatedSectionBody;
	context.currentInstantiatedSectionBody = body;
	InferenceContext::DependencyOwner dependencyOwner{
		section, context.dependencyReads.owner, body ? body->storageScope : nullptr
	};
	if ((context.parseContext.recordCallableLookup || context.parseContext.recordInferenceDependency) &&
		(section == context.parseContext.mainSection || (section->type == SectionType::Function && !section->isFlex) ||
		 section->type == SectionType::Retain || section->type == SectionType::Release))
		context.dependencyReads.owner = &dependencyOwner;
	struct InstantiatedBodyRestore {
		InferenceContext &context;
		InstantiatedSectionBody *savedBody;
		const InferenceContext::DependencyOwner *savedOwner;
		~InstantiatedBodyRestore() {
			context.currentInstantiatedSectionBody = savedBody;
			context.dependencyReads.owner = savedOwner;
		}
	} instantiatedBodyRestore{context, savedInstantiatedBody, dependencyOwner.parent};
	// The first valid inference determines operand ordering per code line. Later
	// passes reuse the committed grouping stored on the line itself.
	if (context.trial && context.trialJournal)
		context.trialJournal->recordTouchedSection(section);
	if (context.trial && context.trialJournal) {
		for (auto &[name, variable] : section->variables) {
			(void)name;
			if (!variable || variable->isGlobal)
				continue;
			context.trialJournal->recordVariableWrite(variable);
		}
	}
	resetSectionExpressionTypes(section, body, startLineIndex);
	if (initializeSection)
		resetSectionLocalVariableTypes(section);
	if (initializeSection && (section->isFlex || section->patternDefinitions.empty())) {
		for (auto &[name, boundVar] : section->variables) {
			if (!boundVar)
				continue;
			ResolvedBindingLayers resolvedBinding =
				resolveBindingReferenceWithCallerScope(boundVar->definition, nullptr, bindingFrameStack);
			Expression *boundExpr = resolvedBinding.expression;
			if (!boundExpr)
				continue;
			Expression *boundExprForType = boundExpr;
			DataType boundType =
				ensureExpressionTypeWithCurrentGrouping(boundExprForType, context, resolvedBinding.bindingFrameStack);
			if (!boundType.isDeduced())
				continue;
			if (context.trial && context.trialJournal)
				context.trialJournal->recordVariableWrite(boundVar);
			commitVariableTypeFromValue(boundVar, boundExpr, boundType);
			CompileTimeValue boundValue = context.lookupExpressionValue(boundExpr);
			context.setKnownConstant(boundVar->definition, boundValue);
			context.setAddressProvenance(
				boundVar->definition, inferAddressProvenance(boundExpr, context, resolvedBinding.bindingFrameStack)
			);
		}
	} else if (initializeSection) {
		seedNonFlexSectionParameterState(section, context);
	}

	bool loopSection = stabilizeLoop && sectionOutcomeIsLoop(openingExpression);
	struct StaticLoopScope {
		InferenceContext &context;
		bool active;
		StaticLoopScope(InferenceContext &context, bool active) : context(context), active(active) {
			if (active)
				context.staticLoopFrames.emplace_back();
		}
		~StaticLoopScope() {
			if (active)
				context.staticLoopFrames.pop_back();
		}
	} staticLoopScope(context, loopSection);
	KnownConstantState constantsAtLoopEntry;
	AddressInferenceState addressesAtLoopEntry;
	InferenceContext::SubjectState subjectAtLoopEntry;
	if (loopSection) {
		constantsAtLoopEntry = context.currentVariableValues;
		addressesAtLoopEntry = context.currentAddressState;
		subjectAtLoopEntry = context.currentSubject;
	}

	auto inferOpenedSection = [&](CodeLine *line, bool *openedSectionFallsThrough = nullptr) {
		if (!line || !line->sectionOpening || !line->sectionOpening->runsInEnclosingBody())
			return true;
		InstantiatedSectionBody *openedBody = body ? body->bodyForChild(line->sectionOpening) : nullptr;
		Expression *activeOpeningExpression = body && line->sectionOpening ? body->expressionForLine(line) : line->expression;
		if (activeOpeningExpression &&
			activeOpeningExpression->sectionBodyExecution != Expression::SectionBodyExecution::None) {
			if (openedSectionFallsThrough)
				*openedSectionFallsThrough = activeOpeningExpression->sectionBodyFallsThrough;
			return true;
		}
		if (!inferSection(
				line->sectionOpening, openedBody, activeOpeningExpression, context, bindingFrameStack, openedSectionFallsThrough
			)) {
			context.typesValid = false;
			return false;
		}
		return true;
	};
	auto inferLineExpression = [&](CodeLine *line, Expression *&lineExpression) {
		if (!lineExpression)
			return true;
		ScopedRecursiveInferenceObservation lineObservation(context, context.currentInstantiation);
		observeCodeLineGrouping(line, context);
		applyCodeLineGrouping(line, lineExpression, context);
		bool alreadyOrdered = codeLineCanReuseGrouping(line, context);
		bool ambiguityChecked = !context.trial || context.detectGroupingAmbiguity;
		if (!inferExpression(
				lineExpression, context, alreadyOrdered, bindingFrameStack, section->type != SectionType::Replacement
			)) {
			context.typesValid = false;
			return false;
		}
		// A recursive operand can leave more than one grouping provisional.
		// Reconsider them once the owning body pass supplies its return type.
		if (!lineObservation.observed())
			commitCodeLineGrouping(line, lineExpression, context, ambiguityChecked);
		bool finalReplacementValue = section->type == SectionType::Replacement && line == section->codeLines.back();
		if (!finalReplacementValue && !consumeStatementMemoryFacts(lineExpression, context))
			return false;
		lineExpression->executionFallsThrough = true;
		return true;
	};

	if (openingExpression && openingExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Switch) {
		struct SwitchBranch {
			size_t lineIndex;
			std::optional<llvm::APInt> value;
			bool isDefault;
		};
		auto entryConstants = context.currentVariableValues;
		auto entryAddresses = context.currentAddressState;
		InferenceContext::SubjectState entrySubject = context.currentSubject;
		std::vector<SwitchBranch> branches;
		std::optional<size_t> defaultBranch;
		std::unordered_set<std::string> caseValues;
		DataType selectorType = openingExpression->sectionOutcome.read().conditionType;
		requireCompilerInvariant(selectorType.isInteger(), "inferred switch outcome has no integer selector type");
		for (size_t index = 0; index < section->codeLines.size(); index++) {
			CodeLine *line = section->codeLines[index];
			Expression *&lineExpression = body ? body->lineExpression(index) : line->expression;
			if (!inferLineExpression(line, lineExpression))
				return false;
			Expression::SectionOutcome::Kind kind =
				lineExpression ? lineExpression->sectionOutcome.read().kind : Expression::SectionOutcome::Kind::None;
			if (kind == Expression::SectionOutcome::Kind::Alternative) {
				kind = Expression::SectionOutcome::Kind::DefaultCase;
				lineExpression->sectionOutcome.write().kind = kind;
			}
			if (kind != Expression::SectionOutcome::Kind::Case && kind != Expression::SectionOutcome::Kind::DefaultCase) {
				context.fail(Diagnostic(
					context.parseContext, Diagnostic::Level::Error, "switch body requires case",
					lineExpression ? lineExpression->range : Range(line, line->patternText)
				));
				return false;
			}
			bool isDefault = kind == Expression::SectionOutcome::Kind::DefaultCase;
			std::optional<llvm::APInt> caseValue;
			if (!isDefault) {
				caseValue = getCompileTimeIntegerBits(
					lineExpression->sectionOutcome.read().conditionValue, selectorType.numericSize * 8
				);
				if (!caseValue) {
					context.fail(Diagnostic(
						context.parseContext, Diagnostic::Level::Error, "case value must be constant integer",
						lineExpression->range
					));
					return false;
				}
			}
			if (isDefault) {
				if (defaultBranch) {
					context.fail(Diagnostic(
						context.parseContext, Diagnostic::Level::Error, "duplicate default case", lineExpression->range
					));
					return false;
				}
				defaultBranch = branches.size();
			} else if (!caseValues.insert(WideInteger{*caseValue, true}.toString(16)).second) {
				context.fail(
					Diagnostic(context.parseContext, Diagnostic::Level::Error, "duplicate case", lineExpression->range)
				);
				return false;
			}
			branches.push_back({index, caseValue, isDefault});
		}

		auto selector =
			getCompileTimeIntegerBits(openingExpression->sectionOutcome.read().conditionValue, selectorType.numericSize * 8);
		bool selectionKnown = selector.has_value();
		std::optional<size_t> selectedBranch;
		if (selectionKnown) {
			for (size_t index = 0; index < branches.size(); index++) {
				if (!branches[index].isDefault && branches[index].value == selector) {
					selectedBranch = index;
					break;
				}
			}
			if (!selectedBranch)
				selectedBranch = defaultBranch;
		}

		std::vector<KnownConstantState> fallthroughConstantStates;
		std::vector<AddressInferenceState> fallthroughAddressStates;
		std::vector<InferenceContext::SubjectState> fallthroughSubjectStates;
		auto inferBranch = [&](const SwitchBranch &branch) {
			context.currentVariableValues = entryConstants;
			context.currentAddressState = entryAddresses;
			context.currentSubject = entrySubject;
			bool branchFallsThrough = true;
			if (!inferOpenedSection(section->codeLines[branch.lineIndex], &branchFallsThrough))
				return false;
			if (branchFallsThrough) {
				fallthroughConstantStates.push_back(context.currentVariableValues);
				fallthroughAddressStates.push_back(context.currentAddressState);
				fallthroughSubjectStates.push_back(context.currentSubject);
			}
			return true;
		};
		for (size_t index = 0; index < branches.size(); index++) {
			Expression *&branchExpression = body ? body->lineExpression(branches[index].lineIndex)
												 : section->codeLines[branches[index].lineIndex]->expression;
			bool reachable = !selectionKnown || selectedBranch == index;
			branchExpression->sectionBodyReachable = reachable;
			if (reachable && !inferBranch(branches[index]))
				return false;
		}
		if ((selectionKnown && !selectedBranch) || (!selectionKnown && !defaultBranch)) {
			fallthroughConstantStates.push_back(entryConstants);
			fallthroughAddressStates.push_back(entryAddresses);
			fallthroughSubjectStates.push_back(entrySubject);
		}
		bool sectionFallsThrough = !fallthroughConstantStates.empty();
		openingExpression->branchSelection = Expression::BranchSelection{
			.known = selectionKnown,
			.selectedBranchIndex =
				selectionKnown && selectedBranch ? static_cast<int>(branches[*selectedBranch].lineIndex) : -1,
		};
		openingExpression->executionFallsThrough = sectionFallsThrough;
		if (sectionFallsThrough)
			mergeExecutionStates(context, fallthroughConstantStates, fallthroughAddressStates, fallthroughSubjectStates);
		if (fallsThrough)
			*fallsThrough = sectionFallsThrough;
		context.typesValid = true;
		return true;
	}

	bool sectionFallsThrough = true;
	auto rootCheckpoint = [&]() {
		if (initializeSection && section == context.parseContext.mainSection && !context.trial &&
			context.parseContext.inferenceProducts)
			context.parseContext.inferenceProducts->rootCheckpoint();
	};
	rootCheckpoint();
	for (size_t i = startLineIndex; i < section->codeLines.size(); i++) {
		CodeLine *line = section->codeLines[i];
		Expression *&lineExpression = body ? body->lineExpression(i) : line->expression;
		auto constantsBeforeLine = context.currentVariableValues;
		auto addressesBeforeLine = context.currentAddressState;
		auto subjectBeforeLine = context.currentSubject;
		if (!inferLineExpression(line, lineExpression))
			return false;
		if (lineExpression && lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::FunctionReturn) {
			lineExpression->executionFallsThrough = false;
			sectionFallsThrough = false;
			break;
		}
		if (lineExpression && lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Conditional) {
			auto constantsBeforeChain = std::move(constantsBeforeLine);
			auto addressesBeforeChain = std::move(addressesBeforeLine);
			auto subjectBeforeChain = subjectBeforeLine;
			size_t chainEnd = i;
			std::optional<size_t> selectedBranch;
			bool branchKnown = true;
			bool fallthroughReachable = true;
			KnownConstantState fallthroughConstants = context.currentVariableValues;
			AddressInferenceState fallthroughAddresses = context.currentAddressState;
			InferenceContext::SubjectState fallthroughSubject = context.currentSubject;
			std::vector<KnownConstantState> branchConstantStates;
			std::vector<AddressInferenceState> branchAddressStates;
			std::vector<InferenceContext::SubjectState> branchSubjectStates;
			for (size_t k = i;; k++) {
				CodeLine *branchLine = section->codeLines[k];
				Expression *&branchExpression = body ? body->lineExpression(k) : branchLine->expression;
				if (k > i) {
					context.currentVariableValues = fallthroughReachable ? fallthroughConstants : constantsBeforeChain;
					context.currentAddressState = fallthroughReachable ? fallthroughAddresses : addressesBeforeChain;
					context.currentSubject = fallthroughReachable ? fallthroughSubject : subjectBeforeChain;
					if (!inferLineExpression(branchLine, branchExpression))
						return false;
				}
				Expression::SectionOutcome outcome = branchExpression->sectionOutcome.read();
				requireCompilerInvariant(
					(k == i && outcome.kind == Expression::SectionOutcome::Kind::Conditional) ||
						(k > i && (outcome.kind == Expression::SectionOutcome::Kind::AlternativeConditional ||
								   outcome.kind == Expression::SectionOutcome::Kind::Alternative)),
					"branch chain contains an invalid section outcome"
				);
				bool bodyReachable = false;
				if (fallthroughReachable) {
					if (outcome.kind == Expression::SectionOutcome::Kind::Alternative) {
						bodyReachable = true;
						fallthroughReachable = false;
						if (branchKnown)
							selectedBranch = k;
					} else if (const auto *condition = std::get_if<bool>(&outcome.conditionValue)) {
						if (*condition) {
							bodyReachable = true;
							fallthroughReachable = false;
							if (branchKnown)
								selectedBranch = k;
						}
					} else {
						bodyReachable = true;
						branchKnown = false;
					}
				}
				branchExpression->sectionBodyReachable = bodyReachable;
				auto branchEntryConstants = context.currentVariableValues;
				auto branchEntryAddresses = context.currentAddressState;
				auto branchEntrySubject = context.currentSubject;
				if (bodyReachable) {
					bool bodyFallsThrough = true;
					if (!inferOpenedSection(branchLine, &bodyFallsThrough))
						return false;
					if (bodyFallsThrough) {
						branchConstantStates.push_back(context.currentVariableValues);
						branchAddressStates.push_back(context.currentAddressState);
						branchSubjectStates.push_back(context.currentSubject);
					}
				}
				context.currentVariableValues = std::move(branchEntryConstants);
				context.currentAddressState = std::move(branchEntryAddresses);
				context.currentSubject = branchEntrySubject;
				if (fallthroughReachable) {
					fallthroughConstants = context.currentVariableValues;
					fallthroughAddresses = context.currentAddressState;
					fallthroughSubject = context.currentSubject;
				}
				chainEnd = k;
				if (k + 1 >= section->codeLines.size())
					break;
				CodeLine *next = section->codeLines[k + 1];
				if (!next->sectionOpening || !next->sectionOpening->runsInEnclosingBody())
					break;
				Expression *&nextExpression = body ? body->lineExpression(k + 1) : next->expression;
				applyCodeLineGrouping(next, nextExpression, context);
				std::optional<Expression::SectionOutcome::Kind> nextOutcome = finalizedBranchOutcome(nextExpression);
				if (!nextOutcome) {
					nextOutcome = inferExpressionSectionOutcomeInTrial(
						nextExpression, context, codeLineCanReuseGrouping(next, context), bindingFrameStack
					);
				}
				if (!nextOutcome || (*nextOutcome != Expression::SectionOutcome::Kind::AlternativeConditional &&
									 *nextOutcome != Expression::SectionOutcome::Kind::Alternative)) {
					break;
				}
			}

			Expression *&firstHeaderExpression = body ? body->lineExpression(i) : line->expression;
			requireCompilerInvariant(firstHeaderExpression, "if chain is missing its inferred header expression");
			if (fallthroughReachable) {
				branchConstantStates.push_back(std::move(fallthroughConstants));
				branchAddressStates.push_back(std::move(fallthroughAddresses));
				branchSubjectStates.push_back(fallthroughSubject);
			}
			bool chainFallsThrough = !branchConstantStates.empty();
			firstHeaderExpression->branchSelection = Expression::BranchSelection{
				.known = branchKnown,
				.selectedBranchIndex = branchKnown && selectedBranch.has_value() ? static_cast<int>(*selectedBranch) : -1,
			};
			firstHeaderExpression->executionFallsThrough = chainFallsThrough;
			if (!chainFallsThrough) {
				sectionFallsThrough = false;
				i = chainEnd;
				break;
			}
			mergeExecutionStates(context, branchConstantStates, branchAddressStates, branchSubjectStates);

			i = chainEnd;
			rootCheckpoint();
			continue;
		}
		if (lineExpression && lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Loop) {
			const bool *condition = std::get_if<bool>(&lineExpression->sectionOutcome.read().conditionValue);
			if (!line->sectionOpening) {
				sectionFallsThrough = true;
				if ((!condition || *condition) && i + 1 < section->codeLines.size() &&
					!inferSectionLineRange(
						section, body, lineExpression, context, bindingFrameStack, i + 1, false, &sectionFallsThrough
					)) {
					return false;
				}
				lineExpression->executionFallsThrough = sectionFallsThrough;
				rootCheckpoint();
				break;
			}
			if (condition && !*condition) {
				lineExpression->sectionBodyReachable = false;
				rootCheckpoint();
				continue;
			}
			bool loopFallsThrough = true;
			if (!inferOpenedSection(line, &loopFallsThrough))
				return false;
			lineExpression->executionFallsThrough = loopFallsThrough;
			if (!loopFallsThrough) {
				sectionFallsThrough = false;
				break;
			}
			rootCheckpoint();
			continue;
		}
		bool openedSectionFallsThrough = true;
		if (!inferOpenedSection(line, &openedSectionFallsThrough))
			return false;
		if (lineExpression)
			lineExpression->executionFallsThrough = openedSectionFallsThrough;
		if ((!lineExpression || lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::None ||
			 lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Switch) &&
			!openedSectionFallsThrough) {
			sectionFallsThrough = false;
			break;
		}
		rootCheckpoint();
	}
	if (loopSection && context.staticLoopFrames.back().required) {
		if (!inferStaticLoopIterations(
				section, body, openingExpression, context, bindingFrameStack, startLineIndex, sectionFallsThrough
			))
			return false;
	} else if (loopSection) {
		const bool *entryCondition = std::get_if<bool>(&openingExpression->sectionOutcome.read().conditionValue);
		bool firstIterationGuaranteed = entryCondition && *entryCondition;
		if (!sectionFallsThrough) {
			if (!firstIterationGuaranteed) {
				context.currentVariableValues = std::move(constantsAtLoopEntry);
				context.currentAddressState = std::move(addressesAtLoopEntry);
				context.currentSubject = subjectAtLoopEntry;
				sectionFallsThrough = true;
			}
		} else {
			auto constantsAfterFirstIteration = context.currentVariableValues;
			auto addressesAfterFirstIteration = context.currentAddressState;
			auto subjectAfterFirstIteration = context.currentSubject;
			// The exit state can exploit a guaranteed first iteration. Runtime
			// body annotations must still describe that first entry as well as
			// every later entry, including a later pass which returns.
			auto runtimeConstants = constantsAtLoopEntry;
			auto runtimeAddresses = addressesAtLoopEntry;
			auto runtimeSubject = subjectAtLoopEntry;
			auto annotatedConstants = constantsAtLoopEntry;
			auto annotatedAddresses = addressesAtLoopEntry;
			auto annotatedSubject = subjectAtLoopEntry;
			const auto &baseConstants = firstIterationGuaranteed ? constantsAfterFirstIteration : constantsAtLoopEntry;
			const auto &baseAddresses = firstIterationGuaranteed ? addressesAfterFirstIteration : addressesAtLoopEntry;
			const auto &baseSubject = firstIterationGuaranteed ? subjectAfterFirstIteration : subjectAtLoopEntry;
			if (!firstIterationGuaranteed) {
				mergeExecutionStates(
					context, {constantsAtLoopEntry, constantsAfterFirstIteration},
					{addressesAtLoopEntry, addressesAfterFirstIteration}, {subjectAtLoopEntry, subjectAfterFirstIteration}
				);
			}

			while (true) {
				Expression::SectionOutcome nextHeaderOutcome;
				if (!inferNextLoopHeaderOutcomeInTrial(openingExpression, context, bindingFrameStack, nextHeaderOutcome))
					return false;
				const bool *condition = std::get_if<bool>(&nextHeaderOutcome.conditionValue);
				if (condition && !*condition) {
					sectionFallsThrough = true;
					break;
				}

				auto constantsAtIterationEntry = context.currentVariableValues;
				auto addressesAtIterationEntry = context.currentAddressState;
				auto subjectAtIterationEntry = context.currentSubject;
				if (firstIterationGuaranteed) {
					mergeExecutionStates(
						context, {runtimeConstants, constantsAtIterationEntry}, {runtimeAddresses, addressesAtIterationEntry},
						{runtimeSubject, subjectAtIterationEntry}
					);
					runtimeConstants = context.currentVariableValues;
					runtimeAddresses = context.currentAddressState;
					runtimeSubject = context.currentSubject;
					context.currentVariableValues = constantsAtIterationEntry;
					context.currentAddressState = addressesAtIterationEntry;
					context.currentSubject = subjectAtIterationEntry;
				}
				annotatedConstants = constantsAtIterationEntry;
				annotatedAddresses = addressesAtIterationEntry;
				annotatedSubject = subjectAtIterationEntry;
				bool iterationFallsThrough = true;
				if (!inferSectionLineRange(
						section, body, openingExpression, context, bindingFrameStack, startLineIndex, false,
						&iterationFallsThrough, false
					)) {
					return false;
				}
				if (!iterationFallsThrough) {
					sectionFallsThrough = !condition;
					if (sectionFallsThrough) {
						context.currentVariableValues = std::move(constantsAtIterationEntry);
						context.currentAddressState = std::move(addressesAtIterationEntry);
						context.currentSubject = subjectAtIterationEntry;
					}
					break;
				}

				mergeExecutionStates(
					context, {baseConstants, context.currentVariableValues}, {baseAddresses, context.currentAddressState},
					{baseSubject, context.currentSubject}
				);
				if (context.currentVariableValues == constantsAtIterationEntry &&
					context.currentAddressState == addressesAtIterationEntry &&
					context.currentSubject == subjectAtIterationEntry) {
					sectionFallsThrough = !condition;
					break;
				}
			}
			if (firstIterationGuaranteed && sectionFallsThrough)
				openingExpression->sectionOutcome.write().conditionValue = {};
			if (firstIterationGuaranteed && (runtimeConstants != annotatedConstants || runtimeAddresses != annotatedAddresses ||
											 runtimeSubject != annotatedSubject)) {
				InferenceExecutionSnapshot exitState(context);
				context.currentVariableValues = std::move(runtimeConstants);
				context.currentAddressState = std::move(runtimeAddresses);
				context.currentSubject = runtimeSubject;
				bool runtimeBodyFallsThrough = true;
				if (!inferSectionLineRange(
						section, body, openingExpression, context, bindingFrameStack, startLineIndex, false,
						&runtimeBodyFallsThrough, false
					))
					return false;
				exitState.restoreState(context);
			}
		}
	}
	if (fallsThrough)
		*fallsThrough = sectionFallsThrough;
	context.typesValid = true;
	return true;
}

#include "static_loop_inference.inl"

static bool inferSection(
	Section *section, InstantiatedSectionBody *body, Expression *openingExpression, InferenceContext &context,
	const BindingFrameStack &bindingFrameStack, bool *fallsThrough
) {
	return inferSectionLineRange(section, body, openingExpression, context, bindingFrameStack, 0, true, fallsThrough);
}

#include "declared_type_constraint_work_item.inl"

#include "declared_constraint_inference.inl"

#include "runtime_lifecycle_uses.inl"

static bool inferManagedClassLifecycles(ParseContext &parseContext, InferenceContext &callerContext) {
	RuntimeLifecycleUses uses(callerContext);
	uses.collectSection(parseContext.mainSection);
	uses.collectExposedFunctions(parseContext.mainSection);
	size_t replacementIndex = 0;
	auto collectReplacements = [&]() {
		if (parseContext.activateIncrementalReplacements)
			parseContext.activateIncrementalReplacements();
		for (; replacementIndex < parseContext.incrementalReplacementFunctions.size(); replacementIndex++) {
			const auto &request = parseContext.incrementalReplacementFunctions[replacementIndex];
			auto instantiation = request.section->instantiations.find(request.key);
			requireCompilerInvariant(
				instantiation != request.section->instantiations.end() && instantiation->second.valid,
				"incremental replacement lost its inferred lifecycle root"
			);
			uses.collectInstantiation(instantiation->second);
		}
	};
	collectReplacements();
	if (!uses.valid)
		return false;
	for (size_t index = 0; index < uses.customTypes.size(); index++) {
		DataType classType = uses.customTypes[index];
		ClassDefinition &definition = *classType.classDefinition;
		Expression placeholder;
		placeholder.kind = Expression::Kind::TypedPlaceholder;
		placeholder.type = classType;
		placeholder.range = definition.range;
		std::vector<std::pair<std::string, Expression *>> bindings = {
			{std::string(managedLifecycleParameterName), &placeholder}
		};
		std::vector<DataType> argumentTypes = {classType};
		for (Section *lifecycleSection : {definition.retainSection, definition.releaseSection}) {
			if (!ensureSectionInstantiationInferred(
					parseContext, lifecycleSection, nullptr, bindings, argumentTypes, {}, callerContext.currentInstantiation,
					&callerContext
				))
				return false;
			InstantiationKey key{.argumentTypes = argumentTypes, .compileTimeParameters = {}};
			auto instantiation = lifecycleSection->instantiations.find(key);
			requireCompilerInvariant(
				instantiation != lifecycleSection->instantiations.end(),
				"managed lifecycle inference did not retain its instantiation"
			);
			if (instantiation->second.returnType.kind != DataType::Kind::Void) {
				parseContext.diagnostics.push_back(Diagnostic(
					parseContext, Diagnostic::Level::Error, "retain and release sections cannot return a value",
					lifecycleSection->openingLine
						? Range(lifecycleSection->openingLine, lifecycleSection->openingLine->patternText)
						: Range()
				));
				return false;
			}
			uses.collectInstantiation(instantiation->second);
		}
		collectReplacements();
	}
	return uses.valid;
}

#include "incremental_function_inference.inl"

bool inferTypes(ParseContext &parseContext) {
	auto stageStart = std::chrono::steady_clock::now();
	size_t stageIndex = 0;
	auto finishStage = [&]() {
		parseContext.inferenceStageMilliseconds.at(stageIndex++) =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stageStart).count();
		stageStart = std::chrono::steady_clock::now();
	};
	ActiveTypeResolutionParseContextGuard typeResolutionGuard(parseContext);
	struct ScopeRuleWarningEmission {
		ParseContext &context;
		~ScopeRuleWarningEmission() { emitScopeRuleWarnings(context); }
	} scopeRuleWarningEmission{parseContext};
	if (!inferDeclaredTypeConstraints(parseContext))
		return false;
	finishStage();
	if (!validatePatternDefinitionConflicts(parseContext))
		return false;
	parseContext.compilationStage = ParseContext::CompilationStage::InferredConstraints;
	finishStage();
	if (parseContext.runIncrementalPreinference) {
		auto inferRequest = [&](const ParseContext::IncrementalFunctionRequest &request) {
			return inferIncrementalFunction(parseContext, request);
		};
		parseContext.runIncrementalPreinference(parseContext, inferRequest);
	}
	finishStage();
	if (parseContext.options.noMain) {
		for (CodeLine *line : parseContext.mainSection->codeLines) {
			if (!line || !line->expression)
				continue;
			parseContext.diagnostics.push_back(Diagnostic(
				parseContext, Diagnostic::Level::Error, "definition-only output cannot contain executable top-level statements",
				Range(line, line->patternText)
			));
			return false;
		}
	}
	InferenceContext context(parseContext);
	context.currentVariableValues.clear();
	context.currentAddressState = {};
	if (!parseContext.reuseRootExecution) {
		size_t firstDiagnostic = parseContext.diagnostics.size();
		if (!inferSection(parseContext.mainSection, nullptr, nullptr, context, {})) {
			if (parseContext.inferenceProducts)
				parseContext.rootGroupingProduct = captureGroupingProduct(context.groupingTrace, {});
			emitPendingInferenceFailure(context);
			return false;
		}
		if (parseContext.inferenceProducts)
			parseContext.rootGroupingProduct = captureGroupingProduct(context.groupingTrace, {});
		auto &rootDiagnostics = parseContext.deferredInferenceDiagnostics[{}];
		validateVariableUsage(context, parseContext.mainSection, nullptr, {}, {});
		for (size_t index = firstDiagnostic; index < parseContext.diagnostics.size(); index++) {
			Diagnostic diagnostic = parseContext.diagnostics[index];
			context.prepareDiagnostic(diagnostic);
			rootDiagnostics.push_back(std::move(diagnostic));
		}
	}
	finishStage();
	std::function<bool(Section *)> inferExposedFunctions = [&](Section *section) {
		if (!section)
			return true;
		if (section->isExposed) {
			if (section->patternDefinitions.size() != 1 || section->patternDefinitions.front()->indexedPaths.size() != 1) {
				context.setTypeFailure("exposed function requires exactly one pattern path");
				return false;
			}
			PatternDefinition *definition = section->patternDefinitions.front();
			if (!ensureCallableFunctionInstantiationInferred(
					{definition, 0}, context,
					section->openingLine ? Range(section->openingLine, section->openingLine->patternText) : Range()
				)) {
				return false;
			}
		}
		for (Section *child : section->children) {
			if (!inferExposedFunctions(child))
				return false;
		}
		return true;
	};
	if (!inferExposedFunctions(parseContext.mainSection)) {
		emitPendingInferenceFailure(context);
		return false;
	}
	if (!inferManagedClassLifecycles(parseContext, context)) {
		emitPendingInferenceFailure(context);
		return false;
	}
	finishStage();

	// Validate variables — all must have deduced types
	// Skip definition body sections: their variables are inferred when the definition is instantiated/expanded.
	bool valid = true;
	std::function<void(Section *)> validateVariables = [&](Section *section) {
		if (!section->patternDefinitions.empty())
			return;
		if (section->parent && !section->parent->patternDefinitions.empty())
			return;
		for (auto &[name, var] : section->variables) {
			if (!var->type.isDeduced()) {
				parseContext.diagnostics.push_back(Diagnostic(
					parseContext, Diagnostic::Level::Error, "variable has no type", var->definition->range, "name", name
				));
				valid = false;
			}
		}
		for (Section *child : section->children) {
			Expression *openingExpression = child && child->openingLine ? child->openingLine->expression : nullptr;
			if (openingExpression && !openingExpression->sectionBodyReachable)
				continue;
			validateVariables(child);
		}
	};
	if (!parseContext.reuseRootExecution)
		validateVariables(parseContext.mainSection);

	// Validate non-flex functions have deduced return types
	std::function<void(Section *)> validateReturnTypes = [&](Section *section) {
		if (section->type == SectionType::Function && !section->isFlex && !section->patternDefinitions.empty()) {
			PatternDefinition *definition = section->patternDefinitions.front();
			for (auto &[argTypes, inst] : section->instantiations) {
				(void)argTypes;
				if (!inst.valid)
					continue;
				std::string_view contractViolation = definitionReturnContractViolation(section, inst.returnType);
				if (!contractViolation.empty()) {
					parseContext.diagnostics.push_back(Diagnostic(
						parseContext, Diagnostic::Level::Error, contractViolation, definition->range, "function",
						std::string(definition->range.subString)
					));
					valid = false;
					break;
				}
				if (!inst.returnType.isDeduced()) {
					parseContext.diagnostics.push_back(Diagnostic(
						parseContext, Diagnostic::Level::Error, "function has no deduced return type", definition->range,
						"function", (std::string)definition->range.subString
					));
					valid = false;
					break; // one error per section is enough
				}
				if (inst.returnType.kind != DataType::Kind::Void && inst.fallsThrough) {
					parseContext.diagnostics.push_back(Diagnostic(
						parseContext, Diagnostic::Level::Error, "function has missing return path", definition->range,
						"function", (std::string)definition->range.subString
					));
					valid = false;
					break;
				}
			}
		}
		for (Section *child : section->children)
			validateReturnTypes(child);
	};
	validateReturnTypes(parseContext.mainSection);
	finishStage();

	return valid;
}

#include "section_instantiation_inference.inl"
