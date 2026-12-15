#include "incrementalModulePartition.h"
#include "compilerUtils.h"
#include "incrementalModuleNames.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalAlias.h"
#include "llvm/IR/GlobalIFunc.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Module.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ValueMapper.h"
#include <queue>
#include <unordered_set>

class ModuleIRCloner::Impl final : public llvm::ValueMaterializer {
	llvm::Module &destination;
	llvm::ValueToValueMapTy values;
	std::unordered_set<const llvm::GlobalValue *> definitions;
	std::unordered_set<const llvm::GlobalVariable *> initialized;
	std::queue<const llvm::GlobalValue *> pendingInterfaces;
	ModulePartitionCloneWork &work;
	ModuleCloneReferences references;
	ModuleCloneMetadata *sharedMetadata;

	void copyComdat(llvm::GlobalObject &copy, const llvm::GlobalObject &original) {
		if (const llvm::Comdat *group = original.getComdat()) {
			auto *copiedGroup = destination.getOrInsertComdat(group->getName());
			copiedGroup->setSelectionKind(group->getSelectionKind());
			copy.setComdat(copiedGroup);
		}
	}

	void copyAttachments(llvm::GlobalObject &copy, const llvm::GlobalObject &original) {
		llvm::SmallVector<std::pair<unsigned, llvm::MDNode *>, 4> metadata;
		original.getAllMetadata(metadata);
		for (const auto &[kind, node] : metadata)
			copy.addMetadata(kind, *llvm::MapMetadata(node, values, llvm::RF_None, nullptr, this));
	}

	void bind(const llvm::GlobalValue &source, llvm::GlobalValue &copy) {
		requireCompilerInvariant(
			source.getValueType() == copy.getValueType() && source.getAddressSpace() == copy.getAddressSpace(),
			"cloned symbol has an incompatible declaration"
		);
		if (auto found = values.find(&source); found != values.end())
			requireCompilerInvariant(found->second == &copy, "cloned symbol was bound twice");
		else
			values[&source] = &copy;
	}

	llvm::GlobalValue &declare(const llvm::GlobalValue &original, llvm::StringRef name) {
		if (auto found = values.find(&original); found != values.end())
			return *llvm::cast<llvm::GlobalValue>(found->second);
		bool definition = definitions.contains(&original);
		llvm::GlobalValue *copy;
		if (const auto *function = llvm::dyn_cast<llvm::Function>(&original)) {
			auto *declared = llvm::Function::Create(
				function->getFunctionType(),
				definition || function->isDeclaration() ? function->getLinkage() : llvm::GlobalValue::ExternalLinkage,
				function->getAddressSpace(), name, &destination
			);
			declared->copyAttributesFrom(function);
			if (!definition)
				declared->setPersonalityFn(nullptr);
			copy = declared;
		} else if (const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(&original)) {
			auto *declared = new llvm::GlobalVariable(
				destination, global->getValueType(), global->isConstant(),
				definition || global->isDeclaration() ? global->getLinkage() : llvm::GlobalValue::ExternalLinkage, nullptr,
				name, nullptr, global->getThreadLocalMode(), global->getAddressSpace()
			);
			declared->copyAttributesFrom(global);
			copy = declared;
		} else if (definition && llvm::isa<llvm::GlobalAlias>(original)) {
			auto *alias = llvm::GlobalAlias::create(
				original.getValueType(), original.getAddressSpace(), original.getLinkage(), name, &destination
			);
			alias->copyAttributesFrom(llvm::cast<llvm::GlobalAlias>(&original));
			copy = alias;
		} else if (definition && llvm::isa<llvm::GlobalIFunc>(original)) {
			auto *ifunc = llvm::GlobalIFunc::create(
				original.getValueType(), original.getAddressSpace(), original.getLinkage(), name, nullptr, &destination
			);
			ifunc->copyAttributesFrom(llvm::cast<llvm::GlobalIFunc>(&original));
			copy = ifunc;
		} else if (original.getValueType()->isFunctionTy()) {
			// LLVM aliases and indirect functions have no declaration form.
			copy = llvm::Function::Create(
				llvm::cast<llvm::FunctionType>(original.getValueType()), llvm::GlobalValue::ExternalLinkage,
				original.getAddressSpace(), name, &destination
			);
		} else {
			const auto &alias = llvm::cast<llvm::GlobalAlias>(original);
			copy = new llvm::GlobalVariable(
				destination, alias.getValueType(), false, llvm::GlobalValue::ExternalLinkage, nullptr, name, nullptr,
				alias.getThreadLocalMode(), alias.getAddressSpace()
			);
		}
		values[&original] = copy;
		pendingInterfaces.push(&original);
		if (definition)
			work.definitions++;
		else
			work.declarations++;
		return *copy;
	}

	llvm::Value *materialize(llvm::Value *value) override {
		const auto *global = llvm::dyn_cast<llvm::GlobalValue>(value);
		if (!global)
			return nullptr; // LLVM maps local values and composite constants itself.
		if (auto found = values.find(global); found != values.end())
			return found->second;
		if (global->hasName())
			if (auto *existing = destination.getNamedValue(global->getName())) {
				bind(*global, *existing);
				return existing;
			}
		requireCompilerInvariant(references != ModuleCloneReferences::Existing, "replay referenced an absent global");
		if (references == ModuleCloneReferences::GlobalInitializers && llvm::isa<llvm::GlobalVariable>(global) &&
			!global->isDeclaration())
			definitions.insert(global);
		return &declare(*global, global->getName());
	}

	void restoreUseOrder(const llvm::Value &source) {
		if (!source.hasNUsesOrMore(2))
			return;
		llvm::Value *copy = values.lookup(&source);
		llvm::SmallDenseMap<const llvm::Use *, unsigned, 8> ranks;
		unsigned index = 0;
		for (const llvm::Use &use : source.uses()) {
			auto *user = llvm::cast_if_present<llvm::User>(values.lookup(use.getUser()));
			requireCompilerInvariant(user, "cloned function shares an external local value");
			ranks.try_emplace(&user->getOperandUse(use.getOperandNo()), index++);
		}
		requireCompilerInvariant(index == copy->getNumUses(), "cloned function has different local uses");
		copy->sortUseList([&](const llvm::Use &left, const llvm::Use &right) {
			return ranks.lookup(&left) < ranks.lookup(&right);
		});
	}

  public:
	Impl(
		llvm::Module &destination, ModulePartitionCloneWork &work, ModuleCloneReferences references,
		ModuleCloneMetadata *metadata
	)
		: destination(destination), work(work), references(references), sharedMetadata(metadata) {
		if (sharedMetadata)
			values.MD().swap(*sharedMetadata);
	}

	~Impl() {
		requireCompilerInvariant(pendingInterfaces.empty(), "module clone was not finished");
		if (sharedMetadata)
			values.MD().swap(*sharedMetadata);
	}

	llvm::GlobalValue &reference(const llvm::GlobalValue &source) {
		return *llvm::cast<llvm::GlobalValue>(materialize(const_cast<llvm::GlobalValue *>(&source)));
	}

	llvm::GlobalValue &declareGlobal(const llvm::GlobalValue &source, bool definition, std::string_view name) {
		if (definition)
			definitions.insert(&source);
		return declare(source, name.empty() ? source.getName() : llvm::StringRef(name));
	}

	void copyFunction(const llvm::Function &source, llvm::Function &copy, bool preserveLocalUseOrder) {
		requireCompilerInvariant(&source != &copy, "function clone overwrote its source");
		bind(source, copy);
		if (definitions.insert(&source).second)
			work.definitions++;
		copy.deleteBody();
		copy.setLinkage(source.getLinkage());
		copy.clearMetadata();
		for (auto &argument : copy.args())
			argument.setName("");
		for (auto [original, argument] : llvm::zip(source.args(), copy.args())) {
			argument.setName(original.getName());
			values[&original] = &argument;
		}
		llvm::SmallVector<llvm::ReturnInst *, 4> returns;
		llvm::CloneFunctionInto(
			&copy, &source, values, llvm::CloneFunctionChangeType::ClonedModule, returns, "", nullptr, nullptr, this
		);
		copyLLVMFunctionNameState(source, copy);
		copyComdat(copy, source);
		if (preserveLocalUseOrder) {
			for (const auto &argument : source.args())
				restoreUseOrder(argument);
			for (const auto &block : source) {
				restoreUseOrder(block);
				for (const auto &instruction : block)
					restoreUseOrder(instruction);
			}
		}
	}

	void copyInitializer(const llvm::GlobalVariable &source, llvm::GlobalVariable &copy) {
		bind(source, copy);
		if (definitions.insert(&source).second)
			work.definitions++;
		if (source.hasInitializer())
			copy.setInitializer(llvm::MapValue(source.getInitializer(), values, llvm::RF_None, nullptr, this));
		initialized.insert(&source);
		copyComdat(copy, source);
	}

	void copyNamedMetadata(const llvm::Module &source) {
		for (const llvm::NamedMDNode &named : source.named_metadata()) {
			auto *copy = destination.getOrInsertNamedMetadata(named.getName());
			for (const llvm::MDNode *node : named.operands())
				copy->addOperand(llvm::MapMetadata(node, values, llvm::RF_None, nullptr, this));
		}
	}

	void finish() {
		while (!pendingInterfaces.empty()) {
			const auto *original = pendingInterfaces.front();
			pendingInterfaces.pop();
			auto *copy = llvm::cast<llvm::GlobalValue>(values.lookup(original));
			if (const auto *function = llvm::dyn_cast<llvm::Function>(original)) {
				if (!definitions.contains(original)) {
					auto *declared = llvm::cast<llvm::Function>(copy);
					if (function->isDeclaration())
						copyAttachments(*declared, *function);
					if (function->hasPrefixData())
						declared->setPrefixData(
							llvm::MapValue(function->getPrefixData(), values, llvm::RF_None, nullptr, this)
						);
					if (function->hasPrologueData())
						declared->setPrologueData(
							llvm::MapValue(function->getPrologueData(), values, llvm::RF_None, nullptr, this)
						);
				}
			} else if (const auto *global = llvm::dyn_cast<llvm::GlobalVariable>(original)) {
				copyAttachments(*llvm::cast<llvm::GlobalVariable>(copy), *global);
				if (definitions.contains(original) && !initialized.contains(global))
					copyInitializer(*global, *llvm::cast<llvm::GlobalVariable>(copy));
			} else if (definitions.contains(original)) {
				if (const auto *alias = llvm::dyn_cast<llvm::GlobalAlias>(original))
					llvm::cast<llvm::GlobalAlias>(copy)->setAliasee(
						llvm::MapValue(alias->getAliasee(), values, llvm::RF_None, nullptr, this)
					);
				else if (const auto *ifunc = llvm::dyn_cast<llvm::GlobalIFunc>(original))
					llvm::cast<llvm::GlobalIFunc>(copy)->setResolver(
						llvm::MapValue(ifunc->getResolver(), values, llvm::RF_None, nullptr, this)
					);
			}
		}
	}
};

ModuleIRCloner::ModuleIRCloner(
	llvm::Module &destination, ModulePartitionCloneWork &work, ModuleCloneReferences references, ModuleCloneMetadata *metadata
)
	: impl(std::make_unique<Impl>(destination, work, references, metadata)) {}
ModuleIRCloner::~ModuleIRCloner() = default;
llvm::GlobalValue &ModuleIRCloner::reference(const llvm::GlobalValue &source) { return impl->reference(source); }
llvm::GlobalValue &ModuleIRCloner::declareGlobal(const llvm::GlobalValue &source, bool definition, std::string_view name) {
	return impl->declareGlobal(source, definition, name);
}
void ModuleIRCloner::copyFunction(const llvm::Function &source, llvm::Function &destination, bool preserveLocalUseOrder) {
	impl->copyFunction(source, destination, preserveLocalUseOrder);
}
void ModuleIRCloner::copyInitializer(const llvm::GlobalVariable &source, llvm::GlobalVariable &destination) {
	impl->copyInitializer(source, destination);
}
void ModuleIRCloner::copyNamedMetadata(const llvm::Module &source) { impl->copyNamedMetadata(source); }
void ModuleIRCloner::finish() { impl->finish(); }

std::unique_ptr<llvm::Module> cloneModulePartition(
	const llvm::Module &source, std::span<const llvm::GlobalValue *const> definitions, ModulePartitionCloneWork &work,
	ModuleCloneOptions options
) {
	auto destination = std::make_unique<llvm::Module>(source.getModuleIdentifier(), source.getContext());
	destination->setSourceFileName(source.getSourceFileName());
	destination->setDataLayout(source.getDataLayout());
	destination->setTargetTriple(source.getTargetTriple());
	destination->setModuleInlineAsm(source.getModuleInlineAsm());
	ModuleIRCloner cloner(*destination, work, options.references);
	llvm::SmallVector<std::pair<const llvm::Function *, llvm::Function *>, 8> functions;
	for (const auto *value : definitions) {
		requireCompilerInvariant(!value->isDeclaration(), "partition requested a declaration as a definition");
		auto &copy = cloner.declareGlobal(*value, true);
		if (const auto *function = llvm::dyn_cast<llvm::Function>(value))
			functions.emplace_back(function, &llvm::cast<llvm::Function>(copy));
	}
	for (auto [sourceFunction, copy] : functions)
		cloner.copyFunction(*sourceFunction, *copy);
	if (options.copyNamedMetadata)
		cloner.copyNamedMetadata(source);
	cloner.finish();
	return destination;
}
