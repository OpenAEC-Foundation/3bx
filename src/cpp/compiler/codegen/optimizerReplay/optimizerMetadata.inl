namespace optimizer_replay {

inline bool isClosedMetadata(const llvm::Metadata &root, bool allowDistinct) {
	llvm::SmallVector<const llvm::Metadata *, 8> metadata = {&root};
	llvm::SmallVector<const llvm::Constant *, 8> constants;
	llvm::SmallPtrSet<const llvm::Metadata *, 8> seenMetadata;
	llvm::SmallPtrSet<const llvm::Constant *, 8> seenConstants;
	while (!metadata.empty()) {
		const auto *item = metadata.pop_back_val();
		if (!item || !seenMetadata.insert(item).second)
			continue;
		if (const auto *node = llvm::dyn_cast<llvm::MDNode>(item)) {
			if (!allowDistinct && node->isDistinct())
				return false;
			for (const auto &operand : node->operands())
				metadata.push_back(operand.get());
		} else if (const auto *value = llvm::dyn_cast<llvm::ConstantAsMetadata>(item)) {
			constants.push_back(value->getValue());
		} else if (!llvm::isa<llvm::MDString>(item)) {
			return false;
		}
	}
	while (!constants.empty()) {
		const auto *value = constants.pop_back_val();
		if (!seenConstants.insert(value).second)
			continue;
		if (llvm::isa<llvm::GlobalValue, llvm::BlockAddress>(value))
			return false;
		for (const auto &operand : value->operands()) {
			const auto *constant = llvm::dyn_cast<llvm::Constant>(operand.get());
			if (!constant)
				return false;
			constants.push_back(constant);
		}
	}
	return true;
}

inline std::string metadataGraphState(const llvm::Module &module, llvm::Metadata &root, bool allowDistinct) {
	if (!isClosedMetadata(root, allowDistinct))
		return "unsupported";
	llvm::Module isolated("metadata-query", module.getContext());
	isolated.getOrInsertNamedMetadata("value")->addOperand(llvm::MDNode::get(module.getContext(), &root));
	llvm::SmallVector<char, 256> bytes;
	llvm::raw_svector_ostream output(bytes);
	llvm::WriteBitcodeToFile(isolated, output);
	return llvm::toHex(llvm::BLAKE3::hash(llvm::arrayRefFromStringRef(llvm::StringRef(bytes.data(), bytes.size()))), true);
}

struct FlagQuery {
	static constexpr llvm::StringLiteral name = "module-flag";
	static constexpr llvm::StringLiteral key = "dynlex.optimizer.module-flags";
	using Result = llvm::Metadata;

	static const Result *read(const llvm::Module &module, llvm::StringRef flag) { return module.getModuleFlag(flag); }

	static std::string state(const llvm::Module &module, const Result *value) {
		if (!value)
			return "absent";
		if (const auto *integer = llvm::mdconst::dyn_extract<llvm::ConstantInt>(value)) {
			llvm::SmallString<48> digits;
			integer->getValue().toStringUnsigned(digits);
			return ("int" + llvm::Twine(integer->getBitWidth()) + ":" + llvm::StringRef(digits)).str();
		}
		if (const auto *string = llvm::dyn_cast<llvm::MDString>(value))
			return ("str:" + string->getString()).str();
		return metadataGraphState(module, *const_cast<Result *>(value), true);
	}
};

struct NamedMetadataQuery {
	static constexpr llvm::StringLiteral name = "module-named-metadata";
	static constexpr llvm::StringLiteral key = "dynlex.optimizer.named-metadata";
	using Result = llvm::NamedMDNode;

	static const Result *read(const llvm::Module &module, llvm::StringRef name) { return module.getNamedMetadata(name); }

	static std::string state(const llvm::Module &module, const Result *value) {
		if (!value)
			return "absent";
		llvm::SmallVector<llvm::Metadata *, 8> operands;
		for (const auto *node : value->operands())
			operands.push_back(const_cast<llvm::MDNode *>(node));
		// A distinct node can compare equal by itself while changing its sharing
		// with an attachment elsewhere in the module.
		return metadataGraphState(module, *llvm::MDTuple::get(module.getContext(), operands), false);
	}
};

template <typename Query> class ModuleMetadataInputs {
	const llvm::Module *module = nullptr;
	llvm::StringMap<std::string> first;
	bool mutableOrUnsupported = false;
	llvm::StringMap<const llvm::MDNode *> recorded;

  public:
	void begin(const llvm::Module &current) {
		module = &current;
		first.clear();
		mutableOrUnsupported = false;
	}

	void read(const llvm::Module &current, llvm::StringRef name, const typename Query::Result *value) {
		if (&current != module)
			return;
		auto key = Query::state(current, value);
		auto [entry, inserted] = first.try_emplace(name, key);
		if (key == "unsupported" || (!inserted && entry->getValue() != key))
			mutableOrUnsupported = true;
	}

	void write(const llvm::Module *current) {
		if (current == module)
			mutableOrUnsupported = true;
	}

	void finish(const llvm::Function &function, llvm::Module &snapshot) {
		const auto &current = *module;
		module = nullptr;
		if (first.empty() && !mutableOrUnsupported)
			return;
		auto &context = snapshot.getContext();
		llvm::SmallVector<llvm::Metadata *, 8> row = {llvm::MDString::get(context, function.getName())};
		for (const auto &entry : first) {
			auto name = entry.getKey();
			auto previous = llvm::StringRef(entry.getValue());
			if (Query::state(current, Query::read(current, name)) != previous)
				mutableOrUnsupported = true;
			row.push_back(llvm::MDString::get(context, name));
			row.push_back(llvm::MDString::get(context, previous));
		}
		if (mutableOrUnsupported)
			row.resize(1);
		snapshot.getOrInsertNamedMetadata(Query::key)->addOperand(llvm::MDNode::get(context, row));
	}

	void load(const llvm::Module &snapshot) {
		if (const auto *rows = snapshot.getNamedMetadata(Query::key))
			for (const auto *row : rows->operands())
				recorded.try_emplace(llvm::cast<llvm::MDString>(row->getOperand(0))->getString(), row);
	}

	bool matches(const llvm::Function &function) {
		const auto *row = recorded.lookup(function.getName());
		if (!row)
			return true;
		const auto &current = *function.getParent();
		if (row->getNumOperands() == 1)
			return false;
		for (unsigned i = 1; i < row->getNumOperands(); i += 2) {
			const auto name = llvm::cast<llvm::MDString>(row->getOperand(i))->getString();
			const auto previous = llvm::cast<llvm::MDString>(row->getOperand(i + 1))->getString();
			if (Query::state(current, Query::read(current, name)) != previous)
				return false;
		}
		return true;
	}
};

using ModuleFlagInputs = ModuleMetadataInputs<FlagQuery>;
using NamedMetadataInputs = ModuleMetadataInputs<NamedMetadataQuery>;
} // namespace optimizer_replay
