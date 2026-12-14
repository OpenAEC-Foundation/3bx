class OptimizerBranchFacts {
	static std::string digest(llvm::StringRef text) {
		return llvm::toHex(llvm::BLAKE3::hash(llvm::arrayRefFromStringRef(text)), true);
	}

	static std::string probabilities(const llvm::Function &function, const llvm::BranchProbabilityInfo &analysis) {
		std::string result;
		llvm::raw_string_ostream stream(result);
		for (const auto &block : function) {
			stream << analysis.hasExplicitEdgeProbabilities(&block) << ':';
			const auto *terminator = block.getTerminator();
			for (unsigned edge = 0; edge < terminator->getNumSuccessors(); ++edge)
				stream << analysis.getEdgeProbability(&block, edge).getNumerator() << ',';
			stream << '\n';
		}
		return digest(result);
	}

	static std::string frequencies(const llvm::Function &function, llvm::BlockFrequencyInfo &analysis) {
		std::string result;
		llvm::raw_string_ostream stream(result);
		stream << analysis.getEntryFreq().getFrequency() << '\n';
		for (const auto &block : function)
			stream << analysis.getBlockFreq(&block).getFrequency() << ':' << analysis.isIrrLoopHeader(&block) << '\n';
		return digest(result);
	}

  public:
	static std::pair<std::string, std::string> snapshot(llvm::Function &function, llvm::FunctionAnalysisManager &analyses) {
		auto *bpi = analyses.getCachedResult<llvm::BranchProbabilityAnalysis>(function);
		auto *bfi = analyses.getCachedResult<llvm::BlockFrequencyAnalysis>(function);
		return {bpi ? probabilities(function, *bpi) : "absent", bfi ? frequencies(function, *bfi) : "absent"};
	}
};
