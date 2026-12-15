using MetadataCopies = llvm::DenseMap<const llvm::Metadata *, llvm::TrackingMDRef>;

struct OptimizerDebugOwnership {
	using Anchors = llvm::SmallVector<const llvm::MDNode *, 8>;
	llvm::StringMap<const llvm::MDNode *> previous;
	bool enabled = false, compatible = true;
	size_t replayedAnchors = 0, missedAnchors = 0;

	static void copyUnitHeaders(const llvm::Module &source, llvm::Module &destination, MetadataCopies &mapping, bool publish) {
		auto *units = source.getNamedMetadata("llvm.dbg.cu");
		if (!units || units->getNumOperands() == 0)
			return;
		for (auto *node : units->operands()) {
			const auto &unit = *llvm::cast<llvm::DICompileUnit>(node);
			auto *header = llvm::MDNode::replaceWithDistinct(unit.clone());
			header->replaceEnumTypes({});
			header->replaceRetainedTypes({});
			header->replaceGlobalVariables({});
			header->replaceImportedEntities({});
			header->replaceMacros({});
			mapping[&unit] = llvm::TrackingMDRef(header);
			if (publish)
				destination.getOrInsertNamedMetadata("llvm.dbg.cu")->addOperand(header);
		}
		if (publish)
			for (auto name : {"Debug Info Version", "Dwarf Version"})
				if (auto *value = source.getModuleFlag(name))
					destination.addModuleFlag(llvm::Module::Warning, name, value);
	}

	void prepare(const llvm::Module &source, llvm::Module &destination, MetadataCopies &mapping) {
		enabled = source.getNamedMetadata("llvm.dbg.cu") != nullptr;
		if (enabled)
			copyUnitHeaders(source, destination, mapping, true);
	}

	void load(const llvm::Module &saved, const llvm::Module &live, MetadataCopies &mapping) {
		auto *old = saved.getNamedMetadata("llvm.dbg.cu");
		auto *current = live.getNamedMetadata("llvm.dbg.cu");
		enabled = current != nullptr;
		if (!old || !current) {
			compatible = old == current;
			return;
		}
		compatible = old->getNumOperands() == current->getNumOperands();
		if (!compatible)
			return;
		for (unsigned i = 0; i < old->getNumOperands(); ++i)
			mapping[old->getOperand(i)] = llvm::TrackingMDRef(current->getOperand(i));
		if (const auto *rows = saved.getNamedMetadata("dynlex.optimizer.debug-anchors"))
			for (const auto *row : rows->operands())
				previous.try_emplace(
					llvm::cast<llvm::MDString>(row->getOperand(0))->getString(), llvm::cast<llvm::MDNode>(row->getOperand(1))
				);
	}

	Anchors input(const llvm::Function &function) const {
		if (!enabled)
			return {};
		llvm::SmallVector<const llvm::Metadata *, 16> pending;
		auto attachments = [&](const auto &value) {
			llvm::SmallVector<std::pair<unsigned, llvm::MDNode *>, 4> rows;
			value.getAllMetadata(rows);
			for (const auto &row : rows)
				pending.push_back(row.second);
		};
		attachments(function);
		for (const auto &block : function)
			for (const auto &instruction : block) {
				attachments(instruction);
				for (const auto &record : instruction.getDbgRecordRange()) {
					pending.push_back(record.getDebugLoc().get());
					if (const auto *variable = llvm::dyn_cast<llvm::DbgVariableRecord>(&record))
						pending.push_back(variable->getVariable());
					else if (const auto *label = llvm::dyn_cast<llvm::DbgLabelRecord>(&record))
						pending.push_back(label->getLabel());
				}
			}
		llvm::SmallPtrSet<const llvm::MDNode *, 32> seen;
		Anchors result;
		while (!pending.empty()) {
			const auto *node = llvm::dyn_cast_if_present<llvm::MDNode>(pending.pop_back_val());
			if (!node || llvm::isa<llvm::DICompileUnit>(node) || !seen.insert(node).second)
				continue;
			// Recursive uniqued types can get a second identity when read
			// from a separate bitcode graph in the same context.
			if (llvm::isa<llvm::DIType>(node) ||
				(node->isDistinct() && llvm::isa<llvm::DINode, llvm::DILocation, llvm::DIAssignID>(node)))
				result.push_back(node);
			for (const auto &operand : node->operands())
				pending.push_back(operand.get());
		}
		return result;
	}

	void
	save(const llvm::Function &function, llvm::Module &snapshot, const Anchors &anchors, const MetadataCopies &mapping) const {
		if (anchors.empty())
			return;
		llvm::SmallVector<llvm::Metadata *, 8> values;
		for (const auto *anchor : anchors) {
			auto found = mapping.find(anchor);
			values.push_back(found == mapping.end() ? nullptr : found->second.get());
		}
		auto &context = snapshot.getContext();
		snapshot.getOrInsertNamedMetadata("dynlex.optimizer.debug-anchors")
			->addOperand(
				llvm::MDNode::get(
					context, {llvm::MDString::get(context, function.getName()), llvm::MDTuple::get(context, values)}
				)
			);
	}

	bool remap(const llvm::Function &function, const Anchors &anchors, MetadataCopies &mapping) {
		auto *old = previous.lookup(function.getName());
		if (!old)
			return true;
		if (old->getNumOperands() != anchors.size()) {
			++missedAnchors;
			return false;
		}
		for (auto [entry, anchor] : llvm::zip(old->operands(), anchors)) {
			if (!entry)
				continue;
			if (auto it = mapping.find(entry.get()); it != mapping.end() && it->second.get() != anchor) {
				++missedAnchors;
				return false;
			}
		}
		for (auto [entry, anchor] : llvm::zip(old->operands(), anchors))
			if (entry) {
				mapping[entry.get()] = llvm::TrackingMDRef(const_cast<llvm::MDNode *>(anchor));
				++replayedAnchors;
			}
		return true;
	}
};
