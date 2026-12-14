// The program snapshot owns these entries throughout frontend compilation.
struct PriorMatchKey {
	std::string_view initialKey;
	std::string_view finalKey;
	const Section *owner;
};
using PriorMatchKeys = std::unordered_map<const PatternReference *, PriorMatchKey>;

struct BodyResolutionUnit {
	Section *section = nullptr;
	std::string path;
	std::vector<PatternReference *> references;
	std::vector<size_t> deferredIndices;
	std::string key;
	size_t referenceCount = 0;
	std::vector<CodeLine *> lines;
	std::vector<const lsp::SourceFile *> referenceSources;
	std::vector<std::vector<PatternElement>> referenceTokens;
	bool finalOnly = false;
	bool partial = false;
};

void prepareDeferredMatchReplay(
	ParseContext &context, const Json &previous, const Json &observations, std::string_view initialMatcherTree,
	MatcherPathSnapshots &matcherPaths, IncrementalMatcherCache &matcherCache,
	const InitialMatcherProjection &currentProjection, PriorMatchKeys &precedenceKeys,
	std::vector<BodyResolutionUnit> &bodyUnits
) {
	if (!previous.contains("all_function_projection") || !compatibleObservations(previous, observations, context))
		return;
	const Json &projection = previous.at("all_function_projection");
	const Json &prior = projection.at("matcher_projection");
	const Json &current = currentProjection.value;
	auto treeChanges =
		matcherPaths.compare(projection.at("initial_matcher_tree").get_ref<const std::string &>(), initialMatcherTree);
	const Json &priorDeclarations = prior.at("declaration_digests");
	// Matching consumes declarations and lexical bindings, not flex execution.
	// The active tree below already accounts for body-driven parameter promotion.
	bool stableBindings = current.at("selected_digest") == prior.at("selected_digest") &&
						  sourceProjectionsEqual(current.at("sources"), prior.at("sources"));
	if (!stableBindings) {
		stableBindings = sourceProjectionsEqual(current.at("ambient_sources"), prior.at("ambient_sources"));
		if (!stableBindings) {
			if (treeChanges)
				return;
			if (!sourceProjectionsEqual(current.at("ambient_nonexecution_sources"), prior.at("ambient_nonexecution_sources")))
				return;
		}
	}
	const Json &rootDeclarations = current.at("global_resolution");
	const Json &priorRoot = prior.at("global_resolution");
	if (rootDeclarations.at(0) != priorRoot.at(0) || rootDeclarations.at(2) != priorRoot.at(2))
		return;
	const Json &bodies = current.at("bodies");
	{
		const Json &scopeRuleBodies = current.at("scope_rule_bodies");
		if (scopeRuleBodies != prior.at("scope_rule_bodies"))
			return;
		for (const auto &[path, _] : scopeRuleBodies.items())
			if (!bodies.contains(path) || !prior.at("bodies").contains(path) || bodies.at(path) != prior.at("bodies").at(path))
				return;
	}
	const Json &diagnosticUnits = previous.at("frontend_diagnostic_units");
	const auto &partialBodies = prior.at("partial_body_units");
	for (const auto &owner : currentProjection.owners) {
		const std::string &path = owner.path;
		const Section *section = owner.section;
		if (!priorDeclarations.contains(path) || current.at("declaration_digests").at(path) != priorDeclarations.at(path) ||
			(treeChanges && (section->parent != context.mainSection ||
							 treeChanges->mayAffect(*section, &current.at("numeric_spellings").at(path)))) ||
			(!stableBindings && !hasNoGlobalAccess(section)) || !prior.at("bodies").contains(path) || !bodies.contains(path) ||
			bodies.at(path) != prior.at("bodies").at(path))
			continue;
		bool diagnosticFree = diagnosticUnits.empty() || !diagnosticUnits.contains(digest(sectionIdentity(*section).dump()));
		if (diagnosticFree && !owner.deferredReferences.empty() && partialBodies.contains(path)) {
			BodyResolutionUnit unit;
			unit.section = const_cast<Section *>(section);
			unit.path = path;
			unit.references = owner.references;
			unit.key = partialBodies.at(path).get<std::string>();
			unit.partial = true;
			for (const auto &[index, reference] : owner.deferredReferences) {
				(void)reference;
				unit.deferredIndices.push_back(index);
			}
			bodyUnits.push_back(std::move(unit));
		}
		auto savedEntries = savedReferenceKeys(projection, matcherCache, path);
		if (!savedEntries)
			continue;
		const auto &entries = *savedEntries;
		const std::vector<PatternReference *> &references = owner.references;
		if (owner.referenceCount != entries.size())
			continue;
		bool sameShapes = true;
		for (size_t index = 0; index < references.size(); index++) {
			const auto &saved = entries.at(index);
			PatternReference *reference = references[index];
			if (saved.pattern != reference->pattern.text || saved.patternType != static_cast<int>(reference->patternType) ||
				saved.purpose != static_cast<int>(reference->purpose)) {
				sameShapes = false;
				break;
			}
		}
		if (!sameShapes)
			continue;
		BodyResolutionUnit unit;
		unit.section = const_cast<Section *>(section);
		unit.path = path;
		unit.referenceCount = owner.referenceCount;
		unit.lines = owner.lines;
		unit.finalOnly = !prior.at("body_units").contains(path);
		const Json &bodyResults = prior.at(unit.finalOnly ? "final_body_units" : "body_units");
		bool restoreUnit = section->parent == context.mainSection && bodyResults.contains(path) && diagnosticFree;
		size_t deferredIndex = 0;
		for (size_t index = 0; index < references.size(); index++) {
			PatternReference *reference = references[index];
			const auto &entry = entries.at(index);
			bool isDeferred =
				deferredIndex < owner.deferredReferences.size() && owner.deferredReferences[deferredIndex].first == index;
			if (isDeferred) {
				deferredIndex++;
				unit.deferredIndices.push_back(index);
			}
			if (entry.initialKey.empty())
				continue;
			std::string_view initial = entry.initialKey;
			if (isDeferred)
				reference->prevalidatedMatcherKey = initial;
			if (!entry.finalKey.empty() && entry.finalKey != entry.initialKey)
				precedenceKeys.emplace(reference, PriorMatchKey{entry.initialKey, entry.finalKey, section});
		}
		if (restoreUnit && (!unit.deferredIndices.empty() || context.retainedSourceOwners.contains(section))) {
			unit.references = references;
			unit.key = bodyResults.at(path).get<std::string>();
			bodyUnits.push_back(std::move(unit));
		}
	}
}

std::vector<ParseContext::RestoredBodyReference> restoreBodyResolutionUnits(
	ParseContext &context, IncrementalMatcherCache &matcherCache, std::vector<BodyResolutionUnit> &units
) {
	std::vector<ParseContext::RestoredBodyReference> result;
	for (const BodyResolutionUnit &unit : units) {
		auto decoded = matcherCache.restoreBodyResolution(unit.key);
		if (!decoded)
			continue;
		requireCompilerInvariant(
			unit.partial ? decoded->size() < unit.references.size() : decoded->size() == unit.references.size(),
			"cached body has mismatched reference count"
		);
		std::vector<ParseContext::RestoredBodyReference> staged;
		auto deferred = unit.deferredIndices.begin();
		for (auto &saved : *decoded) {
			while (deferred != unit.deferredIndices.end() && *deferred < saved.referenceIndex)
				++deferred;
			if (deferred == unit.deferredIndices.end())
				break;
			if (*deferred != saved.referenceIndex)
				continue;
			++deferred;
			PatternReference *reference = unit.references.at(saved.referenceIndex);
			ParseContext::RestoredBodyReference restored{reference, {}, {}};
			if (saved.variable) {
				if (!saved.matchKey.empty()) {
					if (!matcherCache.contains(saved.matchKey)) {
						staged.clear();
						break;
					}
					matcherCache.retain(saved.matchKey);
				}
				reference->incrementalMatcherKey = saved.matchKey;
				reference->prevalidatedMatcherKey.clear();
				restored.variable = std::move(saved.variable);
			} else {
				MatchDependencies dependencies;
				reference->prevalidatedMatcherKey = saved.matchKey;
				auto match = matcherCache.reuse(reference, {}, &dependencies);
				if (!match || !*match) {
					staged.clear();
					break;
				}
				restored.match.reset(*match);
			}
			staged.push_back(std::move(restored));
		}
		if (staged.empty() || (!unit.partial && staged.size() != unit.deferredIndices.size()))
			continue;
		context.bodyResolutionUnitsReused++;
		for (auto &reference : staged)
			result.push_back(std::move(reference));
	}
	units.clear();
	return result;
}

bool changedTreeMayAffectPrecedenceRules(const MatcherTreeChanges &changes, const Section &root) {
	if (!root.patternDefinitions.empty() &&
		(!root.beforePatterns.empty() || !root.afterPatterns.empty() ||
		 root.associativity != PatternAssociativity::Unspecified) &&
		changes.mayAffect(root))
		return true;
	for (const Section *child : root.children)
		if (changedTreeMayAffectPrecedenceRules(changes, *child))
			return true;
	return false;
}

void preparePrecedenceMatchReplay(
	ParseContext &context, const Json &prior, IncrementalMatcherCache &matcherCache, const PriorMatchKeys &precedenceKeys,
	MatcherPathSnapshots &matcherPaths, const std::vector<PatternReference *> &candidates, double &treeMilliseconds,
	double &precedenceMilliseconds, double &ruleMilliseconds, size_t &signaturesReused
) {
	// The projection also consumes this global product when no reference replays a key.
	if (context.patternPrecedenceRevision != 1)
		return;
	auto started = Clock::now();
	std::string tree = matcherTreeSignature(context);
	treeMilliseconds += elapsedMilliseconds(started);
	matcherPaths.retain(tree, context);
	auto treeChanges = matcherPaths.compare(prior.at("final_matcher_tree").get_ref<const std::string &>(), tree);
	started = Clock::now();
	std::string rules = precedenceRulesSignature(*context.mainSection);
	ruleMilliseconds += elapsedMilliseconds(started);
	if (rules == prior.at("precedence_rules").get<std::string>() &&
		(!treeChanges || !changedTreeMayAffectPrecedenceRules(*treeChanges, *context.mainSection))) {
		matcherCache.reusePrecedenceSignature(prior.at("precedence_signature").get_ref<const std::string &>());
		signaturesReused++;
	} else {
		started = Clock::now();
		std::string precedence = matcherCache.precedenceSignature();
		precedenceMilliseconds += elapsedMilliseconds(started);
		if (precedence != prior.at("precedence_signature").get<std::string>())
			return;
	}
	std::unordered_map<const Section *, bool> affectedOwners;
	for (PatternReference *reference : candidates) {
		auto old = precedenceKeys.find(reference);
		if (old == precedenceKeys.end())
			continue;
		if (treeChanges) {
			auto [affected, inserted] = affectedOwners.try_emplace(old->second.owner, false);
			if (inserted)
				affected->second = treeChanges->mayAffect(*old->second.owner);
			if (affected->second)
				continue;
		}
		if (reference->incrementalMatcherKey == old->second.initialKey)
			reference->prevalidatedMatcherKey = old->second.finalKey;
	}
}
