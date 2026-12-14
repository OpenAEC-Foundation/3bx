#include "patternResolutionDataNames.inl"
#include "patternResolutionVariableDeclarations.inl"
#include "variableBindings.h"

static void removeVariableReferencesFromMatch(
	ParseContext &context, PatternReference *reference, PatternMatch &match, std::vector<Section *> &affectedSections,
	bool revertImplicitPromotions
) {
	Section *refSection = reference->range().section();
	for (VariableMatch &varMatch : match.discoveredVariables) {
		const std::string &name = varMatch.variableReference->name;

		// Remove from section's variableReferences
		auto it = refSection->variableReferences.find(name);
		if (it != refSection->variableReferences.end()) {
			auto &vec = it->second;
			vec.erase(std::remove(vec.begin(), vec.end(), varMatch.variableReference), vec.end());
			if (vec.empty())
				refSection->variableReferences.erase(it);
		}

		removeUnresolvedVariableReference(context, *varMatch.variableReference);

		// Undo searchParentPatterns effects when requested. Stale invalidation may call
		// this with revertImplicitPromotions=false to avoid transient promotion thrash
		// while references are being immediately re-matched in the same pass.
		if (varMatch.variableReference->definition) {
			VariableReference *definitionReference = varMatch.variableReference->definition;
			Section *ownerSection = findDefinitionOwnerSection(refSection, name, definitionReference);
			if (ownerSection)
				appendUniqueSection(affectedSections, ownerSection);
			if (revertImplicitPromotions && ownerSection &&
				!sectionSubtreeHasBoundReferenceToDefinition(ownerSection, name, definitionReference)) {
				// Remove variableDefinitions entry if it was created by searchParentPatterns.
				auto defIt = ownerSection->variableDefinitions.find(name);
				if (defIt != ownerSection->variableDefinitions.end() && defIt->second == definitionReference) {
					// Remove the definition VarRef from variableReferences too.
					auto vit = ownerSection->variableReferences.find(name);
					if (vit != ownerSection->variableReferences.end()) {
						auto &vec = vit->second;
						vec.erase(std::remove(vec.begin(), vec.end(), definitionReference), vec.end());
						if (vec.empty())
							ownerSection->variableReferences.erase(vit);
					}
					ownerSection->variableDefinitions.erase(defIt);
					eraseOwnedSectionVariable(ownerSection, name, definitionReference);
				}

				// Revert Variable→VariableLike through the indexed-definition transaction.
				for (PatternDefinition *def : ownerSection->patternDefinitions) {
					std::vector<DefinitionPatternElement *> elementsToRevert;
					forEachLeafElement(def->patternElements, [&](DefinitionPatternElement &element) {
						// Only revert unconstrained Variables — typed arguments ({type:name})
						// were never VariableLike and must not be reverted.
						if (element.type == PatternElement::Type::Variable && element.text == name &&
							element.typeConstraintName.empty() && element.promotedFromVariableLike)
							elementsToRevert.push_back(&element);
					});
					for (DefinitionPatternElement *element : elementsToRevert)
						revertImplicitPatternParameter(context, *def, *element);
					if (!elementsToRevert.empty())
						appendUniqueSection(affectedSections, ownerSection);
				}
			}
		}

		varMatch.variableReference = nullptr;
	}
	for (PatternMatch &subMatch : match.subMatches)
		removeVariableReferencesFromMatch(context, reference, subMatch, affectedSections, revertImplicitPromotions);
}

// Un-resolve a reference: undo all effects and prepare it for re-matching.
// Returns the set of definition sections that had their VL classification affected.
static std::vector<Section *> unresolveReference(
	ParseContext &context, PatternReference *reference,
	std::unordered_map<PatternDefinition *, std::vector<PatternReference *>> &defToRefs, bool revertImplicitPromotions = true
) {
	std::vector<Section *> affectedSections;
	// Remove variable references created from the match
	removeVariableReferencesFromMatch(context, reference, *reference->match, affectedSections, revertImplicitPromotions);

	// Re-increment VL counts (inverse of decrementVariableLikeCounts done during resolve)
	incrementVariableLikeCounts(reference);

	// Remove from defToRefs tracking (including submatches)
	untrackMatchDefinitions(*reference->match, reference, defToRefs);

	// Clear match and mark unresolved
	delete reference->match;
	reference->match = nullptr;
	reference->incrementalMatcherKey.clear();
	reference->resolved = false;
	reference->range().section()->incrementUnresolved();
	TRACE_RESOLUTION("unresolve " + referenceTraceId(reference));

	return affectedSections;
}

static bool cleanupStaleImplicitPromotionsInSection(
	ParseContext &context, Section *section,
	const std::function<bool(const std::string &)> &acceptName = [](const std::string &) {
		return true;
	}
) {
	bool changed = false;
	std::vector<std::pair<std::string, VariableReference *>> ownedDefinitions;
	ownedDefinitions.reserve(section->variableDefinitions.size());
	for (const auto &[name, definitionReference] : section->variableDefinitions)
		ownedDefinitions.emplace_back(name, definitionReference);

	for (const auto &[name, definitionReference] : ownedDefinitions) {
		if (!acceptName(name))
			continue;
		if (sectionSubtreeHasBoundReferenceToDefinition(section, name, definitionReference))
			continue;

		auto defIt = section->variableDefinitions.find(name);
		if (defIt != section->variableDefinitions.end() && defIt->second == definitionReference) {
			auto vit = section->variableReferences.find(name);
			if (vit != section->variableReferences.end()) {
				auto &vec = vit->second;
				vec.erase(std::remove(vec.begin(), vec.end(), definitionReference), vec.end());
				if (vec.empty())
					section->variableReferences.erase(vit);
			}
			section->variableDefinitions.erase(defIt);
			eraseOwnedSectionVariable(section, name, definitionReference);
		}

		for (PatternDefinition *def : section->patternDefinitions) {
			std::vector<DefinitionPatternElement *> elementsToRevert;
			forEachLeafElement(def->patternElements, [&](DefinitionPatternElement &element) {
				if (element.type == PatternElement::Type::Variable && element.text == name &&
					element.typeConstraintName.empty() && element.promotedFromVariableLike)
					elementsToRevert.push_back(&element);
			});
			for (DefinitionPatternElement *element : elementsToRevert)
				revertImplicitPatternParameter(context, *def, *element);
			changed = changed || !elementsToRevert.empty();
		}
	}

	return changed;
}

static bool patternMatchUsesDefinition(const PatternMatch &match, const PatternDefinition *definition) {
	if (std::find(match.matchingDefinitions.begin(), match.matchingDefinitions.end(), definition) !=
		match.matchingDefinitions.end())
		return true;
	return std::any_of(match.subMatches.begin(), match.subMatches.end(), [&](const PatternMatch &subMatch) {
		return patternMatchUsesDefinition(subMatch, definition);
	});
}

// A literal word in a newly indexed definition must be present in the
// reference's matcher input (or in the spelling of a numeric argument). If
// every canonical path requires a missing word, adding this definition cannot
// change the reference's existing match.
bool definitionCouldMatchReference(const PatternDefinition &definition, const PatternReference &reference) {
	for (const auto &path : definition.indexedPaths) {
		bool pathPossible = true;
		for (const PatternElement &required : path) {
			if (required.type != PatternElement::Type::VariableLike)
				continue;
			bool present = std::ranges::any_of(reference.patternElements, [&](const PatternElement &source) {
				return source.text == required.text;
			});
			if (!present && reference.expression) {
				for (size_t index = 0; index < reference.expression.argumentCount(); index++) {
					if (numericPatternArgumentSpelling(&reference, index) == required.text) {
						present = true;
						break;
					}
				}
			}
			if (!present) {
				pathPossible = false;
				break;
			}
		}
		if (pathPossible)
			return true;
	}
	return false;
}

#include "patternResolutionDefinitionPreparation.inl"
#include "patternResolutionFailedWorklist.inl"

static bool isArgumentExpressionReference(const PatternReference *reference) {
	requireCompilerInvariant(
		reference && reference->expression && reference->range().line,
		"pattern reference argument classification requires a source expression"
	);
	return (reference->expression.deferred()
				? !reference->expression.isRoot()
				: reference->range().line->expression.materialized() != reference->expression.get()) ||
		   reference->range().section()->isValueExpressionContext();
}

#include "patternResolutionDeferredBodies.inl"

#include "patternResolutionSkippedBodies.inl"

// Resolve a list of pattern references against the tree. Returns true if all resolved.
static bool resolveReferences(
	ParseContext &context, std::list<PatternReference *> &references, bool decrementCounts, bool allowUnmatchedVariables,
	FailedMatchDependencies &failedMatchDependencies,
	std::unordered_map<PatternDefinition *, std::vector<PatternReference *>> *defToRefs = nullptr, const char *phase = "body",
	PatternReference **activeReference = nullptr, PatternMatch **activeMatch = nullptr,
	bool *activeReferenceNeedsRematch = nullptr, bool *deferredActiveRematch = nullptr,
	std::vector<Section *> *pendingPromotionCleanupSections = nullptr, FailedReferenceWorklist *failedWorklist = nullptr
) {
	bool resolvedAny = false;
	std::erase_if(references, [&](PatternReference *reference) {
		if (decrementCounts)
			context.bodyResolutionReferenceVisits++;
		if (const std::string *explicitVariableName = findVisibleExplicitWholeVariableName(reference)) {
			failedMatchDependencies.erase(reference);
			if (decrementCounts)
				decrementVariableLikeCounts(reference);
			size_t lineStart = reference->pattern.getLinePos(0);
			size_t lineEnd = reference->pattern.getLinePos(reference->pattern.text.size());
			Range variableRange(
				reference->range().line, reference->range().start() + static_cast<int>(lineStart),
				reference->range().start() + static_cast<int>(lineEnd)
			);
			reference->patternElements = {PatternElement(PatternElement::Type::Variable, *explicitVariableName, 0)};
			reference->resolve();
			reference->variableResolutionOffsets =
				std::pair{variableRange.start() - reference->range().start(), variableRange.end() - reference->range().start()};
			reference->range().section()->addVariableReference(
				context, context.createVariableReference(variableRange, *explicitVariableName)
			);
			TRACE_RESOLUTION(std::string(phase) + " resolved-as-explicit-variable " + referenceTraceId(reference));
			resolvedAny = true;
			return reference->resolved;
		}
		PatternMatch *match = nullptr;
		MatchDependencies dependencies;
		auto failedMatch = failedMatchDependencies.find(reference);
		bool shouldRetry = failedMatch == failedMatchDependencies.end();
		if (!shouldRetry) {
			const auto &[observations, indexRevision] = failedMatch->second;
			shouldRetry =
				observations.empty() ? indexRevision != context.patternIndexRevision : matchDependenciesChanged(observations);
		}
		if (shouldRetry) {
			if (failedMatch != failedMatchDependencies.end())
				failedMatchDependencies.erase(failedMatch);
			match = context.match(reference, {}, &dependencies, decrementCounts);
		}
		if (match) {
			if (activeReference)
				*activeReference = reference;
			if (activeMatch)
				*activeMatch = match;
			if (activeReferenceNeedsRematch)
				*activeReferenceNeedsRematch = false;
			if (reference->patternElements.size() == 1 &&
				reference->patternElements[0].type == PatternElement::Type::VariableLike) {
				const std::string &token = reference->patternElements[0].text;
				if (findEnclosingParameterCandidate(reference, token)) {
					AlternativePatternSuggestion suggestion = findAlternativePatternSuggestion(reference, match, token);
					const SyntaxConfig &syntax = syntaxConfigForRange(context, reference->range());
					std::string suggestionMessage =
						suggestion.spelling.empty()
							? renderConfiguredMessage(syntax, "ambiguous single word reference", "suggestion fallback")
							: " Consider using '" + suggestion.spelling + "'.";
					Diagnostic diag(
						context, Diagnostic::Level::Warning, "ambiguous single word reference", reference->range(), "token",
						token, "suggestion", suggestionMessage
					);
					if (suggestion.spelling.empty())
						diag.setConfiguredPlaceholder(
							context, "suggestion",
							configuredDiagnosticMessage(
								context, reference->range(), "ambiguous single word reference", "suggestion fallback", {}
							)
						);
					for (const Range &candidateRange : collectEnclosingParameterCandidateRanges(reference, token))
						diag.relatedInfo.push_back(configuredRelatedInfo(
							context, reference->range(), "ambiguous single word reference", "related parameter", candidateRange
						));
					Range functionRange = firstMatchedDefinitionRange(match);
					if (functionRange.line)
						diag.relatedInfo.push_back(configuredRelatedInfo(
							context, reference->range(), "ambiguous single word reference", "related matched pattern",
							functionRange
						));
					if (suggestion.definition && suggestion.definition->range.line)
						diag.relatedInfo.push_back(configuredRelatedInfo(
							context, reference->range(), "ambiguous single word reference", "related suggestion",
							suggestion.definition->range
						));
					if (suggestion.isMultiWord && !suggestion.spelling.empty()) {
						diag.quickFixes.push_back(configuredDiagnosticFix(
							context, reference->range(), "ambiguous single word reference", "quick fix", reference->range(),
							suggestion.spelling, {{"spelling", suggestion.spelling}}
						));
					}
					// Intentionally no per-reference dedupe tracking here.
					context.diagnostics.push_back(std::move(diag));
				}
			}

			// Multi-word reference matched a pattern in the tree
			reference->resolve(match);
			addVariableReferencesFromMatch(context, reference, *match);
			if (decrementCounts)
				decrementVariableLikeCounts(reference);
			if (defToRefs)
				trackMatchDefinitions(*match, reference, *defToRefs);
			TRACE_RESOLUTION(std::string(phase) + " resolved " + referenceTraceId(reference));
			resolvedAny = true;
			if (activeReferenceNeedsRematch && *activeReferenceNeedsRematch) {
				requireCompilerInvariant(
					defToRefs && deferredActiveRematch && pendingPromotionCleanupSections,
					"active pattern rematch requires resolution bookkeeping"
				);
				*deferredActiveRematch = true;
				*activeReferenceNeedsRematch = false;
				if (activeReference)
					*activeReference = nullptr;
				if (activeMatch)
					*activeMatch = nullptr;
				auto affectedSections = unresolveReference(context, reference, *defToRefs, false);
				for (Section *affectedSection : affectedSections)
					appendUniqueSection(*pendingPromotionCleanupSections, affectedSection);
				return false;
			}
			if (activeReference)
				*activeReference = nullptr;
			if (activeMatch)
				*activeMatch = nullptr;
		} else if (reference->patternElements.size() == 1 &&
				   reference->patternElements[0].type == PatternElement::Type::VariableLike) {
			const std::string &varName = reference->patternElements[0].text;
			if ((!isArgumentExpressionReference(reference) && !isDataSectionBodyReference(*reference)) ||
				(!allowUnmatchedVariables && !findEnclosingParameterCandidate(reference, varName))) {
				if (shouldRetry)
					failedMatchDependencies.emplace(
						reference, FailedMatch{std::move(dependencies), context.patternIndexRevision}
					);
				if (failedWorklist) {
					failedWorklist->park(reference);
					return true;
				}
				return false;
			}
			failedMatchDependencies.erase(reference);
			// An unmatched word can only be a variable when another expression consumes it as an argument.
			reference->patternElements[0].type = PatternElement::Type::Variable;
			reference->resolve();
			reference->variableResolutionOffsets = std::pair{0, static_cast<int>(reference->range().subString.size())};
			reference->range().section()->addVariableReference(
				context, context.createVariableReference(reference->range(), reference->patternElements[0].text)
			);
			if (decrementCounts)
				decrementVariableLikeCounts(reference);
			TRACE_RESOLUTION(std::string(phase) + " resolved-as-variable " + referenceTraceId(reference));
			resolvedAny = true;
		} else if (shouldRetry) {
			failedMatchDependencies.emplace(reference, FailedMatch{std::move(dependencies), context.patternIndexRevision});
		}
		if (failedWorklist && !reference->resolved) {
			failedWorklist->park(reference);
			return true;
		}
		if (reference->resolved && context.matchingBodyOnDemand && context.commitMatcherResult)
			context.commitMatcherResult(*reference);
		return reference->resolved;
	});
	return resolvedAny;
}

#include "patternPrecedenceMatching.inl"
#include "patternResolutionCachedBodies.inl"
#include "patternResolutionClassificationInvalidation.inl"
#include "patternResolutionOnDemand.inl"

// step 3: loop over code, resolve patterns and build up a pattern tree until all patterns are resolved
bool resolvePatterns(ParseContext &context) {
	auto setupStart = ResolutionClock::now();
	prepareDataSectionDefinitions(context);
	generateClassPropertyPatterns(context);
	if (context.prepareSourceOutlines)
		context.prepareSourceOutlines();
	std::list<PatternReference *> bodyReferences;
	std::list<PatternReference *> globalReferences;
	std::list<Section *> unResolvedSections;
	context.mainSection->collectPatternReferencesAndSections(bodyReferences, globalReferences, unResolvedSections);
	TRACE_RESOLUTION(
		"start sections=" + std::to_string(unResolvedSections.size()) + " body_refs=" + std::to_string(bodyReferences.size()) +
		" global_refs=" + std::to_string(globalReferences.size())
	);
	bool hadPatternParseError = false;
	for (Section *unResolvedSection : unResolvedSections) {
		for (PatternDefinition *unresolvedDefinition : unResolvedSection->patternDefinitions) {
			if (unresolvedDefinition->hasPrebuiltPatternElements) {
				unResolvedSection->indexExplicitParameters(*unresolvedDefinition);
				continue;
			}
			std::vector<DefinitionPatternElement> parsedElements;
			bool reused =
				context.reuseParsedDefinition && context.reuseParsedDefinition(unresolvedDefinition->range, parsedElements);
			if (!reused && !parsePatternElements(
							   context, unresolvedDefinition->range, unresolvedDefinition->range.subString, parsedElements
						   )) {
				hadPatternParseError = true;
				continue;
			}
			if (!reused && context.recordParsedDefinition)
				context.recordParsedDefinition(unresolvedDefinition->range, parsedElements);
			unresolvedDefinition->patternElements = std::move(parsedElements);
			if (!prepareConversionPattern(context, *unresolvedDefinition)) {
				hadPatternParseError = true;
				continue;
			}
			unResolvedSection->indexExplicitParameters(*unresolvedDefinition);
		}
	}
	if (hadPatternParseError)
		return false;
	context.sourceReferencesReady = true;
	context.publishSourceVariableReferences();
	for (Section *section : unResolvedSections) {
		if (section->type == SectionType::Class)
			populateClassPatternNames(section);
	}
	for (PatternReference *ref : bodyReferences)
		ref->patternElements = getPatternElements(ref->pattern.text);
	for (PatternReference *ref : globalReferences)
		ref->patternElements = getPatternElements(ref->pattern.text);
	DataDeclarationNameIndex declarationNames;
	declarationNames.add(globalReferences);
	declarationNames.add(bodyReferences);

	// Compute initial VL counts before resolution
	computeVariableLikeCounts(context, unResolvedSections, true);
	bodyReferences.clear();
	globalReferences.clear();
	unResolvedSections.clear();
	context.mainSection->collectPatternReferencesAndSections(bodyReferences, globalReferences, unResolvedSections);
	std::vector<PatternReference *> definitionReferences(bodyReferences.begin(), bodyReferences.end());
	SkippedCachedBodies skippedCachedBodies;
	std::unordered_set<const PatternReference *> keepEager;
	skipCachedBodyReferences(context, bodyReferences, skippedCachedBodies, definitionReferences, keepEager);
	std::list<PatternReference *> deferredBodyReferences;
	std::unordered_set<PatternReference *> declarationIndependent;
	for (auto reference = bodyReferences.begin(); reference != bodyReferences.end();) {
		if (!bodyReferenceCanWaitForDefinitions(*reference)) {
			++reference;
			continue;
		}
		auto delayed = reference++;
		if (context.options.bodyCheckMode != BodyCheckMode::All)
			declarationIndependent.insert(*delayed);
		TRACE_RESOLUTION("defer " + referenceTraceId(*delayed));
		deferredBodyReferences.splice(deferredBodyReferences.end(), bodyReferences, delayed);
	}

	// add the roots
	std::generate(std::begin(context.patternTrees), std::end(context.patternTrees), [&]() {
		auto *root = new PatternTreeNode(PatternElement::Type::Other, "");
		if (context.reuseMatcherResult)
			root->mutationState = std::make_unique<PatternTreeMutationState>();
		return root;
	});

	// Phase 1: resolve body references and definitions
	std::unordered_map<PatternDefinition *, std::vector<PatternReference *>> definitionToReferences;
	context.restoredBodyReference = [&](PatternReference *reference) {
		if (reference->match)
			trackMatchDefinitions(*reference->match, reference, definitionToReferences);
	};
	struct RestoredBodyTrackingScope {
		ParseContext &context;
		~RestoredBodyTrackingScope() { context.restoredBodyReference = {}; }
	} restoredBodyTrackingScope{context};
	FailedMatchDependencies failedBodyMatchDependencies;
	FailedReferenceWorklist failedBodyWorklist(failedBodyMatchDependencies);
	bool staleInvalidationOccurred = false;
	std::vector<Section *> pendingPromotionCleanupSections;
	std::vector<PatternReference *> referencesToRequeue;
	PatternReference *activeResolvingReference = nullptr;
	PatternMatch *activeResolvingMatch = nullptr;
	bool activeReferenceNeedsRematch = false;

	auto queueReferenceForRematch = [&](PatternReference *reference) {
		if (!reference || !reference->resolved)
			return;
		staleInvalidationOccurred = true;
		if (reference == activeResolvingReference) {
			activeReferenceNeedsRematch = true;
			return;
		}
		auto affectedSections = unresolveReference(context, reference, definitionToReferences, false);
		for (Section *affectedSection : affectedSections)
			appendUniqueSection(pendingPromotionCleanupSections, affectedSection);
		if (std::find(referencesToRequeue.begin(), referencesToRequeue.end(), reference) == referencesToRequeue.end())
			referencesToRequeue.push_back(reference);
	};

	auto appendRequeuedReferences = [&]() {
		if (referencesToRequeue.empty())
			return false;
		bool appended = false;
		std::sort(referencesToRequeue.begin(), referencesToRequeue.end(), referenceComesBefore);
		std::unordered_set<PatternReference *> queuedReferences(bodyReferences.begin(), bodyReferences.end());
		queuedReferences.reserve(bodyReferences.size() + referencesToRequeue.size());
		for (PatternReference *reference : referencesToRequeue) {
			if (reference->resolved || !queuedReferences.insert(reference).second)
				continue;
			bodyReferences.push_back(reference);
			appended = true;
		}
		referencesToRequeue.clear();
		return appended;
	};

	// Helper: after adding a definition to the tree, find less-specific definitions
	// and unresolve any references that matched them so they can re-match the more specific one.
	auto invalidateStaleMatches = [&](PatternDefinition *definition, SectionType treeType) {
		if (definitionToReferences.empty() && !activeResolvingReference)
			return;
		auto lessSpecific = context.patternTrees[(size_t)treeType]->findLessSpecificDefinitions(*definition);
		for (PatternTreeNode *endNode : definition->endNodes) {
			for (PatternDefinition *candidate : endNode->matchingDefinitions) {
				if (candidate != definition &&
					std::find(lessSpecific.begin(), lessSpecific.end(), candidate) == lessSpecific.end())
					lessSpecific.push_back(candidate);
			}
		}
		std::sort(lessSpecific.begin(), lessSpecific.end(), patternDefinitionComesBefore);
		TRACE_RESOLUTION(
			"invalidate base=" + definitionTraceId(definition) + " candidates=" + std::to_string(lessSpecific.size())
		);
		for (PatternDefinition *lessDef : lessSpecific) {
			if (activeResolvingReference && activeResolvingMatch &&
				patternMatchUsesDefinition(*activeResolvingMatch, lessDef)) {
				const lsp::SourceFile *sourceFile =
					activeResolvingReference->range().line ? activeResolvingReference->range().line->sourceFile : nullptr;
				requireCompilerInvariant(sourceFile != nullptr, "active stale match invalidation requires a source file");
				if (isPatternDefinitionVisibleFromSource(*definition, *sourceFile) &&
					definitionCouldMatchReference(*definition, *activeResolvingReference))
					queueReferenceForRematch(activeResolvingReference);
			}
			auto it = definitionToReferences.find(lessDef);
			if (it == definitionToReferences.end())
				continue;
			// Copy the vector since unresolveReference modifies it
			std::vector<PatternReference *> refs = it->second;
			std::sort(refs.begin(), refs.end(), referenceComesBefore);
			for (PatternReference *ref : refs) {
				if (!ref->resolved)
					continue;
				const lsp::SourceFile *sourceFile = ref->range().line ? ref->range().line->sourceFile : nullptr;
				requireCompilerInvariant(sourceFile != nullptr, "stale match invalidation requires a source file");
				if (!isPatternDefinitionVisibleFromSource(*definition, *sourceFile))
					continue;
				if (!definitionCouldMatchReference(*definition, *ref))
					continue;
				queueReferenceForRematch(ref);
			}
		}
	};

	// Helper: add a definition to the pattern tree.
	auto addDefinitionToTree = [&](PatternDefinition *definition, SectionType treeType) {
		if (context.demandBodiesForDefinition)
			context.demandBodiesForDefinition(*definition);
		context.patternTrees[(size_t)treeType]->addPatternDefinition(definition, treeType);
		context.patternIndexRevision++;
		failedBodyWorklist.notifyAddedDefinition(*definition);
		TRACE_RESOLUTION("add " + definitionTraceId(definition) + " tree=" + std::to_string((int)treeType));
		invalidateStaleMatches(definition, treeType);
	};

	bool precedenceNeedsRebuild = false;
	context.indexedPatternDefinitionMutation = [&](PatternDefinition &definition, const std::function<void()> &mutation) {
		requireCompilerInvariant(definition.resolved, "indexed pattern mutation requires a resolved definition");
		if (context.compilationStage >= ParseContext::CompilationStage::ResolvedPatternPrecedence) {
			precedenceNeedsRebuild = true;
			context.compilationStage = ParseContext::CompilationStage::AnalyzedSections;
		}
		PatternTreeNode *tree = definition.indexedTree;
		SectionType treeType = definition.indexedTreeType;
		requireCompilerInvariant(
			tree != nullptr && tree == context.patternTrees[(size_t)treeType],
			"indexed pattern mutation records inconsistent tree identity"
		);

		auto referencesIt = definitionToReferences.find(&definition);
		if (referencesIt != definitionToReferences.end()) {
			std::vector<PatternReference *> oldReferences = referencesIt->second;
			std::sort(oldReferences.begin(), oldReferences.end(), referenceComesBefore);
			for (PatternReference *reference : oldReferences)
				queueReferenceForRematch(reference);
		}
		if (activeResolvingReference && activeResolvingMatch && patternMatchUsesDefinition(*activeResolvingMatch, &definition))
			queueReferenceForRematch(activeResolvingReference);

		if (context.demandBodiesForDefinition)
			context.demandBodiesForDefinition(definition);
		tree->removePatternDefinition(&definition);
		mutation();
		tree->addPatternDefinition(&definition, treeType);
		context.patternIndexRevision++;
		TRACE_RESOLUTION("reindex " + definitionTraceId(&definition) + " tree=" + std::to_string((int)treeType));
		invalidateStaleMatches(&definition, treeType);
		staleInvalidationOccurred = true;
	};
	struct IndexedPatternMutationScope {
		ParseContext &context;
		~IndexedPatternMutationScope() { context.indexedPatternDefinitionMutation = {}; }
	} indexedPatternMutationScope{context};
	context.resolutionSetupMilliseconds += resolutionMilliseconds(setupStart);

	auto resolveReferencesAndDefinitions = [&]() -> bool {
		for (int resolutionIteration = 0; resolutionIteration < context.options.maxResolutionIterations;
			 resolutionIteration++) {

			bool madeProgress = false;
			staleInvalidationOccurred = false;
			size_t sectionsBefore = unResolvedSections.size();
			TRACE_RESOLUTION(
				"iter " + std::to_string(resolutionIteration) + " begin sections=" + std::to_string(unResolvedSections.size()) +
				" body_refs=" + std::to_string(bodyReferences.size())
			);
			if (resolutionTraceEnabled()) {
				std::vector<Section *> debugSections(unResolvedSections.begin(), unResolvedSections.end());
				std::sort(debugSections.begin(), debugSections.end(), sectionComesBefore);
				std::ostringstream sectionList;
				sectionList << "iter " << resolutionIteration << " section-list";
				for (Section *section : debugSections)
					sectionList << " | " << sectionTraceId(section);
				TRACE_RESOLUTION(sectionList.str());
			}

			// each iteration, we go over all sections first
			auto definitionStart = ResolutionClock::now();
			std::erase_if(unResolvedSections, [&](Section *section) {
				section->patternDefinitionsResolved = true;
				for (PatternDefinition *definition : section->patternDefinitions) {
					if (!definition->resolved) {
						definition->resolved = true;
						bool resolveImmediately = hasSingleWordPatternSpelling(definition->patternElements);
						forEachLeafElement(definition->patternElements, [&](DefinitionPatternElement &element) {
							if (!resolveImmediately && section->canPromoteImplicitParameter(*definition, element)) {
								if (definition->patternElements.size() > 1) {
									if (section->variableLikeCounts[element.text] != 0) {
										definition->resolved = false;
										section->patternDefinitionsResolved = false;
									}
								}
							}
						});
						if (definition->resolved) {
							SectionType treeType = definitionPatternTreeType(section);
							addDefinitionToTree(definition, treeType);
						}
					}
				}
				if (!section->patternDefinitionsResolved) {
					section->patternDefinitionsResolved = section->unresolvedCount == 0;
				}
				if (section->patternDefinitionsResolved) {
					for (PatternDefinition *definition : section->patternDefinitions) {
						if (!definition->resolved) {
							definition->resolved = true;
							SectionType treeType = definitionPatternTreeType(section);
							addDefinitionToTree(definition, treeType);
						}
					}
				}
				return section->patternDefinitionsResolved;
			});
			context.resolutionDefinitionMilliseconds += resolutionMilliseconds(definitionStart);
			if (unResolvedSections.size() < sectionsBefore) {
				madeProgress = true;
			}
			if (staleInvalidationOccurred) {
				madeProgress = true;
			}
			declarationNames.add(globalReferences);
			declarationNames.add(bodyReferences);
			std::unordered_set<Section *> changedScopes;
			if (declarationNames.refresh(context, changedScopes)) {
				for (PatternReference *reference : referencesAffectedByDataNames(definitionReferences, changedScopes)) {
					if (reference->match)
						queueReferenceForRematch(reference);
					else
						for (Section *section = reference->range().section(); section; section = section->parent)
							if (!section->patternDefinitions.empty())
								appendUniqueSection(pendingPromotionCleanupSections, section);
				}
				failedBodyWorklist.invalidateExplicitVariableNames();
				appendRequeuedReferences();
				continue;
			}

			failedBodyWorklist.setUnmatchedVariablesAllowed(unResolvedSections.empty());
			if (failedBodyWorklist.drain(bodyReferences))
				madeProgress = true;
			appendRequeuedReferences();
			activeResolvingReference = nullptr;
			activeResolvingMatch = nullptr;
			activeReferenceNeedsRematch = false;
			bool deferredActiveRematch = false;
			auto bodyStart = ResolutionClock::now();
			bool resolvedReference = resolveReferences(
				context, bodyReferences, true, unResolvedSections.empty(), failedBodyMatchDependencies, &definitionToReferences,
				"body", &activeResolvingReference, &activeResolvingMatch, &activeReferenceNeedsRematch, &deferredActiveRematch,
				&pendingPromotionCleanupSections, &failedBodyWorklist
			);
			context.resolutionBodyMilliseconds += resolutionMilliseconds(bodyStart);
			activeResolvingReference = nullptr;
			activeResolvingMatch = nullptr;
			activeReferenceNeedsRematch = false;
			bool wokenAfterResolution = failedBodyWorklist.drain(bodyReferences);
			bool requeuedAfterResolution = appendRequeuedReferences();
			bool appendedAfterResolution = wokenAfterResolution || requeuedAfterResolution;
			if (resolvedReference || deferredActiveRematch || appendedAfterResolution || staleInvalidationOccurred) {
				madeProgress = true;
			}
			if (!deferredActiveRematch && !appendedAfterResolution && !pendingPromotionCleanupSections.empty()) {
				std::vector<Section *> sectionsToClean = std::move(pendingPromotionCleanupSections);
				pendingPromotionCleanupSections.clear();
				std::sort(sectionsToClean.begin(), sectionsToClean.end(), sectionComesBefore);
				bool cleanupChanged = false;
				for (Section *sec : sectionsToClean) {
					if (!cleanupStaleImplicitPromotionsInSection(context, sec))
						continue;
					cleanupChanged = true;
				}
				appendRequeuedReferences();
				if (cleanupChanged)
					madeProgress = true;
			}

			if (reactivateCachedClassifications(
					context, skippedCachedBodies, bodyReferences, unResolvedSections, definitionToReferences,
					queueReferenceForRematch, definitionReferences
				)) {
				appendRequeuedReferences();
				continue;
			}
			if (unResolvedSections.empty() && bodyReferences.empty() && !failedBodyWorklist.hasWaiting()) {
				break;
			}

			// Deadlock detection: if no progress was made, we have a cycle (self-recursion,
			// mutual recursion, or any dependency loop). Break the cycle by force-resolving
			// all remaining sections — their unresolved VL elements become parameters.
			// The cyclic body references will then resolve against the newly-added definitions
			// in the next iteration.
			if (!madeProgress) {
				bool promotedCyclicParameter = false;
				for (Section *section : unResolvedSections) {
					std::unordered_set<std::string> promotableNames;
					std::unordered_set<Section *> visitedSections;
					collectPromotablePatternNames(section, promotableNames, visitedSections);
					if (promotableNames.empty())
						continue;
					std::vector<PatternReference *> candidateReferences(bodyReferences.begin(), bodyReferences.end());
					for (PatternReference *reference : failedBodyWorklist.blockedReferences())
						if (failedBodyWorklist.isWaiting(reference))
							candidateReferences.push_back(reference);
					for (PatternReference *reference : candidateReferences) {
						Section *referenceSection = reference->range().section();
						if (!sectionContainsOrIsAncestorOf(section, referenceSection))
							continue;
						// Deadlock recovery must not reinterpret multi-word call literals as
						// parameters; only unresolved single-token references are valid
						// evidence for implicit parameter promotion here.
						if (reference->patternElements.size() != 1)
							continue;
						const PatternElement &element = reference->patternElements.front();
						if (element.type != PatternElement::Type::VariableLike || !promotableNames.contains(element.text))
							continue;
						if (promotePatternNameInSectionChain(context, referenceSection, element.text, reference->range())) {
							promotedCyclicParameter = true;
							TRACE_RESOLUTION(
								"iter " + std::to_string(resolutionIteration) + " cyclic promote '" + element.text + "' from " +
								referenceTraceId(reference)
							);
						}
					}
				}
				if (promotedCyclicParameter) {
					computeVariableLikeCounts(context, unResolvedSections);
					continue;
				}
				TRACE_RESOLUTION("iter " + std::to_string(resolutionIteration) + " deadlock force-resolve");
				if (unResolvedSections.empty())
					break; // no sections to force-resolve and no progress — truly stuck
				// Force-resolve all remaining sections by adding their definitions as-is.
				// Copy the list first because addDefinitionToTree may trigger invalidations
				// whose cleanup re-adds sections on the next iteration.
				std::list<Section *> toForceResolve = std::move(unResolvedSections);
				unResolvedSections.clear();
				for (Section *section : toForceResolve) {
					section->patternDefinitionsResolved = true;
					for (PatternDefinition *definition : section->patternDefinitions) {
						if (!definition->resolved) {
							definition->resolved = true;
							SectionType treeType = definitionPatternTreeType(section);
							addDefinitionToTree(definition, treeType);
						}
					}
				}
				// Invalidation cleanup runs during the next iteration.
			}
		}

		auto emitUnresolvedPatternDiagnostics = [&]() {
			TRACE_RESOLUTION(
				"failed sections=" + std::to_string(unResolvedSections.size()) + " body_refs=" +
				std::to_string(bodyReferences.size()) + " global_refs=" + std::to_string(globalReferences.size())
			);
			std::vector<Section *> sections(unResolvedSections.begin(), unResolvedSections.end());
			std::sort(sections.begin(), sections.end(), sectionComesBefore);
			for (Section *sec : sections) {
				for (PatternDefinition *def : sec->patternDefinitions) {
					context.diagnostics.push_back(Diagnostic(
						context, Diagnostic::Level::Error, "unresolved pattern definition", def->range, "pattern",
						(std::string)def->range.subString
					));
				}
			}
			std::vector<PatternReference *> unresolvedBody(bodyReferences.begin(), bodyReferences.end());
			for (PatternReference *reference : failedBodyWorklist.blockedReferences())
				if (failedBodyWorklist.isWaiting(reference))
					unresolvedBody.push_back(reference);
			orderSourceReferences(unresolvedBody);
			for (PatternReference *reference : unresolvedBody)
				emitUnresolvedPatternReference(context, reference);
			std::vector<PatternReference *> unresolvedGlobals(globalReferences.begin(), globalReferences.end());
			orderSourceReferences(unresolvedGlobals);
			for (PatternReference *reference : unresolvedGlobals) {
				emitUnresolvedPatternReference(context, reference);
			}
		};

		// Commit phase 1 only after definitions and definition bodies are fully resolved.
		if (!unResolvedSections.empty() || !bodyReferences.empty() || failedBodyWorklist.hasWaiting()) {
			emitUnresolvedPatternDiagnostics();
			return false;
		}
		context.compilationStage = ParseContext::CompilationStage::IndexedPatternDefinitions;
		replayCachedBodies(context, deferredBodyReferences, skippedCachedBodies, declarationIndependent, keepEager);
		if (context.prepareDeferredMatcherReplay && context.patternPrecedenceRevision == 0)
			context.prepareDeferredMatcherReplay(deferredBodyReferences);
		{
			auto bodyStart = ResolutionClock::now();
			restoreDeferredBodyReferences(context, deferredBodyReferences);
			deferOrdinaryBodyMatches(context, deferredBodyReferences, declarationIndependent);
			context.resolutionBodyMilliseconds += resolutionMilliseconds(bodyStart);
		}
		auto resolveDeferred = [&]() {
			for (int iteration = 0; iteration < context.options.maxResolutionIterations && !deferredBodyReferences.empty();
				 iteration++) {
				auto bodyStart = ResolutionClock::now();
				bool resolved = resolveReferences(
					context, deferredBodyReferences, true, true, failedBodyMatchDependencies, &definitionToReferences,
					"deferred-body"
				);
				context.resolutionBodyMilliseconds += resolutionMilliseconds(bodyStart);
				if (!resolved)
					break;
			}
		};
		resolveDeferred();
		if (deferredBodyReferences.empty()) {
			resumePendingDataBodies(context, deferredBodyReferences);
			resolveDeferred();
		}
		if (!deferredBodyReferences.empty()) {
			bodyReferences.splice(bodyReferences.end(), deferredBodyReferences);
			emitUnresolvedPatternDiagnostics();
			return false;
		}
		context.compilationStage = ParseContext::CompilationStage::ResolvedFunctionPatterns;
		// Phase 2: resolve global references (all definitions are now in the tree).
		// Typed-domain conflicts are checked after signature inference, when every
		// constraint has a concrete type.
		emitDuplicatePatternWordWarnings(context);

		deferExecutionUnits(context, *context.mainSection, *context.mainSection, globalReferences);
		FailedMatchDependencies failedGlobalMatchDependencies;
		for (int resolutionIteration = 0; resolutionIteration < context.options.maxResolutionIterations;
			 resolutionIteration++) {
			resolveReferences(context, globalReferences, false, true, failedGlobalMatchDependencies, nullptr, "global");
			resumeGlobalDataBodies(context, globalReferences);
			if (globalReferences.empty())
				break;
		}

		if (!globalReferences.empty()) {
			emitUnresolvedPatternDiagnostics();
			return false;
		}
		context.compilationStage = ParseContext::CompilationStage::ResolvedGlobalPatterns;
		return true;
	};

	int precedencePass = 0;
	auto commitMatches = [&](auto &&self, Section &section, bool beforePrecedence) -> void {
		for (PatternReference *reference : section.patternReferences) {
			if (!beforePrecedence || precedencePass == 0)
				context.commitMatcherResult(*reference);
			if (beforePrecedence)
				reference->initialMatcherKey = precedencePass == 0 ? reference->incrementalMatcherKey : "";
		}
		for (Section *child : section.children)
			self(self, *child, beforePrecedence);
	};
	while (true) {
		if (!resolveReferencesAndDefinitions())
			return false;
		if (context.commitMatcherResult)
			commitMatches(commitMatches, *context.mainSection, true);
		if (precedencePass == 0 && !prepareDeferredSectionBodies(context))
			return false;
		auto precedenceStart = ResolutionClock::now();
		if (!resolvePatternPrecedence(context))
			return false;
		context.resolutionPrecedenceMilliseconds += resolutionMilliseconds(precedenceStart);
		context.compilationStage = ParseContext::CompilationStage::ResolvedPatternPrecedence;
		precedenceNeedsRebuild = false;
		PrecedenceMatchChanges changes;
		auto rematchStart = ResolutionClock::now();
		if (!collectPrecedenceMatchChanges(context, changes))
			return false;
		context.resolutionRematchMilliseconds += resolutionMilliseconds(rematchStart);
		for (auto &[reference, match] : changes) {
			std::vector<Section *> affectedSections;
			removeVariableReferencesFromMatch(context, reference, *reference->match, affectedSections, false);
			untrackMatchDefinitions(*reference->match, reference, definitionToReferences);
			delete reference->match;
			reference->match = match.release();
			activeResolvingReference = reference;
			activeResolvingMatch = reference->match;
			activeReferenceNeedsRematch = false;
			addVariableReferencesFromMatch(context, reference, *reference->match);
			trackMatchDefinitions(*reference->match, reference, definitionToReferences);
			activeResolvingReference = nullptr;
			activeResolvingMatch = nullptr;
			for (Section *section : affectedSections)
				appendUniqueSection(pendingPromotionCleanupSections, section);
			if (activeReferenceNeedsRematch) {
				auto affected = unresolveReference(context, reference, definitionToReferences, false);
				for (Section *section : affected)
					appendUniqueSection(pendingPromotionCleanupSections, section);
				bodyReferences.push_back(reference);
				activeReferenceNeedsRematch = false;
			}
			if (precedenceNeedsRebuild)
				break;
		}
		if (!precedenceNeedsRebuild) {
			auto cleanupSections = std::move(pendingPromotionCleanupSections);
			pendingPromotionCleanupSections.clear();
			for (Section *section : cleanupSections)
				cleanupStaleImplicitPromotionsInSection(context, section);
		}
		if (!precedenceNeedsRebuild)
			break;
		appendRequeuedReferences();
		clearPatternFamilies(context);
		if (++precedencePass >= context.options.maxResolutionIterations) {
			context.addDiagnostic(
				Diagnostic(context, Diagnostic::Level::Error, "pattern resolution did not converge", Range())
			);
			return false;
		}
	}
	if (context.commitMatcherResult)
		commitMatches(commitMatches, *context.mainSection, false);

	emitExplicitDefinitionParameterAmbiguityWarnings(context);
	for (const auto &[owner, references] : context.pendingBodyMatches)
		context.bodyReferencesDeferredToInference += context.retainedSourceOwners.contains(owner)
														 ? context.retainedSourceOwners.at(owner).referenceCount
														 : references.size();
	// Expand and bind completed bodies. Pending bodies do both on demand.
	context.sourceSyntaxResolutionComplete = true;
	for (CodeLine *line : context.codeLines) {
		if (line->expression.materialized() && !context.hasPendingBodyMatches(line->section) &&
			!context.hasPendingExecutionMatches(line->section))
			expandExpression(line->expression, line->section);
	}
	materializeVariableGroups(context);
	return true;
}
