#pragma once
#include "groupingProduct.h"
#include "groupingSnapshot.h"
#include "patternElement.h"
#include "sourceExpression.h"
#include <optional>
#include <string>
#include <vector>

namespace lsp {
struct SourceFile;
}
struct Section;
struct Expression;

struct SourceLocation {
	lsp::SourceFile *sourceFile{};
	int sourceFileLineIndex{};
	int column{};
};

struct SourceSlice {
	int transformedStart{};
	int transformedEnd{};
	lsp::SourceFile *sourceFile{};
	int sourceFileLineIndex{};
	int sourceColumnStart{};
};

enum class DefinitionShorthand {
	None,
	Action,
	Value,
	Replacement,
	Condition,
	ReplacementCondition,
};

struct CodeLine {
	CodeLine(std::string_view fullText, lsp::SourceFile *sourceFile) : sourceFile(sourceFile), fullText(fullText) {}

	// the source file in which this line resides
	lsp::SourceFile *sourceFile;

	// the line index in the source file
	int sourceFileLineIndex;

	// the line index after all source files are merged
	int mergedLineIndex;

	// the section in which this line resides
	Section *section{};
	// the section which this line starts
	Section *sectionOpening{};

	// full text including line terminators
	std::string ownedText;
	std::string_view fullText;
	// the text without comments and right-trimmed
	std::string_view rightTrimmedText{};
	// the pattern part of the line. excludes system patterns.
	std::string_view patternText{};
	// extra logical indentation levels injected by preprocessing for one-line sections
	int logicalIndentOffset = 0;
	// the next logical line is the body introduced by this line's section opener
	bool inlineBodyFollows = false;
	// declaration syntax normalized into an ordinary function section
	DefinitionShorthand definitionShorthand = DefinitionShorthand::None;
	// Locality inherited from an enclosing declaration group.
	bool groupedLocal = false;
	// generated structural lines do not represent authored source tokens
	bool synthetic = false;
	// whether this logical line reuses a physical indent prefix from another source line
	bool hasIndentOverride = false;
	std::string indentOverride{};

	// when resolved, this code line doesn't need to do any form of pattern matching.
	bool resolved{};

	// the elements of this code lines pattern
	std::vector<PatternElement> patternElements;

	// the expression tree for this code line (built during analysis)
	SourceExpression expression;
	// Operand regrouping chosen for this code line. Once a valid grouping is
	// known, later inference passes reuse it instead of searching again.
	bool hasCommittedGrouping = false;
	bool groupingAmbiguityChecked = false;
	GroupingSnapshot committedGrouping;
	GroupingState groupingState;
	std::vector<Expression *> groupingSourceNodes;
	std::optional<bool> groupingDependencyTracked;

	// Mapping from transformed text back to original file locations.
	std::vector<SourceSlice> sourceSlices;

	bool isPatternDefinition() const;
	bool isPatternReference() const;
	void setOwnedText(std::string text);
	void appendSourceSlices(std::vector<SourceSlice> &target, size_t sourceStart, size_t sourceEnd, int transformedStart) const;
	SourceLocation mapOffsetToSource(int offset, bool preferNextAtBoundary = false) const;
	int mapCanonicalSourceToOffset(const std::string &sourceKey, int sourceLineIndex, int column) const;
	bool containsCanonicalSourceLocation(const std::string &sourceKey, int sourceLineIndex, int column) const;
	bool hasIdentitySourceMapping() const;
};
