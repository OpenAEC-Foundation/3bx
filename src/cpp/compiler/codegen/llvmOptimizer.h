#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace llvm {
class Module;
class TargetMachine;
} // namespace llvm

struct LLVMOptimizerSettings {
	int optimizationLevel = 2;
	bool prepareThinLTO = false;
	std::optional<bool> loopVectorization, slpVectorization, loopUnrolling;
};

struct LLVMOptimizerReplayInput {
	std::string_view identity;
	std::string_view previous;
};

struct LLVMOptimizerReplayWork {
	size_t reused = 0, executed = 0;
	double encodeMilliseconds = 0;
	size_t debugAnchorsReused = 0, debugAnchorConflicts = 0;
	size_t restoredBodies = 0, unchangedBodies = 0;
	double digestMilliseconds = 0, globalsMilliseconds = 0;
	size_t globalsSnapshots = 0, globalsReused = 0, globalsQueries = 0;
	size_t symbolQueries = 0, absentSymbolInputs = 0, rejectedSymbolInputs = 0;
};

struct LLVMOptimizerReplayProduct {
	std::string snapshot;
	LLVMOptimizerReplayWork work;
};

// Both cached and ordinary optimization use this pipeline builder. The caller
// owns persisted bytes; every product includes its effective pipeline settings.
LLVMOptimizerReplayProduct runLLVMOptimizerPipeline(
	llvm::Module &module, llvm::TargetMachine *machine, const LLVMOptimizerSettings &settings,
	const LLVMOptimizerReplayInput *reuse = nullptr
);
