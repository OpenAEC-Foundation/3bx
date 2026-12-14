#include "matchProgress.h"
#include "compiler.h"
#include "dataSections.h"
#include "numericLiteral.h"
#include "parseContext.h"
#include "patternDefinition.h"
#include "patternFamily.h"
#include "patternReference.h"
#include "syntaxConfig.h"
#include <algorithm>
#include <cctype>
#include <iterator>
#include <limits>
#include <unordered_set>

namespace {
static void combineMatchStateHash(size_t &seed, size_t value) {
	seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
}

static size_t firstDefinitionStartPos(const PatternTreeNode *node) {
	if (!node)
		return std::numeric_limits<size_t>::max();
	size_t firstStartPos = std::numeric_limits<size_t>::max();
	for (const auto &[ignoredDefinition, occurrences] : node->definitionOccurrences) {
		for (const PatternDefinitionOccurrence &occurrence : occurrences)
			firstStartPos = std::min(firstStartPos, occurrence.startPos);
	}
	return firstStartPos;
}

static std::string consumedSourcePrefix(const PatternReference *reference, size_t elementIndex, size_t charIndex) {
	if (!reference)
		return {};
	const std::vector<PatternElement> &elements = reference->patternElements;
	size_t boundedElementIndex = std::min(elementIndex, elements.size());
	std::string result;
	for (size_t i = 0; i < boundedElementIndex; i++)
		result += elements[i].text;
	if (boundedElementIndex < elements.size() && charIndex > 0) {
		const std::string &currentText = elements[boundedElementIndex].text;
		size_t prefixLength = std::min(charIndex, currentText.size());
		result += currentText.substr(0, prefixLength);
	}
	return result;
}

struct RemainingPatternElement {
	bool exists = false;
	PatternElement::Type type = PatternElement::Type::Count;
	std::string_view text;
};

struct ExplicitVariableCandidate {
	std::string name;
	size_t elementCount{};
	size_t patternLength{};
	size_t sourceArgumentCount{};
};

static bool
explicitVariableDeclarationPrecedes(const Range &declaration, const PatternReference &reference, size_t sourceElementIndex) {
	requireCompilerInvariant(
		declaration.line && reference.range().line && sourceElementIndex < reference.patternElements.size(),
		"explicit variable visibility check has no source position"
	);
	int useStart = reference.range().start() + static_cast<int>(reference.patternElements[sourceElementIndex].startPos);
	return std::pair(declaration.line->mergedLineIndex, declaration.start()) <
		   std::pair(reference.range().line->mergedLineIndex, useStart);
}

static bool namesVisibleSingleWordFunction(const MatchProgress &progress, std::string_view name);

static std::vector<ExplicitVariableCandidate> explicitNamedVariableCandidates(const MatchProgress &progress) {
	std::vector<ExplicitVariableCandidate> result;
	if (!progress.patternReference || progress.sourceCharIndex != 0 || !progress.patternReference->range().line)
		return result;
	const std::vector<PatternElement> &sourceElements = progress.patternReference->patternElements;
	std::unordered_set<std::string> shadowedNames;
	Section *candidateScope = progress.patternReference->matchingScope ? progress.patternReference->matchingScope
																	   : progress.patternReference->range().section();
	for (Section *section = candidateScope; section; section = section->parent) {
		for (const auto &[name, declaration] : section->explicitVariableDeclarations) {
			if (!section->dataVariableDeclarations.contains(name) &&
				!explicitVariableDeclarationPrecedes(declaration, *progress.patternReference, progress.sourceElementIndex))
				continue;
			if (!shadowedNames.insert(name).second)
				continue;
			if (name.find(' ') == std::string::npos && !section->dataVariableDeclarations.contains(name) &&
				namesVisibleSingleWordFunction(progress, name))
				continue;
			std::vector<PatternElement> nameElements = getPatternElements(name);
			if (nameElements.empty() || progress.sourceElementIndex + nameElements.size() > sourceElements.size())
				continue;
			bool matches = true;
			size_t sourceArgumentIndex = progress.sourceArgumentIndex;
			size_t sourceArgumentCount = 0;
			size_t patternLength = 0;
			for (size_t index = 0; index < nameElements.size(); index++) {
				const PatternElement &source = sourceElements[progress.sourceElementIndex + index];
				const PatternElement &expected = nameElements[index];
				bool exact = source.type == expected.type && source.text == expected.text;
				bool numericWord = false;
				if (source.type == PatternElement::Type::Variable) {
					std::optional<std::string> numericSpelling =
						numericPatternArgumentSpelling(progress.patternReference, sourceArgumentIndex++);
					sourceArgumentCount++;
					numericWord = expected.type == PatternElement::Type::VariableLike && numericSpelling &&
								  *numericSpelling == expected.text;
				}
				if (!exact && !numericWord) {
					matches = false;
					break;
				}
				patternLength += source.text.size();
			}
			if (matches)
				result.push_back({name, nameElements.size(), patternLength, sourceArgumentCount});
		}
	}
	std::sort(result.begin(), result.end(), [](const auto &left, const auto &right) {
		if (left.elementCount != right.elementCount)
			return left.elementCount < right.elementCount;
		return left.name < right.name;
	});
	return result;
}

static RemainingPatternElement
remainingPatternElement(const PatternReference *reference, size_t elementIndex, size_t charIndex) {
	if (!reference || elementIndex >= reference->patternElements.size())
		return {};
	const PatternElement &element = reference->patternElements[elementIndex];
	std::string_view text = element.text;
	if (charIndex > 0 && charIndex < text.size())
		text.remove_prefix(charIndex);
	return {true, element.type, text};
}

// A declaration can consume the letter run before an adjacent decimal capture.
static size_t compactLiteralPrefix(std::string_view text) {
	size_t length = 0;
	while (length < text.size() && std::isalpha(static_cast<unsigned char>(text[length])))
		++length;
	if (length != 0 && length < text.size() && std::isdigit(static_cast<unsigned char>(text[length])))
		return length;
	return 0;
}

// A literal continuation belongs to the enclosing pattern. Prefer reaching it
// over extending a captured variable into an inner operator expression. Visible
// single-word functions still resolve as functions before variable capture.
static bool hasLiteralContinuation(const MatchProgress &progress) {
	PatternTreeNode *node = progress.currentNode;
	size_t elementIndex = progress.sourceElementIndex;
	size_t charIndex = progress.sourceCharIndex;
	// Spaces separate arguments and words in every pattern; they do not
	// establish a literal continuation. Look through them to the actual word
	// or operator before preferring a variable over a nested expression.
	while (elementIndex < progress.patternReference->patternElements.size()) {
		RemainingPatternElement next = remainingPatternElement(progress.patternReference, elementIndex, charIndex);
		if (!next.exists || next.type == PatternElement::Type::Variable)
			return false;
		auto literal = node->literalChildren.find(next.text);
		if (literal != node->literalChildren.end()) {
			if (std::ranges::any_of(next.text, [](unsigned char character) {
				return !std::isspace(character);
			}))
				return true;
			node = literal->second;
			elementIndex++;
			charIndex = 0;
			continue;
		}
		if (next.type == PatternElement::Type::Other) {
			for (size_t length = 1; length < next.text.size(); length++) {
				std::string_view prefix = next.text.substr(0, length);
				if (node->literalChildren.contains(prefix) && std::ranges::any_of(prefix, [](unsigned char character) {
					return !std::isspace(character);
				}))
					return true;
			}
		}
		return false;
	}
	return false;
}

static bool namesVisibleSingleWordFunction(const MatchProgress &progress, std::string_view name) {
	PatternTreeNode *functions = progress.context->patternTrees[static_cast<int>(SectionType::Function)];
	auto literal = functions->literalChildren.find(name);
	if (literal == functions->literalChildren.end())
		return false;
	MatchProgress named = progress;
	named.currentNode = literal->second;
	named.match = {};
	named.pack = {};
	return !named.visibleDefinitions().empty();
}

static bool capturesSectionDeclaration(const PatternTreeNode &node) {
	for (const auto &[definition, occurrences] : node.definitionOccurrences) {
		const DataSectionDefinition *data = definition->section->dataSection.get();
		if (!data || data->declarationParameter.empty())
			continue;
		for (const auto &occurrence : occurrences) {
			if (matchedPatternParameterElement(definition, data->declarationParameter, occurrence.startPos))
				return true;
		}
	}
	return false;
}

template <typename T>
static std::vector<T> materializeSequence(const MatchSequence<T> &sequence, const std::vector<MatchSequenceNode<T>> &storage) {
	std::vector<T> result;
	result.reserve(sequence.size());
	for (size_t nodeIndex = sequence.last; nodeIndex != noMatchSequenceNode; nodeIndex = storage[nodeIndex].previous) {
		requireCompilerInvariant(nodeIndex < storage.size(), "matcher sequence contains an invalid node index");
		result.push_back(storage[nodeIndex].value);
	}
	std::reverse(result.begin(), result.end());
	return result;
}

static std::vector<PatternMatch> materializeSubMatches(
	const MatchSequence<const PatternMatch *> &sequence, const std::vector<MatchSequenceNode<const PatternMatch *>> &storage
) {
	std::vector<PatternMatch> result;
	result.reserve(sequence.size());
	for (size_t nodeIndex = sequence.last; nodeIndex != noMatchSequenceNode; nodeIndex = storage[nodeIndex].previous) {
		requireCompilerInvariant(nodeIndex < storage.size(), "matcher submatch sequence contains an invalid node index");
		const PatternMatch *match = storage[nodeIndex].value;
		requireCompilerInvariant(match != nullptr, "matcher submatch sequence contains a null match");
		result.push_back(*match);
	}
	std::reverse(result.begin(), result.end());
	return result;
}

template <typename T>
static void appendSequence(std::vector<MatchSequenceNode<T>> &storage, MatchSequence<T> &sequence, T value) {
	storage.push_back({std::move(value), sequence.last});
	sequence.last = storage.size() - 1;
	sequence.count++;
}

} // namespace

#include "matchArgumentPacks.inl"

void collectMatchDependencies(const MatchControlState &state, MatchDependencies &dependencies) {
	dependencies.push_back({MatchDependency::Kind::Endpoint, state.currentNode, state.currentNode->endpointRevision, {}});
	if (!state.rootNode->argumentPackChild)
		dependencies.push_back({MatchDependency::Kind::ArgumentPackChild, state.rootNode, 0, {}});
	if (!state.rootNode->argumentChild)
		dependencies.push_back({MatchDependency::Kind::ArgumentChild, state.rootNode, 0, {}});

	RemainingPatternElement element =
		remainingPatternElement(state.patternReference, state.sourceElementIndex, state.sourceCharIndex);
	if (!element.exists)
		return;

	if (!state.currentNode->argumentPackChild)
		dependencies.push_back({MatchDependency::Kind::ArgumentPackChild, state.currentNode, 0, {}});
	if (!state.currentNode->argumentChild)
		dependencies.push_back({MatchDependency::Kind::ArgumentChild, state.currentNode, 0, {}});
	if (element.type == PatternElement::Type::Variable) {
		if (std::optional<std::string> numericSpelling =
				numericPatternArgumentSpelling(state.patternReference, state.sourceArgumentIndex);
			numericSpelling && !state.currentNode->literalChildren.contains(*numericSpelling))
			dependencies.push_back({MatchDependency::Kind::LiteralChild, state.currentNode, 0, *numericSpelling});
		return;
	}

	auto fullLiteral = state.currentNode->literalChildren.find(element.text);
	if (fullLiteral == state.currentNode->literalChildren.end())
		dependencies.push_back({MatchDependency::Kind::LiteralChild, state.currentNode, 0, std::string(element.text)});
	if (element.type == PatternElement::Type::VariableLike) {
		std::string_view prefix = element.text.substr(0, compactLiteralPrefix(element.text));
		if (!prefix.empty() && !state.currentNode->literalChildren.contains(prefix))
			dependencies.push_back({MatchDependency::Kind::LiteralChild, state.currentNode, 0, std::string(prefix)});
	}
	if (element.type != PatternElement::Type::Other || element.text.size() <= 1 ||
		fullLiteral != state.currentNode->literalChildren.end())
		return;

	for (size_t prefixLength = 1; prefixLength < element.text.size(); prefixLength++) {
		std::string_view prefix = element.text.substr(0, prefixLength);
		if (!state.currentNode->literalChildren.contains(prefix))
			dependencies.push_back({MatchDependency::Kind::LiteralChild, state.currentNode, 0, std::string(prefix)});
	}
}

void normalizeMatchDependencies(MatchDependencies &dependencies) {
	auto comesBefore = [](const MatchDependency &left, const MatchDependency &right) {
		if (left.node != right.node)
			return std::less<const PatternTreeNode *>{}(left.node, right.node);
		if (left.kind != right.kind)
			return left.kind < right.kind;
		if (left.literal != right.literal)
			return left.literal < right.literal;
		return left.endpointRevision < right.endpointRevision;
	};
	std::sort(dependencies.begin(), dependencies.end(), comesBefore);
	dependencies.erase(
		std::unique(
			dependencies.begin(), dependencies.end(),
			[](const MatchDependency &left, const MatchDependency &right) {
		return left.node == right.node && left.kind == right.kind && left.literal == right.literal &&
			   left.endpointRevision == right.endpointRevision;
	}
		),
		dependencies.end()
	);
}

size_t MatchControlStateHash::operator()(const MatchControlState &state) const {
	size_t hash = 0;
	combineMatchStateHash(hash, std::hash<const PatternTreeNode *>{}(state.rootNode));
	combineMatchStateHash(hash, std::hash<const PatternTreeNode *>{}(state.currentNode));
	combineMatchStateHash(hash, std::hash<const PatternReference *>{}(state.patternReference));
	combineMatchStateHash(hash, static_cast<size_t>(state.type));
	combineMatchStateHash(hash, state.acceptLiterals);
	combineMatchStateHash(hash, state.hasParents);
	combineMatchStateHash(hash, state.sourceElementIndex);
	combineMatchStateHash(hash, state.sourceCharIndex);
	combineMatchStateHash(hash, state.sourceArgumentIndex);
	combineMatchStateHash(hash, state.patternStartPos);
	combineMatchStateHash(hash, state.patternPos);
	combineMatchStateHash(hash, state.matchedArgumentIndex);
	combineMatchStateHash(hash, std::hash<PatternTreeNode *>{}(state.pack.captureNode));
	combineMatchStateHash(hash, state.pack.argumentIndex);
	combineMatchStateHash(hash, state.pack.count);
	combineMatchStateHash(hash, state.pack.minimumCount);
	combineMatchStateHash(hash, state.pack.expectsItem);
	combineMatchStateHash(hash, state.pack.finalSeparator);
	combineMatchStateHash(hash, state.pack.singleOnly);
	for (const auto &operand : state.operandFamilies) {
		combineMatchStateHash(hash, std::hash<const PatternFamily *>{}(operand.family));
		combineMatchStateHash(hash, operand.start);
		combineMatchStateHash(hash, operand.end);
		combineMatchStateHash(hash, operand.startsWithArgument);
		combineMatchStateHash(hash, operand.endsWithArgument);
	}
	return hash;
}

size_t MatchContinuationStateHash::operator()(const MatchContinuationState &state) const {
	size_t hash = MatchControlStateHash{}(state.control);
	combineMatchStateHash(hash, std::hash<const MatchParentAlternatives *>{}(state.parents));
	return hash;
}

size_t CompletedMatchStateHash::operator()(const CompletedMatchState &state) const {
	size_t hash = 0;
	combineMatchStateHash(hash, std::hash<const PatternTreeNode *>{}(state.currentNode));
	combineMatchStateHash(hash, state.sourceElementIndex);
	combineMatchStateHash(hash, state.sourceCharIndex);
	combineMatchStateHash(hash, state.sourceArgumentIndex);
	combineMatchStateHash(hash, state.patternStartPos);
	combineMatchStateHash(hash, state.patternPos);
	return hash;
}

CompletedMatchState CompletedMatchProgress::state() const {
	return {currentNode, sourceElementIndex, sourceCharIndex, sourceArgumentIndex, patternStartPos, patternPos};
}

bool MatchParentAlternatives::addParent(const MatchProgress *parent) {
	if (redirect)
		return canonical()->addParent(parent);
	if (!parent || !valueStates.insert(parent->continuationState()).second)
		return false;
	values.push_back(parent);
	return true;
}

bool MatchParentAlternatives::addCompletion(CompletedMatchProgress completion) {
	if (redirect)
		return canonical()->addCompletion(std::move(completion));
	if (!completedSubmatchStates.insert(completion.state()).second)
		return false;
	completedSubmatches.push_back(std::move(completion));
	return true;
}

MatchParentAlternatives *MatchParentAlternatives::canonical() {
	MatchParentAlternatives *root = this;
	while (root->redirect)
		root = root->redirect;
	for (MatchParentAlternatives *node = this; node->redirect;) {
		MatchParentAlternatives *next = node->redirect;
		node->redirect = root;
		node = next;
	}
	return root;
}

MatchProgress::MatchProgress(ParseContext *context, PatternReference *patternReference)
	: MatchProgress(context, patternReference, {}) {}

MatchProgress::MatchProgress(ParseContext *context, PatternReference *patternReference, MatchOptions options)
	: context(context), patternReference(patternReference), type(patternReference->patternType) {
	this->options = options;
	rootNode = context->patternTrees[(int)patternReference->patternType];
	currentNode = rootNode;
}

bool MatchProgress::isComplete(const std::vector<PatternDefinition *> &visibleDefinitions) const {
	return !parents && sourceElementIndex == patternReference->patternElements.size() && !visibleDefinitions.empty();
}

void MatchProgress::publishCompletion(MatchStorage &storage, std::vector<MatchProgress> &queue) const {
	requireCompilerInvariant(completionToPublish && parents, "submatch publication has no completion or parents");
	MatchParentAlternatives *group = parents->canonical();
	CompletedMatchProgress completion{currentNode,		   completionToPublish, sourceElementIndex, sourceCharIndex,
									  sourceArgumentIndex, patternStartPos,		patternPos};
	if (group->addCompletion(completion))
		for (auto parent = group->values.rbegin(); parent != group->values.rend(); parent++)
			queue.push_back(resumeParent(storage, **parent, completion));
}

void MatchProgress::mergeParents(
	MatchStorage &storage, MatchParentAlternatives *known, std::vector<MatchProgress> &queue
) const {
	requireCompilerInvariant(bool(known) == bool(parents), "equivalent matcher states disagree on parent ownership");
	if (!known)
		return;
	MatchParentAlternatives *canonicalParents = known->canonical();
	MatchParentAlternatives *incomingParents = parents->canonical();
	if (canonicalParents == incomingParents)
		return;
	// Equivalent states share future continuations as well as parents and
	// completions already discovered on either path. The compiler and editor
	// consume the same canonical groups and publication ordering.
	auto previousParents = canonicalParents->values;
	auto incomingValues = std::move(incomingParents->values);
	auto incomingCompletions = std::move(incomingParents->completedSubmatches);
	incomingParents->valueStates.clear();
	incomingParents->completedSubmatchStates.clear();
	incomingParents->redirect = canonicalParents;
	std::vector<const MatchProgress *> addedParents;
	for (const MatchProgress *incomingParent : incomingValues)
		if (canonicalParents->addParent(incomingParent))
			addedParents.push_back(incomingParent);
	std::vector<CompletedMatchProgress> addedCompletions;
	for (const auto &completion : incomingCompletions)
		if (canonicalParents->addCompletion(completion))
			addedCompletions.push_back(completion);
	for (auto parent = previousParents.rbegin(); parent != previousParents.rend(); parent++)
		for (auto completion = addedCompletions.rbegin(); completion != addedCompletions.rend(); completion++)
			queue.push_back(resumeParent(storage, **parent, *completion));
	for (auto parent = addedParents.rbegin(); parent != addedParents.rend(); parent++)
		for (auto completion = canonicalParents->completedSubmatches.rbegin();
			 completion != canonicalParents->completedSubmatches.rend(); completion++)
			queue.push_back(resumeParent(storage, **parent, *completion));
}

std::vector<PatternDefinition *> MatchProgress::visibleDefinitions() const {
	std::vector<PatternDefinition *> result;
	if (!currentNode || !packCanEnd(pack))
		return result;
	const lsp::SourceFile *sourceFile =
		patternReference && patternReference->range().line ? patternReference->range().line->sourceFile : nullptr;
	requireCompilerInvariant(sourceFile != nullptr, "pattern matching requires a source file");
	for (PatternDefinition *definition : currentNode->matchingDefinitions) {
		requireCompilerInvariant(definition != nullptr, "pattern tree endpoint contains a null definition");
		if (context->compilationStage >= ParseContext::CompilationStage::ResolvedPatternPrecedence) {
			requireCompilerInvariant(definition->family != nullptr, "precedence matching requires a syntax family");
			if (std::ranges::any_of(match.operandFamilies, [&](const MatchedOperandPrecedence &operand) {
				return definition->family->precedenceSuccessors.contains(operand.family) &&
					   (operand.start == patternStartPos || operand.startsWithArgument) &&
					   (operand.end == patternPos || operand.endsWithArgument);
			}))
				continue;
		}
		if (isPatternDefinitionVisibleFromSource(*definition, *sourceFile) &&
			dataSectionFieldVisible(definition->section, *patternReference))

			result.push_back(definition);
	}
	return result;
}

MatchControlState MatchProgress::controlState() const {
	return {
		rootNode,
		currentNode,
		patternReference,
		type,
		options.acceptLiterals,
		parents != nullptr,
		sourceElementIndex,
		sourceCharIndex,
		sourceArgumentIndex,
		patternStartPos,
		patternPos,
		matchedArgumentIndex,
		match.operandFamilies,
		pack,
	};
}

MatchContinuationState MatchProgress::continuationState() const { return {controlState(), parents}; }

MatchStep MatchProgress::step(MatchStorage &storage, const std::vector<PatternDefinition *> &visibleDefinitions) {
	MatchStep result;
	auto &nextMatches = result.nextMatches;
	if (pack.captureNode && !pack.expectsItem) {
		for (bool final : {false, true})
			if (auto continuation = packContinuation(*this, final))
				nextMatches.push_back(std::move(*continuation));
		if (!packCanEnd(pack))
			return result;
	}
	if (!pack.expectsItem && currentNode->argumentPackChild) {
		// Single-item packs are a fallback when an ordinary capture also matches.
		MatchProgress single = *this;
		single.pack = {
			.captureNode = currentNode->argumentPackChild,
			.argumentIndex = matchedArgumentIndex,
			.expectsItem = true,
			.singleOnly = true
		};
		nextMatches.insert(nextMatches.begin(), std::move(single));
	}

	llvm::SmallVector<MatchProgress, 2> explicitOperands;
	RemainingPatternElement element = remainingPatternElement(patternReference, sourceElementIndex, sourceCharIndex);
	bool hasSourceElement = element.exists;
	PatternElement::Type elementType = element.type;
	std::string_view elementText = element.text;
	auto fullLiteralMatch = !pack.expectsItem && hasSourceElement && elementType != PatternElement::Type::Variable
								? currentNode->literalChildren.find(elementText)
								: currentNode->literalChildren.end();

	// Lowest priority first. ParseContext::match() explores queue.back(), so later pushes run earlier.
	if (!pack.expectsItem && elementType == PatternElement::Type::VariableLike) {
		size_t length = compactLiteralPrefix(elementText);
		if (length != 0) {
			auto prefix = currentNode->literalChildren.find(elementText.substr(0, length));
			if (prefix != currentNode->literalChildren.end()) {
				MatchProgress split = *this;
				split.currentNode = prefix->second;
				storage.append(split.match.nodesPassed, split.currentNode);
				split.sourceCharIndex += length;
				split.patternPos += length;
				nextMatches.push_back(std::move(split));
			}
		}
	}
	if (!pack.expectsItem && hasSourceElement && elementType == PatternElement::Type::Other && elementText.size() > 1) {
		if (fullLiteralMatch == currentNode->literalChildren.end()) {
			for (size_t prefixLength = 1; prefixLength < elementText.size(); prefixLength++) {
				std::string_view prefix = elementText.substr(0, prefixLength);
				auto prefixMatch = currentNode->literalChildren.find(prefix);
				if (prefixMatch == currentNode->literalChildren.end())
					continue;
				MatchProgress splitStep = *this;
				splitStep.currentNode = prefixMatch->second;
				storage.append(splitStep.match.nodesPassed, splitStep.currentNode);
				splitStep.sourceCharIndex += prefixLength;
				splitStep.patternPos += prefixLength;
				nextMatches.push_back(std::move(splitStep));
			}
		}
	}

	if (!pack.expectsItem && hasSourceElement && options.acceptLiterals && elementType == PatternElement::Type::Variable) {
		struct LiteralFallbackCandidate {
			PatternTreeNode *node{};
			size_t firstStartPos{std::numeric_limits<size_t>::max()};
		};
		std::vector<LiteralFallbackCandidate> literalFallbackChildren;
		literalFallbackChildren.reserve(currentNode->literalChildren.size());
		for (const auto &[ignoredText, child] : currentNode->literalChildren) {
			if (!child || child->type != PatternElement::Type::VariableLike)
				continue;
			literalFallbackChildren.push_back({child, firstDefinitionStartPos(child)});
		}
		std::sort(
			literalFallbackChildren.begin(), literalFallbackChildren.end(),
			[](const LiteralFallbackCandidate &left, const LiteralFallbackCandidate &right) {
			if (left.firstStartPos != right.firstStartPos)
				return left.firstStartPos < right.firstStartPos;
			return left.node->text < right.node->text;
		}
		);
		for (const LiteralFallbackCandidate &candidate : literalFallbackChildren) {
			PatternTreeNode *child = candidate.node;
			MatchProgress acceptedLiteralStep = *this;
			acceptedLiteralStep.currentNode = child;
			storage.append(acceptedLiteralStep.match.nodesPassed, child);
			storage.append(acceptedLiteralStep.match.acceptedLiterals, AcceptedLiteralMatch{child});
			acceptedLiteralStep.sourceElementIndex++;
			if (!patternReference->expression || sourceArgumentIndex >= patternReference->expression.argumentCount())
				continue;
			storage.append(
				acceptedLiteralStep.match.orderedArguments,
				{acceptedLiteralStep.matchedArgumentIndex, MatchedArgument::Kind::Expression,
				 patternReference->expression.argument(sourceArgumentIndex), 0}
			);
			acceptedLiteralStep.sourceArgumentIndex++;
			acceptedLiteralStep.matchedArgumentIndex++;
			acceptedLiteralStep.patternPos += elementText.size();
			nextMatches.push_back(std::move(acceptedLiteralStep));
		}
	}

	if (!visibleDefinitions.empty() && canBeSubmatch()) {
		CompletedMatchProgress completed = completedSubmatch(storage, visibleDefinitions);

		// Try extending as left operand of a new expression first (lower LIFO priority).
		// f.e: 'the result' in 'the result = 10', or '$ + $' in 'set $ to $ + $ dollars'
		if (canStartSubmatch()) {
			auto extend = [&](PatternTreeNode *slot, PackMatchState pack) {
				if (!slot)
					return;
				MatchProgress clone = *this;
				clone.currentNode = slot;
				clone.match = {};
				clone.pack = std::move(pack);
				storage.append(clone.match.nodesPassed, slot);
				clone.matchedArgumentIndex = 0;
				clone.type = SectionType::Function;
				nextMatches.push_back(resumeParent(storage, clone, completed));
			};
			extend(
				rootNode->argumentPackChild,
				{.captureNode = rootNode->argumentPackChild, .expectsItem = true, .singleOnly = true}
			);
			extend(rootNode->argumentChild, {});
			extend(
				rootNode->argumentPackChild,
				{.captureNode = rootNode->argumentPackChild, .minimumCount = 2, .expectsItem = true}
			);
		}
		// Publish in traversal order, after higher-priority literal continuations.
		// Publishing here immediately would let a newly joined parent replay a
		// shorter match before the enclosing pattern's continuation was explored.
		if (parents) {
			MatchProgress publication = *this;
			publication.completionToPublish = completed.match;
			nextMatches.push_back(std::move(publication));
		}
	}

	if (hasSourceElement) {
		llvm::SmallVector<MatchProgress, 2> literalContinuations;
		// less priority: arguments
		PatternTreeNode *captureNode = pack.expectsItem ? pack.captureNode : currentNode->argumentChild;
		if (captureNode) {

			auto pushArgumentCapture = [&]() -> void {
				if (elementType != PatternElement::Type::Variable && elementType != PatternElement::Type::VariableLike)
					return;
				if (elementType == PatternElement::Type::VariableLike && namesVisibleSingleWordFunction(*this, elementText))
					return;
				MatchProgress substituteStep = *this;
				substituteStep.currentNode = captureNode;
				if (!pack.expectsItem || pack.count == 0)
					storage.append(substituteStep.match.nodesPassed, captureNode);
				if (!pack.expectsItem)
					substituteStep.pack = {};
				substituteStep.sourceElementIndex++;
				if (elementType == PatternElement::Type::VariableLike) {
					size_t lineStart = patternReference->pattern.getLinePos(patternPos);
					size_t lineEnd = patternReference->pattern.getLinePos(patternPos + elementText.size());
					size_t variableIndex = substituteStep.match.discoveredVariables.size();
					storage.append(
						substituteStep.match.discoveredVariables, VariableMatch{std::string(elementText), lineStart, lineEnd}
					);
					substituteStep.appendArgument(
						storage, {substituteStep.matchedArgumentIndex, MatchedArgument::Kind::Variable, nullptr, variableIndex}
					);
				} else {
					substituteStep.appendArgument(
						storage, {substituteStep.matchedArgumentIndex, MatchedArgument::Kind::Expression,
								  patternReference->expression.argument(sourceArgumentIndex), 0}
					);
					substituteStep.sourceArgumentIndex++;
				}
				substituteStep.patternPos += elementText.size();
				if (hasLiteralContinuation(substituteStep) || packContinuation(substituteStep, false) ||
					packContinuation(substituteStep, true))
					literalContinuations.push_back(std::move(substituteStep));
				else
					nextMatches.push_back(std::move(substituteStep));
			};

			auto pushExplicitNamedCaptures = [&]() {
				for (const ExplicitVariableCandidate &candidate : explicitNamedVariableCandidates(*this)) {
					MatchProgress substituteStep = *this;
					substituteStep.currentNode = captureNode;
					if (!pack.expectsItem || pack.count == 0)
						storage.append(substituteStep.match.nodesPassed, captureNode);
					if (!pack.expectsItem)
						substituteStep.pack = {};
					substituteStep.sourceElementIndex += candidate.elementCount;
					substituteStep.sourceArgumentIndex += candidate.sourceArgumentCount;
					size_t lineStart = patternReference->pattern.getLinePos(patternPos);
					size_t lineEnd = patternReference->pattern.getLinePos(patternPos + candidate.patternLength);
					size_t variableIndex = substituteStep.match.discoveredVariables.size();
					storage.append(substituteStep.match.discoveredVariables, VariableMatch{candidate.name, lineStart, lineEnd});
					substituteStep.appendArgument(
						storage, {substituteStep.matchedArgumentIndex, MatchedArgument::Kind::Variable, nullptr, variableIndex}
					);
					substituteStep.patternPos += candidate.patternLength;
					if (type == SectionType::Function && currentNode == rootNode)
						explicitOperands.push_back(std::move(substituteStep));
					else
						nextMatches.push_back(std::move(substituteStep));
				}
			};

			auto pushSubmatch = [&]() {
				if (!canStartSubmatch())
					return;
				MatchProgress subMatch = *this;
				subMatch.currentNode = context->patternTrees[(int)SectionType::Function];
				subMatch.rootNode = subMatch.currentNode;
				subMatch.type = SectionType::Function;
				subMatch.patternStartPos = patternPos;
				subMatch.match = {};
				subMatch.pack = {};

				MatchProgress parentStep = *this;
				parentStep.currentNode = captureNode;
				if (!pack.expectsItem || pack.count == 0)
					storage.append(parentStep.match.nodesPassed, captureNode);
				if (!pack.expectsItem)
					parentStep.pack = {};
				subMatch.parents = storage.createParentAlternatives();
				subMatch.parents->addParent(storage.storeParent(std::move(parentStep)));
				nextMatches.push_back(std::move(subMatch));
			};

			if (elementType == PatternElement::Type::VariableLike) {
				size_t digits = 0;
				while (digits < elementText.size() && std::isdigit(static_cast<unsigned char>(elementText[digits])))
					++digits;
				if (digits != 0 && (sourceCharIndex != 0 || digits < elementText.size()) &&
					parseNumericLiteral(elementText.substr(0, digits))) {
					MatchProgress next = *this;
					next.currentNode = captureNode;
					if (!pack.expectsItem || pack.count == 0)
						storage.append(next.match.nodesPassed, captureNode);
					const size_t offset = patternReference->pattern.getLinePos(patternPos);
					next.appendArgument(storage, {matchedArgumentIndex, MatchedArgument::Kind::CompactInteger, {}, offset});
					next.patternPos += digits;
					next.sourceCharIndex += digits;
					if (digits == elementText.size()) {
						next.sourceElementIndex++;
						next.sourceCharIndex = 0;
					}
					nextMatches.push_back(std::move(next));
				}
			}
			if (sourceCharIndex == 0 || elementType != PatternElement::Type::VariableLike) {
				pushArgumentCapture();
				pushSubmatch();
			}
			// An explicitly named value is an operand before it is a nested
			// call. Literal continuations retain their normal higher priority.
			pushExplicitNamedCaptures();
			// Only the section trie can contain declaration parameters. An
			// expression nested in a section header switches to the function trie.
			if (rootNode == context->patternTrees[static_cast<size_t>(SectionType::Section)] && sourceCharIndex == 0 &&
				elementType == PatternElement::Type::VariableLike && capturesSectionDeclaration(*captureNode)) {
				size_t length = 0;
				for (size_t end = sourceElementIndex; end < patternReference->patternElements.size(); end++) {
					const auto &part = patternReference->patternElements[end];
					if (part.type != PatternElement::Type::VariableLike && part.text != " ")
						break;
					length += part.text.size();
					if (part.type != PatternElement::Type::VariableLike)
						continue;
					MatchProgress next = *this;
					next.currentNode = captureNode;
					if (!pack.expectsItem || pack.count == 0)
						storage.append(next.match.nodesPassed, next.currentNode);
					if (!pack.expectsItem)
						next.pack = {};
					size_t first = patternReference->pattern.getLinePos(patternPos);
					size_t last = patternReference->pattern.getLinePos(patternPos + length);
					size_t index = next.match.discoveredVariables.size();
					std::string name(patternReference->range().subString.substr(first, last - first));
					storage.append(next.match.discoveredVariables, VariableMatch{name, first, last});
					next.appendArgument(storage, {next.matchedArgumentIndex, MatchedArgument::Kind::Variable, nullptr, index});
					next.sourceElementIndex = end + 1;
					next.patternPos += length;
					if (hasLiteralContinuation(next))
						literalContinuations.push_back(std::move(next));
					else
						nextMatches.push_back(std::move(next));
				}
			}
		}
		if (!pack.expectsItem && currentNode->argumentPackChild) {
			MatchProgress multiple = *this;
			multiple.pack = {
				.captureNode = currentNode->argumentPackChild,
				.argumentIndex = matchedArgumentIndex,
				.minimumCount = 2,
				.expectsItem = true
			};
			nextMatches.push_back(std::move(multiple));
		}
		// A declared literal continuation takes priority over an open argument pack.
		nextMatches.insert(
			nextMatches.end(), std::make_move_iterator(literalContinuations.begin()),
			std::make_move_iterator(literalContinuations.end())
		);
		// most priority: text match
		if (fullLiteralMatch != currentNode->literalChildren.end()) {
			MatchProgress elemStep = *this;
			elemStep.currentNode = fullLiteralMatch->second;
			elemStep.pack = {};
			storage.append(elemStep.match.nodesPassed, elemStep.currentNode);
			elemStep.sourceElementIndex++;
			elemStep.sourceCharIndex = 0;
			elemStep.patternPos += elementText.size();
			nextMatches.push_back(std::move(elemStep));
		}
		if (!pack.expectsItem && elementType == PatternElement::Type::Variable) {
			std::optional<std::string> numericSpelling = numericPatternArgumentSpelling(patternReference, sourceArgumentIndex);
			if (numericSpelling) {
				auto numericLiteralMatch = currentNode->literalChildren.find(*numericSpelling);
				if (numericLiteralMatch != currentNode->literalChildren.end()) {
					MatchProgress numericLiteralStep = *this;
					numericLiteralStep.currentNode = numericLiteralMatch->second;
					storage.append(numericLiteralStep.match.nodesPassed, numericLiteralStep.currentNode);
					numericLiteralStep.sourceElementIndex++;
					numericLiteralStep.sourceArgumentIndex++;
					numericLiteralStep.patternPos += elementText.size();
					nextMatches.push_back(std::move(numericLiteralStep));
				}
			}
		}
	}
	// At the start of an expression, a visible explicit name is an operand
	// before it is a prefix call. Enclosing literal continuations retain their
	// normal priority once the current pattern has consumed its prefix.
	nextMatches.insert(
		nextMatches.end(), std::make_move_iterator(explicitOperands.begin()), std::make_move_iterator(explicitOperands.end())
	);
	return result;
}

bool MatchProgress::canStartSubmatch() const {
	// prevent infinite recursion
	return type != SectionType::Function || currentNode != rootNode;
}

bool MatchProgress::canBeSubmatch() const {
	return type == SectionType::Function &&
		   (sourceCharIndex == 0 ||
			patternReference->patternElements[sourceElementIndex].type != PatternElement::Type::VariableLike);
}

CompletedMatchProgress
MatchProgress::completedSubmatch(MatchStorage &storage, const std::vector<PatternDefinition *> &visibleDefinitions) const {
	CompletedMatchProgress completed;
	completed.currentNode = currentNode;
	completed.match = storage.storeCompletedMatch(materializeMatch(storage, visibleDefinitions));
	completed.sourceElementIndex = sourceElementIndex;
	completed.sourceCharIndex = sourceCharIndex;
	completed.sourceArgumentIndex = sourceArgumentIndex;
	completed.patternStartPos = patternStartPos;
	completed.patternPos = patternPos;
	return completed;
}

MatchProgress MatchProgress::resumeParent(
	MatchStorage &storage, const MatchProgress &parentProgress, const CompletedMatchProgress &submatch
) {
	requireCompilerInvariant(submatch.match != nullptr, "cannot resume a pattern match from a null submatch");
	storage.resumedSubmatch = true;
	MatchProgress resumed = parentProgress;
	if (resumed.context->compilationStage >= ParseContext::CompilationStage::ResolvedPatternPrecedence) {
		requireCompilerInvariant(!submatch.match->matchingDefinitions.empty(), "matched operand has no definition");
		const PatternFamily *family = submatch.match->matchingDefinitions.front()->family;
		requireCompilerInvariant(family != nullptr, "matched operand has no syntax family");
		MatchedOperandPrecedence operand{
			family, submatch.patternStartPos, submatch.patternPos,
			submatch.match->nodesPassed.front()->type == PatternElement::Type::Variable,
			submatch.match->nodesPassed.back()->type == PatternElement::Type::Variable
		};
		auto &families = resumed.match.operandFamilies;
		auto position = std::lower_bound(families.begin(), families.end(), operand);
		if (position == families.end() || *position != operand)
			families.insert(position, operand);
	}
	size_t subMatchIndex = resumed.match.subMatches.size();
	storage.append(resumed.match.subMatches, submatch.match);
	resumed.appendArgument(storage, {0, MatchedArgument::Kind::SubMatch, nullptr, subMatchIndex});
	// A submatch can advance past a split source element or leave part of it for its parent.
	resumed.sourceElementIndex = submatch.sourceElementIndex;
	resumed.sourceCharIndex = submatch.sourceCharIndex;
	resumed.sourceArgumentIndex = submatch.sourceArgumentIndex;
	resumed.patternPos = submatch.patternPos;
	return resumed;
}

PatternMatch
MatchProgress::materializeMatch(const MatchStorage &storage, const std::vector<PatternDefinition *> &visibleDefinitions) const {
	PatternMatch result{};
	result.matchedEndNode = currentNode;
	result.matchingDefinitions = visibleDefinitions;
	result.lineStartPos = patternReference->pattern.getLinePos(patternStartPos);
	result.lineEndPos = patternReference->pattern.getLinePos(patternPos);
	result.nodesPassed = materializeSequence(match.nodesPassed, storage.matchedNodes);
	result.discoveredVariables = materializeSequence(match.discoveredVariables, storage.matchedVariables);
	result.acceptedLiterals = materializeSequence(match.acceptedLiterals, storage.acceptedLiterals);
	result.subMatches = materializeSubMatches(match.subMatches, storage.subMatches);
	result.orderedArguments = materializeSequence(match.orderedArguments, storage.orderedArguments);
	return result;
}

const MatchProgress *MatchProgress::firstParent() const {
	if (!parents)
		return nullptr;
	const MatchParentAlternatives *group = parents->canonical();
	requireCompilerInvariant(!group->values.empty(), "matcher has a parent group without a parent");
	return group->values.front();
}

std::string MatchProgress::toString() const {
	const std::string currentConsumed = consumedSourcePrefix(patternReference, sourceElementIndex, sourceCharIndex);
	const MatchProgress *parent = firstParent();
	if (!parent)
		return currentConsumed;

	const std::string parentRendered = parent->toString();
	const std::string parentConsumed =
		consumedSourcePrefix(parent->patternReference, parent->sourceElementIndex, parent->sourceCharIndex);
	std::string submatchConsumed = currentConsumed;
	if (currentConsumed.size() >= parentConsumed.size() &&
		currentConsumed.compare(0, parentConsumed.size(), parentConsumed) == 0)
		submatchConsumed = currentConsumed.substr(parentConsumed.size());
	return parentRendered + "(" + submatchConsumed;
}

const MatchProgress *MatchStorage::storeParent(MatchProgress progress) {
	parentProgresses.push_back(std::move(progress));
	return &parentProgresses.back();
}

MatchParentAlternatives *MatchStorage::createParentAlternatives() {
	parentAlternatives.emplace_back();
	return &parentAlternatives.back();
}

const PatternMatch *MatchStorage::storeCompletedMatch(PatternMatch match) {
	completedMatches.push_back(std::move(match));
	return &completedMatches.back();
}

void MatchStorage::append(MatchSequence<PatternTreeNode *> &sequence, PatternTreeNode *value) {
	appendSequence(matchedNodes, sequence, value);
}

void MatchStorage::append(MatchSequence<VariableMatch> &sequence, VariableMatch value) {
	appendSequence(matchedVariables, sequence, std::move(value));
}

void MatchStorage::append(MatchSequence<AcceptedLiteralMatch> &sequence, AcceptedLiteralMatch value) {
	appendSequence(acceptedLiterals, sequence, value);
}

void MatchStorage::append(MatchSequence<const PatternMatch *> &sequence, const PatternMatch *value) {
	appendSequence(subMatches, sequence, value);
}

void MatchStorage::append(MatchSequence<MatchedArgument> &sequence, MatchedArgument value) {
	appendSequence(orderedArguments, sequence, value);
}
