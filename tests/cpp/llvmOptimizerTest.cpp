#include "compiler/codegen/llvmOptimizer.h"
#include "llvm/AsmParser/Parser.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/ValueSymbolTable.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/raw_ostream.h"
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
		error.print("optimizer test", llvm::errs());
	expect(module && !llvm::verifyModule(*module, &llvm::errs()), "invalid optimizer test input");
	return module;
}

static std::string render(const llvm::Module &module) {
	std::string text;
	llvm::raw_string_ostream stream(text);
	module.print(stream, nullptr);
	stream << "; module naming sequence: " << module.getValueSymbolTable().getUniqueNameCounter() << '\n';
	for (const auto &function : module)
		if (const auto *names = function.getValueSymbolTable())
			stream << "; local naming sequence " << function.getName() << ": " << names->getUniqueNameCounter() << '\n';
	return text;
}

static const std::string program = R"(
    target triple = "x86_64-unknown-linux-gnu"
    declare void @sink(i32)
    define i32 @stable(i32 %x) noinline {
        %a = add i32 %x, 7
        ret i32 %a
    }
    define i32 @edited(i32 %x) noinline {
        %a = add i32 %x, 11
        ret i32 %a
    }
    define void @entry(i32 %x) {
        %a = call i32 @stable(i32 %x)
        %b = call i32 @edited(i32 %a)
        call void @sink(i32 %b)
        ret void
    }
)";

static void checkProviderEdit(const std::string &before, const std::string &after) {
	for (bool thin : {false, true}) {
		for (int level : {1, 2, 3}) {
			LLVMOptimizerSettings settings;
			settings.optimizationLevel = level;
			settings.prepareThinLTO = thin;
			llvm::LLVMContext initialContext, editedContext, freshContext, repeatedContext;
			auto initial = parse(initialContext, before);
			LLVMOptimizerReplayInput empty{"provider-edit", {}};
			auto first = runLLVMOptimizerPipeline(*initial, nullptr, settings, &empty);
			auto changed = parse(editedContext, after);
			auto fresh = parse(freshContext, after);
			LLVMOptimizerReplayInput previous{"provider-edit", first.snapshot};
			auto edited = runLLVMOptimizerPipeline(*changed, nullptr, settings, &previous);
			runLLVMOptimizerPipeline(*fresh, nullptr, settings);
			expect(!llvm::verifyModule(*changed, &llvm::errs()), "provider edit produced invalid optimized IR");
			expect(render(*changed) == render(*fresh), "provider edit differs from fresh optimization");
			auto repeated = parse(repeatedContext, after);
			LLVMOptimizerReplayInput current{"provider-edit", edited.snapshot};
			runLLVMOptimizerPipeline(*repeated, nullptr, settings, &current);
			expect(render(*repeated) == render(*fresh), "provider snapshot did not remain valid on its next use");
		}
	}
}

static void checkCallUseOrder() {
	// Importing a body attaches its uses after the newly generated functions.
	// Dead argument elimination walks those uses to name the extracted values.
	const std::string source = R"(
        declare i32 @read(i32)
        define internal {i32, i32, i32} @parts(i32 %x) noinline {
            %a = call i32 @read(i32 %x)
            %b = call i32 @read(i32 %a)
            %c = call i32 @read(i32 %b)
            %one = insertvalue {i32, i32, i32} poison, i32 %a, 0
            %two = insertvalue {i32, i32, i32} %one, i32 %b, 1
            %three = insertvalue {i32, i32, i32} %two, i32 %c, 2
            ret {i32, i32, i32} %three
        }
        define i32 @entry(i32 %x) {
            %first = call {i32, i32, i32} @parts(i32 %x)
            %a = extractvalue {i32, i32, i32} %first, 0
            %second = call {i32, i32, i32} @parts(i32 %a)
            %b = extractvalue {i32, i32, i32} %second, 1
            ret i32 %b
        }
    )";
	llvm::LLVMContext originalContext, importedContext, cachedContext;
	auto original = parse(originalContext, source);
	auto imported = parse(importedContext, source);
	auto cached = parse(cachedContext, source);
	imported->getFunction("parts")->reverseUseList();
	LLVMOptimizerReplayInput empty{"order", {}};
	auto saved = runLLVMOptimizerPipeline(*imported, nullptr, {}, &empty);
	runLLVMOptimizerPipeline(*original, nullptr, {});
	expect(render(*imported) == render(*original), "Call use order changed optimized LLVM text");
	LLVMOptimizerReplayInput previous{"order", saved.snapshot};
	auto product = runLLVMOptimizerPipeline(*cached, nullptr, {}, &previous);
	expect(product.work.reused > 0, "No pipelines replayed in the call order test");
	expect(render(*cached) == render(*original), "Restoring call sites changed optimized LLVM text");
}

int main() {
	checkCallUseOrder();
	// Inlining a callback can add a direct edge and merge call-graph SCCs.
	// Cached local products must remain valid across that pipeline scheduling.
	const std::string indirectRecursion = R"(
        define internal i32 @apply(ptr %callback, i32 %x) {
            %r = call i32 %callback(i32 %x)
            ret i32 %r
        }
        define internal i32 @middle(i32 %x) {
            %r = call i32 @apply(ptr @outer, i32 %x)
            ret i32 %r
        }
        define internal i32 @outer(i32 %x) {
            %zero = icmp eq i32 %x, 0
            br i1 %zero, label %base, label %step
        base:
            ret i32 0
        step:
            %n = sub i32 %x, 1
            %r = call i32 @middle(i32 %n)
            ret i32 %r
        }
        define i32 @entry(i32 %x) {
            %r = call i32 @outer(i32 %x)
            ret i32 %r
        }
    )";
	auto editedRecursion = indirectRecursion;
	editedRecursion.replace(editedRecursion.find("ret i32 0"), 9, "ret i32 1");
	checkProviderEdit(indirectRecursion, editedRecursion);
	for (bool thin : {false, true}) {
		for (int level : {1, 2, 3}) {
			LLVMOptimizerSettings settings;
			settings.optimizationLevel = level;
			settings.prepareThinLTO = thin;
			llvm::LLVMContext initialContext;
			auto initial = parse(initialContext, program);
			LLVMOptimizerReplayInput empty{"test-program", {}};
			auto first = runLLVMOptimizerPipeline(*initial, nullptr, settings, &empty);
			expect(!first.snapshot.empty() && first.work.executed > 0, "population recorded no executed pipelines");
			expect(first.work.reused == 0 && first.work.unchangedBodies == 0, "fresh runs counted as replay");
			std::string edited = program;
			edited.replace(edited.find("%x, 11"), 6, "%x, 19");
			llvm::LLVMContext editedContext, freshContext;
			auto changed = parse(editedContext, edited);
			auto fresh = parse(freshContext, edited);
			LLVMOptimizerReplayInput previous{"test-program", first.snapshot};
			auto reused = runLLVMOptimizerPipeline(*changed, nullptr, settings, &previous);
			runLLVMOptimizerPipeline(*fresh, nullptr, settings);
			expect(!llvm::verifyModule(*changed, &llvm::errs()), "replay produced invalid optimized IR");
			expect(render(*changed) == render(*fresh), "replay differs from fresh optimization");
			if (!reused.work.reused || !reused.work.executed)
				llvm::errs() << "pipeline level=" << level << " thin=" << thin << " reused=" << reused.work.reused
							 << " executed=" << reused.work.executed << '\n';
			expect(reused.work.reused > 0 && reused.work.executed > 0, "body edit did not selectively execute/reuse pipelines");

			expect(
				reused.work.reused == reused.work.unchangedBodies + reused.work.restoredBodies,
				"replayed body counts differ from skipped pipelines"
			);

			// Pipeline settings are part of the product identity even when the caller
			// retains the same program identity and source text.
			LLVMOptimizerSettings changedSettings = settings;
			changedSettings.loopVectorization = false;
			changedSettings.slpVectorization = false;
			changedSettings.loopUnrolling = false;
			llvm::LLVMContext settingsContext, cleanSettingsContext;
			auto configured = parse(settingsContext, edited);
			auto cleanConfigured = parse(cleanSettingsContext, edited);
			LLVMOptimizerReplayInput configuredPrevious{"test-program", reused.snapshot};
			auto configuredProduct = runLLVMOptimizerPipeline(*configured, nullptr, changedSettings, &configuredPrevious);
			runLLVMOptimizerPipeline(*cleanConfigured, nullptr, changedSettings);
			expect(configuredProduct.work.reused == 0, "changed pipeline settings reused incompatible products");
			expect(render(*configured) == render(*cleanConfigured), "configured replay differs from fresh optimization");
		}
	}
	const std::string providerCaller = R"(
 target triple = "x86_64-unknown-linux-gnu"
 define i32 @entry(i32 %x) {
  %value = call i32 @provider(i32 %x)
  ret i32 %value
 }
 )";
	checkProviderEdit(
		providerCaller + "declare i32 @provider(i32)\n",
		providerCaller + "define i32 @provider(i32 %x) noinline { %v = add i32 %x, 3 ret i32 %v }\n"
	);
	checkProviderEdit(
		providerCaller + "define i32 @provider(i32 %x) noinline { %v = add i32 %x, 3 ret i32 %v }\n",
		providerCaller + "declare i32 @provider(i32)\n"
	);
	const std::string aliasInput = R"(
 target triple = "x86_64-unknown-linux-gnu"
 @first = global i32 3
 @second = global i32 7
 @selected = alias i32, ptr @first
 define i32 @entry() {
  %value = load i32, ptr @selected
  ret i32 %value
 }
 )";
	std::string aliasEdit = aliasInput;
	aliasEdit.replace(aliasEdit.find("alias i32, ptr @first"), 21, "alias i32, ptr @second");
	checkProviderEdit(aliasInput, aliasEdit);
	const std::string functionAlias = providerCaller + R"(
 @provider = alias i32 (i32), ptr @first
 define i32 @first(i32 %x) noinline { %v = add i32 %x, 3 ret i32 %v }
 define i32 @second(i32 %x) noinline { %v = sub i32 %x, 3 ret i32 %v }
 )";
	std::string functionAliasEdit = functionAlias;
	const std::string target = "alias i32 (i32), ptr @first";
	functionAliasEdit.replace(functionAliasEdit.find(target), target.size(), "alias i32 (i32), ptr @second");
	checkProviderEdit(functionAlias, functionAliasEdit);
	// A CGSCC pipeline can revisit a recursive component after inlining changes
	// its edges. Replay must preserve the complete sequence of local pipelines.
	const std::string recursive = R"(
 target triple = "x86_64-unknown-linux-gnu"
 define internal i32 @even(i32 %x) {
  %done = icmp eq i32 %x, 0
  br i1 %done, label %base, label %step
 base:
  ret i32 1
 step:
  %next = sub i32 %x, 1
  %value = call i32 @odd(i32 %next)
  ret i32 %value
 }
 define internal i32 @odd(i32 %x) {
  %done = icmp eq i32 %x, 0
  br i1 %done, label %base, label %step
 base:
  ret i32 0
 step:
  %next = sub i32 %x, 1
  %value = call i32 @even(i32 %next)
  ret i32 %value
 }
 define i32 @entry(i32 %x) {
  %value = call i32 @even(i32 %x)
  ret i32 %value
 }
 )";
	for (int level : {1, 2, 3}) {
		LLVMOptimizerSettings settings;
		settings.optimizationLevel = level;
		llvm::LLVMContext initialContext, editedContext, freshContext;
		auto initial = parse(initialContext, recursive);
		LLVMOptimizerReplayInput empty{"recursive", {}};
		auto first = runLLVMOptimizerPipeline(*initial, nullptr, settings, &empty);
		std::string edit = recursive;
		edit.replace(edit.find("ret i32 1"), 9, "ret i32 2");
		auto changed = parse(editedContext, edit);
		auto fresh = parse(freshContext, edit);
		LLVMOptimizerReplayInput previous{"recursive", first.snapshot};
		runLLVMOptimizerPipeline(*changed, nullptr, settings, &previous);
		runLLVMOptimizerPipeline(*fresh, nullptr, settings);
		expect(!llvm::verifyModule(*changed, &llvm::errs()), "recursive replay produced invalid IR");
		expect(render(*changed) == render(*fresh), "recursive replay differs from fresh optimization");
	}
	// The local pipeline checks for the guard intrinsic, including its absence.
	// Introducing that declaration must invalidate the lookup, even though this
	// function's authored body and original callee are unchanged.
	const std::string library = R"(
        target triple = "x86_64-unknown-linux-gnu"
        target datalayout = "e-p:64:64"
        @format = private unnamed_addr constant [7 x i8] c"hello\0A\00"
        declare i32 @printf(ptr, ...)
        define i32 @example() {
            %unused = call i32 (ptr, ...) @printf(ptr @format)
            ret i32 0
        }
        define void @guarded(i1 %condition) { ret void }
    )";
	LLVMOptimizerSettings settings;
	llvm::LLVMContext libraryContext, repeatedContext, addedContext, freshAddedContext;
	auto original = parse(libraryContext, library);
	LLVMOptimizerReplayInput empty{"library", {}};
	auto libraryProduct = runLLVMOptimizerPipeline(*original, nullptr, settings, &empty);
	expect(libraryProduct.work.absentSymbolInputs > 0, "library case did not record its failed symbol lookup");
	auto repeated = parse(repeatedContext, library);
	LLVMOptimizerReplayInput priorLibrary{"library", libraryProduct.snapshot};
	auto repeatedProduct = runLLVMOptimizerPipeline(*repeated, nullptr, settings, &priorLibrary);
	expect(repeatedProduct.work.reused > 0, "identical library pipeline was not reused");
	expect(render(*repeated) == render(*original), "library replay differs from its original result");
	std::string guarded = library;
	const std::string originalGuard = "define void @guarded(i1 %condition) { ret void }";
	guarded.replace(guarded.find(originalGuard), originalGuard.size(), R"(
        define void @guarded(i1 %condition) {
            call void (i1, ...) @llvm.experimental.guard(i1 %condition) ["deopt"()]
            ret void
        }
        declare void @llvm.experimental.guard(i1, ...)
    )");
	auto added = parse(addedContext, guarded);
	auto freshAdded = parse(freshAddedContext, guarded);
	LLVMOptimizerReplayInput beforeDeclaration{"library", repeatedProduct.snapshot};
	auto addedProduct = runLLVMOptimizerPipeline(*added, nullptr, settings, &beforeDeclaration);
	runLLVMOptimizerPipeline(*freshAdded, nullptr, settings);
	expect(addedProduct.work.executed >= 2, "new declaration did not reevaluate its affected pipeline");
	expect(render(*added) == render(*freshAdded), "changed library lookup differs from fresh optimization");
	return 0;
}
