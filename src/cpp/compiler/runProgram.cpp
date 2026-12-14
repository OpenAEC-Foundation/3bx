#include "runProgram.h"
#include "codegen/codegen.h"
#include "compiler.h"
#include "incrementalModuleBitcode.h"
#include "parseContext.h"
#include "sourceIdentity.h"
#include "sourceTransform.h"
#include "syntaxConfig.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/Linker/Linker.h"
#include <algorithm>
#include <iterator>

namespace {
std::string runSymbol(const std::string &path) { return "dynlex.run." + digest(canonicalSourceKey(path)); }

void publishDiagnostics(ParseContext &parent, ParseContext &child) {
	// The child has already applied its diagnostic publication and deduplication rules.
	std::ranges::move(child.diagnostics, std::back_inserter(parent.diagnostics));
	child.diagnostics.clear();
}

void internalizeProgram(llvm::Module &module) {
	for (llvm::GlobalValue &value : module.global_values()) {
		if (value.isDeclaration() || value.hasAppendingLinkage() || value.getName().starts_with("llvm."))
			continue;
		value.setLinkage(llvm::GlobalValue::InternalLinkage);
		value.setVisibility(llvm::GlobalValue::DefaultVisibility);
		value.setDLLStorageClass(llvm::GlobalValue::DefaultStorageClass);
		if (auto *object = llvm::dyn_cast<llvm::GlobalObject>(&value))
			object->setComdat(nullptr);
		if (auto *function = llvm::dyn_cast<llvm::Function>(&value))
			function->removeFnAttr("wasm-export-name");
	}
}
} // namespace

lsp::SourceFile *RunFileSystem::getFile(const std::string &path, lsp::FileReadPurpose) {
	parent.runInputPaths.insert(path);
	return parent.fileSystem->getFile(path);
}

std::string_view RunDirective::filePath() const {
	if (argument.size() >= 2 && argument.front() == '"' && argument.back() == '"')
		return argument.substr(1, argument.size() - 2);
	return argument;
}

std::optional<RunDirective> findRunDirective(std::string_view text, const SyntaxConfig &syntax) {
	// Typed process commands also use the word run. Only a source path is a directive.
	if ((!text.ends_with(".dl") && !text.ends_with(".dl\"")) || text.find(syntax.runKeyword) == text.npos)
		return std::nullopt;
	while (!text.empty()) {
		if (auto argument = extractDirectiveArgument(text, syntax.runKeyword)) {
			RunDirective directive{text.substr(0, syntax.runKeyword.size()), *argument};
			if (directive.filePath().ends_with(".dl"))
				return directive;
			break;
		}
		auto opener = findTopLevelSectionOpener(text, syntax.sectionOpener);
		if (!opener)
			break;
		text.remove_prefix(opener->bodyOffset);
	}
	return std::nullopt;
}

std::string runProgramCall(const std::string &path) {
	return "@intrinsic(\"call\", \"\", \"" + runSymbol(path) + "\", @intrinsic(\"type\", \"nothing\"))";
}

bool prepareRunProgram(
	ParseContext &parent, const std::string &path, const std::string &resolutionRoot, Range site, SourceLoadPurpose purpose
) {
	const std::string key = canonicalSourceKey(path);
	if (auto existing = parent.runPrograms.find(key); existing != parent.runPrograms.end()) {
		parent.importDefinitions.emplace_back(site, existing->second->mainSourceFile);
		return true;
	}
	for (auto *ancestor = &parent; ancestor; ancestor = ancestor->runParent) {
		if (ancestor->mainSourceFile && ancestor->mainSourceFile->canonicalPath == key) {
			parent.addDiagnostic(Diagnostic(parent, Diagnostic::Level::Error, "cyclic run dependency", site, "path", path));
			return false;
		}
	}
	auto entry = std::make_unique<ParseContext>();
	auto &child = *entry;
	parent.runPrograms.emplace(key, std::move(entry));
	child.runParent = &parent;
	child.options = parent.options;
	child.options.inputPath = path;
	child.options.noMain = false;
	child.fileSystem = std::make_unique<RunFileSystem>(parent);
	bool success = purpose == SourceLoadPurpose::Dependencies ? loadSourceFiles(path, child, purpose, resolutionRoot)
															  : compile(path, child, resolutionRoot);
	publishDiagnostics(parent, child);
	if (success)
		parent.importDefinitions.emplace_back(site, child.mainSourceFile);
	else
		parent.addDiagnostic(Diagnostic(parent, Diagnostic::Level::Error, "failed to build run target", site, "path", path));
	return success;
}

bool linkRunPrograms(ParseContext &parent) {
	for (auto &[path, child] : parent.runPrograms) {
		auto *wrapper = parent.llvmModule->getFunction(runSymbol(path));
		if (!wrapper || !wrapper->isDeclaration())
			continue;
		bool success = generateCode(*child, [&](ParseContext &compiled) {
			auto module = parseCachedModule(serializeCachedModule(*compiled.llvmModule), *parent.llvmContext);
			auto *entry = module->getFunction("main");
			requireCompilerInvariant(entry && !entry->isDeclaration(), "run target has no program entry");
			internalizeProgram(*module);
			auto name = wrapper->getName().str() + ".entry";
			entry->setName(name);
			entry->setLinkage(llvm::GlobalValue::ExternalLinkage);
			if (llvm::Linker::linkModules(*parent.llvmModule, std::move(module)))
				return false;
			entry = parent.llvmModule->getFunction(name);
			entry->setLinkage(llvm::GlobalValue::InternalLinkage);
			wrapper->setLinkage(llvm::GlobalValue::InternalLinkage);
			llvm::IRBuilder<> builder(llvm::BasicBlock::Create(*parent.llvmContext, "entry", wrapper));
			llvm::SmallVector<llvm::Value *, 2> arguments;
			if (!parent.options.emitWASM && !parent.options.emitSPIRV) {
				if (parent.options.noMain) {
					arguments = {builder.getInt32(0), llvm::ConstantPointerNull::get(builder.getPtrTy())};
				} else {
					arguments = {
						builder.CreateLoad(builder.getInt32Ty(), parent.commandLineArgumentCountGlobal),
						builder.CreateLoad(builder.getPtrTy(), parent.commandLineArgumentValuesGlobal)
					};
				}
			}
			auto *status = builder.CreateCall(entry, arguments);
			if (!status->getType()->isVoidTy()) {
				auto *failed = llvm::BasicBlock::Create(*parent.llvmContext, "failed", wrapper);
				auto *done = llvm::BasicBlock::Create(*parent.llvmContext, "done", wrapper);
				builder.CreateCondBr(builder.CreateICmpNE(status, builder.getInt32(0)), failed, done);
				builder.SetInsertPoint(failed);
				auto exit = parent.llvmModule->getOrInsertFunction(
					parent.options.emitWASM ? "dynlex_host_exit" : "exit", builder.getVoidTy(), builder.getInt32Ty()
				);
				builder.CreateCall(exit, {status});
				builder.CreateUnreachable();
				builder.SetInsertPoint(done);
			}
			builder.CreateRetVoid();
			parent.requiredLibraries.insert(compiled.requiredLibraries.begin(), compiled.requiredLibraries.end());
			return true;
		});
		publishDiagnostics(parent, *child);
		if (!success)
			return false;
	}
	return true;
}
