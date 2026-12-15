#pragma once
#include "llvm/IR/Function.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/ValueSymbolTable.h"
#include "llvm/Support/Endian.h"
#include <stdexcept>
#include <string>
#include <string_view>

inline constexpr std::string_view cachedModuleMagic{"DLIR\1\0\0\0", 8};

// Bitcode retains the surviving names, but not allocations which were removed.
// A cache envelope preserves that state without changing the immutable module.
inline std::string captureLLVMModuleNameState(const llvm::Module &module) {
	std::string state(cachedModuleMagic);
	state.resize(16 + module.size() * 4);
	llvm::support::endian::write32le(state.data() + 8, module.getValueSymbolTable().getUniqueNameCounter());
	llvm::support::endian::write32le(state.data() + 12, module.size());
	size_t offset = 16;
	for (const llvm::Function &function : module) {
		const auto *table = function.getValueSymbolTable();
		llvm::support::endian::write32le(state.data() + offset, table ? table->getUniqueNameCounter() : 0);
		offset += 4;
	}
	return state;
}

inline size_t llvmModuleNameStateSize(std::string_view data) {
	if (data.size() < 16 || !data.starts_with(cachedModuleMagic))
		throw std::runtime_error("invalid cached LLVM module envelope");
	auto functions = llvm::support::endian::read32le(data.data() + 12);
	if (functions > (data.size() - 16) / 4)
		throw std::runtime_error("truncated cached LLVM module name state");
	return 16 + size_t(functions) * 4;
}

inline void restoreLLVMModuleNameState(llvm::Module &module, std::string_view state) {
	if (module.size() != llvm::support::endian::read32le(state.data() + 12))
		throw std::runtime_error("cached LLVM module changed its function inventory while parsing");
	module.getValueSymbolTable().restoreUniqueNameCounter(llvm::support::endian::read32le(state.data() + 8));
	size_t offset = 16;
	for (llvm::Function &function : module) {
		if (auto *table = function.getValueSymbolTable())
			table->restoreUniqueNameCounter(llvm::support::endian::read32le(state.data() + offset));
		offset += 4;
	}
}

inline void copyLLVMFunctionNameState(const llvm::Function &source, llvm::Function &destination) {
	const auto *original = source.getValueSymbolTable();
	auto *copy = destination.getValueSymbolTable();
	if (original && copy)
		copy->restoreUniqueNameCounter(original->getUniqueNameCounter());
}
