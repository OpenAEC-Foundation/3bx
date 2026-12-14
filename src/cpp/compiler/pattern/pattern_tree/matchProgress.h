#pragma once
#include "codeLine.h"
#include "patternMatch.h"
#include "patternTreeNode.h"
#include "sectionType.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include <compare>
#include <deque>
#include <limits>
#include <string>
struct ParseContext;
struct PatternReference;
struct MatchProgress;
struct MatchParentAlternatives;
struct MatchStorage;
struct MatchStep;
struct PatternFamily;

inline constexpr size_t noMatchSequenceNode = std::numeric_limits<size_t>::max();

template <typename State, typename Hash> struct MatchStateInfo {
	static unsigned getHashValue(const State &state) { return static_cast<unsigned>(Hash{}(state)); }
	static bool isEqual(const State &left, const State &right) { return left == right; }
};

template <typename T> struct MatchSequenceNode {
	T value;
	size_t previous = noMatchSequenceNode;
};

template <typename T> struct MatchSequence {
	size_t last = noMatchSequenceNode;
	size_t count = 0;

	size_t size() const { return count; }
};

struct MatchedOperandPrecedence {
	const PatternFamily *family{};
	size_t start{}, end{};
	bool startsWithArgument{}, endsWithArgument{};
	auto operator<=>(const MatchedOperandPrecedence &) const = default;
};

struct MatchState {
	MatchSequence<PatternTreeNode *> nodesPassed;
	MatchSequence<VariableMatch> discoveredVariables;
	MatchSequence<AcceptedLiteralMatch> acceptedLiterals;
	MatchSequence<const PatternMatch *> subMatches;
	MatchSequence<MatchedArgument> orderedArguments;
	llvm::SmallVector<MatchedOperandPrecedence, 2> operandFamilies;
};

struct PackMatchState {
	PatternTreeNode *captureNode{};
	size_t argumentIndex{};
	size_t count{};
	size_t minimumCount = 1;
	bool expectsItem = false;
	bool finalSeparator = false;
	bool singleOnly = false;
	bool operator==(const PackMatchState &) const = default;
};

struct MatchControlState {
	const PatternTreeNode *rootNode{};
	const PatternTreeNode *currentNode{};
	const PatternReference *patternReference{};
	SectionType type{};
	bool acceptLiterals{};
	bool hasParents{};
	size_t sourceElementIndex{};
	size_t sourceCharIndex{};
	size_t sourceArgumentIndex{};
	size_t patternStartPos{};
	size_t patternPos{};
	size_t matchedArgumentIndex{};
	llvm::SmallVector<MatchedOperandPrecedence, 2> operandFamilies;
	PackMatchState pack;

	bool operator==(const MatchControlState &other) const = default;
};

void collectMatchDependencies(const MatchControlState &state, MatchDependencies &dependencies);
void normalizeMatchDependencies(MatchDependencies &dependencies);

struct MatchControlStateHash {
	size_t operator()(const MatchControlState &state) const;
};

struct MatchContinuationState {
	MatchControlState control;
	const MatchParentAlternatives *parents{};

	bool operator==(const MatchContinuationState &other) const = default;
};

struct MatchContinuationStateHash {
	size_t operator()(const MatchContinuationState &state) const;
};

struct CompletedMatchState {
	const PatternTreeNode *currentNode{};
	size_t sourceElementIndex{};
	size_t sourceCharIndex{};
	size_t sourceArgumentIndex{};
	size_t patternStartPos{};
	size_t patternPos{};

	bool operator==(const CompletedMatchState &other) const = default;
};

struct CompletedMatchStateHash {
	size_t operator()(const CompletedMatchState &state) const;
};

struct CompletedMatchProgress {
	PatternTreeNode *currentNode{};
	const PatternMatch *match{};
	size_t sourceElementIndex{};
	size_t sourceCharIndex{};
	size_t sourceArgumentIndex{};
	size_t patternStartPos{};
	size_t patternPos{};

	CompletedMatchState state() const;
};

struct MatchParentAlternatives {
	MatchParentAlternatives *redirect{};
	std::vector<const MatchProgress *> values;
	llvm::SmallDenseSet<MatchContinuationState, 4, MatchStateInfo<MatchContinuationState, MatchContinuationStateHash>>
		valueStates;
	std::vector<CompletedMatchProgress> completedSubmatches;
	llvm::SmallDenseSet<CompletedMatchState, 4, MatchStateInfo<CompletedMatchState, CompletedMatchStateHash>>
		completedSubmatchStates;

	bool addParent(const MatchProgress *parent);
	bool addCompletion(CompletedMatchProgress completion);
	MatchParentAlternatives *canonical();
};

// Traversing the tree outputs the first deterministic tree of possibilities.
struct MatchProgress {
	MatchProgress(ParseContext *context, PatternReference *patternReference);
	MatchProgress(ParseContext *context, PatternReference *patternReference, MatchOptions options);
	MatchProgress(const MatchProgress &other) = default;
	MatchProgress(MatchProgress &&other) noexcept = default;
	MatchProgress &operator=(const MatchProgress &other) = default;
	MatchProgress &operator=(MatchProgress &&other) noexcept = default;
	~MatchProgress() = default;
	MatchParentAlternatives *parents{};
	// A queued publication runs after higher-priority literal continuations.
	// Publications bypass control-state memoization and resume canonical parents.
	const PatternMatch *completionToPublish{};
	ParseContext *context{};
	PatternTreeNode *rootNode{};
	PatternTreeNode *currentNode{};
	MatchState match;
	PatternReference *patternReference{};
	SectionType type{};
	MatchOptions options{};
	size_t sourceElementIndex{};
	size_t sourceCharIndex{};
	size_t patternStartPos{};
	size_t patternPos{};
	size_t sourceArgumentIndex{};
	size_t matchedArgumentIndex{};
	PackMatchState pack;

	bool isComplete(const std::vector<PatternDefinition *> &visibleDefinitions) const;
	MatchStep step(MatchStorage &storage, const std::vector<PatternDefinition *> &visibleDefinitions);
	void publishCompletion(MatchStorage &storage, std::vector<MatchProgress> &queue) const;
	void mergeParents(MatchStorage &storage, MatchParentAlternatives *known, std::vector<MatchProgress> &queue) const;
	const MatchProgress *firstParent() const;
	MatchControlState controlState() const;
	MatchContinuationState continuationState() const;
	bool canStartSubmatch() const;
	bool canBeSubmatch() const;
	std::vector<PatternDefinition *> visibleDefinitions() const;
	CompletedMatchProgress
	completedSubmatch(MatchStorage &storage, const std::vector<PatternDefinition *> &visibleDefinitions) const;
	static MatchProgress
	resumeParent(MatchStorage &storage, const MatchProgress &parentProgress, const CompletedMatchProgress &submatch);
	PatternMatch
	materializeMatch(const MatchStorage &storage, const std::vector<PatternDefinition *> &visibleDefinitions) const;
	std::string toString() const;
	void appendArgument(MatchStorage &storage, MatchedArgument argument);
};

struct MatchStep {
	llvm::SmallVector<MatchProgress, 4> nextMatches;
};

struct MatchStorage {
	std::deque<MatchParentAlternatives> parentAlternatives;
	std::deque<MatchProgress> parentProgresses;
	std::deque<PatternMatch> completedMatches;
	std::vector<MatchSequenceNode<PatternTreeNode *>> matchedNodes;
	std::vector<MatchSequenceNode<VariableMatch>> matchedVariables;
	std::vector<MatchSequenceNode<AcceptedLiteralMatch>> acceptedLiterals;
	std::vector<MatchSequenceNode<const PatternMatch *>> subMatches;
	std::vector<MatchSequenceNode<MatchedArgument>> orderedArguments;
	bool resumedSubmatch = false;

	MatchParentAlternatives *createParentAlternatives();
	const MatchProgress *storeParent(MatchProgress progress);
	const PatternMatch *storeCompletedMatch(PatternMatch match);
	void append(MatchSequence<PatternTreeNode *> &sequence, PatternTreeNode *value);
	void append(MatchSequence<VariableMatch> &sequence, VariableMatch value);
	void append(MatchSequence<AcceptedLiteralMatch> &sequence, AcceptedLiteralMatch value);
	void append(MatchSequence<const PatternMatch *> &sequence, const PatternMatch *value);
	void append(MatchSequence<MatchedArgument> &sequence, MatchedArgument value);
};
