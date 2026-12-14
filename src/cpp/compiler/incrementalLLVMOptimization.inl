void optimizeCachedLLVMModule(
	ParseContext &context, llvm::Module &module, const fs::path &directory, const std::string &environment,
	BuildStatistics &statistics
) {
	if (!context.options.optimizationLevel)
		return;
	const auto loadStart = Clock::now();
	// The environment contains the compiler identity, source entry, target and
	// options. Individual pipeline products validate current IR and query inputs.
	// Atomic replacement keeps one snapshot per environment across edits.
	const auto path = directory / ("llvm-optimizer-" + digest(environment) + ".entry");
	auto previous = IncrementalCacheEntry::open(path);
	const LLVMOptimizerReplayInput input{environment, previous ? previous->payload() : std::string_view{}};
	statistics.llvmOptimizerLoadMilliseconds += elapsedMilliseconds(loadStart);
	auto product = optimizeLLVMModule(context, module, input);
	previous.reset();
	statistics.llvmOptimizer = product.work;
	const auto saveStart = Clock::now();
	writeEntry(path, product.snapshot);
	statistics.llvmOptimizerSnapshotBytes += product.snapshot.size();
	statistics.llvmOptimizerStoreMilliseconds += elapsedMilliseconds(saveStart);
}
