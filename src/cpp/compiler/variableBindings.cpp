#include "variableBindings.h"
#include "parseContext.h"
#include "section/variable.h"
#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace {
static std::pair<int, int> variableReferenceSourcePosition(const VariableReference *reference) {
	requireCompilerInvariant(reference && reference->range.line, "variable reference has no source position");
	return {reference->range.line->mergedLineIndex, reference->range.start()};
}

static bool isVariableFunctionScope(const Section *section) {
	return (section->type == SectionType::Function && !section->isFlex) || section->type == SectionType::Retain ||
		   section->type == SectionType::Release;
}

static Section *enclosingVariableFunctionScope(Section *section) {
	for (Section *ancestor = section; ancestor; ancestor = ancestor->parent) {
		if (isVariableFunctionScope(ancestor))
			return ancestor;
	}
	return nullptr;
}

static bool functionDeclaresGlobalName(const Section *functionScope, const std::string &name) {
	return functionScope && std::ranges::find(functionScope->globalVariables, name) != functionScope->globalVariables.end();
}

static Section *visibleExplicitVariableSection(Section *section, const std::string &name, const VariableReference *reference) {
	Section *functionScope = enclosingVariableFunctionScope(section);
	bool declaredGlobalHere = functionDeclaresGlobalName(functionScope, name);
	const std::pair<int, int> referencePosition = variableReferenceSourcePosition(reference);
	for (Section *current = section; current; current = current->parent) {
		auto declaration = current->explicitVariableDeclarations.find(name);
		if (declaration != current->explicitVariableDeclarations.end()) {
			const Range &range = declaration->second;
			if (current->dataVariableDeclarations.contains(name) ||
				std::pair(range.line->mergedLineIndex, range.start()) <= referencePosition)
				return current;
		}
		if (!declaredGlobalHere && current == functionScope)
			break;
	}
	return nullptr;
}

static Section *highestImplicitVariableSection(
	Section *section, const VariableBindingUnit &unit,
	const std::unordered_map<Section *, VariableReference *> &earliestImplicitSectionReferences
) {
	Section *highest = section;
	Section *functionScope = enclosingVariableFunctionScope(section);
	bool declaredGlobalHere = functionDeclaresGlobalName(functionScope, unit.name);
	// Lifecycle bodies can declare locals directly in the function scope.
	// Include that scope, but do not let its own references escape to a parent.
	for (Section *ancestor = section; ancestor; ancestor = ancestor->parent) {
		if (earliestImplicitSectionReferences.contains(ancestor))
			highest = ancestor;
		// Implicit replacement locals belong to the expansion. Explicit outer
		// declarations were resolved separately, and globals share storage.
		if (ancestor->isFlex && !unit.global)
			break;
		if (!declaredGlobalHere && ancestor == functionScope)
			break;
	}
	return highest;
}

static bool isReplacementReference(const VariableReference *reference) {
	for (Section *scope = reference->range.section(); scope; scope = scope->parent) {
		if (scope->isFlex)
			return true;
	}
	return false;
}

static void materializeVariableGroup(
	const std::string &name, Section *highestSection, std::vector<VariableReference *> &groupReferences, bool isGlobal,
	VariableReference *definition
) {
	// A top-level declaration captured by a replacement can also be read
	// when that replacement expands inside a separately emitted function.
	bool captured = !highestSection->parent && !highestSection->dataVariableDeclarations.contains(name) &&
					std::ranges::any_of(groupReferences, isReplacementReference);
	bool groupIsGlobal = captured || (isGlobal && !enclosingVariableFunctionScope(highestSection));

	auto existingDefinition = highestSection->variableDefinitions.find(name);
	if (existingDefinition != highestSection->variableDefinitions.end() && existingDefinition->second != definition) {
		VariableReference *oldDefinition = existingDefinition->second;
		auto references = highestSection->variableReferences.find(name);
		if (references != highestSection->variableReferences.end()) {
			auto &values = references->second;
			values.erase(std::remove(values.begin(), values.end(), oldDefinition), values.end());
			if (values.empty())
				highestSection->variableReferences.erase(references);
		}
	}
	highestSection->variableDefinitions[name] = definition;
	auto variable = highestSection->variables.find(name);
	if (variable == highestSection->variables.end()) {
		highestSection->variables.emplace(name, new Variable(name, definition, groupIsGlobal));
	} else {
		requireCompilerInvariant(variable->second, "section variable map contains a null variable");
		*variable->second = Variable(name, definition, groupIsGlobal);
	}
	Variable *materialized = highestSection->variables.at(name);
	for (VariableReference *reference : groupReferences) {
		if (!reference->declaredTypeConstraintName.empty())
			materialized->addDeclaredTypeConstraintReference(reference);
	}
	for (VariableReference *reference : groupReferences) {
		if (reference != definition)
			reference->definition = definition;
	}
}

// Global readers may cross their enclosing function boundary. Join every
// ancestor domain they can reach before partitioning ordinary local queries.
class BindingDomains {
	std::unordered_map<Section *, Section *> parents;

  public:
	Section *find(Section *section) {
		auto [entry, inserted] = parents.try_emplace(section, section);
		if (entry->second != section)
			entry->second = find(entry->second);
		return entry->second;
	}
	void join(Section *inner, Section *outer) { parents[find(inner)] = find(outer); }
};

static std::vector<VariableBindingGroup> evaluateBindings(const VariableBindingUnit &unit) {
	std::unordered_map<VariableReference *, Section *> explicitOwners;
	std::unordered_map<Section *, VariableReference *> earliest;
	for (VariableReference *reference : unit.references) {
		Section *section = reference->range.section();
		if (Section *owner = visibleExplicitVariableSection(section, unit.name, reference))
			explicitOwners.emplace(reference, owner);
		else
			earliest.try_emplace(section, reference); // References are in source order.
	}
	std::unordered_map<Section *, Section *> implicitOwners;
	for (const auto &[section, _] : earliest)
		implicitOwners.emplace(section, highestImplicitVariableSection(section, unit, earliest));
	std::map<Section *, size_t> indices;
	std::vector<VariableBindingGroup> groups;
	for (VariableReference *reference : unit.references) {
		auto explicitOwner = explicitOwners.find(reference);
		Section *owner =
			explicitOwner != explicitOwners.end() ? explicitOwner->second : implicitOwners.at(reference->range.section());
		auto [index, inserted] = indices.try_emplace(owner, groups.size());
		if (inserted)
			groups.push_back({owner, reference, {}});
		groups[index->second].references.push_back(reference);
	}
	return groups;
}
} // namespace

Section *variableBindingDomain(const ParseContext &context, const VariableReference &reference) {
	Section *function = enclosingVariableFunctionScope(reference.range.section());
	return function ? function : context.mainSection;
}

void registerUnresolvedVariableReference(ParseContext &context, VariableReference &reference) {
	context.unresolvedVariableReferences[reference.name].push_back(&reference);
	if (auto *hooks = context.variableBindingHooks)
		hooks->referenceChanged(reference, true);
}

void removeUnresolvedVariableReference(ParseContext &context, VariableReference &reference) {
	auto found = context.unresolvedVariableReferences.find(reference.name);
	// Pattern parameters are bound directly and never enter this collection.
	if (found == context.unresolvedVariableReferences.end())
		return;
	if (found->second.remove(&reference)) {
		if (auto *hooks = context.variableBindingHooks)
			hooks->referenceChanged(reference, false);
	}
	if (found->second.empty())
		context.unresolvedVariableReferences.erase(found);
}

void materializeVariableGroups(ParseContext &context, Section *selectedDomain) {
	auto started = std::chrono::steady_clock::now();
	auto *hooks = context.variableBindingHooks;
	VariableBindingHooks::References selected;
	if (selectedDomain) {
		requireCompilerInvariant(context.sourceSyntaxResolutionComplete, "binding domain requested before resolution");
		if (hooks) {
			selected = hooks->selectDomain(selectedDomain);
		} else {
			std::unordered_set<std::string_view> names;
			selectedDomain->forEachExecutionSection([&](Section *scope) {
				for (const auto &[name, references] : scope->variableReferences)
					names.insert(name);
				return true;
			});
			for (std::string_view name : names)
				if (auto found = context.unresolvedVariableReferences.find(std::string(name));
					found != context.unresolvedVariableReferences.end())
					for (VariableReference *reference : found->second)
						if (variableBindingDomain(context, *reference) == selectedDomain)
							selected[found->first].push_back(reference);
		}
	}
	std::vector<std::string> names;
	if (selectedDomain) {
		for (const auto &[name, _] : selected)
			names.push_back(name);
	} else {
		for (const auto &[name, _] : context.unresolvedVariableReferences)
			names.push_back(name);
		std::sort(names.begin(), names.end());
	}
	for (const std::string &name : names) {
		if (hooks)
			hooks->work.nameVisits++;
		BindingDomains domains;
		auto boundary = [&](Section *section) {
			Section *function = enclosingVariableFunctionScope(section);
			return function ? function : context.mainSection;
		};
		std::vector<VariableReference *> references;
		auto collect = [&](const auto &available) {
			for (VariableReference *reference : available) {
				if (hooks)
					hooks->work.referenceVisits++;
				if (!context.hasPendingBodyMatches(reference->range.section()) &&
					!context.hasPendingExecutionMatches(reference->range.section()) &&
					(!context.deferredBodyResolution || !context.deferredBodyResolution(reference->range.section())))
					references.push_back(reference);
			}
		};
		if (selectedDomain)
			collect(selected.at(name));
		else
			collect(context.unresolvedVariableReferences.at(name));
		for (VariableReference *reference : references) {
			Section *function = enclosingVariableFunctionScope(reference->range.section());
			if (!functionDeclaresGlobalName(function, name))
				continue;
			Section *inner = function;
			for (Section *ancestor = function->parent; ancestor; ancestor = ancestor->parent)
				if (isVariableFunctionScope(ancestor) || ancestor == context.mainSection) {
					domains.join(inner, ancestor);
					inner = ancestor;
				}
		}
		std::map<Section *, size_t> indices;
		std::vector<VariableBindingUnit> units;
		for (VariableReference *reference : references) {
			Section *domain = domains.find(boundary(reference->range.section()));
			auto [index, inserted] = indices.try_emplace(domain, units.size());
			if (inserted)
				units.push_back(
					{name, domain, domain == context.mainSection && context.declaredGlobalVariables.contains(name), {}}
				);
			units[index->second].references.push_back(reference);
		}
		for (VariableBindingUnit &unit : units) {
			std::stable_sort(unit.references.begin(), unit.references.end(), [](auto *left, auto *right) {
				return variableReferenceSourcePosition(left) < variableReferenceSourcePosition(right);
			});
			auto evaluate = [&]() {
				if (hooks) {
					hooks->work.evaluated++;
					hooks->work.referencesClassified += unit.references.size();
				}
				return evaluateBindings(unit);
			};
			auto groups = hooks ? hooks->unit(unit, evaluate) : evaluate();
			for (VariableBindingGroup &group : groups)
				materializeVariableGroup(unit.name, group.owner, group.references, unit.global, group.definition);
			if (hooks) {
				hooks->work.referencesRebound += unit.references.size();
				hooks->work.groupsMaterialized += groups.size();
			}
		}
	}
	if (hooks) {
		hooks->complete(selectedDomain);
		hooks->work.milliseconds +=
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
	}
}

void materializeIndependentExecutionBindings(ParseContext &context, Section *region) {
	std::set<std::string> names;
	region->forEachExecutionSection([&](Section *scope) {
		if (!context.hasPendingExecutionMatches(scope))
			for (const auto &[name, _] : scope->variableReferences)
				names.insert(name);
		return true;
	});
	for (const std::string &name : names) {
		auto available = context.unresolvedVariableReferences.find(name);
		if (available == context.unresolvedVariableReferences.end())
			continue;
		std::vector<VariableReference *> references;
		for (VariableReference *reference : available->second) {
			Section *scope = reference->range.section();
			if ((scope == region || scope->isDescendantOf(region)) && !context.hasPendingExecutionMatches(scope))
				references.push_back(reference);
		}
		if (references.empty())
			continue;
		std::stable_sort(references.begin(), references.end(), [](const auto *left, const auto *right) {
			return variableReferenceSourcePosition(left) < variableReferenceSourcePosition(right);
		});
		Section *domain = variableBindingDomain(context, *references.front());
		for (VariableBindingGroup &group : evaluateBindings({name, domain, false, std::move(references)})) {
			requireCompilerInvariant(
				group.owner == region || group.owner->isDescendantOf(region), "independent execution binding escaped its region"
			);
			materializeVariableGroup(name, group.owner, group.references, false, group.definition);
		}
	}
}
