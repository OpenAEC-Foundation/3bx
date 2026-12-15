class ModulePublication {
	const llvm::Module &snapshot;
	llvm::StringMap<llvm::MDNode *> byFunction;

	static llvm::StringRef text(const llvm::MDOperand &value) { return llvm::cast<llvm::MDString>(value)->getString(); }

	static uint32_t number(const llvm::MDOperand &value) {
		return static_cast<uint32_t>(llvm::mdconst::extract<llvm::ConstantInt>(value)->getZExtValue());
	}

  public:
	explicit ModulePublication(const llvm::Module &snapshot) : snapshot(snapshot) {
		if (auto *rows = snapshot.getNamedMetadata("dynlex.optimizer.module-publication"))
			for (auto *row : rows->operands())
				byFunction.try_emplace(text(row->getOperand(0)), row);
	}

	bool check(const llvm::Function &function) {
		auto row = byFunction.find(function.getName());
		if (row == byFunction.end())
			return true;
		auto &record = *row->second;
		if (record.getNumOperands() == 1)
			return false;
		const auto &table = function.getParent()->getValueSymbolTable();
		uint32_t before = number(record.getOperand(1)), after = number(record.getOperand(2));
		if (before != after && table.getUniqueNameCounter() != before)
			return false;
		for (const auto &fact : llvm::cast<llvm::MDNode>(record.getOperand(3))->operands()) {
			const auto &name = *llvm::cast<llvm::MDNode>(fact);
			if (bool(table.lookup(text(name.getOperand(0)))) != bool(number(name.getOperand(1))))
				return false;
		}
		return true;
	}

	const llvm::GlobalValue *published(const llvm::Function &function, llvm::StringRef name) const {
		auto row = byFunction.find(function.getName());
		if (row == byFunction.end() || row->second->getNumOperands() == 1)
			return nullptr;
		for (const auto &entry : llvm::cast<llvm::MDNode>(row->second->getOperand(4))->operands()) {
			const auto &output = *llvm::cast<llvm::MDNode>(entry);
			if (text(output.getOperand(1)) == name)
				return snapshot.getNamedValue(name);
		}
		return nullptr;
	}

	bool record(llvm::Function &function, const optimizer_replay::NameWrites &writes, llvm::Module &destination) {
		auto &module = *function.getParent();
		auto &context = module.getContext();
		auto *unit = llvm::MDString::get(context, function.getName());
		if (!writes.isAppendOnly(module) || llvm::any_of(writes.append, [&](const auto &entry) {
			return destination.getNamedValue(entry.value->getName()) != nullptr;
		})) {
			destination.getOrInsertNamedMetadata("dynlex.optimizer.module-publication")
				->addOperand(llvm::MDNode::get(context, unit));
			return false;
		}
		if (writes.append.empty())
			return true;

		auto numberMetadata = [&](uint32_t value) {
			return llvm::ConstantAsMetadata::get(llvm::ConstantInt::get(llvm::Type::getInt32Ty(context), value));
		};
		llvm::SmallVector<llvm::Metadata *, 4> ordered, facts;
		ModulePartitionCloneWork work;
		ModuleIRCloner clone(destination, work);
		for (const auto &entry : writes.append) {
			auto &original = *llvm::cast<llvm::GlobalObject>(static_cast<llvm::Value *>(entry.value));
			clone.declareGlobal(original, !original.isDeclaration(), original.getName());
			ordered.push_back(
				llvm::MDNode::get(
					context, {llvm::MDString::get(context, entry.baseName), llvm::MDString::get(context, original.getName())}
				)
			);
		}
		clone.finish();
		for (const auto &fact : writes.attempts)
			facts.push_back(
				llvm::MDNode::get(context, {llvm::MDString::get(context, fact.getKey()), numberMetadata(fact.getValue())})
			);
		destination.getOrInsertNamedMetadata("dynlex.optimizer.module-publication")
			->addOperand(
				llvm::MDNode::get(
					context, {unit, numberMetadata(writes.sequence), numberMetadata(writes.table.getUniqueNameCounter()),
							  llvm::MDNode::get(context, facts), llvm::MDNode::get(context, ordered)}
				)
			);
		return true;
	}

	void materialize(const llvm::Function &function, llvm::Module &module, bool replaying) {
		auto row = byFunction.find(function.getName());
		if (row == byFunction.end())
			return;
		auto &record = *row->second;
		ModulePartitionCloneWork work;
		ModuleIRCloner clone(module, work, replaying ? ModuleCloneReferences::Existing : ModuleCloneReferences::Declarations);
		for (const auto &entry : llvm::cast<llvm::MDNode>(record.getOperand(4))->operands()) {
			const auto &output = *llvm::cast<llvm::MDNode>(entry);
			auto name = text(output.getOperand(1));
			auto &original = *llvm::cast<llvm::GlobalObject>(snapshot.getNamedValue(name));
			if (module.getNamedValue(name))
				unsupported("Unexpected input declaration when replaying " + name);
			auto &copy =
				clone.declareGlobal(original, !original.isDeclaration(), replaying ? text(output.getOperand(0)) : name);
			if (copy.getName() != name)
				unsupported("Optimizer generated a different global name when materializing " + name);
		}
		clone.finish();
		uint32_t before = number(record.getOperand(1)), after = number(record.getOperand(2));
		if (replaying && before != after) {
			if (module.getValueSymbolTable().getUniqueNameCounter() != after)
				unsupported("Optimizer replay lost changes to the global symbol name sequence");
		}
	}
};
