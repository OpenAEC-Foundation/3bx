#pragma once
#include "bindingResolution.h"
#include "bodyCheckMode.h"
#include "codeLine.h"
#include "compilerUtils.h"
#include "diagnostic.h"
#include "inferenceReadOwner.h"
#include "lsp/fileSystem.h"
#include "patternMatch.h"
#include "patternTreeNode.h"
#include "section.h"
#include "sourceOwner.h"
#include "syntaxConfig.h"
#include "variableStorage.h"
#ifndef __EMSCRIPTEN__
#include "storageScopeOriginIndex.h"
#endif
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stack>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace llvm {
class AllocaInst;
class LLVMContext;
class Module;
class IRBuilderBase;
class Value;
class Constant;
class GlobalVariable;
class Function;
class SwitchInst;
class BasicBlock;
class DIBuilder;
class DICompileUnit;
class DICompositeType;
class DIFile;
class DIScope;
class TargetMachine;
} // namespace llvm

struct CallableFunctionMatch;
struct InferenceContext;
struct InferenceProductHooks;

struct VariableBindingHooks;
struct SourcePreparationHooks;
struct SourceTransformHooks;

struct ParseContext {
	enum class InferenceReuseUse { RuntimeCall, ConstantCall, Callable, SymbolicReference };
	struct IncrementalFunctionRequest {
		Section *section;
		std::vector<std::string> parameterNames;
		InstantiationKey key;
		std::unordered_set<std::string> requiredCompileTimeParameters;
		std::vector<std::vector<CompileTimeValue>> observedArguments;
		PatternDefinition *definition = nullptr;
	};
	struct IncrementalConstraintValue {
		TypeConstraint constraint;
		DataType parameterType;
	};
	struct IncrementalConstraintQuery {
		enum class State { Pending, Ready, Failed, Blocked };
		std::string identity;
		std::string text;
		State state = State::Pending;
		int pass = 0;
		std::optional<IncrementalConstraintValue> value;
		std::unordered_set<const Section *> dependencies;
		std::vector<Diagnostic> diagnostics;
		bool reusable = false;
		bool readsReused = false;
	};
	struct RestoredBodyReference {
		PatternReference *reference;
		std::unique_ptr<PatternMatch> match;
		std::optional<std::tuple<PatternElement, int, int>> variable;
	};

	struct ShaderUniform {
		std::string name;
		std::uint32_t binding = 0;
		DataType type;
		Range range;
	};
	struct ShaderVertexInput {
		std::string name;
		std::uint32_t location = 0;
		DataType type;
		Range range;
	};
	struct ShaderInterpolant {
		std::string name;
		std::uint32_t location;
		DataType type;
		std::string interpolation;
		Range range;
	};

	struct SectionFlexBodyFrame {
		Section *definitionSection = nullptr;
		InstantiatedSectionBody *definitionBody = nullptr;
		Section *bodySection = nullptr;
		InstantiatedSectionBody *instantiatedBody = nullptr;
		Expression *openingExpression = nullptr;
		llvm::BasicBlock *exitBlock = nullptr;
		llvm::BasicBlock *branchBackBlock = nullptr;
		llvm::BasicBlock *continuationBlock = nullptr;
		bool bodyEmitted = false;
	};

	struct ManagedStorageState {
		llvm::Value *address{};
		llvm::Value *initializedAddress{};
		DataType type;
		Section *ownerSection{};
	};

	enum class ShaderStage { Fragment, Vertex, Compute };
	enum class OptimizationSize { None, Size, Smallest };
	enum class FloatingPointContract { Off, Fast };

	// Installed only while pattern resolution owns the reference queues and
	// definition-to-reference index. Indexed pattern elements may be changed
	// only through this transaction.
	std::function<void(PatternDefinition &, const std::function<void()> &)> indexedPatternDefinitionMutation;
	// Installed by native incremental builds while the frontend is being compiled.
	std::function<std::optional<PatternMatch *>(PatternReference *, MatchOptions, MatchDependencies *)> reuseMatcherResult;
	std::function<void(PatternReference *, MatchOptions, const PatternMatch *, const MatchDependencies *)> recordMatcherResult;
	std::function<void(PatternReference &)> commitMatcherResult;
	std::function<void(std::list<PatternReference *> &)> prepareDeferredMatcherReplay;
	std::function<std::vector<RestoredBodyReference>(std::list<PatternReference *> &)> restoreDeferredBodyUnits;
	std::function<bool(const Section *)> deferredBodyResolution;
	std::function<void(Section *)> demandBodyResolution;
	// Cold body syntax stays pending until an inference consumer needs the body.
	std::unordered_map<const Section *, std::list<PatternReference *>> pendingBodyMatches;
	std::unordered_map<const Section *, std::list<PatternReference *>> pendingExecutionMatches;
	std::unordered_map<const Section *, size_t> pendingExecutionMatchCounts;
	std::unordered_map<const Section *, std::vector<Diagnostic>> failedBodyMatches;
	std::function<void(const Section &)> publishMatchedBody;
	bool matchingBodyOnDemand = false;
	bool hasPendingBodyMatches(const Section *scope) const;
	bool matchBodyOnDemand(Section *body);
	bool hasPendingExecutionMatches(const Section *scope) const;
	bool hasIncompleteMatching(const Section *owner) const;
	bool matchExecutionOnDemand(Section *section);
	void materializeExecutionBody(InstantiatedSectionBody &body);
	std::function<std::optional<std::vector<PatternDefinition *>>(CodeLine *)> deferredHeaderDefinitions;
	std::function<void(PatternReference *)> restoredBodyReference;
	std::function<void(PatternDefinition &)> demandBodiesForDefinition;
	std::map<const void *, std::function<void(Section &)>> bodyBindingObservers;
	void restoreBodyReference(RestoredBodyReference result);
	std::vector<PatternDefinition *> sourceDefinitions(CodeLine *line);
	std::function<void()> prepareSourceOutlines;
	std::unordered_map<const Section *, RetainedSourceOwner> retainedSourceOwners;
	bool sourceReferencesReady = false;
	std::function<void(Section *, std::vector<PatternReference *>)> sourceOwnerReferencesPublished;
	void publishSourceVariableReferences();
	void materializeSourceOwnerReferences(Section *owner);
	std::function<void(const std::vector<PatternReference *> &)> preparePrecedenceMatcherReplay;
	std::function<std::vector<Section *>(std::unordered_set<const PatternReference *> &)> selectCachedBodiesForResolutionReuse;
	std::function<std::vector<Section *>()> invalidateCachedClassifications;
	size_t cachedBodyResolutionReferencesSkipped = 0;
	std::function<bool(Section &)> reuseInitialVariableLikeCounts;
	std::function<void(const std::list<Section *> &)> recordInitialVariableLikeCounts;
	size_t variableLikeCountUnitsReused = 0;
	// Query products survive an incomplete constraint stage. Unvisited queries
	// remain pending; completed values and terminal errors retain their reads.
	bool collectedConstraintQueries = false;
	std::vector<IncrementalConstraintQuery> priorConstraintQueries;
	std::vector<IncrementalConstraintQuery> constraintQueries;
	// A stage query retains every selected diagnostic before display suppression.
	std::vector<Diagnostic> *activeDiagnosticProduct = nullptr;
	size_t constraintProbesReused = 0;
	size_t constraintProbesRun = 0;
	size_t constraintValuesReused = 0;
	size_t constraintExpressionsReused = 0;
	// Type queries can affect inference even when the trial that read them was rejected.
	std::function<
		void(const InferenceReadOwner &, const lsp::SourceFile &, std::string_view, const std::vector<CallableFunctionMatch> &)>
		recordCallableLookup;
	std::function<
		void(const InferenceReadOwner &, const Section &, const std::optional<std::shared_ptr<const VariableStorageScope>> &)>
		recordInferenceDependency;
	std::function<void(
		const InferenceReadOwner &, const Section &, const std::shared_ptr<const VariableStorageScope> &,
		const std::vector<CompileTimeValue> &, const CompileTimeValue &
	)>
		recordInferenceValue;
	// Parse cache entries contain only unresolved syntax. Restored executable
	// expressions register references; temporary type expressions keep them local.
	std::function<Expression *(Section *, Range, SectionType, bool)> reuseParsedExpression;
	std::function<bool(Section *, CodeLine *, SectionType)> deferParsedLine;
	std::vector<std::unique_ptr<BodySyntaxProduct>> sourceSyntaxProducts;
	bool sourceSyntaxResolutionComplete = false;
	std::function<void(CodeLine *, Expression *)> sourceExpressionPublished;
	std::function<void(Range, SectionType, bool, const Expression *)> recordParsedExpression;
	std::function<void(Range, SectionType)> retainParsedTemporaryExpression;
	std::function<bool(Range, std::vector<DefinitionPatternElement> &)> reuseParsedDefinition;
	std::function<void(Range, const std::vector<DefinitionPatternElement> &)> recordParsedDefinition;
	// Native incremental builds may import a previously generated function body
	// after this compilation has inferred its current types and selected calls.
	std::function<bool(Section *, Instantiation &, llvm::Function *)> reuseGeneratedFunction;
	std::function<bool(
		Section *, const InstantiationKey &, Instantiation &, InferenceReuseUse, InferenceContext *,
		const std::vector<CompileTimeValue> *
	)>
		reuseInferredInstantiation;
	std::function<bool(Section *, Instantiation &, InferenceContext *)> restoreInferredBody;
	size_t functionBodyInferencePasses = 0;
	size_t uniqueGroupingTrialsSkipped = 0;
	size_t inferenceFailuresReused = 0;
	size_t sourceBodyClones = 0;
	size_t sourceFunctionBodyClones = 0;
	size_t sourceBodyExpressionsCloned = 0;
	double sourceBodyCloneMilliseconds = 0;
	size_t inferenceBodiesLoaded = 0;
	size_t bodySourceAnchorOwnersIndexed = 0, bodySourceAnchorLinesIndexed = 0;
	double inferenceBodyLoadMilliseconds = 0;
	std::function<void(ParseContext &, const std::function<bool(const IncrementalFunctionRequest &)> &)>
		runIncrementalPreinference;
	std::function<void()> activateIncrementalReplacements;
	std::vector<IncrementalFunctionRequest> incrementalReplacementFunctions;
	bool reuseRootExecution = false;
	std::function<void(Section *, const InstantiationKey &, llvm::Function *, bool)> recordGeneratedFunction;
	std::function<bool(ParseContext &)> importReusedFunctions;
	std::array<double, 4> frontendStageMilliseconds{};
	std::array<double, 6> inferenceStageMilliseconds{};
	double resolutionSetupMilliseconds = 0;
	double resolutionDefinitionMilliseconds = 0;
	double resolutionBodyMilliseconds = 0;
	double resolutionPrecedenceMilliseconds = 0;
	double resolutionRematchMilliseconds = 0;
	double resolutionCandidateCollectionMilliseconds = 0;
	double resolutionCandidateSortMilliseconds = 0;
	double resolutionReplaySetupMilliseconds = 0;
	double resolutionCandidateMatchMilliseconds = 0;
	size_t bodyResolutionReferenceVisits = 0;
	size_t bodyResolutionUnitsReused = 0;
	size_t bodyResolutionUnitsDeferred = 0, bodyResolutionUnitsDemanded = 0;
	size_t bodyResolutionReferencesRestored = 0;
	size_t bodyResolutionMatchCacheHits = 0;
	size_t bodyResolutionMatchComputations = 0;
	size_t bodyReferencesDeferredToInference = 0, bodyReferencesMatchedOnDemand = 0;
	size_t variableLikeCountReferencesScanned = 0;
	size_t patternPrecedenceGraphEdges = 0;
	size_t precedenceRematches = 0;
	size_t pureValueSummaryHits = 0;
	size_t preinferredPureValuesChecked = 0;
	// On-demand signature probes are scoped to this compilation and never committed.
	std::set<std::tuple<PatternDefinition *, size_t, size_t>> activePatternConstraintProbes;
	std::map<std::tuple<PatternDefinition *, size_t, size_t>, TypeConstraint> provisionalConstraintDomains;
	// Highest compilation phase that completed successfully.
	// Guarantees by stage:
	// - NotStarted: no compiler-owned artifacts are guaranteed to exist.
	// - ImportedFiles: importedFiles, mainSourceFile, codeLines, and diagnostics gathered during file loading are valid.
	// - AnalyzedSections: mainSection exists and the section tree / CodeLine.section assignments are valid.
	// - IndexedPatternDefinitions: signature discovery has settled the declaration tree.
	// - ResolvedFunctionPatterns: pattern definitions and references inside definition bodies are valid.
	// - ResolvedGlobalPatterns: top-level pattern references are also valid.
	// - ResolvedPatternPrecedence: syntax families and their precedence partial order are valid.
	// - ResolvedPatterns: patternTrees, pattern definitions, variable references, and pattern matches are valid.
	// - Validated: validation diagnostics that depend on resolved symbols have been emitted.
	// - InferredTypes: inferred expression / variable / return types are valid for the compiled program.
	enum class CompilationStage {
		NotStarted,
		ImportedFiles,
		AnalyzedSections,
		IndexedPatternDefinitions,
		ResolvedFunctionPatterns,
		ResolvedGlobalPatterns,
		ResolvedPatternPrecedence,
		ResolvedPatterns,
		Validated,
		InferredConstraints,
		InferredTypes,
	};
	enum class SourceTokenKind {
		Keyword,
		Variable,
		Number,
		String,
		PatternReference,
	};

	struct SourceTokenAnnotation {
		Range range;
		SourceTokenKind kind;
		SectionType referencedPatternType = SectionType::Function;
	};

	struct Options {
		std::string inputPath;
		std::string outputPath;
		bool emitLLVM = false;
		bool emitObject = false;
		bool emitWASM = false;
		bool emitSPIRV = false;
		bool noMain = false;
		ShaderStage shaderStage = ShaderStage::Fragment;
		int optimizationLevel = 2; // 0-3, corresponds to -O0 through -O3
		OptimizationSize optimizationSize = OptimizationSize::None;
		bool fastMath = false;
		FloatingPointContract floatingPointContract = FloatingPointContract::Off;
		std::optional<FloatingPointContract> explicitFloatingPointContract;
		std::optional<bool> loopVectorization;
		std::optional<bool> slpVectorization;
		std::optional<bool> loopUnrolling;
		std::string targetCPU = "generic";
		std::string targetTuneCPU;
		std::string targetFeatures;
		bool hasExplicitTargetConfiguration = false;
		// Maximum iterations for resolving pattern references and sections.
		// Pattern resolution is iterative: each pass resolves patterns that become unambiguous
		// when other patterns are resolved. 256 iterations is sufficient for deeply nested patterns.
		int maxResolutionIterations = 256;
		bool emitDebugInfo = false;
		bool traceExecution = false;
		BodyCheckMode bodyCheckMode = BodyCheckMode::All;
	} options;

	// LLVM

	// File system for reading source files (imports)
	// Owned by ParseContext so cached SourceFile objects outlive compilation
	std::unique_ptr<lsp::FileSystem> fileSystem;
	// Each run target has its own declarations, diagnostics and type inference.
	std::map<std::string, std::unique_ptr<ParseContext>> runPrograms;
	ParseContext *runParent = nullptr;
	std::set<std::string> runInputPaths;

	// LLVM codegen state (initialized in codegen.cpp)
	llvm::LLVMContext *llvmContext{};
	llvm::Module *llvmModule{};
	llvm::IRBuilderBase *llvmBuilder{};
	std::unique_ptr<llvm::TargetMachine> targetMachine;
	std::string resolvedTargetTuneCPU;
	llvm::Function *mainLLVMFunction{};
	std::unordered_map<const Section *, std::string> functionSymbolIdentities;
	llvm::BasicBlock *mainCleanupBlock{};
	llvm::AllocaInst *mainReturnStorage{};
	llvm::GlobalVariable *commandLineArgumentCountGlobal{};
	llvm::GlobalVariable *commandLineArgumentValuesGlobal{};

	// Debug info (initialized when emitDebugInfo is true, not for SPIR-V)
	llvm::DIBuilder *diBuilder{};
	llvm::DICompileUnit *diCompileUnit{};
	std::unordered_map<std::string, llvm::DIFile *> diFiles;
	std::map<std::pair<ClassDefinition *, int>, llvm::DICompositeType *> classDebugTypes;
	llvm::DIScope *currentDebugScope{};

	// Temporary codegen bindings (pushed/popped during generation).
	// Function parameters use declaration identity so local shadows cannot alias them.
	std::unordered_map<VariableReference *, llvm::Value *> codegenParameterBindings;
	std::unordered_set<VariableReference *> codegenParameterDefinitions;
	llvm::Value *managedLifecycleValueBinding{};
	// Flex binding stack for flex expansion and variable resolution across nested flex scopes.
	BindingFrameStack flexBindingFrames;
	// Current body section for flex expansion (used by loop intrinsics to store loop info)
	Section *currentBodySection{};
	InstantiatedSectionBody *currentBodyInstantiation{};
	InstantiatedSectionBody *currentInstantiatedSectionBody{};
	// Active flex definition sections currently being expanded (outermost to innermost).
	// Used by execute-body ownership resolution when the intrinsic is wrapped through helper flexes.
	std::vector<Section *> activeFlexDefinitionStack;
	// Source sections for active flex call sites (outermost to innermost). This preserves
	// caller ownership when helper flexes wrap ownership-sensitive intrinsics.
	std::vector<Section *> flexCallSiteSectionStack;
	// Source ranges of the flex pattern calls currently being expanded, so
	// diagnostics from intrinsics inside flex replacement bodies can point at
	// the caller's line instead of the library definition.
	std::vector<Range> flexCallSiteRangeStack;
	// Active section-flex call frames. `execute body` resolves against this stack by
	// source ownership so nested section-flex expansions can emit the correct caller body.
	std::vector<SectionFlexBodyFrame> sectionFlexBodyFrames;
	// Current monomorphized function instantiation during codegen (for compile-time constants in conditions).
	const Instantiation *currentCodegenInstantiation{};
	// Most-refined type of each variable in the active monomorphized function or flex expansion.
	std::map<VariableStorageKey, DataType> finalizedVariableTypes;
	std::map<VariableStorageKey, llvm::Value *> variableStorage;
	// Current switch statement being built (set by "switch" intrinsic, used by "case" intrinsic)
	llvm::SwitchInst *currentSwitchInst{};
	llvm::BasicBlock *currentSwitchExitBlock{};
	// Switches whose default block was already claimed by an `otherwise`
	// branch; keyed by identity so scoped state restoration cannot revive it.
	std::unordered_set<llvm::SwitchInst *> switchesWithDefaultCase;
	// For each `if` chain, keyed by the block where code after the chain continues: the block that the
	// last condition's false edge enters. `else if` and `else` nest their selection on that edge.
	std::unordered_map<llvm::BasicBlock *, llvm::BasicBlock *> ifChainFalseTargets;
	// Global variables (module-level, accessible across all DynLex files in the program)
	std::unordered_map<std::string, llvm::GlobalVariable *> globalLLVMVariables;
	// Only module constants can be shared between generated functions.
	std::unordered_map<const Expression *, llvm::Constant *> dataLLVMValues;
	// Constants or owning stack slots, scoped to the generated function.
	std::unordered_map<const Expression *, llvm::Value *> localDataLLVMValues;
	unsigned staticReferenceDepth = 0;
	std::unordered_map<const Expression *, llvm::GlobalVariable *> staticLLVMValues;
	// A dynamic place keeps its evaluated address across control-flow edges.
	struct SubjectStorage {
		llvm::Value *storage;
		llvm::Type *storedAddressType{};
	};
	std::unordered_map<const Expression *, SubjectStorage> subjectStorage;
	// Runtime storage that owns values with class-defined or recursively derived
	// lifecycle behavior. Locals are scoped per generated function; globals are
	// released from main after all user code has completed.
	std::vector<ManagedStorageState> managedLocalStorage;
	std::vector<ManagedStorageState> managedGlobalStorage;
	// Return paths are emitted after the complete function's storage is known.
	// A later subject assignment may still own a value from a preceding loop pass.
	std::vector<ManagedStorageState> managedFunctionStorage;
	llvm::BasicBlock *managedReturnBlock{};
	llvm::Value *managedReturnStorage{};

	// Libraries required for linking (collected from @intrinsic("call", ...) calls)
	std::unordered_set<std::string> requiredLibraries;

	// String constants (maps string content to global variable)
	std::unordered_map<std::string, llvm::GlobalVariable *> stringConstants;

	// Shader uniforms used by the selected stage, with explicit descriptor-set-zero bindings.
	std::vector<ShaderUniform> shaderUniforms;
	std::vector<ShaderResourceValue> shaderResources;
	std::vector<ShaderVertexInput> shaderVertexInputs;
	std::vector<ShaderInterpolant> shaderInterpolants;

	// imported source files by path (also prevents circular imports)
	std::unordered_map<std::string, lsp::SourceFile *> importedFiles;
	// Each import path points to the source selected by the compiler, including repeated imports.
	std::vector<std::pair<Range, lsp::SourceFile *>> importDefinitions;
	// The main source file (the one passed on the command line)
	lsp::SourceFile *mainSourceFile{};
	// Owns transformed/imported logical lines used throughout compilation.
	std::vector<std::unique_ptr<CodeLine>> ownedCodeLines;
	// all code lines in 'chronological' order: imported code lines get put before the import statement
	std::vector<CodeLine *> codeLines;
	std::vector<Diagnostic> diagnostics;
	CompilationStage compilationStage = CompilationStage::NotStarted;
	Section *mainSection{};
	// Rules stated by `in this file` blocks, per source file.
	std::unordered_map<const lsp::SourceFile *, ScopeRules> fileScopeRules;
	// Warnings about code that a number rule widened or that contradicts an absolute rule. They are reported once
	// inference has settled, keeping only the outermost of nested phrases.
	struct ScopeRuleWarning {
		std::string key;
		Range range;
		Range ruleRange;
		std::vector<std::pair<std::string, std::string>> placeholders;
	};
	std::vector<ScopeRuleWarning> scopeRuleWarnings;
	// for each section type, we store a tree with patterns, leading to sections.
	// we use global pattern trees which can store multiple end nodes (exclusion based).
	// this is to prevent having to search all pattern trees of every scope, or merging trees per scope.
	PatternTreeNode *patternTrees[(int)SectionType::Count]{};
	// In-memory only. A restored miss can be retried if the index changes during this resolution.
	size_t patternIndexRevision = 0;
	std::vector<std::unique_ptr<PatternFamily>> patternFamilies;
	// Incremented when precedence families are rebuilt during pattern resolution.
	std::uint64_t patternPrecedenceRevision = 0;
	// variable references that don't correspond to any pattern element
	std::unordered_map<std::string, std::list<VariableReference *>> unresolvedVariableReferences;
	// Owns all VariableReference instances for this compilation.
	// Other structures keep non-owning raw pointers into this arena.
	std::vector<std::unique_ptr<VariableReference>> ownedVariableReferences;
	// Temporary constraint matches retain absent-name lookups separately from
	// source declarations. Selected unbound references are diagnosed by inference.
	std::unordered_map<const VariableReference *, Section *> unboundConstraintVariableScopes;
	std::vector<std::shared_ptr<ExpressionStorage>> restoredBodyExpressionArenas;
	std::vector<std::unique_ptr<PatternReference>> restoredBodyPatternReferences;
	// Explicit source captures are parsed before pattern definitions. Register
	// their references after definition parameters have been indexed.
	std::vector<VariableReference *> pendingExplicitVariableReferences;
	VariableBindingHooks *variableBindingHooks = nullptr;
	// A conversion source is usable only while its selected call storage lives.
	// Failed trials and replaced bodies expire these entries before finalization.
	std::unordered_set<std::string> emittedDiagnosticKeys;
	bool incrementalPreinferenceActive = false;
	std::shared_ptr<const VariableStorageScope> preinferenceDiagnosticRoot;
	std::unordered_set<const DiagnosticPublication *> preinferencePublications;
	std::map<std::string, std::shared_ptr<DiagnosticPublication>> inferenceDiagnosticPublications;
	std::map<
		std::shared_ptr<const VariableStorageScope>, std::vector<Diagnostic>,
		std::owner_less<std::shared_ptr<const VariableStorageScope>>>
		deferredInferenceDiagnostics;
	size_t preinferredDiagnosticsDeferred = 0;
	size_t deferredInferenceDiagnosticsPublished = 0;
	size_t inferenceDiagnosticUnitsRestored = 0;
	size_t inferenceDiagnosticRecordsRestored = 0;
	// variable names declared as global (collected from globals: sections)
	std::unordered_set<std::string> declaredGlobalVariables;
	// Parse-time source token annotations for metadata syntax that is not represented as normal functions.
	std::vector<SourceTokenAnnotation> sourceTokenAnnotations;
	SyntaxConfig builtinSyntax;
	SyntaxConfig projectSyntax;
	std::string builtinSyntaxConfigPath;
	std::string projectSyntaxConfigPath;
	SourcePreparationHooks *sourcePreparationHooks = nullptr;
	SourceTransformHooks *sourceTransformHooks = nullptr;
	// prohibit copies
	ParseContext(ParseContext &) = delete;
	ParseContext();
	~ParseContext();
	bool hasCompleted(CompilationStage stage) const { return compilationStage >= stage; }
	void retainInferenceDiagnostic(const Diagnostic &diagnostic);
	[[gnu::noinline]] void addDiagnostic(Diagnostic diagnostic) {
		retainInferenceDiagnostic(diagnostic);
		const DiagnosticEmission *emission = diagnostic.emission.get();
		if (emission && emission->publication) {
			if (incrementalPreinferenceActive) {
				if (!preinferencePublications.insert(emission->publication.get()).second)
					return;
			} else {
				if (emission->publication->published)
					return;
				if (!emission->publication->identity.empty()) {
					auto [canonical, inserted] =
						inferenceDiagnosticPublications.try_emplace(emission->publication->identity, emission->publication);
					if (canonical->second->published)
						return;
					canonical->second->published = true;
				}
				emission->publication->published = true;
			}
		}
		if (emission && !emission->discriminator.empty()) {
			std::string key = std::to_string(reinterpret_cast<uintptr_t>(diagnostic.range.line)) + "|" +
							  std::to_string(diagnostic.range.start()) + "|" + std::to_string(diagnostic.range.end()) + "|" +
							  emission->discriminator;
			if (!emittedDiagnosticKeys.insert(std::move(key)).second)
				return;
		}
		if (emission && emission->publication && !incrementalPreinferenceActive)
			deferredInferenceDiagnosticsPublished++;
		diagnostics.push_back(std::move(diagnostic));
	}
	CodeLine *createCodeLine(
		lsp::SourceFile *sourceFile, int sourceFileLineIndex, std::string text, std::vector<SourceSlice> sourceSlices
	);
	// The caller owns immutable source text for this context's lifetime.
	CodeLine *createBorrowedSourceLine(lsp::SourceFile *sourceFile, int sourceFileLineIndex, std::string_view text);
	void addSourceToken(Range range, SourceTokenKind kind, SectionType referencedPatternType = SectionType::Function) {
		sourceTokenAnnotations.push_back({range, kind, referencedPatternType});
	}
	void printDiagnostics();
	PatternMatch *match(
		PatternReference *reference, MatchOptions options = {}, MatchDependencies *dependencies = nullptr,
		bool countBodyResolution = false
	);
	bool registerShaderUniform(std::string uniformName, std::uint32_t binding, DataType type, Range range);
	bool registerShaderResource(ShaderResourceValue resource, Range range);
	void registerShaderVertexInput(std::string name, std::uint32_t location, DataType type, Range range);
	bool registerShaderInterpolant(ShaderInterpolant interpolant);
	VariableReference *createVariableReference(Range range, const std::string &name);
	std::shared_ptr<ExpressionAllocationStats> expressionAllocationStats = std::make_shared<ExpressionAllocationStats>();
	std::uint64_t expressionInferenceRevision = 0;
	std::shared_ptr<ExpressionStorage> createExpressionStorage();
	std::unordered_map<InstantiatedSectionBody *, std::shared_ptr<InstantiatedSectionBody>> capturedExpressionBodies;
	void retainCapturedExpressionBody(Expression *expression);
	Expression *cloneExpressionTree(Expression *expression, ExpressionStorage &storage, bool preserveInferenceMetadata = false);
	std::shared_ptr<InstantiatedSectionBody> cloneSectionBody(
		Section *section, bool preserveInferenceMetadata = false, InstantiatedSectionBody *parentBody = nullptr,
		std::shared_ptr<const VariableStorageScope> storageScope = {}
	);

	InferenceProductHooks *inferenceProducts = nullptr;
	std::shared_ptr<const GroupingProduct> rootGroupingProduct;
	InferenceInstanceSet availableInferenceInstances;
	std::map<std::pair<Section *, InstantiationKey>, std::shared_ptr<const VariableStorageScope>> instantiationStorageScopes;
	std::map<std::string, std::shared_ptr<const VariableStorageScope>> logicalInstantiationScopes;
	std::map<const VariableStorageScope *, std::string> frozenStorageIdentities;
	std::shared_ptr<const VariableStorageScope> storageScopeForInstantiation(Section *section, const InstantiationKey &key);
	void refineInstantiationStorageScope(Section *section, const InstantiationKey &before, const InstantiationKey &after);
	std::map<
		std::tuple<std::shared_ptr<const VariableStorageScope>, const Expression *, size_t>,
		std::shared_ptr<const VariableStorageScope>>
		invocationStorageScopes;
#ifndef __EMSCRIPTEN__
	struct StorageScopeOrigins {
		StorageScopeOriginIndex<decltype(instantiationStorageScopes)> instantiations;
		StorageScopeOriginIndex<decltype(invocationStorageScopes)> invocations;
	};
	std::unique_ptr<StorageScopeOrigins> storageScopeOrigins;
	void discardStorageScopes(const std::set<const VariableStorageScope *> &scopes);
#endif
	std::shared_ptr<const VariableStorageScope> storageScopeForInvocation(
		const Expression *expression, size_t iteration = 0, std::shared_ptr<const VariableStorageScope> parentScope = {}
	);
};

// Extract the body expression and parameter bindings from a flex PatternCall.
// If expr is a PatternCall to a flex section, returns the flex body's last expression
// and fills outBindings with parameter name → call-site argument expression.
// Returns nullptr if expr is not a flex PatternCall. Does not modify any binding stack —
// the caller decides how to apply the bindings (push onto codegen stack, or pass explicitly).
// Return every authored canonical path represented by one structural trie
// match. Callers must either evaluate all entries or use the path selected
// during overload inference; choosing the first entry loses choice semantics.
inline std::vector<size_t>
matchingPatternPathIndices(const std::vector<PatternTreeNode *> &nodesPassed, const PatternDefinition *definition) {
	requireCompilerInvariant(definition != nullptr, "matched path lookup requires a definition");
	requireCompilerInvariant(
		definition->indexedPaths.size() == definition->indexedNodePaths.size(),
		"matched path lookup requires complete indexed path metadata"
	);
	std::vector<size_t> pathIndices;
	for (size_t pathIndex = 0; pathIndex < definition->indexedNodePaths.size(); pathIndex++) {
		if (definition->indexedNodePaths[pathIndex] == nodesPassed)
			pathIndices.push_back(pathIndex);
	}
	requireCompilerInvariant(!pathIndices.empty(), "matched pattern nodes do not identify an indexed definition path");
	return pathIndices;
}

template <typename OnPatternParameterNameFn>
inline void forEachPatternParameterName(
	PatternDefinition *definition, size_t pathIndex, OnPatternParameterNameFn &&onPatternParameterName
) {
	requireCompilerInvariant(definition != nullptr, "pattern parameter traversal requires a definition");
	requireCompilerInvariant(
		pathIndex < definition->indexedPaths.size() && pathIndex < definition->indexedNodePaths.size(),
		"pattern parameter traversal received an invalid indexed path"
	);
	const auto &elements = definition->indexedPaths[pathIndex];
	const auto &nodes = definition->indexedNodePaths[pathIndex];
	requireCompilerInvariant(elements.size() == nodes.size(), "indexed pattern path metadata has the wrong size");
	for (size_t elementIndex = 0; elementIndex < elements.size(); elementIndex++) {
		const PatternElement &element = elements[elementIndex];
		if (element.type != PatternElement::Type::Variable)
			continue;
		onPatternParameterName(element.text, nodes[elementIndex], element.startPos);
	}
}

template <typename OnPatternBindingFn>
inline void forEachPatternCallBindingOnPath(
	Expression *expr, PatternDefinition *definition, size_t pathIndex, OnPatternBindingFn &&onPatternBinding
) {
	requireCompilerInvariant(
		expr && definition && expr->patternMatch, "pattern call binding requires a matched expression and definition"
	);
	requireCompilerInvariant(
		pathIndex < definition->indexedNodePaths.size() &&
			definition->indexedNodePaths[pathIndex] == expr->patternMatch->nodesPassed,
		"pattern call binding path does not match the expression"
	);
	size_t argIndex = 0;
	forEachPatternParameterName(definition, pathIndex, [&](const std::string &parameterName, PatternTreeNode *, size_t) {
		requireCompilerInvariant(argIndex < expr->arguments.size(), "pattern call has fewer arguments than parameters");
		onPatternBinding(parameterName, expr->arguments[argIndex++]);
	});
	requireCompilerInvariant(argIndex == expr->arguments.size(), "pattern call has more arguments than parameters");
}

template <typename OnPatternBindingFn>
inline void forEachPatternCallBinding(Expression *expr, PatternDefinition *definition, OnPatternBindingFn &&onPatternBinding) {
	requireCompilerInvariant(
		expr && expr->selectedPatternDefinition == definition && expr->selectedPatternPathIndex.has_value(),
		"pattern call binding requires a selected definition path"
	);
	forEachPatternCallBindingOnPath(
		expr, definition, *expr->selectedPatternPathIndex, std::forward<OnPatternBindingFn>(onPatternBinding)
	);
}

inline VariableReference *findPatternParameterDefinition(PatternDefinition *definition, const std::string &parameterName) {
	if (!definition || !definition->section)
		return nullptr;
	auto definitionIt = definition->section->variableDefinitions.find(parameterName);
	if (definitionIt == definition->section->variableDefinitions.end())
		return nullptr;
	return normalizeBindingReference(definitionIt->second);
}

inline void collectPatternCallBindingPairs(
	Expression *expr, PatternDefinition *definition, std::vector<std::pair<std::string, Expression *>> &outBindings
) {
	forEachPatternCallBinding(expr, definition, [&](const std::string &parameterName, Expression *argumentExpression) {
		outBindings.push_back({parameterName, argumentExpression});
	});
}

inline void collectPatternCallBindingPairsForPath(
	Expression *expr, PatternDefinition *definition, size_t pathIndex,
	std::vector<std::pair<std::string, Expression *>> &outBindings
) {
	forEachPatternCallBindingOnPath(
		expr, definition, pathIndex, [&](const std::string &parameterName, Expression *argumentExpression) {
		outBindings.push_back({parameterName, argumentExpression});
	}
	);
}

inline void collectPatternCallBindings(Expression *expr, PatternDefinition *definition, BindingMap &bindings) {
	forEachPatternCallBinding(expr, definition, [&](const std::string &parameterName, Expression *argumentExpression) {
		bindings[parameterName] = argumentExpression;
	});
}

inline BindingFrame patternDeclarationBindingFrame(PatternDefinition *definition) {
	requireCompilerInvariant(definition && definition->section, "pattern binding scope requires a declaration section");
	BindingFrame frame;
	for (const auto &[name, reference] : definition->section->variableDefinitions)
		frame.declarations.emplace(name, normalizeBindingReference(reference));
	return frame;
}

inline void collectPatternCallBindings(Expression *expr, PatternDefinition *definition, BindingFrame &bindingFrame) {
	forEachPatternCallBinding(expr, definition, [&](const std::string &parameterName, Expression *argumentExpression) {
		bindingFrame.bindings[parameterName] = argumentExpression;
		if (VariableReference *parameterDefinition = findPatternParameterDefinition(definition, parameterName))
			bindingFrame.parameterBindings[parameterDefinition] = argumentExpression;
	});
}

inline void
pushPatternCallBindingScope(BindingFrameStack &bindingFrameStack, Expression *expression, PatternDefinition *definition) {
	BindingFrame bindings = patternDeclarationBindingFrame(definition);
	collectPatternCallBindings(expression, definition, bindings);
	pushBindingScope(bindingFrameStack, std::move(bindings));
}

inline ResolvedBindingLayers resolveExpressionBindingWithCallerScope(
	Expression *expression, const BindingFrameStack &bindingFrameStack, bool followReferences = true
) {
	if (!expression)
		return {nullptr, bindingFrameStack};
	if (expression->kind == Expression::Kind::Pending && expression->patternReference) {
		auto &elements = expression->patternReference->patternElements;
		if (elements.empty())
			elements = getPatternElements(expression->patternReference->pattern.text);
		if (elements.size() == 1 &&
			(elements[0].type == PatternElement::Type::Variable || elements[0].type == PatternElement::Type::VariableLike)) {
			return resolveNamedBindingWithCallerScope(elements[0].text, expression, bindingFrameStack);
		}
	}
	return resolveVariableBindingWithCallerScope(expression, bindingFrameStack, followReferences);
}

struct FlexBindingExpansion {
	PatternDefinition *definition{};
	Expression *bodyExpression{};
};

inline std::optional<FlexBindingExpansion> selectedFlexBindingExpansion(Expression *expression) {
	if (!expression || !expression->inferredFlexExpansion)
		return std::nullopt;
	return FlexBindingExpansion{expression->selectedPatternDefinition, expression->inferredFlexExpansion};
}

template <typename SelectFlexExpansionFn, typename StopFn>
inline ResolvedBindingLayers resolveThroughBindingLayers(
	Expression *expression, BindingFrameStack bindingFrameStack, SelectFlexExpansionFn &&selectFlexExpansion, StopFn &&stop,
	bool followReferences = true
) {
	std::unordered_set<Expression *> expandedFlexCalls;
	while (expression) {
		ResolvedBindingLayers bound = resolveExpressionBindingWithCallerScope(expression, bindingFrameStack, followReferences);
		if (bound.expression != expression) {
			expression = bound.expression;
			bindingFrameStack = std::move(bound.bindingFrameStack);
			continue;
		}

		if (stop(expression))
			break;
		std::optional<FlexBindingExpansion> expansion = selectFlexExpansion(expression);
		if (!expansion)
			break;
		requireCompilerInvariant(
			expansion->definition && expansion->definition->section && expansion->definition->section->isFlex &&
				expansion->bodyExpression,
			"binding traversal received an invalid flex expansion"
		);
		requireCompilerInvariant(
			expandedFlexCalls.insert(expression).second, "binding traversal encountered a cyclic flex expansion"
		);
		pushPatternCallBindingScope(bindingFrameStack, expression, expansion->definition);
		expression = expansion->bodyExpression;
	}
	return {expression, std::move(bindingFrameStack)};
}

template <typename SelectFlexExpansionFn>
inline ResolvedBindingLayers resolveThroughBindingLayers(
	Expression *expression, BindingFrameStack bindingFrameStack, SelectFlexExpansionFn &&selectFlexExpansion
) {
	return resolveThroughBindingLayers(
		expression, std::move(bindingFrameStack), std::forward<SelectFlexExpansionFn>(selectFlexExpansion), [](Expression *) {
		return false;
	}
	);
}

inline Expression *flexPatternBodyExpression(PatternDefinition *definition, bool *isOnlyExpression = nullptr) {
	if (!definition || !definition->section || !definition->section->isFlex)
		return nullptr;
	Expression *bodyExpression = nullptr;
	size_t expressionCount = 0;
	definition->section->forEachDefinitionBodySection([&](Section *bodySection) {
		for (CodeLine *line : bodySection->codeLines) {
			if (line && line->expression) {
				bodyExpression = line->expression;
				expressionCount++;
			}
		}
		return true;
	});
	if (isOnlyExpression)
		*isOnlyExpression = expressionCount == 1;
	return bodyExpression;
}

inline Expression *singleExpressionFlexFunctionOutcome(PatternDefinition *definition) {
	if (!definition || !definition->section || !definition->section->isFlex ||
		definition->section->type != SectionType::Function)
		return nullptr;
	Expression *outcomeExpression = nullptr;
	size_t expressionLineCount = 0;
	definition->section->forEachDefinitionBodySection([&](Section *bodySection) {
		for (CodeLine *line : bodySection->codeLines) {
			if (!line || !line->expression)
				continue;
			expressionLineCount++;
			if (!line->sectionOpening)
				outcomeExpression = line->expression;
		}
		return true;
	});
	return expressionLineCount == 1 ? outcomeExpression : nullptr;
}
