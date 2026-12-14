class OptimizerSnapshotRows {
	struct Row {
		llvm::StringRef table;
		llvm::MDNode *product;
	};
	llvm::StringMap<llvm::SmallVector<Row, 8>> rows;

  public:
	explicit OptimizerSnapshotRows(llvm::Module &snapshot) {
		for (auto &table : snapshot.named_metadata()) {
			auto name = table.getName();
			if (!name.starts_with("dynlex.optimizer.") || name == "dynlex.optimizer.pipeline-key" ||
				name == "dynlex.optimizer.debug-anchors")
				continue;
			for (auto *record : table.operands()) {
				auto function = llvm::cast<llvm::MDString>(record->getOperand(0))->getString();
				rows[function].push_back({name, record});
			}
		}
	}

	void carry(const llvm::Function &function, llvm::Module &destination) const {
		auto entry = rows.find(function.getName());
		if (entry == rows.end())
			llvm::report_fatal_error("Missing validated optimizer snapshot product");
		for (const auto &row : entry->second)
			destination.getOrInsertNamedMetadata(row.table)->addOperand(row.product);
	}
};
