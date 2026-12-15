class OptimizerAssumptions {
	enum State : unsigned { Absent, Lazy, Indexed };

	struct Coordinates {
		llvm::DenseMap<const llvm::Value *, unsigned> ordinals;
		llvm::SmallVector<llvm::Value *, 64> values;

		explicit Coordinates(llvm::Function &function, bool encode) {
			auto append = [&](llvm::Value &value) {
				values.push_back(&value);
				if (encode)
					ordinals.try_emplace(&value, values.size());
			};
			for (auto &arg : function.args())
				append(arg);
			for (auto &instruction : llvm::instructions(function))
				append(instruction);
		}

		unsigned id(const llvm::Value *value) const {
			if (!value)
				return 0;
			auto id = ordinals.find(value);
			if (id == ordinals.end())
				llvm::report_fatal_error("Assumption cache references a value outside its function");
			return id->second;
		}

		llvm::Value *get(unsigned id) const { return id ? values[id - 1] : nullptr; }
	};

	static llvm::ConstantAsMetadata *integer(llvm::LLVMContext &context, unsigned value) {
		return llvm::ConstantAsMetadata::get(llvm::ConstantInt::get(llvm::Type::getInt32Ty(context), value));
	}

	static unsigned number(const llvm::MDOperand &value) {
		return static_cast<unsigned>(llvm::mdconst::extract<llvm::ConstantInt>(value)->getZExtValue());
	}

	static llvm::StringRef text(const llvm::MDOperand &value) { return llvm::cast<llvm::MDString>(value)->getString(); }

	static std::string globalType(const llvm::GlobalValue &global) {
		std::string result;
		llvm::raw_string_ostream written(result);
		written << global.getValueID() << ':' << global.getAddressSpace() << ':';
		global.getValueType()->print(written);
		return result;
	}

	static State mode(const llvm::MDNode &node) { return static_cast<State>(number(node.getOperand(0))); }

  public:
	static llvm::MDNode *snapshot(llvm::Function &function, llvm::FunctionAnalysisManager &analyses) {
		auto &context = function.getContext();
		auto *analysis = analyses.getCachedResult<llvm::AssumptionAnalysis>(function);
		auto cached = analysis ? analysis->getCachedState() : llvm::AssumptionCache::CachedState{};
		auto state = !analysis ? Absent : cached.Scanned ? Indexed : Lazy;
		auto *stateValue = integer(context, state);
		if (state != Indexed || (cached.Assumptions.empty() && cached.AffectedValues.empty()))
			return llvm::MDNode::get(context, stateValue);

		const Coordinates coords(function, true);
		llvm::SmallVector<llvm::Metadata *, 8> calls, values;
		for (const auto &handle : cached.Assumptions)
			calls.push_back(integer(context, coords.id(handle)));
		struct Subject {
			unsigned ordinal;
			const llvm::GlobalValue *global;
			llvm::MDNode *fact;
		};
		llvm::SmallVector<Subject, 8> subjects;
		for (const auto &entry : cached.AffectedValues) {
			auto *value = static_cast<llvm::Value *>(entry.Subject);
			auto *global = llvm::dyn_cast<llvm::GlobalValue>(value);
			unsigned ordinal = global ? 0 : coords.id(value);
			llvm::Metadata *anchor;
			if (global) {
				if (!global->hasName() || global->getParent() != function.getParent())
					llvm::report_fatal_error("Assumption cache references an unnamed or foreign global");
				anchor = llvm::MDNode::get(
					context,
					{llvm::MDString::get(context, global->getName()), llvm::MDString::get(context, globalType(*global))}
				);
			} else {
				anchor = integer(context, ordinal);
			}
			llvm::SmallVector<llvm::Metadata *, 8> facts;
			for (const auto &fact : entry.Facts)
				facts.push_back(
					llvm::MDNode::get(context, {integer(context, coords.id(fact.Assume)), integer(context, fact.Index)})
				);
			subjects.push_back({ordinal, global, llvm::MDNode::get(context, {anchor, llvm::MDNode::get(context, facts)})});
		}
		llvm::sort(subjects, [](const Subject &left, const Subject &right) {
			if (left.ordinal != right.ordinal)
				return left.ordinal < right.ordinal;
			return left.ordinal == 0 && left.global->getName() < right.global->getName();
		});
		for (const auto &subject : subjects)
			values.push_back(subject.fact);
		return llvm::MDNode::get(context, {stateValue, llvm::MDNode::get(context, calls), llvm::MDNode::get(context, values)});
	}

	static bool canRestore(const llvm::MDNode &node, llvm::function_ref<const llvm::GlobalValue *(llvm::StringRef)> find) {
		if (node.getNumOperands() == 1)
			return true;
		for (const auto &entry : llvm::cast<llvm::MDNode>(node.getOperand(2))->operands()) {
			const auto &subject = *llvm::cast<llvm::MDNode>(entry);
			auto *anchor = llvm::dyn_cast<llvm::MDNode>(subject.getOperand(0));
			if (!anchor)
				continue;
			auto *global = find(text(anchor->getOperand(0)));
			if (!global || globalType(*global) != text(anchor->getOperand(1)))
				return false;
		}
		return true;
	}

	static void restore(llvm::MDNode &node, llvm::Function &function, llvm::FunctionAnalysisManager &analyses) {
		auto *current = analyses.getCachedResult<llvm::AssumptionAnalysis>(function);
		if (mode(node) == Absent) {
			if (current)
				analyses.clearAnalysis<llvm::AssumptionAnalysis>(function);
			return;
		}
		auto &analysis = current ? *current : analyses.getResult<llvm::AssumptionAnalysis>(function);
		llvm::AssumptionCache::CachedState cached;
		cached.Scanned = mode(node) == Indexed;
		if (node.getNumOperands() == 1) {
			analysis.restoreCachedState(std::move(cached));
			return;
		}

		const Coordinates coords(function, false);
		for (const auto &id : llvm::cast<llvm::MDNode>(node.getOperand(1))->operands()) {
			cached.Assumptions.push_back(coords.get(number(id)));
		}
		for (const auto &entry : llvm::cast<llvm::MDNode>(node.getOperand(2))->operands()) {
			const auto &subject = *llvm::cast<llvm::MDNode>(entry);
			auto &target = subject.getOperand(0);
			auto *global = llvm::dyn_cast<llvm::MDNode>(target);
			auto *value =
				global ? function.getParent()->getNamedValue(text(global->getOperand(0))) : coords.get(number(target));
			if (!value)
				llvm::report_fatal_error("Missing verified assumption-cache value");
			auto &facts =
				cached.AffectedValues.emplace_back(llvm::AssumptionCache::CachedState::AffectedValue{value, {}}).Facts;
			for (const auto &fact : llvm::cast<llvm::MDNode>(subject.getOperand(1))->operands()) {
				auto &record = *llvm::cast<llvm::MDNode>(fact);
				facts.push_back({coords.get(number(record.getOperand(0))), number(record.getOperand(1))});
			}
		}
		analysis.restoreCachedState(std::move(cached));
	}
};
