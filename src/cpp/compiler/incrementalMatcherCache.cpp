#include "incrementalMatcherCache.h"
#include "cachedCbor.h"
#include "compilerUtils.h"
#include "dataSections.h"
#include "lsp/sourceFile.h"
#include "parseContext.h"
#include "pattern/pattern_tree/compactSpelling.h"
#include "patternDefinition.h"
#include "patternReference.h"
#include "section.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/BLAKE3.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace {
using Json = IncrementalMatcherCache::Json;
constexpr std::string_view matcherCacheHeader = "DynLex matcher results v9\n";

// A failed lookup can inspect an orphaned trie node left by a definition that
// was removed during resolution. The next process may build the same active
// definitions without ever creating that node.
struct MissingCachedMatcherNode {};

void appendLength(std::string &output, std::uint64_t value) {
	do {
		unsigned char byte = value & 0x7f;
		value >>= 7;
		output.push_back(static_cast<char>(byte | (value ? 0x80 : 0)));
	} while (value);
}

std::uint64_t readLength(std::string_view input, size_t &position) {
	std::uint64_t value = 0;
	for (unsigned index = 0; index < 10; index++) {
		if (position == input.size())
			throw std::runtime_error("truncated incremental matcher cache length");
		unsigned char byte = input[position++];
		if (index == 9 && byte > 1)
			throw std::runtime_error("invalid incremental matcher cache length");
		value |= static_cast<std::uint64_t>(byte & 0x7f) << (index * 7);
		if (!(byte & 0x80))
			return value;
	}
	throw std::runtime_error("invalid incremental matcher cache length");
}

void appendString(std::string &output, std::string_view value) {
	appendLength(output, value.size());
	if (!value.empty())
		output.append(value.data(), value.size());
}

std::string_view readString(std::string_view input, size_t &position) {
	std::uint64_t length = readLength(input, position);
	if (length > input.size() - position)
		throw std::runtime_error("truncated incremental matcher cache string");
	std::string_view value = input.substr(position, static_cast<size_t>(length));
	position += static_cast<size_t>(length);
	return value;
}

std::string digest(std::string_view value) {
	llvm::BLAKE3 hash;
	hash.update(llvm::StringRef(value.data(), value.size()));
	return llvm::toHex(hash.final(), true);
}

class Fingerprint {
  public:
	Fingerprint() { buffer.reserve(2048); }
	void number(std::uint64_t value) {
		std::array<char, 8> bytes;
		for (size_t index = 0; index < bytes.size(); index++) {
			bytes[index] = static_cast<char>(value & 0xff);
			value >>= 8;
		}
		buffer.append(bytes.data(), bytes.size());
	}
	void boolean(bool value) { number(value); }
	void string(std::string_view value) {
		number(value.size());
		if (!value.empty())
			buffer.append(value.data(), value.size());
	}
	std::string finish() const { return digest(buffer); }

  private:
	std::string buffer;
};

void appendDefinition(Fingerprint &key, const PatternDefinition *definition) {
	requireCompilerInvariant(
		definition && definition->range.line && definition->range.line->sourceFile,
		"incremental matcher encountered a definition without a source location"
	);
	const CodeLine *line = definition->range.line;
	const Section *section = definition->section;
	key.string(line->sourceFile->canonicalPath);
	key.number(definition->range.start());
	key.number(definition->range.end());
	key.string(line->fullText);
	key.string(definition->toString());
	key.number(static_cast<int>(section->type));
	key.boolean(section->isLocal);
	key.boolean(section->isConversion);
	key.string(section->dataSection ? std::string_view(section->dataSection->declarationParameter) : std::string_view{});
	key.boolean(section->dataFieldOwner != nullptr);
	if (section->dataFieldOwner) {
		const CodeLine *opening = section->dataFieldOwner->openingLine;
		requireCompilerInvariant(opening && opening->sourceFile, "data field matcher definition has no owning source section");
		key.string(opening->sourceFile->canonicalPath);
		key.string(opening->fullText);
		key.number(static_cast<int>(section->dataFieldOwner->type));
	}
}

// Endpoint insertion order can change when declarations move between imports.
// Source order within each file remains meaningful when unrelated lines shift.
std::vector<PatternDefinition *> endpointInSourceOrder(const PatternTreeNode &node) {
	auto definitions = node.matchingDefinitions;
	std::ranges::sort(definitions, {}, [](const PatternDefinition *definition) {
		const Range &range = definition->range;
		return std::tuple{
			std::string_view(range.line->sourceFile->canonicalPath), range.line->sourceFileLineIndex, range.start(),
			range.end(), range.subString
		};
	});
	return definitions;
}

void appendSourcePosition(Fingerprint &key, const Range &range) {
	requireCompilerInvariant(range.line && range.line->sourceFile, "incremental matcher source position has no source file");
	key.string(range.line->sourceFile->canonicalPath);
	key.number(range.start());
	key.number(range.end());
}

void appendDeclarationVisibility(Fingerprint &key, const Range &declaration, const Range &reference) {
	requireCompilerInvariant(declaration.line && reference.line, "incremental matcher declaration has no source line");
	int declarationLine = declaration.line->mergedLineIndex;
	int referenceLine = reference.line->mergedLineIndex;
	key.number(declarationLine < referenceLine ? 0 : declarationLine == referenceLine ? 1 : 2);
	if (declarationLine == referenceLine)
		key.number(declaration.start());
}
} // namespace

#include "incrementalMatcherSegments.inl"

bool IncrementalMatcherCache::contains(std::string_view key) { return findPrevious(key) != previousEntries.end(); }

void IncrementalMatcherCache::retain(std::string_view key) {
	auto entry = findPrevious(key);
	requireCompilerInvariant(entry != previousEntries.end(), "retained matcher metadata is unavailable");
	recorded[std::string(key)] = entry->second;
}

#include "incrementalBodyResolutionCache.inl"
#include "incrementalClassificationData.inl"
#include "incrementalReferenceKeys.inl"

std::optional<std::string_view> IncrementalMatcherCache::resultKey(const PatternReference *reference) const {
	return reference->incrementalMatcherKey.empty() ? std::nullopt
													: std::optional<std::string_view>(reference->incrementalMatcherKey);
}

void IncrementalMatcherCache::reusePrecedenceSignature(std::string_view signature) {
	requireCompilerInvariant(context.patternPrecedenceRevision != 0, "precedence signature reuse needs resolved families");
	requireCompilerInvariant(
		cachedPrecedenceRevision != context.patternPrecedenceRevision || cachedPrecedenceDigest == signature,
		"cached precedence signature disagrees with the reusable signature"
	);
	cachedPrecedenceDigest = signature;
	cachedPrecedenceRevision = context.patternPrecedenceRevision;
}

std::string IncrementalMatcherCache::precedenceDigest() {
	requireCompilerInvariant(
		context.patternPrecedenceRevision != 0, "precedence match cache requires resolved syntax families"
	);
	if (cachedPrecedenceRevision == context.patternPrecedenceRevision)
		return cachedPrecedenceDigest;
	std::unordered_map<const PatternFamily *, size_t> familyIndices;
	familyIndices.reserve(context.patternFamilies.size());
	for (size_t index = 0; index < context.patternFamilies.size(); index++)
		familyIndices.emplace(context.patternFamilies[index].get(), index);
	std::vector<bool> participating(context.patternFamilies.size(), false);
	for (size_t index = 0; index < context.patternFamilies.size(); index++) {
		const PatternFamily &family = *context.patternFamilies[index];
		if (family.associativity != PatternAssociativity::Unspecified || !family.precedenceSuccessors.empty())
			participating[index] = true;
		for (const PatternFamily *successor : family.precedenceSuccessors)
			participating[familyIndices.at(successor)] = true;
	}
	std::vector<Fingerprint> memberFingerprints(context.patternFamilies.size());
	auto appendSections = [&](auto &&self, const Section *section) -> void {
		for (const PatternDefinition *definition : section->patternDefinitions) {
			size_t index = familyIndices.at(definition->family);
			if (participating[index])
				appendDefinition(memberFingerprints[index], definition);
		}
		for (const Section *child : section->children)
			self(self, child);
	};
	appendSections(appendSections, context.mainSection);
	std::vector<std::string> familyIds(context.patternFamilies.size());
	std::unordered_map<std::string, size_t> duplicateCounts;
	for (size_t index = 0; index < participating.size(); index++) {
		if (!participating[index])
			continue;
		std::string members = memberFingerprints[index].finish();
		familyIds[index] = members + ":" + std::to_string(duplicateCounts[members]++);
	}
	std::vector<std::string> records;
	for (size_t index = 0; index < participating.size(); index++) {
		if (!participating[index])
			continue;
		const PatternFamily &family = *context.patternFamilies[index];
		Fingerprint record;
		record.string(familyIds[index]);
		record.number(static_cast<int>(family.associativity));
		std::vector<std::string> successors;
		successors.reserve(family.precedenceSuccessors.size());
		for (const PatternFamily *successor : family.precedenceSuccessors)
			successors.push_back(familyIds[familyIndices.at(successor)]);
		std::sort(successors.begin(), successors.end());
		record.number(successors.size());
		for (const std::string &successor : successors)
			record.string(successor);
		records.push_back(record.finish());
	}
	std::sort(records.begin(), records.end());
	Fingerprint fingerprint;
	fingerprint.number(records.size());
	for (const std::string &record : records)
		fingerprint.string(record);
	cachedPrecedenceDigest = fingerprint.finish();
	cachedPrecedenceRevision = context.patternPrecedenceRevision;
	return cachedPrecedenceDigest;
}

bool IncrementalMatcherCache::available(MatchOptions options) {
	if (options.acceptLiterals || options.maxSteps ||
		context.compilationStage < ParseContext::CompilationStage::IndexedPatternDefinitions ||
		(context.compilationStage > ParseContext::CompilationStage::ResolvedPatternPrecedence && !context.matchingBodyOnDemand))
		return false;
	for (const PatternTreeNode *root : context.patternTrees) {
		if (!root)
			return false;
		requireCompilerInvariant(root->mutationState != nullptr, "incremental matcher root has no mutation state");
	}
	return true;
}

std::string IncrementalMatcherCache::key(PatternReference &reference, bool trackDependencies) {
	auto started = std::chrono::steady_clock::now();
	keyComputationCount++;
	const Range &range = reference.range();
	requireCompilerInvariant(range.line && range.line->sourceFile, "incremental matcher reference has no source");
	if (!reference.matcherKeyLiterals) {
		auto literals = std::make_unique<MatcherKeyLiterals>();
		// Punctuation and spaces create many duplicate substrings; sort only distinct candidates.
		llvm::SmallDenseSet<llvm::StringRef, 64> candidateSet;
		auto includeStartLiterals = [&](std::string_view text) {
			for (size_t runStart = 0; runStart < text.size();) {
				auto category = [](unsigned char character) {
					if (std::isalnum(character) || character == '_')
						return 0;
					return character == ' ' ? 1 : 2;
				};
				int runCategory = category(static_cast<unsigned char>(text[runStart]));
				size_t runEnd = runStart + 1;
				while (runEnd < text.size() && category(static_cast<unsigned char>(text[runEnd])) == runCategory)
					runEnd++;
				if (runCategory == 0) {
					// A compact match can consume a word suffix as a whole, or continue
					// through a literal prefix or decimal capture.
					std::string_view word = text.substr(runStart, runEnd - runStart);
					while (!word.empty()) {
						candidateSet.insert(llvm::StringRef(word.data(), word.size()));
						size_t consumed = compactLiteralPrefix(word);
						if (consumed != 0)
							candidateSet.insert(llvm::StringRef(word.data(), consumed));
						else
							consumed = compactDecimalPrefix(word);
						if (consumed == 0)
							break;
						word.remove_prefix(consumed);
					}
				} else {
					for (size_t start = runStart; start < runEnd; start++)
						for (size_t end = start + 1; end <= runEnd; end++)
							candidateSet.insert(llvm::StringRef(text.data() + start, end - start));
				}
				runStart = runEnd;
			}
		};
		includeStartLiterals(range.line->fullText);
		includeStartLiterals(reference.pattern.text);
		if (reference.expression) {
			literals->numericSpellings.reserve(reference.expression.argumentCount());
			for (size_t index = 0; index < reference.expression.argumentCount(); index++) {
				literals->numericSpellings.push_back(numericPatternArgumentSpelling(&reference, index));
				if (literals->numericSpellings.back())
					includeStartLiterals(*literals->numericSpellings.back());
			}
		}
		std::vector<std::string_view> candidates;
		candidates.reserve(candidateSet.size());
		for (llvm::StringRef candidate : candidateSet)
			candidates.emplace_back(candidate.data(), candidate.size());
		std::sort(candidates.begin(), candidates.end());
		literals->possibleStartLiterals.reserve(candidates.size());
		for (std::string_view candidate : candidates)
			literals->possibleStartLiterals.emplace_back(candidate);
		reference.matcherKeyLiterals = std::move(literals);
	}
	const MatcherKeyLiterals &literals = *reference.matcherKeyLiterals;
	Fingerprint fingerprint;
	bool precedencePhase =
		context.matchingBodyOnDemand || context.compilationStage == ParseContext::CompilationStage::ResolvedPatternPrecedence;
	fingerprint.boolean(precedencePhase);
	if (precedencePhase)
		fingerprint.string(precedenceDigest());
	auto appendTreeState = [&](const PatternTreeNode *root) {
		Fingerprint treeFingerprint;
		std::vector<std::string_view> path;
		auto visit = [&](auto &&self, const PatternTreeSignatureNode &node, size_t firstLiteral) -> void {
			if (!node.digest.empty()) {
				treeFingerprint.number(path.size());
				for (std::string_view literal : path)
					treeFingerprint.string(literal);
				treeFingerprint.string(node.digest);
			}
			// Required literal paths and query literals are sorted and unique.
			// Descendants can therefore contain only later query literals.
			signatureLookupCount += literals.possibleStartLiterals.size() - firstLiteral;
			for (size_t index = firstLiteral; index < literals.possibleStartLiterals.size(); index++) {
				const std::string &literal = literals.possibleStartLiterals[index];
				auto found = node.children.find(literal);
				if (found == node.children.end())
					continue;
				path.push_back(literal);
				self(self, *found->second, index + 1);
				path.pop_back();
			}
		};
		visit(visit, root->mutationState->signatures, 0);
		fingerprint.string(treeFingerprint.finish());
	};
	const PatternTreeNode *root = context.patternTrees[static_cast<size_t>(reference.patternType)];
	const PatternTreeNode *functions = context.patternTrees[static_cast<size_t>(SectionType::Function)];
	appendTreeState(root);
	// Nested expression matches and named single-word probes use the function tree.
	if (functions != root)
		appendTreeState(functions);
	fingerprint.string(range.line->sourceFile->canonicalPath);
	fingerprint.number(range.start());
	fingerprint.number(range.end());
	fingerprint.string(range.line->fullText);
	fingerprint.string(reference.pattern.text);
	fingerprint.number(static_cast<int>(reference.patternType));
	fingerprint.number(static_cast<int>(reference.purpose));
	fingerprint.number(reference.patternElements.size());
	for (const PatternElement &element : reference.patternElements) {
		fingerprint.number(static_cast<int>(element.type));
		fingerprint.string(element.text);
		fingerprint.number(element.startPos);
		fingerprint.boolean(element.isArgumentPack);
	}
	fingerprint.number(reference.pattern.keyframes.size());
	for (const auto &keyframe : reference.pattern.keyframes) {
		fingerprint.number(keyframe.patternPos);
		fingerprint.number(keyframe.linePos);
	}
	fingerprint.boolean(reference.expression != nullptr);
	if (reference.expression) {
		fingerprint.number(literals.numericSpellings.size());
		for (const std::optional<std::string> &spelling : literals.numericSpellings) {
			fingerprint.boolean(spelling.has_value());
			if (spelling)
				fingerprint.string(*spelling);
		}
	}
	fingerprint.boolean(reference.matchingScope != nullptr);
	for (const Section *scope = reference.matchingScope ? reference.matchingScope : range.section(); scope;
		 scope = scope->parent) {
		fingerprint.boolean(true);
		fingerprint.number(static_cast<int>(scope->type));
		fingerprint.boolean(scope->isValueExpressionContext());
		fingerprint.boolean(scope->openingLine != nullptr);
		if (scope->openingLine) {
			appendSourcePosition(fingerprint, Range(scope->openingLine, 0, 0));
			fingerprint.string(scope->openingLine->fullText);
		}
		std::vector<std::pair<std::string_view, const Range *>> declarations;
		declarations.reserve(scope->explicitVariableDeclarations.size());
		for (const auto &[name, declaration] : scope->explicitVariableDeclarations)
			declarations.emplace_back(name, &declaration);
		std::sort(declarations.begin(), declarations.end(), [](const auto &left, const auto &right) {
			return left.first < right.first;
		});
		fingerprint.number(declarations.size());
		for (const auto &[name, declaration] : declarations) {
			fingerprint.string(name);
			appendDeclarationVisibility(fingerprint, *declaration, range);
		}
		std::vector<std::string_view> dataVariables;
		dataVariables.reserve(scope->dataVariableDeclarations.size());
		for (const std::string &name : scope->dataVariableDeclarations)
			dataVariables.push_back(name);
		std::sort(dataVariables.begin(), dataVariables.end());
		fingerprint.number(dataVariables.size());
		for (std::string_view name : dataVariables)
			fingerprint.string(name);
		Expression *header = scope->openingLine ? scope->openingLine->expression : nullptr;
		PatternMatch *headerMatch = header && header->patternReference ? header->patternReference->match
									: header						   ? header->patternMatch
																	   : nullptr;
		fingerprint.boolean(headerMatch != nullptr);
		if (headerMatch) {
			fingerprint.number(headerMatch->matchingDefinitions.size());
			for (const PatternDefinition *definition : headerMatch->matchingDefinitions)
				appendDefinition(fingerprint, definition);
		}
	}
	fingerprint.boolean(false);
	auto appendConfigIdentity = [&](const std::string &path, const SyntaxConfig &syntax) {
		fingerprint.boolean(!path.empty());
		fingerprint.string(syntax.nonMessageIdentity);
	};
	fingerprint.boolean(trackDependencies);
	appendConfigIdentity(context.builtinSyntaxConfigPath, context.builtinSyntax);
	appendConfigIdentity(context.projectSyntaxConfigPath, context.projectSyntax);
	std::string result = fingerprint.finish();
	keyMilliseconds += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
	return result;
}

void IncrementalMatcherCache::appendNode(std::string &output, const PatternTreeNode *node) const {
	std::vector<const PatternTreeNode *> edges;
	for (const PatternTreeNode *current = node; current->parentNode; current = current->parentNode)
		edges.push_back(current);
	const PatternTreeNode *root = node;
	while (root->parentNode)
		root = root->parentNode;
	size_t rootIndex = std::size(context.patternTrees);
	for (size_t index = 0; index < std::size(context.patternTrees); index++)
		if (context.patternTrees[index] == root) {
			rootIndex = index;
			break;
		}
	requireCompilerInvariant(rootIndex < std::size(context.patternTrees), "incremental matcher node is outside its tree");
	appendLength(output, rootIndex);
	appendLength(output, edges.size());
	for (auto edge = edges.rbegin(); edge != edges.rend(); edge++) {
		appendLength(output, static_cast<int>((*edge)->type));
		appendString(output, (*edge)->text);
		appendLength(output, (*edge)->isArgumentPack);
	}
}

PatternTreeNode *IncrementalMatcherCache::restoreNode(std::string_view input, size_t &position) const {
	std::uint64_t rootIndex = readLength(input, position);
	requireCompilerInvariant(rootIndex < std::size(context.patternTrees), "cached matcher has an invalid tree index");
	PatternTreeNode *node = context.patternTrees[rootIndex];
	std::uint64_t edgeCount = readLength(input, position);
	for (std::uint64_t index = 0; index < edgeCount; index++) {
		auto type = static_cast<PatternElement::Type>(readLength(input, position));
		std::string_view text = readString(input, position);
		bool isArgumentPack = readLength(input, position) != 0;
		if (type == PatternElement::Type::Variable)
			node = isArgumentPack ? node->argumentPackChild : node->argumentChild;
		else {
			auto found = node->literalChildren.find(text);
			node = found == node->literalChildren.end() ? nullptr : found->second;
		}
		if (!node)
			throw MissingCachedMatcherNode{};
	}
	return node;
}

bool IncrementalMatcherCache::appendMatch(
	std::string &output, const PatternReference &reference, const PatternMatch &match
) const {
	appendNode(output, match.matchedEndNode);
	const auto &endpoint = *match.matchedEndNode;
	requireCompilerInvariant(!match.matchingDefinitions.empty(), "a completed match has no visible definitions");
	if (match.matchingDefinitions.size() == endpoint.matchingDefinitions.size()) {
		appendLength(output, 0); // Every definition at the endpoint participates.
	} else {
		const auto ordered = endpointInSourceOrder(endpoint);
		appendLength(output, match.matchingDefinitions.size());
		for (const PatternDefinition *definition : match.matchingDefinitions) {
			auto found = std::ranges::find(ordered, definition);
			requireCompilerInvariant(found != ordered.end(), "matcher result contains a definition outside its endpoint");
			appendLength(output, found - ordered.begin());
		}
	}
	appendLength(output, match.lineStartPos);
	appendLength(output, match.lineEndPos);
	appendLength(output, match.nodesPassed.size());
	for (const PatternTreeNode *node : match.nodesPassed)
		appendNode(output, node);
	appendLength(output, match.discoveredVariables.size());
	for (const VariableMatch &variable : match.discoveredVariables) {
		appendString(output, variable.name);
		appendLength(output, variable.lineStartPos);
		appendLength(output, variable.lineEndPos);
	}
	appendLength(output, match.acceptedLiterals.size());
	for (const AcceptedLiteralMatch &literal : match.acceptedLiterals)
		appendNode(output, literal.node);
	appendLength(output, match.subMatches.size());
	for (const PatternMatch &submatch : match.subMatches)
		if (!appendMatch(output, reference, submatch))
			return false;
	appendLength(output, match.orderedArguments.size());
	for (const MatchedArgument &argument : match.orderedArguments) {
		appendLength(output, argument.argumentIndex);
		appendLength(output, static_cast<int>(argument.kind));
		appendLength(output, argument.expression != nullptr);
		if (argument.expression) {
			if (!reference.expression)
				return false;
			size_t index = 0;
			while (index < reference.expression.argumentCount() && reference.expression.argument(index) != argument.expression)
				index++;
			if (index == reference.expression.argumentCount())
				return false;
			appendLength(output, index);
		}
		appendLength(output, argument.itemIndex);
		appendLength(output, argument.isPackElement);
	}
	return true;
}

PatternMatch
IncrementalMatcherCache::restoreMatch(std::string_view input, size_t &position, const PatternReference &reference) const {
	PatternMatch match{};
	match.matchedEndNode = restoreNode(input, position);
	std::uint64_t definitionCount = readLength(input, position);
	if (definitionCount == 0) {
		match.matchingDefinitions = match.matchedEndNode->matchingDefinitions;
	} else {
		const auto ordered = endpointInSourceOrder(*match.matchedEndNode);
		std::unordered_set<PatternDefinition *> selected;
		for (std::uint64_t index = 0; index < definitionCount; index++)
			selected.insert(ordered.at(readLength(input, position)));
		for (PatternDefinition *definition : match.matchedEndNode->matchingDefinitions)
			if (selected.contains(definition))
				match.matchingDefinitions.push_back(definition);
	}
	match.lineStartPos = readLength(input, position);
	match.lineEndPos = readLength(input, position);
	std::uint64_t nodeCount = readLength(input, position);
	for (std::uint64_t index = 0; index < nodeCount; index++)
		match.nodesPassed.push_back(restoreNode(input, position));
	std::uint64_t variableCount = readLength(input, position);
	for (std::uint64_t index = 0; index < variableCount; index++) {
		std::string name(readString(input, position));
		size_t start = readLength(input, position);
		size_t end = readLength(input, position);
		match.discoveredVariables.push_back({std::move(name), start, end});
	}
	std::uint64_t literalCount = readLength(input, position);
	for (std::uint64_t index = 0; index < literalCount; index++)
		match.acceptedLiterals.push_back({restoreNode(input, position)});
	std::uint64_t submatchCount = readLength(input, position);
	for (std::uint64_t index = 0; index < submatchCount; index++)
		match.subMatches.push_back(restoreMatch(input, position, reference));
	std::uint64_t argumentCount = readLength(input, position);
	for (std::uint64_t index = 0; index < argumentCount; index++) {
		size_t argumentIndex = readLength(input, position);
		auto kind = static_cast<MatchedArgument::Kind>(readLength(input, position));
		SourceExpressionSite expression;
		if (readLength(input, position) != 0) {
			requireCompilerInvariant(reference.expression != nullptr, "cached matcher argument has no source expression");
			expression = reference.expression.argument(readLength(input, position));
		}
		size_t itemIndex = readLength(input, position);
		bool isPackElement = readLength(input, position) != 0;
		match.orderedArguments.push_back({argumentIndex, kind, expression, itemIndex, isPackElement});
	}
	return match;
}

IncrementalMatcherCache::IncrementalMatcherCache(ParseContext &context, const MemorySnapshot *previous) : context(context) {
	if (!previous)
		return;
	previousEntries.reserve(previous->entries.size());
	for (const auto &[key, value] : previous->entries)
		previousEntries.emplace(key, value);
}

IncrementalMatcherCache::MemorySnapshot IncrementalMatcherCache::takeMemorySnapshot() && {
	MemorySnapshot snapshot;
	snapshot.entries.reserve(recorded.size());
	while (!recorded.empty()) {
		auto entry = recorded.extract(recorded.begin());
		// Views point into the previous generation. Own their bytes before it
		// expires so repeated edits never pin historical generations.
		std::visit([&](auto &value) {
			snapshot.bytes += entry.key().size() + value.size();
			snapshot.entries.emplace_back(std::move(entry.key()), std::move(value));
		}, entry.mapped());
	}
	return snapshot;
}

std::optional<PatternMatch *>
IncrementalMatcherCache::reuse(PatternReference *reference, MatchOptions options, MatchDependencies *dependencies) {
	if (!available(options)) {
		reference->incrementalMatcherKey.clear();
		reference->prevalidatedMatcherKey.clear();
		return std::nullopt;
	}
	bool prevalidated = !reference->prevalidatedMatcherKey.empty();
	std::string cacheKey = prevalidated ? std::exchange(reference->prevalidatedMatcherKey, std::string{})
										: key(*reference, dependencies != nullptr);
	auto entry = findPrevious(cacheKey);
	if (entry == previousEntries.end() && prevalidated) {
		cacheKey = key(*reference, dependencies != nullptr);
		entry = findPrevious(cacheKey);
		prevalidated = false;
	}
	if (entry == previousEntries.end()) {
		// Matching reads this input state. Recording its result consumes the
		// same fingerprint before the caller commits discovered bindings.
		reference->incrementalMatcherKey = std::move(cacheKey);
		return std::nullopt;
	}
	return restoreResult(*reference, std::move(cacheKey), entry->second, prevalidated, dependencies);
}

PatternMatch *IncrementalMatcherCache::restoreBodyMatch(PatternReference &reference, std::string_view key) {
	// The containing unit already proved its source, providers and binding inputs.
	// Its result can be demanded after lookup has finished, including during inference.
	auto entry = findPrevious(key);
	requireCompilerInvariant(entry != previousEntries.end(), "validated deferred body lost a matcher product");
	MatchDependencies dependencies;
	auto result = restoreResult(reference, std::string(key), entry->second, true, &dependencies);
	requireCompilerInvariant(result && *result, "validated deferred body lost a matching result");
	return *result;
}

std::optional<PatternMatch *> IncrementalMatcherCache::restoreResult(
	PatternReference &source, std::string cacheKey, std::string_view value, bool prevalidated, MatchDependencies *dependencies
) {
	PatternReference *reference = &source;
	if (value.empty())
		throw std::runtime_error("empty incremental matcher cache value");
	try {
		size_t position = 1;
		if (value[0] == 0) {
			requireCompilerInvariant(dependencies != nullptr, "cached failure is missing dependency storage");
			dependencies->clear();
			if (position != value.size())
				throw std::runtime_error("trailing incremental matcher cache data");
			reference->incrementalMatcherKey = cacheKey;
			attempts[cacheKey] = value;
			reusedCount++;
			prevalidatedCount += prevalidated;
			if (prevalidated && context.compilationStage == ParseContext::CompilationStage::ResolvedPatternPrecedence)
				prevalidatedPrecedenceCount++;
			if (context.compilationStage == ParseContext::CompilationStage::ResolvedPatternPrecedence)
				reusedPrecedenceCount++;
			return static_cast<PatternMatch *>(nullptr);
		}
		if (value[0] != 1)
			throw std::runtime_error("invalid incremental matcher cache value kind");
		auto restoreStarted = std::chrono::steady_clock::now();
		bool matchedWithoutSubmatchContinuation = readLength(value, position) != 0;
		PatternMatch match = restoreMatch(value, position, *reference);
		match.matchedWithoutSubmatchContinuation = matchedWithoutSubmatchContinuation;
		restoreMilliseconds +=
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - restoreStarted).count();
		if (position != value.size())
			throw std::runtime_error("trailing incremental matcher cache data");
		attempts[cacheKey] = value;
		reference->incrementalMatcherKey = cacheKey;
		reusedCount++;
		prevalidatedCount += prevalidated;
		if (prevalidated && context.compilationStage == ParseContext::CompilationStage::ResolvedPatternPrecedence)
			prevalidatedPrecedenceCount++;
		if (context.compilationStage == ParseContext::CompilationStage::ResolvedPatternPrecedence)
			reusedPrecedenceCount++;
		return new PatternMatch(std::move(match));
	} catch (const MissingCachedMatcherNode &) {
		// Rebuild the selected match if one of its paths no longer exists.
		reference->incrementalMatcherKey = std::move(cacheKey);
		if (dependencies)
			dependencies->clear();
		return std::nullopt;
	}
}

void IncrementalMatcherCache::record(
	PatternReference *reference, MatchOptions options, const PatternMatch *match, const MatchDependencies *dependencies
) {
	if (!available(options)) {
		reference->incrementalMatcherKey.clear();
		return;
	}
	requireCompilerInvariant(!reference->incrementalMatcherKey.empty(), "recorded matcher result has no input fingerprint");
	if (match) {
		std::string packed(1, '\1');
		appendLength(packed, match->matchedWithoutSubmatchContinuation);
		if (appendMatch(packed, *reference, *match)) {
			attempts[reference->incrementalMatcherKey] = std::move(packed);
		} else
			reference->incrementalMatcherKey.clear();
		return;
	}
	if (!dependencies) {
		reference->incrementalMatcherKey.clear();
		return;
	}
	attempts[reference->incrementalMatcherKey] = std::string(1, '\0');
}

void IncrementalMatcherCache::commit(PatternReference &reference) {
	std::string &key = reference.incrementalMatcherKey;
	if (key.empty() && reference.match && available({})) {
		// Signature discovery chose this match without hashing the provisional
		// tree. Give its settled result the now valid request identity.
		key = this->key(reference, true);
		record(&reference, {}, reference.match, nullptr);
	}
	if (key.empty() || recorded.contains(key))
		return;
	auto attempt = attempts.extract(key);
	requireCompilerInvariant(!attempt.empty(), "settled matcher result is missing its product");
	if (auto *owned = std::get_if<std::string>(&attempt.mapped()))
		recordValue(key, std::move(*owned));
	else
		recorded.insert(std::move(attempt));
}
