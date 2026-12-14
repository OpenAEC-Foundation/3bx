// The IR coordinates read while encoding facts form a separate dependency
// proof: an analysis's own revision does not describe changes to borrowed IR.
class OptimizerValueIdentities {
	struct Observation {
		llvm::WeakVH value;
		std::string identity;
		bool named = false;
	};
	llvm::SmallVector<Observation, 16> observed;
	llvm::DenseMap<const llvm::Value *, size_t> slots;
	llvm::SmallVector<llvm::WeakVH, 4> unnamedGlobals;
	llvm::DenseMap<const llvm::Value *, unsigned> unnamedOrdinals;
	const llvm::Module &module;
	std::string layout;

	std::string currentIdentity(const llvm::Value &value) const {
		if (const auto *global = llvm::dyn_cast<llvm::GlobalValue>(&value))
			return global->hasName() ? ("name:" + global->getName()).str()
									 : "unnamed:" + std::to_string(unnamedOrdinals.lookup(global));
		const auto &instruction = llvm::cast<llvm::Instruction>(value);
		const auto *owner = instruction.getFunction();
		assert(owner && "Analysis facts reference a detached instruction");
		const auto block = std::distance(owner->begin(), instruction.getParent()->getIterator());
		const auto index = std::distance(instruction.getParent()->begin(), instruction.getIterator());
		return currentIdentity(*owner) + "/" + std::to_string(block) + "/" + std::to_string(index);
	}

  public:
	explicit OptimizerValueIdentities(const llvm::Module &module) : module(module), layout(module.getDataLayoutStr()) {
		for (const auto &global : module.global_values())
			if (!global.hasName()) {
				unnamedOrdinals.try_emplace(&global, unnamedGlobals.size());
				unnamedGlobals.push_back(const_cast<llvm::GlobalValue *>(&global));
			}
	}

	llvm::StringRef get(const llvm::Value *value) {
		if (const auto found = slots.find(value); found != slots.end())
			return observed[found->second].identity;
		// Instruction identities also read the containing function's identity.
		if (const auto *instruction = llvm::dyn_cast<llvm::Instruction>(value))
			get(instruction->getFunction());
		std::string identity = currentIdentity(*value);
		slots.try_emplace(value, observed.size());
		observed.push_back(
			{const_cast<llvm::Value *>(value), std::move(identity), llvm::isa<llvm::GlobalValue>(value) && value->hasName()}
		);
		return observed.back().identity;
	}

	bool matches() const {
		if (module.getDataLayoutStr() != layout)
			return false;
		size_t unnamed = 0;
		for (const auto &global : module.global_values())
			if (!global.hasName()) {
				if (unnamed == unnamedGlobals.size() || unnamedGlobals[unnamed++] != &global)
					return false;
			}
		if (unnamed != unnamedGlobals.size())
			return false;
		for (const auto &entry : observed) {
			const auto *value = static_cast<llvm::Value *>(entry.value);
			if (!value)
				return false;
			if (entry.named) {
				if (!value->hasName() || value->getName() != llvm::StringRef(entry.identity).drop_front(5))
					return false;
			} else if (currentIdentity(*value) != entry.identity) {
				return false;
			}
		}
		return true;
	}
};
