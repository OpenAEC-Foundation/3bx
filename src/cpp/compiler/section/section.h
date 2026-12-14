#pragma once
#include "addressProvenance.h"
#include "codeLine.h"
#include "compileTimeInfo.h"
#include "explicitParameterIndex.h"
#include "patternDefinition.h"
#include "patternReference.h"
#include "range.h"
#include "scopeRules.h"
#include "sectionType.h"
#include "stringHierarchy.h"
#include "type.h"
#include "variableReference.h"
#include <compare>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct InferenceFailure;

namespace llvm {
class Function;
} // namespace llvm

struct ParseContext;
struct Diagnostic;
struct Section;
struct Variable;
struct Expression;
struct ExpressionStorage;
struct PatternDefinition;
struct DataSectionDefinition;
struct DataBodyField;

struct InstantiatedSectionBody : std::enable_shared_from_this<InstantiatedSectionBody> {
	std::shared_ptr<ExpressionStorage> expressions;
	std::shared_ptr<const VariableStorageScope> storageScope;
	Section *sourceSection{};
	InstantiatedSectionBody *parentBody{};
	std::vector<Expression *> lineExpressions;
	std::vector<std::shared_ptr<InstantiatedSectionBody>> childBodies;
	bool awaitingExecutionMatches = false;

	Expression *&lineExpression(size_t index);
	InstantiatedSectionBody *bodyForChild(Section *child) const;
	Expression *expressionForLine(const CodeLine *sourceLine) const;
	Expression *findCloneOf(const Expression *templateExpression) const;
};

enum class InstantiationPurity {
	Pure,
	Impure,
};

enum class DefinitionReturnContract {
	Inferred,
	Nothing,
	Value,
	ReplacementValue,
	Boolean,
};

struct InstantiationKey {
	std::vector<DataType> argumentTypes;
	std::vector<std::pair<std::string, CompileTimeValue>> compileTimeParameters;

	auto operator<=>(const InstantiationKey &) const = default;
};

struct FlexExpansionKey {
	PatternDefinition *definition{};
	size_t pathIndex{};
	Range callSite;
	std::vector<DataType> argumentTypes;
	std::vector<CompileTimeValue> compileTimeArguments;

	bool sameDefinitionAndArguments(const FlexExpansionKey &other) const {
		return definition == other.definition && pathIndex == other.pathIndex && argumentTypes == other.argumentTypes &&
			   compileTimeArguments == other.compileTimeArguments;
	}

	bool operator==(const FlexExpansionKey &other) const {
		return sameDefinitionAndArguments(other) && callSite.line == other.callSite.line &&
			   callSite.subString.data() == other.callSite.subString.data() &&
			   callSite.subString.size() == other.callSite.subString.size();
	}
};

inline bool parameterRequiresCompileTimeInstantiationValue(
	const std::unordered_set<std::string> &requiredCompileTimeParameters, const std::string &parameterName,
	const DataType &argType
) {
	return argType.isMetaType() || requiredCompileTimeParameters.contains(parameterName);
}

template <typename ReadCompileTimeFn>
inline InstantiationKey buildInstantiationKey(
	const std::unordered_set<std::string> &requiredCompileTimeParameters,
	const std::vector<std::pair<std::string, Expression *>> &paramBindings, const std::vector<DataType> &argTypes,
	ReadCompileTimeFn &&readCompileTime
) {
	InstantiationKey key;
	key.argumentTypes = argTypes;
	size_t bindingCount = std::min(paramBindings.size(), argTypes.size());
	for (size_t i = 0; i < bindingCount; i++) {
		if (!parameterRequiresCompileTimeInstantiationValue(requiredCompileTimeParameters, paramBindings[i].first, argTypes[i]))
			continue;
		CompileTimeValue value = readCompileTime(paramBindings[i].second);
		if (std::holds_alternative<std::monostate>(value) && argTypes[i].kind == DataType::Kind::Type)
			value = TypeReferenceValue::exact(argTypes[i]);
		requireCompilerInvariant(
			!std::holds_alternative<std::monostate>(value), "Compile-time instantiation parameter has no value"
		);
		key.compileTimeParameters.push_back({paramBindings[i].first, std::move(value)});
	}
	return key;
}

// Effects of executing a function, separate from its inferred representation.
struct InstantiationExecutionEffects {
	std::unordered_map<std::string, DataType> parameterOutputTypesByName;
	std::unordered_set<VariableReference *> accessedGlobalReferences;
	std::unordered_set<VariableReference *> writtenGlobalReferences;
	std::unordered_map<VariableReference *, CompileTimeValue> finalGlobalConstantValues;
	GlobalAddressProvenance finalGlobalAddressProvenance;
	std::unordered_set<VariableReference *> addressTakenGlobalReferences;
	AddressProvenance externallyEscapedGlobalProvenance;
	AddressProvenance returnAddressProvenance;
	bool hasReturnAddressProvenance = false;
	std::optional<std::string> returnPointerStorageParameterName;
	bool returnPointerStorageAmbiguous = false;
	bool writesThroughUnknownAddress = false;
	bool externallyEscapesUnknownAddress = false;
	InstantiationPurity purity = InstantiationPurity::Pure;
	bool operator==(const InstantiationExecutionEffects &) const = default;
};

// Per-instantiation state for monomorphized functions.
// Each unique combination of argument types produces a separate instantiation.
struct Instantiation : InstantiationExecutionEffects {
	std::shared_ptr<const Diagnostic> memoryViolation;
	DataType returnType{DataType::Kind::Any};
	Range returnTypeOriginRange;
	bool hasReturnIntrinsic = false;
	std::vector<DataType> argumentTypes;
	PatternDefinition *invokedDefinition = nullptr;
	std::vector<std::string> argumentNames;
	std::unordered_map<std::string, DataType> parameterTypesByName;
	std::unordered_map<std::string, DataType> parameterSeedTypesByName;
	std::unordered_map<std::string, CompileTimeValue> constantParameterValues;
	std::unordered_set<std::string> requiredCompileTimeParameters;
	std::map<std::vector<CompileTimeValue>, CompileTimeValue> pureReturnValuesByArguments;
	// A restored table can omit values that were not portable. Retained caller
	// code can still depend on those observations after another argument is seen.
	bool pureReturnValuesComplete = true;
	bool valueSummaryChanged = false;
	// Semantic facts and diagnostic ownership exist before an executable body is demanded.
	std::shared_ptr<const VariableStorageScope> storageScope;
	std::shared_ptr<const InferenceFailure> failure;
	std::shared_ptr<InstantiatedSectionBody> body;
	bool bodyInferred = false;
	std::map<std::vector<unsigned>, llvm::Function *> llvmFunctionsByParameterAddressSpaces;
	llvm::Function *llvmCallableFunction = nullptr;
	bool fallsThrough = true;
	bool inferring = false;
	bool needsReinfer = false;
	bool valid = true;
	bool inferenceReusedFromCache = false;
	std::string inferenceProductIdentity;
	std::shared_ptr<const GroupingProduct> groupingProduct;
	bool groupingAmbiguityRequested = false;
};

struct Section {
	inline Section(SectionType type, Section *parent = {}) : type(type), parent(parent) {
		if (parent) {
			parent->children.push_back(this);
		}
	}
	virtual ~Section() = default;
	SectionType type;
	Section *parent{};
	// Source declaration/body which produces this compiler-generated declaration.
	// Authored declarations have no producer; generated producers can form a chain.
	Section *declarationProducer{};
	std::vector<PatternDefinition *> patternDefinitions;
	std::vector<PatternReference *> patternReferences;
	std::unordered_map<std::string, std::vector<VariableReference *>> variableReferences;
	std::unordered_map<std::string, VariableReference *> variableDefinitions;
	// First source declaration for names introduced with explicit capture syntax in this lexical scope.
	std::unordered_map<std::string, Range> explicitVariableDeclarations;
	std::unordered_set<std::string> dataVariableDeclarations;
	ExplicitParameterIndex explicitParameterIndex;
	std::vector<CodeLine *> codeLines;
	std::vector<Section *> children;
	std::unordered_map<std::string, Variable *> variables;
	// Monomorphization: each unique combination of runtime argument types and
	// compile-time parameter values gets its own instantiation.
	std::map<InstantiationKey, Instantiation> instantiations;
	// the start and end index of this section in compiled lines.
	int startLineIndex, endLineIndex;
	// count of unresolved pattern references + unresolved child sections
	int unresolvedCount = 0;
	// whether all pattern definitions in this section are resolved
	bool patternDefinitionsResolved = false;
	// Count of body references containing each VariableLike text.
	// Shared across all definitions in this section since they share the same body.
	// When a count reaches 0, that VL element can be classified as text (Other)
	// without waiting for all body references to resolve.
	std::unordered_map<std::string, int> variableLikeCounts;
	// whether this is a flex (inlined at call site instead of function call)
	bool isFlex = false;
	std::shared_ptr<DataSectionDefinition> dataSection;
	Section *dataFieldOwner{};
	DataBodyField *dataField{};
	VariableReference *receiverParameter{};
	DefinitionReturnContract returnContract = DefinitionReturnContract::Inferred;
	// whether this sections patterns can be called from other files
	bool isLocal = false;
	// whether this function must be emitted through a stable callable wrapper
	bool isExposed = false;
	// Conversion definitions execute like functions but are indexed in a
	// separate unary pattern tree so they cannot be called as source patterns.
	bool isConversion = false;
	bool isImplicitConversion = false;
	// list of variable names declared as global in this function (from globals: section)
	std::vector<std::string> globalVariables;
	// precedence declarations: patterns that this definition evaluates before/after
	std::vector<std::string> beforePatterns, afterPatterns;
	PatternAssociativity associativity = PatternAssociativity::Unspecified;
	// Rules targeting this class or function, including blocks declared inside its body.
	ScopeRules scopeRules;
	void collectPatternReferencesAndSections(
		std::list<PatternReference *> &bodyReferences, std::list<PatternReference *> &globalReferences,
		std::list<Section *> &sections, bool insideDefinition = false
	);
	virtual bool processLine(ParseContext &context, CodeLine *line);
	virtual Section *createSection(ParseContext &context, CodeLine *line);
	virtual bool finalize(ParseContext &context);
	// Whether the enclosing body executes this section's lines when it reaches the opening line. Definitions and
	// scope rule blocks only declare.
	virtual bool runsInEnclosingBody() const { return true; }
	virtual bool isValueExpressionContext() const { return false; }
	Expression *
	detectPatterns(ParseContext &context, Range range, SectionType patternType, bool registerPatternReferences = true);
	Expression *detectPatternsRecursively(
		ParseContext &context, Range range, StringHierarchy *node, SectionType patternType,
		bool registerPatternReferences = true
	);
	void addVariableReference(ParseContext &context, VariableReference *reference);
	void registerExplicitVariableName(const std::string &name, const Range &declarationRange);
	void searchParentPatterns(ParseContext &context, VariableReference *reference);
	void indexExplicitParameters(PatternDefinition &definition);
	bool canPromoteImplicitParameter(const PatternDefinition &definition, const DefinitionPatternElement &element) const;
	std::vector<Range> patternParameterCandidateRanges(const std::string &name) const;
	VariableReference *resolvePatternParameterBinding(ParseContext &context, const std::string &name, const Range &useRange);
	void addPatternReference(PatternReference *reference);
	void incrementUnresolved();
	void decrementUnresolved();

	// Check if this section is a descendant of (nested inside) another section
	bool isDescendantOf(Section *ancestor);

	// Find a Variable by name in this section or parent scopes
	Variable *findVariable(const std::string &name);
	// Find the variable visible by name at a source position, before later explicit declarations take effect.
	Variable *findVariable(const std::string &name, const Range &useRange);
	// Find the variable with this exact resolved binding identity.
	Variable *findVariable(const VariableReference *reference);

	// The line that opens this section (e.g. "loop 10 times:")
	CodeLine *openingLine{};

	static bool isDefinitionBodySectionType(SectionType sectionType) {
		return sectionType == SectionType::Get || sectionType == SectionType::Replacement;
	}

	// Nested definitions own independent locals and instantiations. Only blocks
	// executed by this scope share its variable-state lifetime.
	template <typename Visitor> bool forEachExecutionSection(Visitor &&visitor) {
		if (!visitor(this))
			return false;
		for (Section *child : children) {
			if (child->runsInEnclosingBody() && !child->forEachExecutionSection(visitor))
				return false;
		}
		return true;
	}

	template <typename Visitor> bool forEachDefinitionBodySection(Visitor &&visitor) {
		if (!patternDefinitions.empty()) {
			for (Section *child : children) {
				if (!child || !isDefinitionBodySectionType(child->type))
					continue;
				if (!visitor(child))
					return false;
			}
			return true;
		}
		return visitor(this);
	}

	template <typename Visitor> bool forEachDefinitionBodySection(Visitor &&visitor) const {
		if (!patternDefinitions.empty()) {
			for (const Section *child : children) {
				if (!child || !isDefinitionBodySectionType(child->type))
					continue;
				if (!visitor(child))
					return false;
			}
			return true;
		}
		return visitor(this);
	}

	virtual std::string toString() const { return openingLine ? std::string(openingLine->patternText) : "main"; }
};

template <typename ReadCompileTimeFn>
inline std::optional<InstantiationKey> findMatchingInstantiationKey(
	Section *section, const std::vector<std::pair<std::string, Expression *>> &paramBindings,
	const std::vector<DataType> &argTypes, ReadCompileTimeFn &&readCompileTime
) {
	if (!section)
		return std::nullopt;
	for (const auto &[candidateKey, instantiation] : section->instantiations) {
		if (candidateKey.argumentTypes != argTypes)
			continue;
		if (buildInstantiationKey(instantiation.requiredCompileTimeParameters, paramBindings, argTypes, readCompileTime) ==
			candidateKey) {
			return candidateKey;
		}
	}
	return std::nullopt;
}
