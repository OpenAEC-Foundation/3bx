#include "classSection.h"
#include "compiler.h"
#include "compilerUtils.h"
#include "dataSections.h"
#include "expression.h"
#include "functionSection.h"
#include "intrinsicInfo.h"
#include "numericLiteral.h"
#include "patternElement.h"
#include "patternTreeNode.h"
#include "replacementSection.h"
#include "sourcePackages.h"
#include "sourceReferenceOrder.h"
#include "transformedPattern.h"
#include "type.h"
#include "validation.h"
#include "variable.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/SaveAndRestore.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <climits>
#include <functional>
#include <iostream>
#include <iterator>
#include <list>
#include <queue>
#include <ranges>
#include <span>
#include <sstream>
#include <stack>
#include <tuple>
#include <unordered_set>

namespace {
using ResolutionClock = std::chrono::steady_clock;
double resolutionMilliseconds(ResolutionClock::time_point start) {
	return std::chrono::duration<double, std::milli>(ResolutionClock::now() - start).count();
}
enum class ClassPropertyAccessorSyntax {
	NonPossessive,
	SingularPossessive,
	PluralPossessive,
};

static CodeLine *createGeneratedLine(
	ParseContext &context, const Range &sourceRange, Section *section, std::string text, int logicalLineOffset = 0
) {
	auto generatedLine = std::make_unique<CodeLine>(std::string_view{}, sourceRange.line->sourceFile);
	generatedLine->setOwnedText(std::move(text));
	generatedLine->rightTrimmedText = generatedLine->fullText;
	generatedLine->patternText = generatedLine->fullText;
	generatedLine->sourceFileLineIndex = sourceRange.line->sourceFileLineIndex;
	generatedLine->mergedLineIndex = sourceRange.line->mergedLineIndex + logicalLineOffset;
	generatedLine->section = section;
	SourceLocation sourceStart = sourceRange.sourceStart();
	generatedLine->sourceSlices.push_back({0, 0, sourceStart.sourceFile, sourceStart.sourceFileLineIndex, sourceStart.column});
	CodeLine *result = generatedLine.get();
	context.ownedCodeLines.push_back(std::move(generatedLine));
	return result;
}

static PatternDefinition *createClassPropertyPatternDefinition(
	ParseContext &context, FunctionSection *accessorSection, ClassDefinition *classDefinition, const FieldDefinition &field,
	ClassPropertyAccessorSyntax syntax
) {
	std::string patternText;
	switch (syntax) {
	case ClassPropertyAccessorSyntax::NonPossessive:
		patternText = "the " + field.name + " of instance";
		break;
	case ClassPropertyAccessorSyntax::SingularPossessive:
		patternText = "instance's " + field.name;
		break;
	case ClassPropertyAccessorSyntax::PluralPossessive:
		patternText = "instance' " + field.name;
		break;
	}
	CodeLine *patternLine = createGeneratedLine(context, field.range, accessorSection, patternText);
	auto *definition = new PatternDefinition(Range(patternLine, patternLine->fullText), accessorSection);
	definition->hasPrebuiltPatternElements = true;
	definition->isGeneratedClassPropertyAccessor = true;

	auto addLiteralSequence = [&](std::string_view text, size_t startPos) {
		for (const PatternElement &element : getPatternElements(text)) {
			DefinitionPatternElement literal(element);
			literal.startPos += startPos;
			definition->patternElements.push_back(std::move(literal));
		}
	};
	auto addInstance = [&](size_t startPos) {
		DefinitionPatternElement instance(PatternElement::Type::Variable, "instance", startPos);
		DataType ownerType{DataType::Kind::Class};
		ownerType.classDefinition = classDefinition;
		instance.resolvedTypeConstraint = TypeConstraint::any();
		instance.resolvedTypeConstraint.kind = DataType::Kind::Class;
		instance.resolvedTypeConstraint.constrainsClassDefinition = true;
		instance.resolvedTypeConstraint.classDefinition = classDefinition;
		instance.resolvedParameterType = ownerType;
		definition->patternElements.push_back(std::move(instance));
	};

	if (syntax != ClassPropertyAccessorSyntax::NonPossessive) {
		addInstance(0);
		addLiteralSequence(patternText.substr(8), 8);
	} else {
		const size_t instanceStart = patternText.size() - std::string_view("instance").size();
		addLiteralSequence(std::string_view(patternText).substr(0, instanceStart), 0);
		addInstance(instanceStart);
	}

	accessorSection->patternDefinitions.push_back(definition);
	return definition;
}

#include "generatedPropertyBody.inl"

static void generateClassPropertyPatterns(ParseContext &context) {
	std::vector<ClassSection *> classSections;
	std::function<void(Section *)> collectClasses = [&](Section *section) {
		if (section->type == SectionType::Class)
			classSections.push_back(static_cast<ClassSection *>(section));
		for (Section *child : section->children)
			collectClasses(child);
	};
	collectClasses(context.mainSection);

	for (ClassSection *classSection : classSections) {
		ClassDefinition *classDefinition = classSection->classDefinition;
		for (const FieldDefinition &field : classDefinition->fields) {
			auto *accessorSection = new FunctionSection(context.mainSection);
			accessorSection->declarationProducer = classSection;
			accessorSection->isFlex = true;
			accessorSection->isLocal = classSection->isLocal;
			createClassPropertyPatternDefinition(
				context, accessorSection, classDefinition, field, ClassPropertyAccessorSyntax::NonPossessive
			);
			createClassPropertyPatternDefinition(
				context, accessorSection, classDefinition, field, ClassPropertyAccessorSyntax::SingularPossessive
			);
			createClassPropertyPatternDefinition(
				context, accessorSection, classDefinition, field, ClassPropertyAccessorSyntax::PluralPossessive
			);
			for (PatternDefinition *definition : accessorSection->patternDefinitions)
				accessorSection->indexExplicitParameters(*definition);

			auto *replacementSection = new ReplacementSection(accessorSection);
			accessorSection->executionSection = replacementSection;
			CodeLine *bodyLine = createGeneratedLine(
				context, field.range, replacementSection, "@intrinsic(\"property\", instance, \"" + field.name + "\")", 1
			);
			replacementSection->codeLines.push_back(bodyLine);

			auto *receiver = context.createVariableReference(Range(bodyLine, bodyLine->fullText), "instance");
			replacementSection->addVariableReference(context, receiver);
			auto product = std::make_unique<GeneratedPropertyBody>(context, *accessorSection, *bodyLine, *receiver, field.name);
			bodyLine->expression.defer(*product);
			context.sourceSyntaxProducts.push_back(std::move(product));
			bodyLine->resolved = true;
		}
	}
}

static void populateClassPatternNames(Section *section) {
	requireCompilerInvariant(section && section->type == SectionType::Class, "class pattern names require a class section");
	auto *classSection = static_cast<ClassSection *>(section);
	requireCompilerInvariant(classSection->classDefinition, "class section is missing its definition");

	std::vector<std::string> names;
	std::vector<std::string> displayNames;
	for (PatternDefinition *definition : classSection->patternDefinitions) {
		requireCompilerInvariant(definition, "class section contains a null pattern definition");
		for (std::string spelling : canonicalPatternSpellings(definition->patternElements)) {
			if (std::find(names.begin(), names.end(), spelling) == names.end())
				names.push_back(std::move(spelling));
		}
		for (const auto &path : canonicalPatternPaths(definition->patternElements)) {
			std::string spelling;
			for (const DefinitionPatternElement &element : path)
				spelling += element.type == PatternElement::Type::Variable ? "{}" : element.text;
			if (std::find(displayNames.begin(), displayNames.end(), spelling) == displayNames.end())
				displayNames.push_back(std::move(spelling));
		}
	}
	requireCompilerInvariant(!names.empty(), "resolved class has no pattern names");
	requireCompilerInvariant(!displayNames.empty(), "resolved class has no display pattern names");
	std::ranges::sort(names, [](const std::string &left, const std::string &right) {
		if (left.size() != right.size())
			return left.size() < right.size();
		return left < right;
	});
	std::ranges::sort(displayNames, [](const std::string &left, const std::string &right) {
		if (left.size() != right.size())
			return left.size() < right.size();
		return left < right;
	});
	classSection->classDefinition->patternNames = std::move(names);
	classSection->classDefinition->displayPatternNames = std::move(displayNames);
}

static bool sectionComesBefore(const Section *left, const Section *right) {
	auto locationKey = [](const Section *section) {
		if (!section)
			return std::tuple{INT_MAX, INT_MAX, INT_MAX};
		int mergedLineIndex = section->openingLine ? section->openingLine->mergedLineIndex : INT_MAX - 1;
		int sourceLineIndex = section->openingLine ? section->openingLine->sourceFileLineIndex : INT_MAX - 1;
		return std::tuple{mergedLineIndex, sourceLineIndex, static_cast<int>(section->type)};
	};
	auto leftLocation = locationKey(left);
	auto rightLocation = locationKey(right);
	if (leftLocation != rightLocation)
		return leftLocation < rightLocation;
	auto text = [](const Section *section) {
		if (!section)
			return std::string{};
		if (section->openingLine)
			return std::string(section->openingLine->patternText);
		return section->toString();
	};
	return text(left) < text(right);
}

static bool referenceComesBefore(const PatternReference *left, const PatternReference *right) {
	auto locationKey = [](const PatternReference *reference) {
		if (!reference)
			return std::tuple{INT_MAX, INT_MAX, INT_MAX};
		const Range &range = reference->range();
		int lineIndex = range.line ? range.line->mergedLineIndex : INT_MAX - 1;
		return std::tuple{lineIndex, range.start(), range.end()};
	};
	auto leftLocation = locationKey(left);
	auto rightLocation = locationKey(right);
	if (leftLocation != rightLocation)
		return leftLocation < rightLocation;
	std::string leftText = left ? left->pattern.text : "";
	std::string rightText = right ? right->pattern.text : "";
	return leftText < rightText;
}

static bool resolutionTraceEnabled() {
	static const bool enabled = []() {
		const auto env = llvm::sys::Process::GetEnv("DYNLEX_TRACE_RESOLUTION");
		if (!env)
			return false;
		return *env == "1" || *env == "true" || *env == "TRUE" || *env == "yes" || *env == "YES";
	}();
	return enabled;
}

static std::string definitionTraceId(const PatternDefinition *def) {
	if (!def)
		return "def:<null>";
	std::ostringstream out;
	out << "def:" << def->toString();
	if (def->range.line)
		out << "@L" << def->range.line->mergedLineIndex;
	else
		out << "@L?";
	return out.str();
}

static std::string referenceTraceId(const PatternReference *reference) {
	if (!reference)
		return "ref:<null>";
	std::ostringstream out;
	out << "ref:" << reference->pattern.text;
	if (reference->range().line)
		out << "@L" << reference->range().line->mergedLineIndex;
	else
		out << "@L?";
	return out.str();
}

static std::string sectionTraceId(const Section *section) {
	if (!section)
		return "sec:<null>";
	std::ostringstream out;
	out << "sec:" << section->toString();
	if (section->openingLine)
		out << "@L" << section->openingLine->mergedLineIndex;
	else
		out << "@L?";
	return out.str();
}

static bool sectionContainsOrIsAncestorOf(Section *section, Section *candidate) {
	for (Section *current = candidate; current; current = current->parent) {
		if (current == section)
			return true;
	}
	return false;
}

static Section *
findDefinitionOwnerSection(Section *startSection, const std::string &name, const VariableReference *definitionReference) {
	for (Section *section = startSection; section; section = section->parent) {
		auto it = section->variableDefinitions.find(name);
		if (it != section->variableDefinitions.end() && it->second == definitionReference)
			return section;
	}
	return nullptr;
}

static bool sectionSubtreeHasBoundReferenceToDefinition(
	Section *section, const std::string &name, const VariableReference *definitionReference
) {
	auto it = section->variableReferences.find(name);
	if (it != section->variableReferences.end()) {
		for (VariableReference *reference : it->second) {
			if (!reference || reference == definitionReference)
				continue;
			if (reference->definition == definitionReference)
				return true;
		}
	}

	for (Section *child : section->children) {
		if (sectionSubtreeHasBoundReferenceToDefinition(child, name, definitionReference))
			return true;
	}

	return false;
}

static void collectPromotablePatternNames(
	Section *section, std::unordered_set<std::string> &names, std::unordered_set<Section *> &visited
) {
	if (!section || !visited.insert(section).second)
		return;
	for (PatternDefinition *definition : section->patternDefinitions) {
		forEachLeafElement(definition->patternElements, [&](DefinitionPatternElement &element) {
			if (section->canPromoteImplicitParameter(*definition, element))
				names.insert(element.text);
		});
	}
	for (Section *child : section->children)
		collectPromotablePatternNames(child, names, visited);
}

static bool
promotePatternNameInSectionChain(ParseContext &context, Section *section, const std::string &name, const Range &useRange) {
	for (Section *current = section; current; current = current->parent) {
		if (current->resolvePatternParameterBinding(context, name, useRange))
			return true;
	}
	return false;
}

static bool isInternalSection(Section *section) {
	if (!section)
		return false;
	for (CodeLine *line : section->codeLines) {
		if (line && line->sourceFile && !line->sourceFile->uri.empty())
			return line->sourceFile->isInternal;
	}
	return section->openingLine && section->openingLine->sourceFile && section->openingLine->sourceFile->isInternal;
}

struct PatternDomainAutomaton {
	struct Transition {
		size_t target;
		PatternElement element;
		TypeConstraint constraint = TypeConstraint::any();
	};
	struct State {
		std::vector<size_t> epsilonTargets;
		std::vector<Transition> transitions;
		bool accepting = false;
	};

	std::vector<State> states{2};

	explicit PatternDomainAutomaton(const PatternDefinition &definition) {
		states[1].accepting = true;
		requireCompilerInvariant(
			definition.indexedPaths.size() == definition.signaturePaths.size(),
			"pattern paths and compiled signatures diverged during conflict validation"
		);
		for (size_t pathIndex = 0; pathIndex < definition.indexedPaths.size(); pathIndex++)
			addSequence(definition.indexedPaths[pathIndex], definition.signaturePaths[pathIndex], 0, 1);
	}

  private:
	size_t addState() {
		states.emplace_back();
		return states.size() - 1;
	}

	void
	addSequence(const std::vector<PatternElement> &elements, const PatternPathSignature &signature, size_t start, size_t end) {
		if (elements.empty()) {
			states[start].epsilonTargets.push_back(end);
			return;
		}
		size_t current = start;
		size_t parameterIndex = 0;
		for (size_t i = 0; i < elements.size(); i++) {
			size_t next = i + 1 == elements.size() ? end : addState();
			Transition transition{next, elements[i]};
			if (elements[i].type == PatternElement::Type::Variable) {
				requireCompilerInvariant(
					parameterIndex < signature.parameters.size(),
					"compiled signature has fewer parameters than its pattern path"
				);
				const TypeConstraintTemplate &constraint = signature.parameters[parameterIndex++].constraint;
				transition.constraint = constraint.structuralEnvelope();
			}
			states[current].transitions.push_back(std::move(transition));
			current = next;
		}
		requireCompilerInvariant(
			parameterIndex == signature.parameters.size(), "compiled signature has more parameters than its pattern path"
		);
	}
};

struct PatternDomainSearchState {
	size_t leftState;
	size_t rightState;
	bool leftCanBeMoreSpecific;
	bool rightCanBeMoreSpecific;

	bool operator==(const PatternDomainSearchState &) const = default;
};

struct PatternDomainSearchStateHash {
	size_t operator()(const PatternDomainSearchState &state) const {
		size_t hash = std::hash<size_t>{}(state.leftState);
		hash ^= std::hash<size_t>{}(state.rightState) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
		hash ^= std::hash<bool>{}(state.leftCanBeMoreSpecific) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
		hash ^= std::hash<bool>{}(state.rightCanBeMoreSpecific) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
		return hash;
	}
};

static bool
patternTransitionsOverlap(const PatternDomainAutomaton::Transition &left, const PatternDomainAutomaton::Transition &right) {
	if (left.element.type != right.element.type)
		return false;
	if (left.element.isArgumentPack != right.element.isArgumentPack)
		return false;
	if (left.element.type == PatternElement::Type::Variable)
		return left.constraint.structurallyOverlaps(right.constraint);
	return left.element.text == right.element.text;
}

static bool
definitionsHaveAmbiguousTypeDomainOverlap(const PatternDefinition &leftDefinition, const PatternDefinition &rightDefinition) {
	PatternDomainAutomaton left(leftDefinition);
	PatternDomainAutomaton right(rightDefinition);
	std::vector<PatternDomainSearchState> pending{{0, 0, true, true}};
	std::unordered_set<PatternDomainSearchState, PatternDomainSearchStateHash> visited;

	while (!pending.empty()) {
		PatternDomainSearchState current = pending.back();
		pending.pop_back();
		if (!visited.insert(current).second)
			continue;

		const auto &leftState = left.states[current.leftState];
		const auto &rightState = right.states[current.rightState];
		if (leftState.accepting && rightState.accepting) {
			const bool oneDomainStrictlyContainsTheOther = current.leftCanBeMoreSpecific != current.rightCanBeMoreSpecific;
			if (!oneDomainStrictlyContainsTheOther)
				return true;
		}

		for (size_t target : leftState.epsilonTargets)
			pending.push_back({target, current.rightState, current.leftCanBeMoreSpecific, current.rightCanBeMoreSpecific});
		for (size_t target : rightState.epsilonTargets)
			pending.push_back({current.leftState, target, current.leftCanBeMoreSpecific, current.rightCanBeMoreSpecific});
		for (const auto &leftTransition : leftState.transitions) {
			for (const auto &rightTransition : rightState.transitions) {
				if (!patternTransitionsOverlap(leftTransition, rightTransition))
					continue;
				bool leftCanBeMoreSpecific = current.leftCanBeMoreSpecific;
				bool rightCanBeMoreSpecific = current.rightCanBeMoreSpecific;
				if (leftTransition.element.type == PatternElement::Type::Variable) {
					switch (leftTransition.constraint.compareSpecificity(rightTransition.constraint)) {
					case ConstraintSpecificity::Equivalent:
						break;
					case ConstraintSpecificity::LeftMoreSpecific:
						rightCanBeMoreSpecific = false;
						break;
					case ConstraintSpecificity::RightMoreSpecific:
						leftCanBeMoreSpecific = false;
						break;
					case ConstraintSpecificity::Incomparable:
						leftCanBeMoreSpecific = false;
						rightCanBeMoreSpecific = false;
						break;
					}
				}
				pending.push_back(
					{leftTransition.target, rightTransition.target, leftCanBeMoreSpecific, rightCanBeMoreSpecific}
				);
			}
		}
	}

	return false;
}

static void
appendImplicitPromotionDuplicateDetails(Diagnostic &diagnostic, const PatternDefinition *left, const PatternDefinition *right);

struct DefinitionConflict {
	PatternDefinition *primary;
	PatternDefinition *related{};
};

static bool definitionConflictComesBefore(const DefinitionConflict &left, const DefinitionConflict &right) {
	if (patternDefinitionComesBefore(left.primary, right.primary))
		return true;
	if (patternDefinitionComesBefore(right.primary, left.primary))
		return false;
	if (patternDefinitionComesBefore(left.related, right.related))
		return true;
	if (patternDefinitionComesBefore(right.related, left.related))
		return false;
	return false;
}

static bool emitDefinitionConflicts(ParseContext &context) {
	struct DefinitionPairHash {
		size_t operator()(const std::pair<PatternDefinition *, PatternDefinition *> &pair) const {
			return std::hash<PatternDefinition *>{}(pair.first) ^ (std::hash<PatternDefinition *>{}(pair.second) << 1);
		}
	};

	std::vector<PatternDefinition *> definitions;
	std::function<void(Section *)> collectDefinitions = [&](Section *section) {
		for (PatternDefinition *definition : section->patternDefinitions) {
			requireCompilerInvariant(definition != nullptr, "section pattern definition list must not contain null entries");
			requireCompilerInvariant(
				definition->section == section, "pattern definition must point back to its owning section"
			);
			requireCompilerInvariant(definition->resolved, "definition conflict checks require resolved pattern definitions");
			definitions.push_back(definition);
		}
		for (Section *child : section->children)
			collectDefinitions(child);
	};
	collectDefinitions(context.mainSection);
	std::sort(definitions.begin(), definitions.end(), patternDefinitionComesBefore);

	std::vector<DefinitionConflict> conflicts;
	std::unordered_set<std::pair<PatternDefinition *, PatternDefinition *>, DefinitionPairHash> seenDuplicatePairs;

	for (PatternDefinition *definition : definitions) {
		for (PatternTreeNode *endNode : definition->endNodes) {
			requireCompilerInvariant(endNode != nullptr, "definition endpoint nodes must be valid");
			for (PatternDefinition *other : endNode->matchingDefinitions) {
				requireCompilerInvariant(other != nullptr, "pattern tree endpoint definitions must be valid");
				requireCompilerInvariant(other->section != nullptr, "pattern tree endpoint definitions must have sections");
				if (other == definition)
					continue;
				if (definition->section->isConversion && other->section->isConversion)
					continue;
				if (!patternDefinitionsShareVisibilityScope(*definition, *other))
					continue;

				PatternDefinition *earlierDefinition = patternDefinitionComesBefore(definition, other) ? definition : other;
				PatternDefinition *laterDefinition = earlierDefinition == definition ? other : definition;
				if (!seenDuplicatePairs.insert({earlierDefinition, laterDefinition}).second)
					continue;
				if (definitionsHaveAmbiguousTypeDomainOverlap(*earlierDefinition, *laterDefinition))
					conflicts.push_back({laterDefinition, earlierDefinition});
			}
		}
	}

	if (conflicts.empty())
		return true;

	std::sort(conflicts.begin(), conflicts.end(), definitionConflictComesBefore);
	const DefinitionConflict &conflict = conflicts.front();
	Diagnostic diagnostic(context, Diagnostic::Level::Error, "duplicate pattern definition", conflict.primary->range);
	diagnostic.relatedInfo.push_back(configuredRelatedInfo(
		context, conflict.primary->range, "duplicate pattern definition related existing", "message", conflict.related->range
	));
	appendImplicitPromotionDuplicateDetails(diagnostic, conflict.primary, conflict.related);
	context.diagnostics.push_back(std::move(diagnostic));
	return false;
}

static std::vector<std::pair<std::string, Range>> collectImplicitlyPromotedParameters(const PatternDefinition *definition) {
	std::vector<std::pair<std::string, Range>> result;
	std::function<void(const std::vector<DefinitionPatternElement> &)> visit =
		[&](const std::vector<DefinitionPatternElement> &elements) {
		for (const DefinitionPatternElement &element : elements) {
			if (element.type == PatternElement::Type::Choice) {
				for (const auto &alternative : element.alternatives)
					visit(alternative);
				continue;
			}
			if (element.type != PatternElement::Type::Variable || !element.promotedFromVariableLike ||
				!element.firstImplicitPromotionUseRange.line)
				continue;
			auto existing = std::find_if(result.begin(), result.end(), [&](const auto &entry) {
				return entry.first == element.text;
			});
			if (existing == result.end())
				result.push_back({element.text, element.firstImplicitPromotionUseRange});
		}
	};
	visit(definition->patternElements);
	return result;
}

static void
appendImplicitPromotionDuplicateDetails(Diagnostic &diagnostic, const PatternDefinition *left, const PatternDefinition *right) {
	std::vector<std::pair<std::string, Range>> leftPromoted = collectImplicitlyPromotedParameters(left);
	std::vector<std::pair<std::string, Range>> rightPromoted = collectImplicitlyPromotedParameters(right);

	auto hasName = [](const std::vector<std::pair<std::string, Range>> &entries, const std::string &name) {
		return std::any_of(entries.begin(), entries.end(), [&](const auto &entry) {
			return entry.first == name;
		});
	};
	auto appendIfDifferent = [&](const std::vector<std::pair<std::string, Range>> &source,
								 const std::vector<std::pair<std::string, Range>> &other) {
		for (const auto &[name, range] : source) {
			if (hasName(other, name))
				continue;
			diagnostic.relatedInfo.push_back({"'" + name + "' is a parameter because it was used here:", range});
		}
	};

	appendIfDifferent(leftPromoted, rightPromoted);
	appendIfDifferent(rightPromoted, leftPromoted);
}

static void appendUniqueSection(std::vector<Section *> &sections, Section *section) {
	if (std::find(sections.begin(), sections.end(), section) == sections.end())
		sections.push_back(section);
}

static void eraseOwnedSectionVariable(Section *section, const std::string &name, const VariableReference *definitionReference) {
	auto variableIt = section->variables.find(name);
	if (variableIt == section->variables.end() || !variableIt->second || variableIt->second->definition != definitionReference)
		return;
	Variable *variable = variableIt->second;
	section->variables.erase(variableIt);
	delete variable;
}

static std::vector<Range> definitionNodeRanges(
	const PatternDefinition *definition, const PatternTreeNode *node, const std::vector<PatternTreeNode *> &matchedNodePath
) {
	std::vector<Range> ranges;
	std::unordered_set<size_t> seenStartPositions;
	for (size_t pathIndex : matchingPatternPathIndices(matchedNodePath, definition)) {
		const auto &nodes = definition->indexedNodePaths[pathIndex];
		const auto &elements = definition->indexedPaths[pathIndex];
		for (size_t elementIndex = 0; elementIndex < nodes.size(); elementIndex++) {
			if (nodes[elementIndex] != node)
				continue;
			size_t startPos = elements[elementIndex].startPos;
			if (!seenStartPositions.insert(startPos).second)
				break;
			ranges.emplace_back(
				definition->range.line, definition->range.start() + static_cast<int>(startPos),
				definition->range.start() + static_cast<int>(startPos + node->text.length())
			);
			break;
		}
	}
	requireCompilerInvariant(!ranges.empty(), "matched pattern node has no occurrence on its selected path");
	return ranges;
}

static Range definitionElementRange(const PatternDefinition *definition, const DefinitionPatternElement &element) {
	return Range(
		definition->range.line, definition->range.start() + static_cast<int>(element.startPos),
		definition->range.start() + static_cast<int>(element.startPos + element.text.length())
	);
}

struct AcceptedLiteralDiagnosticInfo {
	std::string name;
	Range range;
};

static std::vector<AcceptedLiteralDiagnosticInfo>
collectAcceptedLiteralDiagnosticInfo(const PatternMatch &match, PatternDefinition *definition) {
	std::vector<AcceptedLiteralDiagnosticInfo> result;
	std::unordered_set<std::string> seen;
	std::unordered_set<size_t> explicitLiteralStartPositions;
	forEachLeafElement(definition->patternElements, [&](const DefinitionPatternElement &element) {
		if (element.isExplicitLiteral)
			explicitLiteralStartPositions.insert(element.startPos);
	});
	for (const AcceptedLiteralMatch &acceptedLiteral : match.acceptedLiterals) {
		PatternTreeNode *node = acceptedLiteral.node;
		if (node->type != PatternElement::Type::VariableLike)
			continue;
		for (Range range : definitionNodeRanges(definition, node, match.nodesPassed)) {
			size_t startPos = static_cast<size_t>(range.start() - definition->range.start());
			if (explicitLiteralStartPositions.contains(startPos))
				continue;
			std::string key = range.toString();
			if (!seen.insert(key).second)
				continue;
			result.push_back({node->text, range});
		}
	}
	return result;
}

static void appendUnusedLiteralParameterNotes(ParseContext &context, PatternReference *reference, Diagnostic &diagnostic) {
	static constexpr size_t kAcceptedLiteralDiagnosticMatchStepBudget = 20000;
	MatchOptions options;
	options.acceptLiterals = true;
	options.maxSteps = kAcceptedLiteralDiagnosticMatchStepBudget;
	PatternMatch *acceptedLiteralMatch = context.match(reference, options);
	if (!acceptedLiteralMatch || !acceptedLiteralMatch->matchedEndNode) {
		delete acceptedLiteralMatch;
		return;
	}

	for (PatternDefinition *definition : acceptedLiteralMatch->matchingDefinitions) {
		std::vector<AcceptedLiteralDiagnosticInfo> infos =
			collectAcceptedLiteralDiagnosticInfo(*acceptedLiteralMatch, definition);
		if (infos.empty())
			continue;
		for (const AcceptedLiteralDiagnosticInfo &info : infos) {
			diagnostic.relatedInfo.push_back(configuredRelatedInfo(
				context, reference->range(), "unresolved pattern", "related unused parameter candidate", info.range,
				{{"parameter", info.name}}
			));
			diagnostic.quickFixes.push_back(configuredDiagnosticFix(
				context, reference->range(), "unresolved pattern", "quick fix unused parameter candidate", info.range,
				"{" + info.name + "}", {{"parameter", info.name}}
			));
		}
		break;
	}

	delete acceptedLiteralMatch;
}

struct AlternativePatternSuggestion {
	PatternDefinition *definition = nullptr;
	std::string spelling;
	bool isMultiWord = false;
};

static bool isSingleWordPatternSpelling(const std::string &spelling) {
	std::vector<PatternElement> elements = getPatternElements(spelling);
	int wordCount = 0;
	for (const PatternElement &element : elements) {
		if (element.type == PatternElement::Type::VariableLike || element.type == PatternElement::Type::Variable)
			wordCount++;
	}
	return wordCount <= 1;
}

static bool findEnclosingParameterCandidate(PatternReference *reference, const std::string &token, Range *outRange = nullptr) {
	for (Section *sec = reference->range().section(); sec; sec = sec->parent) {
		std::vector<Range> candidateRanges = sec->patternParameterCandidateRanges(token);
		if (!candidateRanges.empty()) {
			if (outRange)
				*outRange = candidateRanges.front();
			return true;
		}
	}
	return false;
}

static std::vector<Range> collectEnclosingParameterCandidateRanges(PatternReference *reference, const std::string &token) {
	std::vector<Range> ranges;
	for (Section *sec = reference->range().section(); sec; sec = sec->parent) {
		std::vector<Range> sectionRanges = sec->patternParameterCandidateRanges(token);
		ranges.insert(ranges.end(), sectionRanges.begin(), sectionRanges.end());
	}
	return ranges;
}

static std::vector<PatternDefinition *> collectAlternativeSearchOrder(PatternMatch *match) {
	if (!match || match->matchingDefinitions.empty())
		return {};

	PatternDefinition *matchedDefinition = match->matchingDefinitions.front();
	std::vector<Section *> orderedSections;
	if (matchedDefinition && matchedDefinition->section)
		orderedSections.push_back(matchedDefinition->section);
	for (PatternDefinition *definition : match->matchingDefinitions) {
		if (!definition || !definition->section)
			continue;
		if (std::find(orderedSections.begin(), orderedSections.end(), definition->section) == orderedSections.end())
			orderedSections.push_back(definition->section);
	}

	std::vector<PatternDefinition *> orderedDefinitions;
	if (matchedDefinition)
		orderedDefinitions.push_back(matchedDefinition);
	for (Section *section : orderedSections) {
		std::vector<PatternDefinition *> sectionDefinitions = section->patternDefinitions;
		std::sort(sectionDefinitions.begin(), sectionDefinitions.end(), patternDefinitionComesBefore);
		for (PatternDefinition *definition : sectionDefinitions) {
			if (!definition)
				continue;
			if (std::find(orderedDefinitions.begin(), orderedDefinitions.end(), definition) == orderedDefinitions.end())
				orderedDefinitions.push_back(definition);
		}
	}

	return orderedDefinitions;
}

static AlternativePatternSuggestion
findAlternativePatternSuggestion(PatternReference *reference, PatternMatch *match, const std::string &originalToken) {
	for (PatternDefinition *definition : collectAlternativeSearchOrder(match)) {
		for (const std::string &candidateSpelling : canonicalPatternSpellings(definition->patternElements)) {
			if (candidateSpelling.empty() || candidateSpelling == originalToken)
				continue;

			bool isMultiWord = !isSingleWordPatternSpelling(candidateSpelling);
			if (isMultiWord)
				return {definition, candidateSpelling, true};

			if (!findEnclosingParameterCandidate(reference, candidateSpelling))
				return {definition, candidateSpelling, false};
		}
	}
	return {};
}
} // namespace

#include "patternPrecedence.inl"
#include "patternResolutionExpansion.inl"
#define TRACE_RESOLUTION(...)                                                                                                  \
	do {                                                                                                                       \
		if (resolutionTraceEnabled())                                                                                          \
			std::cerr << "[res] " << (__VA_ARGS__) << '\n';                                                                    \
	} while (false)
#include "patternResolutionBodyDemand.inl"
#include "patternResolutionMatching.inl"
#undef TRACE_RESOLUTION
