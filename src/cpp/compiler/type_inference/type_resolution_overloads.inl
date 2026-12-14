#include "expression_invocation_identity.h"
#include "knownConstantState.h"
#include "typeRefinementState.h"

static bool mergeArrayElementType(const DataType &current, const DataType &next, DataType &merged) {
	if (!current.isDeduced() || !next.isDeduced())
		return false;
	if (current == next) {
		merged = current;
		return true;
	}
	if (current.isNumeric() && next.isNumeric())
		return DataType::promoteArithmetic(current, next, merged);
	return false;
}

struct InferredArgumentScope;

// Wraps ParseContext with type validity tracking and trial mode for operand reordering.
// During reordering trials, diagnostics are suppressed and failures only affect the current trial.
struct InferenceContext {
	struct SubjectState {
		Expression *setter{};
		bool ambiguous = false;
		std::shared_ptr<const AddressProvenance> address{};
		// Saved execution state can outlive a replaced flex expansion. Keep
		// the setter and its lexical scopes alive through restoration/replay.
		std::shared_ptr<const std::vector<std::shared_ptr<InstantiatedSectionBody>>> bodyOwners{};

		static SubjectState assigned(Expression *expression) {
			SubjectState state{.setter = expression};
			if (expression->owningSectionBody) {
				auto owners = std::make_shared<std::vector<std::shared_ptr<InstantiatedSectionBody>>>();
				for (auto *body = expression->owningSectionBody; body; body = body->parentBody)
					owners->push_back(body->shared_from_this());
				state.bodyOwners = std::move(owners);
			}
			return state;
		}

		bool operator==(const SubjectState &other) const {
			return setter == other.setter && ambiguous == other.ambiguous &&
				   (address == other.address || (address && other.address && *address == *other.address));
		}
	};

	struct ExpressionFrame {
		Expression *expression;
		std::shared_ptr<const VariableStorageScope> owner;
		int ownerBase;
		bool operator==(const ExpressionFrame &) const = default;
	};

	struct TrialCodeLineGrouping {
		GroupingSnapshot grouping;
		GroupingState state;
		bool reusableTemplate = false;
		bool ambiguityChecked = false;
	};

	struct SectionFlexBodyInferenceFrame {
		Section *definitionSection{};
		InstantiatedSectionBody *definitionBody{};
		Section *bodySection{};
		InstantiatedSectionBody *instantiatedBody{};
		BindingFrameStack callerBindings;
		Expression *executeBodyCallSite{};
		std::optional<ExpressionInvocationIdentity> bodyTransferIdentity;
		bool bodyInferred = false;
		bool bodyFallsThrough = true;
	};
	struct StaticLoopFrame {
		bool required = false;
	};

	struct TrialJournal {
		struct BorrowedExpressionUndo {
			Expression *expression;
			Expression value;
		};
		enum class SectionInstantiationRetargetResult {
			Updated,
			MissingSourceRecord,
			SourceWasPreexisting,
			TargetAlreadyRecorded,
		};

		struct VariableUndo {
			Variable *variable;
			DataType type;
			Range typeOriginRange;
			std::string typeOriginFloatLiteralReplacement;
		};

		struct SectionInstantiationUndo {
			Section *section;
			InstantiationKey key;
			bool existed;
			Instantiation value;
		};

		struct InstantiationUndo {
			Instantiation *instantiation;
			std::unique_ptr<Instantiation> value;
		};

		// Trial value maps and grouping journals borrow pointers into discarded
		// bodies. Retain their storage until rollback/promotion finishes.
		std::vector<std::shared_ptr<InstantiatedSectionBody>> clonedBodies;
		std::vector<std::shared_ptr<ExpressionStorage>> expressionStorage;
		std::vector<VariableUndo> variableTypeUndo;
		std::vector<BorrowedExpressionUndo> borrowedExpressionUndo;
		std::unordered_set<Expression *> seenBorrowedExpressions;
		std::unordered_set<Variable *> seenVariables;
		std::vector<std::pair<ClassDefinition *, size_t>> classInstantiationSizes;
		std::vector<std::pair<ClassDefinition *, std::string>> classRequestInsertions;
		std::unordered_set<ClassDefinition *> seenClassDefinitions;
		std::vector<Section *> touchedSections;
		std::unordered_set<Section *> seenSections;
		std::vector<SectionInstantiationUndo> sectionInstantiationUndo;
		std::unordered_set<std::string> seenSectionInstantiations;
		std::vector<InstantiationUndo> instantiationUndo;
		std::unordered_set<Instantiation *> seenInstantiations;

		static std::string sectionInstantiationUndoId(Section *section, const InstantiationKey &key) {
			std::string keyString = std::to_string(reinterpret_cast<uintptr_t>(section)) + "|";
			for (const DataType &type : key.argumentTypes)
				keyString += encodeDataTypeForCacheKey(type) + ";";
			keyString += "|";
			for (const auto &[name, value] : key.compileTimeParameters) {
				keyString += name + "=";
				keyString += encodeCompileTimeValueForCacheKey(value);
				keyString += ";";
			}
			return keyString;
		}

		void recordVariableWrite(Variable *var) {
			if (!var || seenVariables.contains(var))
				return;
			seenVariables.insert(var);
			variableTypeUndo.push_back({var, var->type, var->typeOriginRange, var->typeOriginFloatLiteralReplacement});
		}

		void recordBorrowedExpressionWrite(Expression *expression) {
			visitExpressionTree(expression, [&](Expression *node) {
				if (seenBorrowedExpressions.insert(node).second)
					borrowedExpressionUndo.push_back({node, *node});
				return false;
			});
		}

		void recordClassInstantiationAppend(ClassDefinition *classDef) {
			if (!classDef || seenClassDefinitions.contains(classDef))
				return;
			seenClassDefinitions.insert(classDef);
			classInstantiationSizes.push_back({classDef, classDef->instantiations.size()});
		}

		void recordTouchedSection(Section *section) {
			if (!section || seenSections.contains(section))
				return;
			seenSections.insert(section);
			touchedSections.push_back(section);
		}

		void recordSectionInstantiationWrite(Section *section, const InstantiationKey &key) {
			if (!section)
				return;
			std::string keyString = sectionInstantiationUndoId(section, key);
			if (seenSectionInstantiations.contains(keyString))
				return;
			seenSectionInstantiations.insert(keyString);
			auto it = section->instantiations.find(key);
			if (it == section->instantiations.end())
				sectionInstantiationUndo.push_back({section, key, false, {}});
			else
				sectionInstantiationUndo.push_back({section, key, true, it->second});
		}

		void recordInstantiationWrite(Instantiation *instantiation) {
			if (!instantiation || seenInstantiations.contains(instantiation))
				return;
			seenInstantiations.insert(instantiation);
			instantiationUndo.push_back({instantiation, std::make_unique<Instantiation>(*instantiation)});
		}

		void absorb(TrialJournal &&nested) {
			for (BorrowedExpressionUndo &undo : nested.borrowedExpressionUndo) {
				if (seenBorrowedExpressions.insert(undo.expression).second)
					borrowedExpressionUndo.push_back(std::move(undo));
			}
			for (auto &body : nested.clonedBodies)
				clonedBodies.push_back(std::move(body));
			for (auto &storage : nested.expressionStorage)
				expressionStorage.push_back(std::move(storage));
			for (VariableUndo &undo : nested.variableTypeUndo) {
				if (seenVariables.insert(undo.variable).second)
					variableTypeUndo.push_back(std::move(undo));
			}
			for (auto &entry : nested.classInstantiationSizes) {
				if (seenClassDefinitions.insert(entry.first).second)
					classInstantiationSizes.push_back(std::move(entry));
			}
			for (auto &entry : nested.classRequestInsertions)
				classRequestInsertions.push_back(std::move(entry));
			for (Section *section : nested.touchedSections) {
				if (seenSections.insert(section).second)
					touchedSections.push_back(section);
			}
			for (SectionInstantiationUndo &undo : nested.sectionInstantiationUndo) {
				std::string id = sectionInstantiationUndoId(undo.section, undo.key);
				if (seenSectionInstantiations.insert(std::move(id)).second)
					sectionInstantiationUndo.push_back(std::move(undo));
			}
			for (InstantiationUndo &undo : nested.instantiationUndo) {
				if (seenInstantiations.insert(undo.instantiation).second)
					instantiationUndo.push_back(std::move(undo));
			}
		}

		SectionInstantiationRetargetResult
		retargetSectionInstantiationWrite(Section *section, const InstantiationKey &fromKey, const InstantiationKey &toKey) {
			if (!section)
				return SectionInstantiationRetargetResult::MissingSourceRecord;
			if (fromKey == toKey)
				return SectionInstantiationRetargetResult::Updated;
			std::string fromId = sectionInstantiationUndoId(section, fromKey);
			auto fromSeenIt = seenSectionInstantiations.find(fromId);
			if (fromSeenIt == seenSectionInstantiations.end())
				return SectionInstantiationRetargetResult::MissingSourceRecord;
			auto undoIt = std::find_if(
				sectionInstantiationUndo.begin(), sectionInstantiationUndo.end(), [&](const SectionInstantiationUndo &undo) {
				return undo.section == section && undo.key == fromKey;
			}
			);
			if (undoIt == sectionInstantiationUndo.end())
				return SectionInstantiationRetargetResult::MissingSourceRecord;
			if (undoIt->existed)
				return SectionInstantiationRetargetResult::SourceWasPreexisting;
			std::string toId = sectionInstantiationUndoId(section, toKey);
			if (seenSectionInstantiations.contains(toId))
				return SectionInstantiationRetargetResult::TargetAlreadyRecorded;
			seenSectionInstantiations.erase(fromSeenIt);
			seenSectionInstantiations.insert(std::move(toId));
			undoIt->key = toKey;
			return SectionInstantiationRetargetResult::Updated;
		}
	};

	struct GroupingTrialJournal {
		using ExpressionValueMap = std::unordered_map<Expression *, CopyOnWrite<CompileTimeValue>>;
		using CodeLineGroupingMap = std::unordered_map<CodeLine *, TrialCodeLineGrouping>;
		using CallableInstantiationMap = std::unordered_map<PatternDefinition *, Instantiation *>;
		template <typename Map, typename Key> using SeenWrites = std::unordered_map<Map *, std::unordered_set<Key *>>;

		struct ExpressionValueUndo {
			ExpressionValueMap *map;
			Expression *expression;
			std::optional<CopyOnWrite<CompileTimeValue>> previous;
		};

		struct CodeLineGroupingUndo {
			CodeLineGroupingMap *map;
			CodeLine *line;
			bool existed;
			TrialCodeLineGrouping grouping;
		};

		struct CallableInstantiationUndo {
			CallableInstantiationMap *map;
			PatternDefinition *definition;
			bool existed;
			Instantiation *instantiation;
		};

		std::vector<ExpressionValueUndo> expressionValueUndo;
		std::vector<std::pair<InferenceInstanceSet *, std::shared_ptr<const VariableStorageScope>>> availabilityUndo;
		void
		recordAvailabilityWrite(InferenceInstanceSet &instances, const std::shared_ptr<const VariableStorageScope> &scope) {
			if (!instances.contains(scope))
				availabilityUndo.emplace_back(&instances, scope);
		}
		SeenWrites<ExpressionValueMap, Expression> seenExpressionValueWrites;
		std::vector<CodeLineGroupingUndo> codeLineGroupingUndo;
		SeenWrites<CodeLineGroupingMap, CodeLine> seenCodeLineGroupingWrites;
		std::vector<CallableInstantiationUndo> callableInstantiationUndo;
		SeenWrites<CallableInstantiationMap, PatternDefinition> seenCallableInstantiationWrites;

		template <typename Map, typename Key>
		static bool recordFirstWrite(SeenWrites<Map, Key> &seenWrites, Map *map, Key *key) {
			return seenWrites[map].insert(key).second;
		}

		void recordExpressionValueWrite(ExpressionValueMap &map, Expression *expression) {
			if (!recordFirstWrite(seenExpressionValueWrites, &map, expression))
				return;
			auto existing = map.find(expression);
			// A present unknown value hides a constant from an enclosing trial.
			expressionValueUndo.push_back(
				{&map, expression, existing == map.end() ? std::nullopt : std::optional(existing->second)}
			);
		}

		void recordCodeLineGroupingWrite(CodeLineGroupingMap &map, CodeLine *line) {
			if (!recordFirstWrite(seenCodeLineGroupingWrites, &map, line))
				return;
			auto existing = map.find(line);
			codeLineGroupingUndo.push_back(
				{&map, line, existing != map.end(), existing != map.end() ? existing->second : TrialCodeLineGrouping{}}
			);
		}

		void recordCallableInstantiationWrite(CallableInstantiationMap &map, PatternDefinition *definition) {
			if (!recordFirstWrite(seenCallableInstantiationWrites, &map, definition))
				return;
			auto existing = map.find(definition);
			callableInstantiationUndo.push_back(
				{&map, definition, existing != map.end(), existing != map.end() ? existing->second : nullptr}
			);
		}

		void absorb(GroupingTrialJournal &&nested) {
			availabilityUndo.insert(
				availabilityUndo.end(), std::make_move_iterator(nested.availabilityUndo.begin()),
				std::make_move_iterator(nested.availabilityUndo.end())
			);
			for (ExpressionValueUndo &undo : nested.expressionValueUndo) {
				if (recordFirstWrite(seenExpressionValueWrites, undo.map, undo.expression))
					expressionValueUndo.push_back(std::move(undo));
			}
			for (CodeLineGroupingUndo &undo : nested.codeLineGroupingUndo) {
				if (recordFirstWrite(seenCodeLineGroupingWrites, undo.map, undo.line))
					codeLineGroupingUndo.push_back(std::move(undo));
			}
			for (CallableInstantiationUndo &undo : nested.callableInstantiationUndo) {
				if (recordFirstWrite(seenCallableInstantiationWrites, undo.map, undo.definition))
					callableInstantiationUndo.push_back(std::move(undo));
			}
		}

		void rollback() {
			for (auto undo = availabilityUndo.rbegin(); undo != availabilityUndo.rend(); ++undo)
				undo->first->erase(undo->second);
			for (auto undo = callableInstantiationUndo.rbegin(); undo != callableInstantiationUndo.rend(); ++undo) {
				if (undo->existed)
					(*undo->map)[undo->definition] = undo->instantiation;
				else
					undo->map->erase(undo->definition);
			}
			for (auto undo = codeLineGroupingUndo.rbegin(); undo != codeLineGroupingUndo.rend(); ++undo) {
				if (undo->existed)
					(*undo->map)[undo->line] = std::move(undo->grouping);
				else
					undo->map->erase(undo->line);
			}
			for (auto undo = expressionValueUndo.rbegin(); undo != expressionValueUndo.rend(); ++undo) {
				if (undo->previous)
					undo->map->at(undo->expression) = std::move(*undo->previous);
				else
					undo->map->erase(undo->expression);
			}
		}
	};

	struct RecursiveInferenceObservationFrame {
		Instantiation *owner{};
		RecursiveInferenceObservationFrame *parent{};
		bool observed = false;
	};

	// Nested inference borrows the enclosing grouping decisions. Keep their
	// scopes separate so a trial records only the roots it actually resolves.
	struct FixedGroupingScope {
		const std::unordered_set<Expression *> &roots;
		const FixedGroupingScope *parent{};

		bool contains(Expression *expression) const {
			for (auto *scope = this; scope; scope = scope->parent) {
				if (scope->roots.contains(expression))
					return true;
			}
			return false;
		}
	};

	ParseContext &parseContext;
	struct DependencyOwner {
		const Section *section;
		const DependencyOwner *parent;
		std::shared_ptr<const VariableStorageScope> scope;
	};
	struct DependencyReads {
		const DependencyOwner *owner = nullptr;
		std::optional<size_t> constraintProbe;
	};
	DependencyReads dependencyReads;
	Instantiation *currentInstantiation{};
	const InferredArgumentScope *inferredArguments{};
	bool inferringReferenceAssignmentTarget = false;
	RecursiveInferenceObservationFrame *recursiveInferenceObservationFrame{};
	InstantiatedSectionBody *currentInstantiatedSectionBody{};
	std::vector<SectionFlexBodyInferenceFrame> sectionFlexBodyFrames;
	std::vector<StaticLoopFrame> staticLoopFrames;
	std::vector<Section *> activeFlexDefinitionStack;
	std::vector<std::optional<FlexExpansionKey>> activeFlexExpansionKeys;
	std::vector<Expression *> activeFlexCallStack;
	std::vector<Section *> flexCallSiteSectionStack;
	// Flow-sensitive variable values. A monostate entry explicitly records that
	// a previously evaluated variable is unknown in the current execution state.
	KnownConstantState currentVariableValues;
	// Flow-sensitive provenance for pointer variables whose runtime value may
	// address local or global variables tracked by constant inference.
	AddressInferenceState currentAddressState;
	TypeRefinementState typeRefinements;
	// Flex invocations below this depth belong to the caller of a non-flex
	// instantiation. Its statements summarize their effects on that callee.
	size_t memoryFlexBase = 0;
	SubjectState currentSubject;
	bool typesValid = true;
	bool trial = false;
	bool suppressDiagnostics = false;
	bool suppressReinferPassDiagnostics = false;
	std::string typeFailureDetail;
	std::shared_ptr<const ConfiguredDiagnosticMessage> configuredTypeFailureDetail;
	std::vector<RelatedInfo> typeFailureRelatedInfo;
	DiagnosticExpressionSnapshot typeFailureSnapshot;
	Diagnostic typeFailureDiagnostic;
	int typeFailurePriority = -1;
	bool hasTypeFailureDiagnostic = false;
	TrialJournal *trialJournal{};
	GroupingTrialJournal *groupingTrialJournal{};
	InferenceInstanceSet trialAvailableInferenceInstances;
	// Signature inference sets this signal while probing a type-constraint
	// expression. Encountering an overload whose own signature is unresolved
	// defers the probe instead of choosing a declaration-order candidate.
	std::shared_ptr<bool> unresolvedPatternConstraintSignal;
	const FixedGroupingScope *fixedGroupingRoots{};
	std::unordered_set<Expression *> *resolvedGroupingRoots{};
	bool detectGroupingAmbiguity = false;
	std::vector<Diagnostic> *pendingDiagnostics{};
	std::vector<ExpressionFrame> expressionStack;
	const InferenceContext *diagnosticCaller = nullptr;
	GroupingTrialJournal::ExpressionValueMap trialExpressionValues;
	const InferenceContext *inheritedTrialContext{};
	std::unordered_map<CodeLine *, TrialCodeLineGrouping> trialCodeLineGroupings;
	const InferenceContext *inheritedGroupingContext = nullptr;
	std::shared_ptr<const GroupingTrace> groupingTrace;
	std::unordered_map<PatternDefinition *, Instantiation *> trialCallableInstantiations;

	InferenceContext(ParseContext &pc) : parseContext(pc) {}
	InferenceContext(ParseContext &pc, bool trial) : parseContext(pc), trial(trial) {}
	const TrialCodeLineGrouping *groupingForLine(CodeLine *line) const {
		for (const InferenceContext *scope = this; scope && scope->trial; scope = scope->inheritedGroupingContext) {
			auto found = scope->trialCodeLineGroupings.find(line);
			if (found != scope->trialCodeLineGroupings.end())
				return &found->second;
		}
		return nullptr;
	}

	template <typename Recorder> void recordDependencyRead(Recorder &&record) const {
		if (dependencyReads.constraintProbe)
			record(InferenceReadOwner{.scope = {}, .constraintProbe = dependencyReads.constraintProbe});
		if (dependencyReads.owner) {
			// Rejected trials may leave no call expression linking the caller
			// to the callee whose inference it consumed.
			for (const auto *owner = dependencyReads.owner; owner; owner = trial ? owner->parent : nullptr)
				record(
					InferenceReadOwner{
						.section = owner->section,
						.scope = owner->scope,
						.constraintProbe = {},
						.direct = owner == dependencyReads.owner
					}
				);
		}
		// Stage-level requests (for example exposed-function validation) are
		// not reads by entry-point execution. Root execution installs its owner.
	}
	void recordBodyRead(
		const Section &dependency, const std::optional<std::shared_ptr<const VariableStorageScope>> &calleeScope = {}
	) const {
		if (const auto &record = parseContext.recordInferenceDependency)
			recordDependencyRead([&](const InferenceReadOwner &owner) {
				record(owner, dependency, calleeScope);
			});
	}

	void inheritSectionExecutionState(const InferenceContext &other) {
		inheritedGroupingContext = &other;
		groupingTrace = other.groupingTrace;
		dependencyReads = other.dependencyReads;
		typeRefinements = other.typeRefinements;
		memoryFlexBase = other.memoryFlexBase;
		currentInstantiatedSectionBody = other.currentInstantiatedSectionBody;
		sectionFlexBodyFrames = other.sectionFlexBodyFrames;
		staticLoopFrames = other.staticLoopFrames;
		inferringReferenceAssignmentTarget = other.inferringReferenceAssignmentTarget;
		activeFlexDefinitionStack = other.activeFlexDefinitionStack;
		activeFlexExpansionKeys = other.activeFlexExpansionKeys;
		activeFlexCallStack = other.activeFlexCallStack;
		flexCallSiteSectionStack = other.flexCallSiteSectionStack;
	}

	void inheritDiagnosticContext(const InferenceContext &other) {
		pendingDiagnostics = other.pendingDiagnostics;
		diagnosticCaller = &other;
		detectGroupingAmbiguity = other.detectGroupingAmbiguity;
		suppressDiagnostics = other.suppressDiagnostics;
		suppressReinferPassDiagnostics = other.suppressReinferPassDiagnostics;
	}

	void addDiagnostic(Diagnostic diagnostic) {
		if (!trial && !suppressDiagnostics && !suppressReinferPassDiagnostics) {
			prepareDiagnostic(diagnostic);
			parseContext.addDiagnostic(std::move(diagnostic));
		}
	}

	std::shared_ptr<const VariableStorageScope> diagnosticOwner() const {
		// Signature probes use a bodyless instantiation for purity tracking.
		// Diagnostic ownership follows executable inference units instead.
		for (const DependencyOwner *owner = dependencyReads.owner; owner; owner = owner->parent)
			if ((owner->section->type == SectionType::Function && !owner->section->isFlex) ||
				owner->section->type == SectionType::Retain || owner->section->type == SectionType::Release) {
				requireCompilerInvariant(owner->scope != nullptr, "inference diagnostic unit has no logical scope");
				return owner->scope;
			}
		return {};
	}
	int diagnosticTraceBase(const std::shared_ptr<const VariableStorageScope> &owner) const {
		if (!owner)
			return -1;
		for (const InferenceContext *context = this; context; context = context->diagnosticCaller)
			for (const ExpressionFrame &frame : context->expressionStack)
				if (frame.owner == owner)
					return frame.ownerBase;
		return static_cast<int>(diagnosticTraceDepth());
	}
	void prepareDiagnostic(Diagnostic &diagnostic) const {
		auto &emission = diagnostic.editEmission();
		if (!emission.owner) {
			emission.owner = diagnosticOwner();
			if (emission.owner)
				emission.traceBase = diagnosticTraceBase(emission.owner);
		}
		if (!emission.publication)
			emission.publication = std::make_shared<DiagnosticPublication>();
		// Caller products retain diagnostics independently of visible trace notes.
		// Metadata stays on pending diagnostics until their trial is accepted.
		for (const InferenceContext *context = this; context; context = context->diagnosticCaller) {
			auto owner = context->diagnosticOwner();
			if (owner && std::ranges::none_of(emission.retentionScopes, [&](const auto &entry) {
				return entry.first == owner;
			}))
				emission.retentionScopes.emplace_back(owner, context->diagnosticTraceBase(owner));
		}
	}
	void queueDiagnostic(Diagnostic diagnostic) {
		prepareDiagnostic(diagnostic);
		if (pendingDiagnostics)
			pendingDiagnostics->push_back(std::move(diagnostic));
		else
			addDiagnostic(std::move(diagnostic));
	}

	Expression *currentExpression() const { return expressionStack.empty() ? nullptr : expressionStack.back().expression; }

	void pushExpression(Expression *expression) {
		auto owner = diagnosticOwner();
		int base = diagnosticTraceBase(owner);
		expressionStack.push_back({expression, std::move(owner), base});
	}

	void popExpression() {
		requireCompilerInvariant(!expressionStack.empty(), "Expression stack underflow during type inference");
		expressionStack.pop_back();
	}

	size_t diagnosticTraceDepth() const {
		size_t depth = 0;
		for (const InferenceContext *context = this; context; context = context->diagnosticCaller)
			depth += context->expressionStack.size();
		return depth;
	}

	std::vector<RelatedInfo> captureInferenceTraceRelatedInfo(Expression *currentExpressionOverride = nullptr) const {
		std::vector<RelatedInfo> relatedInfo;
		std::unordered_set<Expression *> seenExpressions;
		size_t totalDepth = diagnosticTraceDepth();
		if (currentExpressionOverride && expressionParticipatesInInferenceTrace(currentExpressionOverride) &&
			currentExpressionOverride->range.line) {
			auto owner = diagnosticOwner();
			int base = diagnosticTraceBase(owner);
			int depth = static_cast<int>(totalDepth);
			size_t offset = totalDepth;
			for (const InferenceContext *context = this; context; context = context->diagnosticCaller) {
				offset -= context->expressionStack.size();
				auto position =
					std::ranges::find(context->expressionStack, currentExpressionOverride, &ExpressionFrame::expression);
				if (position != context->expressionStack.end()) {
					owner = position->owner;
					base = position->ownerBase;
					depth = static_cast<int>(offset + (position - context->expressionStack.begin()));
					break;
				}
			}
			relatedInfo.push_back(
				{describeInferenceTraceFrame(currentExpressionOverride),
				 currentExpressionOverride->range,
				 {},
				 std::move(owner),
				 depth,
				 base}
			);
			seenExpressions.insert(currentExpressionOverride);
		}
		size_t offset = totalDepth;
		for (const InferenceContext *context = this; context; context = context->diagnosticCaller) {
			offset -= context->expressionStack.size();
			for (auto it = context->expressionStack.rbegin(); it != context->expressionStack.rend(); ++it) {
				Expression *expression = it->expression;
				if (!expressionParticipatesInInferenceTrace(expression) || !expression->range.line)
					continue;
				if (!seenExpressions.insert(expression).second)
					continue;
				relatedInfo.push_back(
					{describeInferenceTraceFrame(expression),
					 expression->range,
					 {},
					 it->owner,
					 static_cast<int>(offset + (context->expressionStack.rend() - it - 1)),
					 it->ownerBase}
				);
			}
		}
		return relatedInfo;
	}

	void appendCurrentInferenceTrace(Diagnostic &diagnostic) const {
		std::vector<RelatedInfo> trace = captureInferenceTraceRelatedInfo();
		for (RelatedInfo &frame : trace) {
			bool alreadyPresent = std::ranges::any_of(diagnostic.relatedInfo, [&](const RelatedInfo &existing) {
				return existing.message == frame.message && existing.range.line == frame.range.line &&
					   existing.range.start() == frame.range.start() && existing.range.end() == frame.range.end();
			});
			if (!alreadyPresent)
				diagnostic.relatedInfo.push_back(std::move(frame));
		}
	}

	void insertTypeFailureCause(std::vector<RelatedInfo> causes) {
		if (causes.empty())
			return;
		requireCompilerInvariant(
			!typeFailureRelatedInfo.empty(), "a typed failure cause requires an originating inference frame"
		);
		typeFailureRelatedInfo.insert(typeFailureRelatedInfo.begin() + 1, causes.begin(), causes.end());
	}

	void addDiagnosticWithCurrentTrace(Diagnostic diagnostic) {
		appendCurrentInferenceTrace(diagnostic);
		addDiagnostic(std::move(diagnostic));
	}

	void setTypeFailure(std::string detail, std::shared_ptr<const ConfiguredDiagnosticMessage> configured = {}) {
		typesValid = false;
		if (typeFailureDetail.empty()) {
			typeFailureDetail = std::move(detail);
			configuredTypeFailureDetail = std::move(configured);
			typeFailureRelatedInfo = captureInferenceTraceRelatedInfo();
			typeFailureSnapshot = captureDiagnosticExpressionSnapshot(currentExpression());
		}
	}
	Diagnostic setConfiguredTypeFailure(
		Range range, std::string_view key, std::string_view variant = "message",
		std::vector<std::pair<std::string, std::string>> replacements = {}
	) {
		Diagnostic diagnostic;
		diagnostic.range = range;
		diagnostic.setConfiguredMessage(parseContext, range, key, variant, std::move(replacements));
		setTypeFailure(diagnostic.message, diagnostic.configuredMessage);
		return diagnostic;
	}

	void fail(Diagnostic diagnostic, int priority = 1, bool includeInferenceTrace = true) {
		typesValid = false;
		if (hasTypeFailureDiagnostic && typeFailurePriority >= priority)
			return;
		if (includeInferenceTrace)
			appendCurrentInferenceTrace(diagnostic);
		typeFailureDiagnostic = std::move(diagnostic);
		typeFailurePriority = priority;
		hasTypeFailureDiagnostic = true;
	}

	void clearTypeFailure() {
		typeFailureDetail.clear();
		configuredTypeFailureDetail.reset();
		typeFailureRelatedInfo.clear();
		typeFailureSnapshot = {};
		typeFailureDiagnostic = Diagnostic();
		typeFailurePriority = -1;
		hasTypeFailureDiagnostic = false;
	}

	void inheritTypeFailureFrom(const InferenceContext &other) {
		if (!hasTypeFailureDiagnostic && other.hasTypeFailureDiagnostic) {
			typeFailureDiagnostic = other.typeFailureDiagnostic;
			typeFailurePriority = other.typeFailurePriority;
			hasTypeFailureDiagnostic = true;
		}
		if (!typeFailureDetail.empty() || other.typeFailureDetail.empty())
			return;
		typeFailureDetail = other.typeFailureDetail;
		configuredTypeFailureDetail = other.configuredTypeFailureDetail;
		typeFailureRelatedInfo = other.typeFailureRelatedInfo;
		typeFailureSnapshot = other.typeFailureSnapshot;
	}

	VariableReference *normalizeReference(VariableReference *reference) const {
		if (!reference)
			return nullptr;
		return reference->definition ? reference->definition : reference;
	}

	std::shared_ptr<InstantiatedSectionBody> cloneSectionBody(
		Section *section, InstantiatedSectionBody *parentBody = nullptr,
		std::shared_ptr<const VariableStorageScope> storageScope = {}, bool preserveInferenceMetadata = false
	) {
		auto body = parseContext.cloneSectionBody(section, preserveInferenceMetadata, parentBody, std::move(storageScope));
		if (trial) {
			requireCompilerInvariant(trialJournal, "trial cloning requires a journal");
			trialJournal->clonedBodies.push_back(body);
		}
		return body;
	}

	std::shared_ptr<ExpressionStorage> createExpressionStorage() {
		auto storage = parseContext.createExpressionStorage();
		if (trial) {
			requireCompilerInvariant(trialJournal, "trial expression allocation requires a journal");
			trialJournal->expressionStorage.push_back(storage);
		}
		return storage;
	}

	CompileTimeValue lookupExpressionValue(Expression *expression) const {
		if (!expression)
			return {};
		if (expression->kind == Expression::Kind::Variable && expression->variable && !expression->inferredArgumentReference) {
			VariableStorageKey key = variableStorageKey(expression);

			const KnownConstantStorage &knownConstants = currentVariableValues.read();
			auto currentValue = knownConstants.find(key);
			if (currentValue != knownConstants.end())
				return currentValue->second;
		}
		return lookupStoredExpressionValue(expression);
	}

	CompileTimeValue lookupStoredExpressionValue(Expression *expression) const {
		if (trial) {
			for (const InferenceContext *scope = this; scope; scope = scope->inheritedTrialContext) {
				auto value = scope->trialExpressionValues.find(expression);
				if (value != scope->trialExpressionValues.end())
					return value->second.read();
			}
		}
		return getExpressionCompileTimeValue(expression);
	}

	void setExpressionValue(Expression *expression, const CompileTimeValue &value) {
		if (!expression)
			return;
		if (trial) {
			if (groupingTrialJournal)
				groupingTrialJournal->recordExpressionValueWrite(trialExpressionValues, expression);
			// An unknown result shadows any constant in an enclosing trial.
			storeCompileTimeValue(trialExpressionValues[expression], value);
			return;
		}
		setExpressionCompileTimeValue(expression, value);
	}

	void absorbTrialResultsFrom(InferenceContext &other) {
		requireCompilerInvariant(
			trial && other.trial && trialJournal == other.trialJournal,
			"committing child inference requires its owning trial context"
		);
		groupingTrace = other.groupingTrace;
		for (auto &[expression, value] : other.trialExpressionValues) {
			if (groupingTrialJournal)
				groupingTrialJournal->recordExpressionValueWrite(trialExpressionValues, expression);
			trialExpressionValues.insert_or_assign(expression, std::move(value));
		}
		for (auto &[line, grouping] : other.trialCodeLineGroupings) {
			if (groupingTrialJournal)
				groupingTrialJournal->recordCodeLineGroupingWrite(trialCodeLineGroupings, line);
			trialCodeLineGroupings.insert_or_assign(line, std::move(grouping));
		}
		for (const auto &[definition, instantiation] : other.trialCallableInstantiations) {
			if (groupingTrialJournal)
				groupingTrialJournal->recordCallableInstantiationWrite(trialCallableInstantiations, definition);
			trialCallableInstantiations.insert_or_assign(definition, instantiation);
		}
		for (const auto &scope : other.trialAvailableInferenceInstances) {
			if (groupingTrialJournal)
				groupingTrialJournal->recordAvailabilityWrite(trialAvailableInferenceInstances, scope);
			trialAvailableInferenceInstances.insert(scope);
		}
	}

	Expression *lookupFlexExpansion(Expression *expression) const {
		return expression ? expression->inferredFlexExpansion : nullptr;
	}

	CompileTimeValue lookupKnownConstant(const VariableStorageKey &key) const {
		const KnownConstantStorage &knownConstants = currentVariableValues.read();
		auto it = knownConstants.find(key);
		return it != knownConstants.end() ? it->second : CompileTimeValue{};
	}

	CompileTimeValue lookupKnownConstant(VariableReference *reference) const {
		return lookupKnownConstant(variableStorageKey(reference, currentInstantiatedSectionBody));
	}

	void setKnownConstant(const VariableStorageKey &key, const CompileTimeValue &value) {
		currentVariableValues.write()[key] = value;
	}

	void setKnownConstant(VariableReference *reference, const CompileTimeValue &value) {
		setKnownConstant(variableStorageKey(reference, currentInstantiatedSectionBody), value);
	}

	AddressProvenance lookupAddressProvenance(const VariableStorageKey &key) const {
		const VariableAddressProvenance &variables = currentAddressState.read().variables;
		auto it = variables.find(key);
		return it != variables.end() ? it->second : AddressProvenance{.mayTargets = {}, .unknown = true};
	}

	void setAddressProvenance(const VariableStorageKey &key, AddressProvenance provenance) {
		currentAddressState.write().variables[key] = std::move(provenance);
	}

	void setAddressProvenance(VariableReference *reference, AddressProvenance provenance) {
		setAddressProvenance(variableStorageKey(reference, currentInstantiatedSectionBody), std::move(provenance));
	}

	void noteAccessedGlobalReference(VariableReference *reference) {
		VariableReference *key = normalizeReference(reference);
		requireCompilerInvariant(key, "global access lost its declaration");
		if (auto *products = parseContext.inferenceProducts)
			recordDependencyRead([&](const InferenceReadOwner &owner) {
				products->globalInput(owner, key);
			});
		noteGlobalEffectAccess(key);
	}

	void noteGlobalEffectAccess(VariableReference *reference) {
		if (!currentInstantiation)
			return;
		if (trial) {
			requireCompilerInvariant(trialJournal, "trial global-access mutation requires a rollback journal");
			trialJournal->recordInstantiationWrite(currentInstantiation);
		}
		VariableReference *key = normalizeReference(reference);
		requireCompilerInvariant(key, "global effect lost its declaration");
		currentInstantiation->accessedGlobalReferences.insert(key);
	}

	void noteWrittenGlobalReference(VariableReference *reference) {
		if (!currentInstantiation || !reference)
			return;
		VariableReference *key = normalizeReference(reference);
		if (key) {
			if (trial) {
				requireCompilerInvariant(trialJournal, "trial global-write mutation requires a rollback journal");
				trialJournal->recordInstantiationWrite(currentInstantiation);
			}
			currentInstantiation->accessedGlobalReferences.insert(key);
			currentInstantiation->writtenGlobalReferences.insert(key);
		}
	}
};
