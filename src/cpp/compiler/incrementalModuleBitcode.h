#pragma once
#include "incrementalModuleNames.h"
#include "llvm/Bitcode/BitcodeReader.h"
#include "llvm/Bitcode/BitcodeWriter.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/MemoryBufferRef.h"
#include "llvm/Support/raw_ostream.h"
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

inline std::string serializeCachedModule(const llvm::Module &module, bool preserveUseListOrder = false) {
	auto bitcode = captureLLVMModuleNameState(module);
	llvm::raw_string_ostream output(bitcode);
	llvm::WriteBitcodeToFile(module, output, preserveUseListOrder);
	output.flush();
	return bitcode;
}

inline std::string serializeLLVMPartitionInput(const llvm::Module &module) {
	// Another pipeline can register metadata kinds, operand bundles or sync
	// scopes in the same context without changing this partition.
	auto bytes = captureLLVMModuleNameState(module);
	{
		llvm::raw_string_ostream output(bytes);
		llvm::BitcodeWriter writer(output);
		writer.writeModule(module, llvm::BitcodeWriter::RegistryMode::Referenced, true);
		writer.writeStrtab();
	}
	return bytes;
}

inline std::unique_ptr<llvm::Module>
parseCachedModule(std::string_view bitcode, llvm::LLVMContext &context, llvm::ParserCallbacks callbacks = {}) {
	const auto stateSize = llvmModuleNameStateSize(bitcode);
	auto payload = bitcode.substr(stateSize);
	llvm::MemoryBufferRef buffer(llvm::StringRef(payload.data(), payload.size()), "cached LLVM module");
	auto parsed = llvm::parseBitcodeFile(buffer, context, std::move(callbacks));
	if (!parsed)
		throw std::runtime_error("invalid cached LLVM bitcode: " + llvm::toString(parsed.takeError()));
	restoreLLVMModuleNameState(**parsed, bitcode.substr(0, stateSize));
	return std::move(*parsed);
}
