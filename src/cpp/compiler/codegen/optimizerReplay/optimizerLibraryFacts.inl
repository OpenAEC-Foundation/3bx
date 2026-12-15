struct OptimizerLibraryFacts {
	std::string libraries;
	llvm::StringRef typeAlias;

	static OptimizerLibraryFacts read(llvm::Function &function, llvm::FunctionAnalysisManager &analyses) {
		const auto *library = analyses.getCachedResult<llvm::TargetLibraryAnalysis>(function);
		const auto *typeAlias = analyses.getCachedResult<llvm::TypeBasedAA>(function);
		const auto mode = !typeAlias ? "absent" : typeAlias->isUsingTypeSanitizer() ? "sanitized" : "ordinary";
		return {library ? library->getUnavailableFunctionOverrides().to_string() : "absent", mode};
	}
};
