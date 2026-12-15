struct OptimizerGlobalsState {
	std::string digest = "absent";
	size_t snapshots = 0, reused = 0;
	const llvm::GlobalsAAResult *last = nullptr;
	uint64_t lastRevision = 0;
	std::optional<OptimizerValueIdentities> identities;
	double snapshotMs = 0;

	static const llvm::GlobalsAAResult *cached(llvm::Function &function, llvm::FunctionAnalysisManager &analyses) {
		auto &proxy = analyses.getResult<llvm::ModuleAnalysisManagerFunctionProxy>(function);
		return proxy.getCachedResult<llvm::GlobalsAA>(*function.getParent());
	}

	uint64_t revision(llvm::Function &function, llvm::FunctionAnalysisManager &analyses) const {
		const auto *result = cached(function, analyses);
		return result ? result->getStateRevision() : 0;
	}

	llvm::StringRef snapshot(llvm::Function &function, llvm::FunctionAnalysisManager &analyses) {
		auto started = Clock::now();
		llvm::scope_exit tally([&] {
			snapshotMs += milliseconds(started);
		});
		const auto *result = cached(function, analyses);
		if (!result) {
			last = nullptr;
			identities.reset();
			digest = "absent";
			return digest;
		}
		if (last == result && lastRevision == result->getStateRevision() && identities->matches()) {
			++reused;
			return digest;
		}
		last = result;
		lastRevision = result->getStateRevision();
		const auto state = result->getCachedState();
		const auto &module = *function.getParent();
		identities.emplace(module);
		auto identity = [&](const llvm::Value *value) -> std::string {
			return identities->get(value).str();
		};
		std::vector<std::string> rows;
		auto row = [&](std::initializer_list<llvm::StringRef> fields) {
			std::string &out = rows.emplace_back();
			for (auto field : fields) {
				out += std::to_string(field.size()) + ":";
				out.append(field.data(), field.size());
			}
		};
		row({"layout", state.DataLayout});
		row({"unknown", state.UnknownFunctionsWithLocalLinkage ? "1" : "0"});
		for (auto *global : state.NonAddressTakenGlobals)
			row({"non-address-taken", identity(global)});
		for (auto *global : state.IndirectGlobals)
			row({"indirect", identity(global)});
		for (const auto &[value, owner] : state.Allocations)
			row({"allocation", identity(value), identity(owner)});
		for (const auto &entry : state.Functions) {
			auto name = identity(entry.FunctionValue);
			row({"function", name, std::to_string(unsigned(entry.Effects)), entry.MayReadAnyGlobal ? "1" : "0"});
			for (const auto &[global, effect] : entry.Globals)
				row({"effect", name, identity(global), std::to_string(unsigned(effect))});
		}
		std::map<unsigned, std::string> components;
		for (const auto &[owner, id] : state.SCCs) {
			auto name = identity(owner);
			auto [it, inserted] = components.try_emplace(id, name);
			if (!inserted && name < it->second)
				it->second = name;
		}
		for (const auto &[owner, id] : state.SCCs)
			row({"component", identity(owner), components.at(id)});
		llvm::sort(rows);
		llvm::BLAKE3 hash;
		for (const auto &text : rows) {
			hash.update(llvm::StringRef(text));
			hash.update(llvm::StringRef("\0", 1));
		}
		digest = llvm::toHex(hash.final(), true);
		++snapshots;
		return digest;
	}
};
