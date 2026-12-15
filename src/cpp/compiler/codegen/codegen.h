#pragma once
#include "llvmOptimizer.h"
#include "parseContext.h"

bool initializeTargetLayout(ParseContext &context);
void optimizeLLVMModule(ParseContext &context, llvm::Module &module, bool prepareThinLTO = false);
LLVMOptimizerReplayProduct optimizeLLVMModule(
	ParseContext &context, llvm::Module &module, const LLVMOptimizerReplayInput &reuse, bool prepareThinLTO = false
);
bool generateCode(ParseContext &context, const std::function<bool(ParseContext &)> &outputEmitter = {});
