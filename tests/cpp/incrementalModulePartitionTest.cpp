#include "compiler/incrementalModulePartition.h"
#include "compiler/incrementalModuleBitcode.h"
#include "llvm/AsmParser/Parser.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalAlias.h"
#include "llvm/IR/GlobalIFunc.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/ValueSymbolTable.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/raw_ostream.h"
#include <array>
#include <cstdlib>
#include <string>

static void expect(bool condition, const char *message) {
	if (!condition) {
		llvm::errs() << message << '\n';
		std::exit(1);
	}
}

static std::unique_ptr<llvm::Module> parse(llvm::LLVMContext &context, const std::string &source) {
	llvm::SMDiagnostic error;
	auto module = llvm::parseAssemblyString(source, error, context);
	if (!module)
		error.print("partition test", llvm::errs());
	expect(module && !llvm::verifyModule(*module, &llvm::errs()), "invalid test module");
	return module;
}

static void checkNameState() {
	llvm::LLVMContext context;
	auto module = parse(context, "define i32 @f(i32 %taken) { entry: ret i32 %taken }");
	auto *function = module->getFunction("f");
	auto add = [](llvm::Function &owner, llvm::StringRef name) {
		return llvm::BinaryOperator::CreateAdd(
			owner.getArg(0), llvm::ConstantInt::get(owner.getArg(0)->getType(), 1), name,
			owner.getEntryBlock().getTerminator()->getIterator()
		);
	};
	auto *first = add(*function, "temporary");
	auto *second = add(*function, "temporary");
	first->eraseFromParent();
	second->eraseFromParent();
	const auto sequence = function->getValueSymbolTable()->getUniqueNameCounter();
	expect(sequence > 0, "fixture did not advance the local name sequence");
	auto *temporary = new llvm::GlobalVariable(
		*module, llvm::Type::getInt32Ty(context), false, llvm::GlobalValue::ExternalLinkage, nullptr, "f"
	);
	temporary->eraseFromParent();
	const auto globalSequence = module->getValueSymbolTable().getUniqueNameCounter();
	expect(globalSequence > 0, "fixture did not advance the global name sequence");
	llvm::LLVMContext restoredContext;
	const llvm::Module &immutable = *module;
	auto restored = parseCachedModule(serializeCachedModule(immutable), restoredContext);
	expect(module->named_metadata_empty(), "cache serialization changed the source module metadata");
	expect(restored->named_metadata_empty(), "cache state leaked into restored module metadata");
	expect(restored->getValueSymbolTable().getUniqueNameCounter() == globalSequence, "cached module lost its name sequence");
	auto *restoredFunction = restored->getFunction("f");
	expect(
		restoredFunction->getValueSymbolTable()->getUniqueNameCounter() == sequence, "cached function lost its name sequence"
	);
	std::array<const llvm::GlobalValue *, 1> definitions{restoredFunction};
	ModulePartitionCloneWork work;
	auto copy = cloneModulePartition(*restored, definitions, work);
	expect(
		copy->getFunction("f")->getValueSymbolTable()->getUniqueNameCounter() == sequence,
		"cloned function lost its name sequence"
	);
	auto *freshValue = add(*function, "taken");
	auto *cachedValue = add(*restoredFunction, "taken");
	auto *clonedValue = add(*copy->getFunction("f"), "taken");
	expect(freshValue->getName() == cachedValue->getName(), "cached function allocated a different local name");
	expect(freshValue->getName() == clonedValue->getName(), "cloned function allocated a different local name");
}

static void checkPartitionRegistryInputs() {
	llvm::LLVMContext context;
	auto part = parse(context, "define i32 @f() { ret i32 1 }");
	const auto input = serializeLLVMPartitionInput(*part);
	context.getMDKindID("heapallocsite");
	context.getOrInsertBundleTag("nonnull");
	context.getOrInsertSyncScopeID("unrelated");
	expect(serializeLLVMPartitionInput(*part) == input, "An unrelated context registration invalidated an object");
	part->getFunction("f")->setMetadata("heapallocsite", llvm::MDNode::get(context, {}));
	expect(serializeLLVMPartitionInput(*part) != input, "Referenced metadata was omitted from the partition key");
}

int main() {
	checkPartitionRegistryInputs();
	checkNameState();
	llvm::LLVMContext context;
	const std::string source = R"(
        @value = global i32 9, align 16, !test !0
        @meta = global i32 5, !test !1
        @annotation = global i32 3
        define i32 @target(i32 %x) nounwind { ret i32 %x }
        define i32 @unrelated() { ret i32 0 }
        define i32 @entry(i32 %x) {
            %call = call i32 @target(i32 %x)
            %value = load i32, ptr @value, !test !0
            %result = add i32 %call, %value
            ret i32 %result
        }
        !0 = !{ptr @meta}
        !1 = !{ptr @value}
        !named = !{!2}
        !2 = !{ptr @annotation}
        !llvm.module.flags = !{!3}
        !3 = !{i32 1, !"wchar_size", i32 4}
    )";
	auto module = parse(context, source);
	std::array<const llvm::GlobalValue *, 1> selected{module->getFunction("entry")};
	ModulePartitionCloneWork work;
	auto copy = cloneModulePartition(*module, selected, work);
	expect(!llvm::verifyModule(*copy, &llvm::errs()), "partition contains foreign values or invalid metadata");
	expect(work.definitions == 1 && work.declarations == 4, "partition copied unrelated globals");
	expect(std::distance(copy->global_values().begin(), copy->global_values().end()) == 5, "wrong closure size");
	expect(copy->getFunction("target")->isDeclaration(), "copied a dependency body");
	expect(copy->getFunction("target")->hasFnAttribute(llvm::Attribute::NoUnwind), "lost declaration attributes");
	expect(copy->getGlobalVariable("value")->getAlign() == llvm::Align(16), "lost global alignment");
	expect(copy->getGlobalVariable("value")->isDeclaration(), "copied an unrelated initializer");
	expect(copy->getModuleFlag("wchar_size") == module->getModuleFlag("wchar_size"), "lost module flags");
	expect(module->getFunction("unrelated") && module->getFunction("entry")->getParent() == module.get(), "source changed");
	auto weak = parse(context, R"(
        @weak_value = extern_weak global i32
        declare extern_weak i32 @weak_function()
        define i32 @read_weak() { %r = call i32 @weak_function() %v = load i32, ptr @weak_value %a = add i32 %r, %v ret i32 %a }
    )");
	std::array<const llvm::GlobalValue *, 1> weakDefinitions{weak->getFunction("read_weak")};
	ModulePartitionCloneWork weakWork;
	auto weakCopy = cloneModulePartition(*weak, weakDefinitions, weakWork);
	expect(!llvm::verifyModule(*weakCopy, &llvm::errs()), "invalid weak declaration partition");
	expect(weakCopy->getFunction("weak_function")->hasExternalWeakLinkage(), "lost weak function linkage");
	expect(weakCopy->getGlobalVariable("weak_value")->hasExternalWeakLinkage(), "lost weak global linkage");

	auto aliases = parse(context, R"(
        @alias = alias i32 (), ptr @actual
        @indirect = ifunc i32 (), ptr @resolve
        define i32 @actual() { ret i32 7 }
        define ptr @resolve() { ret ptr @actual }
        define i32 @caller() { %r = call i32 @alias() ret i32 %r }
    )");
	std::array<const llvm::GlobalValue *, 4> aliasDefinitions{
		aliases->getNamedAlias("alias"), aliases->getNamedIFunc("indirect"), aliases->getFunction("actual"),
		aliases->getFunction("resolve")
	};
	ModulePartitionCloneWork aliasWork;
	auto aliasCopy = cloneModulePartition(*aliases, aliasDefinitions, aliasWork);
	expect(!llvm::verifyModule(*aliasCopy, &llvm::errs()), "invalid alias/ifunc partition");
	expect(aliasWork.definitions == 4 && aliasWork.declarations == 0, "alias partition copied unrelated globals");
	expect(aliasCopy->getNamedAlias("alias")->getAliasee() == aliasCopy->getFunction("actual"), "foreign aliasee");
	expect(aliasCopy->getNamedIFunc("indirect")->getResolver() == aliasCopy->getFunction("resolve"), "foreign resolver");
	std::array<const llvm::GlobalValue *, 1> caller{aliases->getFunction("caller")};
	ModulePartitionCloneWork callerWork;
	auto callerCopy = cloneModulePartition(*aliases, caller, callerWork);
	expect(!llvm::verifyModule(*callerCopy, &llvm::errs()), "invalid external alias declaration");
	expect(callerCopy->getFunction("alias")->isDeclaration() && !callerCopy->getNamedAlias("alias"), "alias was not declared");
	expect(callerWork.definitions == 1 && callerWork.declarations == 1, "external alias pulled its target body");

	auto blocks = parse(context, R"(
        $group = comdat any
        @table = constant [1 x ptr] [ptr blockaddress(@jump, %target)], comdat($group)
        define i32 @jump() comdat($group) { entry: br label %target target: ret i32 7 }
    )");
	std::array<const llvm::GlobalValue *, 2> blockDefinitions{blocks->getGlobalVariable("table"), blocks->getFunction("jump")};
	ModulePartitionCloneWork blockWork;
	auto blockCopy = cloneModulePartition(*blocks, blockDefinitions, blockWork);
	expect(!llvm::verifyModule(*blockCopy, &llvm::errs()), "invalid block-address partition");
	auto *table = blockCopy->getGlobalVariable("table");
	auto *address = llvm::cast<llvm::BlockAddress>(table->getInitializer()->getOperand(0));
	expect(address->getFunction() == blockCopy->getFunction("jump"), "foreign block address");
	expect(table->getComdat() == blockCopy->getFunction("jump")->getComdat(), "COMDAT identity changed");
	expect(table->getComdat() != blocks->getGlobalVariable("table")->getComdat(), "COMDAT belongs to source module");

	auto cycles = parse(context, R"(
        @left = constant ptr @right
        @right = constant ptr @left
    )");
	std::array<const llvm::GlobalValue *, 2> cycleDefinitions{
		cycles->getGlobalVariable("left"), cycles->getGlobalVariable("right")
	};
	ModulePartitionCloneWork cycleWork;
	auto cycleCopy = cloneModulePartition(*cycles, cycleDefinitions, cycleWork);
	expect(!llvm::verifyModule(*cycleCopy, &llvm::errs()), "invalid cyclic initializer partition");
	expect(
		cycleCopy->getGlobalVariable("left")->getInitializer() == cycleCopy->getGlobalVariable("right"), "foreign cycle edge"
	);
	expect(cycleCopy->getGlobalVariable("right")->getInitializer() == cycleCopy->getGlobalVariable("left"), "cycle was split");
	// Optimizer inputs need the referenced data definitions without unrelated
	// module annotations or callee bodies.
	ModuleCloneOptions inputOptions;
	inputOptions.references = ModuleCloneReferences::GlobalInitializers;
	inputOptions.copyNamedMetadata = false;
	ModulePartitionCloneWork inputWork;
	auto input = cloneModulePartition(*module, selected, inputWork, inputOptions);
	expect(!llvm::verifyModule(*input, &llvm::errs()), "invalid optimizer input projection");
	expect(inputWork.definitions == 3 && inputWork.declarations == 1, "wrong initializer/metadata closure");
	expect(input->getGlobalVariable("value")->hasInitializer(), "missing referenced initializer");
	expect(input->getGlobalVariable("meta")->hasInitializer(), "missing metadata-referenced initializer");
	expect(!input->getNamedGlobal("annotation") && !input->getNamedMetadata("named"), "copied unobserved annotation");
	expect(input->getFunction("target")->isDeclaration(), "input projection copied a callee body");

	auto recursiveData = parse(context, R"(
        @a = constant ptr @b
        @b = constant ptr @a
        define ptr @reader() { ret ptr @a }
    )");
	std::array<const llvm::GlobalValue *, 1> reader{recursiveData->getFunction("reader")};
	ModulePartitionCloneWork recursiveWork;
	auto recursiveInput = cloneModulePartition(*recursiveData, reader, recursiveWork, inputOptions);
	expect(!llvm::verifyModule(*recursiveInput, &llvm::errs()), "invalid recursive input projection");
	expect(recursiveWork.definitions == 3, "recursive initializer closure was incomplete");
	expect(
		recursiveInput->getGlobalVariable("b")->getInitializer() == recursiveInput->getGlobalVariable("a"),
		"recursive initializer retained a foreign value"
	);

	// Replay replaces only a selected body and binds its references to the
	// current module. It must retain the source function's local use order.
	auto bodies = parse(context, R"(
        @data = global i32 7
        define i32 @body(i32 %x) {
            %a = add i32 %x, 1
            %b = add i32 %x, 2
            %c = load i32, ptr @data
            %d = add i32 %a, %b
            %e = add i32 %d, %c
            ret i32 %e
        }
    )");
	std::array<const llvm::GlobalValue *, 1> bodyDefinitions{bodies->getFunction("body")};
	ModulePartitionCloneWork bodyWork;
	auto destination = cloneModulePartition(*bodies, bodyDefinitions, bodyWork);
	auto &originalBody = *bodies->getFunction("body");
	originalBody.getArg(0)->reverseUseList();
	ModulePartitionCloneWork replayWork;
	{
		ModuleIRCloner replay(*destination, replayWork, ModuleCloneReferences::Existing);
		replay.copyFunction(originalBody, *destination->getFunction("body"), true);
		replay.finish();
	}
	expect(!llvm::verifyModule(*destination, &llvm::errs()), "body replay retained foreign references");
	expect(replayWork.definitions == 1 && replayWork.declarations == 0, "body replay allocated declarations");
	auto beforeUse = originalBody.getArg(0)->use_begin();
	for (const auto &use : destination->getFunction("body")->getArg(0)->uses()) {
		expect(beforeUse != originalBody.getArg(0)->use_end(), "body replay added a use");
		expect(
			use.getUser()->getName() == beforeUse->getUser()->getName() && use.getOperandNo() == beforeUse->getOperandNo(),
			"body replay changed local use order"
		);
		++beforeUse;
	}
	expect(beforeUse == originalBody.getArg(0)->use_end(), "body replay lost a use");
	llvm::Module anonymous("anonymous", context);
	auto *anonymousFunction = llvm::Function::Create(
		llvm::FunctionType::get(llvm::Type::getVoidTy(context), false), llvm::GlobalValue::ExternalLinkage, "", anonymous
	);
	auto *anonymousBlock = llvm::BasicBlock::Create(context, "", anonymousFunction);
	llvm::ReturnInst::Create(context, anonymousBlock);
	std::array<const llvm::GlobalValue *, 1> anonymousDefinitions{anonymousFunction};
	ModulePartitionCloneWork anonymousWork;
	auto anonymousCopy = cloneModulePartition(anonymous, anonymousDefinitions, anonymousWork);
	expect(!llvm::verifyModule(*anonymousCopy, &llvm::errs()), "invalid anonymous definition clone");
	expect(!anonymousCopy->empty() && !anonymousCopy->begin()->isDeclaration(), "lost anonymous function body");
	ModulePartitionCloneWork publicationWork;
	{
		ModuleIRCloner publication(*bodies, publicationWork);
		auto &published = publication.declareGlobal(*bodies->getNamedGlobal("data"), true, "data");
		expect(
			&published != bodies->getNamedGlobal("data") && published.getName() != "data",
			"explicit publication bound an occupied name"
		);
		publication.finish();
	}
	expect(!llvm::verifyModule(*bodies, &llvm::errs()), "invalid published definition");
	return 0;
}
