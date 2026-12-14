static void emitUnresolvedPatternReference(ParseContext &context, PatternReference *reference) {
	if (context.commitMatcherResult)
		context.commitMatcherResult(*reference);
	Diagnostic diagnostic = reference->purpose == PatternReference::Purpose::TypeConstraint
								? unknownTypeConstraintDiagnostic(context, reference->range(), reference->range().subString)
								: Diagnostic(
									  context, Diagnostic::Level::Error, "unresolved pattern", reference->range(), "pattern",
									  (std::string)reference->range().subString
								  );
	appendUnusedLiteralParameterNotes(context, reference, diagnostic);
	context.diagnostics.push_back(std::move(diagnostic));
}

static Section *topLevelBodyOwner(const ParseContext &context, Section *scope) {
	while (scope && scope->parent && scope->parent != context.mainSection)
		scope = scope->parent;
	return scope;
}

bool ParseContext::hasPendingBodyMatches(const Section *scope) const {
	if (pendingBodyMatches.empty())
		return false;
	while (scope && scope->parent && scope->parent != mainSection)
		scope = scope->parent;
	return pendingBodyMatches.contains(scope);
}

// Global bindings, declared constraints and nested definitions have frontend
// consumers. Only independent ordinary function bodies can wait for inference.
static bool bodyCanWaitForInference(Section &owner, bool checkProjectSources, const auto &requiresCompleteCheck) {
	if (owner.type != SectionType::Function || owner.isFlex || owner.isConversion)
		return false;
	if (checkProjectSources && std::ranges::any_of(owner.patternDefinitions, [&](const PatternDefinition *definition) {
		return requiresCompleteCheck(definition->range.line->sourceFile);
	}))
		return false;
	return owner.forEachExecutionSection([&](Section *scope) {
		if (!scope->globalVariables.empty() || scope->type == SectionType::ScopeRules)
			return false;
		if (checkProjectSources && std::ranges::any_of(scope->codeLines, [&](const CodeLine *line) {
			return requiresCompleteCheck(line->sourceFile);
		}))
			return false;
		for (Section *child : scope->children)
			if (!child->runsInEnclosingBody())
				return false;
		for (const auto &[name, references] : scope->variableReferences)
			for (const VariableReference *reference : references)
				if (!reference->declaredTypeConstraintName.empty())
					return false;
		return true;
	});
}

static bool requiresCompleteProjectSourceCheck(const ParseContext &context, const lsp::SourceFile &source);

static void deferOrdinaryBodyMatches(
	ParseContext &context, std::list<PatternReference *> &references,
	const std::unordered_set<PatternReference *> &declarationIndependent
) {
	auto mode = context.options.bodyCheckMode;
	if (mode == BodyCheckMode::All)
		return;
	std::unordered_map<const lsp::SourceFile *, bool> projectSources;
	auto requiresCompleteCheck = [&](const lsp::SourceFile *source) {
		auto [check, inserted] = projectSources.try_emplace(source);
		if (inserted)
			check->second = requiresCompleteProjectSourceCheck(context, *source);
		return check->second;
	};
	std::unordered_map<Section *, bool> eligible;
	for (auto current = references.begin(); current != references.end();) {
		auto reference = current++;
		CodeLine *line = (*reference)->range().line;
		if (line->sectionOpening || !declarationIndependent.contains(*reference))
			continue;
		Section *owner = topLevelBodyOwner(context, (*reference)->range().section());
		auto [entry, inserted] = eligible.try_emplace(owner);
		if (inserted)
			entry->second = bodyCanWaitForInference(*owner, mode == BodyCheckMode::Project, requiresCompleteCheck);
		if (entry->second) {
			auto &body = context.pendingBodyMatches[owner];
			body.splice(body.end(), references, reference);
		}
	}
}

static bool resolveBodyMatches(ParseContext &context, std::list<PatternReference *> &references) {
	FailedMatchDependencies failures;
	resolveReferences(context, references, true, true, failures);
	for (PatternReference *reference : references)
		emitUnresolvedPatternReference(context, reference);
	return references.empty();
}

static bool retainMatchFailure(ParseContext &context, Section *scope, size_t firstDiagnostic) {
	auto &failure = context.failedBodyMatches[scope];
	for (size_t index = firstDiagnostic; index < context.diagnostics.size(); index++)
		if (context.diagnostics[index].level == Diagnostic::Level::Error)
			failure.push_back(std::move(context.diagnostics[index]));
	context.diagnostics.resize(firstDiagnostic);
	requireCompilerInvariant(!failure.empty(), "deferred matching failed without a diagnostic");
	std::ranges::stable_sort(failure, {}, [](const Diagnostic &diagnostic) {
		return std::pair(diagnostic.range.line->mergedLineIndex, diagnostic.range.start());
	});
	return false;
}

#include "patternResolutionExecutionDemand.inl"

// Data and receiver sections are prepared before inference. Their headers are
// resolved eagerly, so they can identify owners that need their full bodies.
static void resumePendingDataBodies(ParseContext &context, std::list<PatternReference *> &references) {
	if (context.pendingBodyMatches.empty())
		return;
	for (CodeLine *line : context.codeLines) {
		if (!line->sectionOpening || !context.hasPendingBodyMatches(line->section))
			continue;
		auto definitions = context.sourceDefinitions(line);
		if (std::ranges::none_of(definitions, [](const PatternDefinition *definition) {
			return definition->section->dataSection != nullptr;
		}))
			continue;
		Section *owner = topLevelBodyOwner(context, line->section);
		auto pending = context.pendingBodyMatches.extract(owner);
		references.splice(references.end(), pending.mapped());
	}
	references.sort(referenceComesBefore);
}

bool ParseContext::matchBodyOnDemand(Section *body) {
	body = topLevelBodyOwner(*this, body);
	auto pending = pendingBodyMatches.find(body);
	if (pending == pendingBodyMatches.end())
		return !failedBodyMatches.contains(body);
	requireCompilerInvariant(sourceSyntaxResolutionComplete, "body demanded before precedence was settled");
	if (retainedSourceOwners.contains(body)) {
		materializeSourceOwnerReferences(body);
		for (PatternReference *reference : sourceOwnerReferences(*body)) {
			reference->patternElements = getPatternElements(reference->pattern.text);
			pending->second.push_back(reference);
		}
	}
	size_t firstDiagnostic = diagnostics.size();
	auto retainFailure = [&]() {
		pendingBodyMatches.erase(body);
		return retainMatchFailure(*this, body, firstDiagnostic);
	};
	bool matched;
	{
		llvm::SaveAndRestore<bool> matching(matchingBodyOnDemand, true);
		matched = resolveExecutionMatches(*this, *body, *body, pending->second);
	}
	if (!matched)
		return retainFailure();
	expandMatchedExecutionScopes(*this, *body);
	pendingBodyMatches.erase(body);
	materializeVariableGroups(*this, body);
	for (const auto &[observer, publish] : bodyBindingObservers) {
		(void)observer;
		publish(*body);
	}
	if (hasCompleted(CompilationStage::Validated) && !validateFunctionCaptures(*this, body))
		return retainFailure();
	if (publishMatchedBody)
		publishMatchedBody(*body);
	return true;
}
