#pragma once
#include "llvm/ADT/DenseMap.h"
#include "llvm/IR/TrackingMDRef.h"
#include <cstddef>
#include <memory>
#include <span>
#include <string_view>

namespace llvm {
class Function;
class GlobalValue;
class GlobalVariable;
class Metadata;
class Module;
} // namespace llvm

struct ModulePartitionCloneWork {
	size_t definitions = 0;
	size_t declarations = 0;
};

enum class ModuleCloneReferences {
	Declarations,
	GlobalInitializers,
	Existing
};

struct ModuleCloneOptions {
	ModuleCloneReferences references = ModuleCloneReferences::Declarations;
	bool copyNamedMetadata = true;
};

using ModuleCloneMetadata = llvm::DenseMap<const llvm::Metadata *, llvm::TrackingMDRef>;

// One mapper owns prototypes, definition bodies, initializers and metadata for
// a clone operation. A supplied metadata map is borrowed until destruction.
class ModuleIRCloner {
	class Impl;
	std::unique_ptr<Impl> impl;

  public:
	ModuleIRCloner(
		llvm::Module &destination, ModulePartitionCloneWork &work,
		ModuleCloneReferences references = ModuleCloneReferences::Declarations, ModuleCloneMetadata *metadata = nullptr
	);
	~ModuleIRCloner();
	ModuleIRCloner(const ModuleIRCloner &) = delete;
	ModuleIRCloner &operator=(const ModuleIRCloner &) = delete;

	llvm::GlobalValue &reference(const llvm::GlobalValue &source);
	llvm::GlobalValue &declareGlobal(const llvm::GlobalValue &source, bool definition, std::string_view name = {});
	void copyFunction(const llvm::Function &source, llvm::Function &destination, bool preserveLocalUseOrder = false);
	void copyInitializer(const llvm::GlobalVariable &source, llvm::GlobalVariable &destination);
	void copyNamedMetadata(const llvm::Module &source);
	void finish();
};

// Copy selected definitions and demand referenced interfaces, optionally
// retaining referenced global-variable initializers as optimizer inputs.
std::unique_ptr<llvm::Module> cloneModulePartition(
	const llvm::Module &source, std::span<const llvm::GlobalValue *const> definitions, ModulePartitionCloneWork &work,
	ModuleCloneOptions options = {}
);
