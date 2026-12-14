llvm::StringRef functionAliasState(llvm::Function &function, llvm::FunctionAnalysisManager &analyses) {
	const auto *result = analyses.getCachedResult<llvm::AAManager>(function);
	if (!result)
		return "absent";
	// DynLex targets use the default providers followed by the optional module GlobalsAA.
	llvm::AnalysisKey *expected[] = {llvm::BasicAA::ID(), llvm::ScopedNoAliasAA::ID(), llvm::TypeBasedAA::ID()};
	const auto providers = result->getProviderCount();
	if (result->getDependencyIDs() != llvm::ArrayRef(expected) || providers < 3 || providers > 4)
		llvm::report_fatal_error("Unexpected LLVM alias provider list");
	return providers == 4 ? "with-globals" : "local-only";
}
