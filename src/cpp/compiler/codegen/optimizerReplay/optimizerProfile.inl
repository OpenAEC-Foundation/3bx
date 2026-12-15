inline std::string profileDigest(const llvm::ProfileSummaryInfo &profile) {
	const auto state = profile.getCachedState();
	if (!state.Summary)
		return "empty";
	std::string contents;
	llvm::raw_string_ostream text(contents);
	const auto &s = *state.Summary;
	text << s.getKind() << ',' << s.getTotalCount() << ',' << s.getMaxCount() << ',' << s.getMaxInternalCount() << ','
		 << s.getMaxFunctionCount() << ',' << s.getNumCounts() << ',' << s.getNumFunctions() << ',' << s.isPartialProfile()
		 << ',' << std::bit_cast<uint64_t>(s.getPartialProfileRatio()) << '\n';
	for (const auto &entry : state.Summary->getDetailedSummary())
		text << entry.Cutoff << ',' << entry.MinCount << ',' << entry.NumCounts << '\n';
	auto optional = [&](auto value) {
		if (value)
			text << *value;
		text << ',';
	};
	optional(state.HotCountThreshold);
	optional(state.ColdCountThreshold);
	optional(state.HasHugeWorkingSetSize);
	optional(state.HasLargeWorkingSetSize);
	text << '\n';
	llvm::SmallVector<std::pair<int, uint64_t>, 8> memo;
	for (auto entry : state.Thresholds)
		memo.emplace_back(entry.first, entry.second);
	llvm::sort(memo);
	for (auto [cutoff, threshold] : memo)
		text << cutoff << ',' << threshold << '\n';

	return llvm::toHex(llvm::BLAKE3::hash(llvm::arrayRefFromStringRef(contents)), true);
}

class CachedAnalysisState {
	llvm::ModuleAnalysisManager &modules;

  public:
	explicit CachedAnalysisState(llvm::ModuleAnalysisManager &modules) : modules(modules) {}
	std::string profile(llvm::Function &function) {
		auto *summary = modules.getCachedResult<llvm::ProfileSummaryAnalysis>(*function.getParent());
		return summary ? profileDigest(*summary) : "absent";
	}
};
