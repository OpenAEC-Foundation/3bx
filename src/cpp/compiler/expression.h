#pragma once
#include "bindingMap.h"
#include "compileTimeInfo.h"
#include "copyOnWrite.h"
#include "memoryFacts.h"
#include "range.h"
#include "type.h"
#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <variant>
#include <vector>

struct AddressProvenance;
struct PatternMatch;
struct PatternDefinition;
struct PatternReference;
struct VariableReference;
struct Instantiation;
struct InstantiatedSectionBody;
struct ExpressionStorage;
struct DataSectionValues;
struct ExpressionAllocationStats {
	size_t liveExpressions = 0;
	size_t peakExpressions = 0;
};

struct Expression {
	struct SectionOutcome {
		enum class Kind {
			None,
			Conditional,
			AlternativeConditional,
			Alternative,
			Loop,
			Switch,
			Case,
			DefaultCase,
			FunctionReturn
		};

		Kind kind = Kind::None;
		CompileTimeValue conditionValue{};
		DataType conditionType;
	};

	struct BranchSelection {
		bool known = false;
		int selectedBranchIndex = -1;
	};

	enum class SectionBodyExecution { None, Explicit, Implicit };

	enum class Kind {
		Literal,
		ArrayLiteral,
		ArgumentPack,
		Variable,
		PatternCall,
		IntrinsicCall,
		TypedPlaceholder,
		Pending // not yet resolved - could become PatternCall or Variable
	};

	Kind kind = Kind::Pending;
	DataType type;
	// Most nodes have no constant. Share the empty value and detach only on a known result.
	CopyOnWrite<CompileTimeValue> compileTimeValue;
	MemoryFacts memoryFacts;
	std::uint64_t inferenceRevision = 0;
	Range range;

	// For Literal: the actual value
	std::variant<std::monostate, std::int64_t, std::uint64_t, MinimumSignedIntegerMagnitude, double, std::string, WideInteger>
		literalValue;

	// For Variable: reference to the variable
	VariableReference *variable{};
	Expression *dataDeclaration{};
	std::shared_ptr<DataSectionValues> dataSectionValues;
	Expression *inferredDataValue{};
	Section *deferredFunction{};
	// Lexical instance containing this expression; source templates have none.
	InstantiatedSectionBody *owningSectionBody{};

	// For PatternCall: the matched pattern (filled after resolution)
	PatternMatch *patternMatch{};
	// For PatternCall: overload selected during type inference.
	PatternDefinition *selectedPatternDefinition{};
	// Authored canonical path selected within the definition. Multiple choice
	// alternatives can share one structural trie path while carrying different
	// parameter constraints or names.
	std::optional<size_t> selectedPatternPathIndex;
	// For the function intrinsic: the exact callable definition and authored path selected during inference.
	PatternDefinition *selectedCallableDefinition{};
	std::optional<size_t> selectedCallablePathIndex;
	// For the subject intrinsic: the exact preceding subject assignment whose runtime value is read.
	Expression *subjectSetter{};
	// For set subject: the resolved writable place, or null for a published value.
	Expression *subjectPlace{};
	// Flow fact captured by a subject read during inference. Typed bodies persist the selected place.
	std::shared_ptr<const AddressProvenance> subjectAddress;
	std::optional<ExpressionCapture> inferredArgumentReference;
	// For non-flex PatternCalls: the exact monomorphized callee selected during
	// type inference. Later stages consume this instance without rebuilding its key.
	Instantiation *selectedInstantiation{};
	// For flex PatternCalls: the call-site-specific expanded expression selected
	// during type inference. Function-flex codegen clones this complete body
	// expression. Section-flex inference consumes its recorded outcome while
	// structural codegen traverses the complete replacement section.
	Expression *inferredFlexExpansion{};
	std::shared_ptr<PatternMatch> syntheticPatternMatch;
	// A synthetic call can take ownership of an existing expression by moving
	// its root under the call. This aliases that argument's expression storage;
	// arguments still contains the same node, with no copied source subtree.
	std::shared_ptr<Expression> ownedArgument;
	std::shared_ptr<ExpressionStorage> inferredValueStorage;
	// For pointer-producing calls: the caller expression whose storage supplies
	// the returned pointer.
	Expression *inferredPointerStorage{};
	// Section flexes own the complete call-site-specific replacement structure.
	std::shared_ptr<InstantiatedSectionBody> inferredFlexBody;
	std::shared_ptr<InstantiatedSectionBody> inferredCallerBody;
	std::optional<std::vector<std::shared_ptr<InstantiatedSectionBody>>> staticLoopBodies;
	// Control-flow intrinsics produce section outcomes during ordinary inference.
	// Flex calls forward the outcome of their inferred replacement expression.
	CopyOnWrite<SectionOutcome> sectionOutcome;
	// Set by the section walker only when execution reaches this top-level
	// expression. The value records whether execution can continue beyond the
	// complete construct, including its attached section. An empty value marks
	// an unreachable expression whose inference metadata is intentionally absent.
	std::optional<bool> executionFallsThrough;
	// Branch headers are inferred even when compile-time control flow proves
	// their bodies unreachable. Later stages skip those uninferred bodies.
	bool sectionBodyReachable = true;
	// Inference assigns a consumed caller body either to an explicit transfer
	// or to the continuation after the replacement. This is static ownership:
	// an explicit transfer may execute zero or many times inside a runtime loop.
	SectionBodyExecution sectionBodyExecution = SectionBodyExecution::None;
	// The control-flow result produced while consuming that body. This remains
	// separate from sectionOutcome because the flex still forwards the header
	// outcome (for example, Conditional) to the enclosing section walk.
	bool sectionBodyFallsThrough = true;
	std::optional<BranchSelection> branchSelection;
	// Reusable body clones point to the corresponding immutable template node.
	// Directly-owned expressions leave this null.
	Expression *reusableTemplateExpression{};

	// For Pending: the pattern reference (used during resolution)
	PatternReference *patternReference{};

	// For IntrinsicCall: the intrinsic name
	std::string intrinsicName;

	// Arguments (for PatternCall and IntrinsicCall)
	std::vector<Expression *> arguments;

	// True if this node was created from a subMatch in expandMatch.
	// Only subMatch-originated PatternCalls participate in operand reordering.
	bool isSubMatch = false;

	// True if this expression came from explicit parentheses in the source.
	// Grouped expressions are inferred independently and should not be flattened
	// back into surrounding operator regrouping.
	bool isExplicitGroup = false;
};

// Own nodes independently of their mutable operand grouping. Argument pointers
// and reusable-template pointers never transfer ownership.
struct ExpressionStorage {
	std::vector<std::unique_ptr<Expression>> expressions;

	std::shared_ptr<ExpressionAllocationStats> allocationStats;
	explicit ExpressionStorage(std::shared_ptr<ExpressionAllocationStats> stats);
	~ExpressionStorage();
	Expression *create();
};

template <typename Visitor>
inline bool visitExpressionTree(Expression *expression, Visitor &&visitor, std::unordered_set<Expression *> &visited) {
	if (!expression || !visited.insert(expression).second)
		return false;
	if (visitor(expression))
		return true;
	for (Expression *argument : expression->arguments) {
		if (visitExpressionTree(argument, visitor, visited))
			return true;
	}
	return visitExpressionTree(expression->inferredFlexExpansion, visitor, visited) ||
		   visitExpressionTree(expression->inferredDataValue, visitor, visited);
}

template <typename Visitor> inline bool visitExpressionTree(Expression *expression, Visitor &&visitor) {
	std::unordered_set<Expression *> visited;
	return visitExpressionTree(expression, std::forward<Visitor>(visitor), visited);
}

// Utility: Sort expression arguments by their source position
inline std::vector<Expression *> sortArgumentsByPosition(const std::vector<Expression *> &args) {
	std::vector<Expression *> sortedArgs = args;
	bool allArgumentsHaveSourceRanges = std::all_of(sortedArgs.begin(), sortedArgs.end(), [](Expression *arg) {
		return arg && arg->range.line && !arg->range.subString.empty();
	});
	if (!allArgumentsHaveSourceRanges)
		return sortedArgs;
	std::stable_sort(sortedArgs.begin(), sortedArgs.end(), [](Expression *a, Expression *b) {
		return a->range.start() < b->range.start();
	});
	return sortedArgs;
}
