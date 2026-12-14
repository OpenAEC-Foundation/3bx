#include "llvmOptimizer.h"
#include "../incrementalModuleBitcode.h"
#include "../incrementalModulePartition.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Analysis/AliasAnalysis.h"
#include "llvm/Analysis/AssumptionCache.h"
#include "llvm/Analysis/BasicAliasAnalysis.h"
#include "llvm/Analysis/BlockFrequencyInfo.h"
#include "llvm/Analysis/BranchProbabilityInfo.h"
#include "llvm/Analysis/GlobalsModRef.h"
#include "llvm/Analysis/ProfileSummaryInfo.h"
#include "llvm/Analysis/ScopedNoAliasAA.h"
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/Analysis/TypeBasedAliasAnalysis.h"
#include "llvm/Bitcode/BitcodeWriter.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/DebugProgramInstruction.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalValue.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/IRDependencyObserver.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/ProfileSummary.h"
#include "llvm/IR/ValueHandle.h"
#include "llvm/IR/ValueSymbolTable.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/BLAKE3.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include <bit>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
#include "optimizerReplay/optimizerAssumptions.inl"
#include "optimizerReplay/optimizerBranchFacts.inl"
#include "optimizerReplay/optimizerFunctionAlias.inl"
#include "optimizerReplay/optimizerLibraryFacts.inl"
#include "optimizerReplay/optimizerMetadata.inl"
#include "optimizerReplay/optimizerProfile.inl"
#include "optimizerReplay/optimizerSnapshot.inl"

using Clock = std::chrono::steady_clock;

double milliseconds(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

[[noreturn]] void unsupported(const llvm::Twine &reason) { llvm::report_fatal_error(reason); }

// Implementation fragments below depend on the debug ownership definitions.
// clang-format off
#include "optimizerReplay/optimizerDebugOwnership.inl"
#include "optimizerReplay/optimizerValueIdentities.inl"
#include "optimizerReplay/optimizerBodyProduct.inl"
// clang-format on

namespace optimizer_replay {
std::string declarationState(const llvm::GlobalValue *value) {
	if (!value)
		return "absent";
	auto *function = llvm::dyn_cast<llvm::Function>(value);
	if (!function || !function->isDeclaration() || function->getNumOperands() || function->hasMetadata())
		return "unsupported";
	std::string description;
	llvm::raw_string_ostream text(description);
	function->getFunctionType()->print(text);
	text << '\n'
		 << function->getAddressSpace() << ',' << function->getCallingConv() << ',' << function->getLinkage() << ','
		 << function->getVisibility() << ',' << function->getDLLStorageClass() << ',' << unsigned(function->getUnnamedAddr())
		 << ',' << function->isDSOLocal() << ',' << function->getAlign().valueOrOne().value() << ',' << function->getPartition()
		 << ',' << function->getSection() << '\n';
	if (function->hasGC())
		text << function->getGC();
	text << '\n';
	function->getAttributes().print(text);
	return llvm::toHex(llvm::BLAKE3::hash(llvm::arrayRefFromStringRef(description)), true);
}

struct SymbolReads {
	const llvm::Module &module;
	llvm::StringMap<std::string> first;
	size_t queries = 0;

	explicit SymbolReads(const llvm::Module &module) : module(module) {}
};

struct NameWrites {
	struct Request {
		llvm::WeakVH value;
		std::string baseName;
	};

	const llvm::ValueSymbolTable &table;
	const uint32_t sequence;
	const bool hadGlobal;
	const llvm::WeakVH functionTail, globalTail;
	llvm::SmallVector<Request, 4> append;
	llvm::StringMap<bool> attempts;
	bool removed = false;

	explicit NameWrites(llvm::Module &module)
		: table(module.getValueSymbolTable()), sequence(table.getUniqueNameCounter()), hadGlobal(!module.global_empty()),
		  functionTail(&module.getFunctionList().back()), globalTail(hadGlobal ? &*std::prev(module.global_end()) : nullptr) {}

	bool isAppendOnly(llvm::Module &module) const {
		if (removed || !functionTail || (hadGlobal && !globalTail))
			return false;
		auto nextFunction = std::next(llvm::cast<llvm::Function>(functionTail)->getIterator());
		auto nextGlobal =
			hadGlobal ? std::next(llvm::cast<llvm::GlobalVariable>(globalTail)->getIterator()) : module.global_begin();
		for (const auto &request : append) {
			auto *value = llvm::dyn_cast_if_present<llvm::GlobalObject>(static_cast<llvm::Value *>(request.value));
			if (!value || !value->hasName() || value->getComdat() || value->hasMetadata())
				return false;
			if (auto *function = llvm::dyn_cast<llvm::Function>(value)) {
				if (!function->isDeclaration() || function->getNumOperands() || nextFunction == module.end() ||
					&*nextFunction++ != function)
					return false;
			} else if (auto *global = llvm::dyn_cast<llvm::GlobalVariable>(value)) {
				if (nextGlobal == module.global_end() || &*nextGlobal++ != global)
					return false;
			} else {
				return false;
			}
		}
		return nextFunction == module.end() && nextGlobal == module.global_end();
	}
};

class Observer : public llvm::IRDependencyObserver {
	SymbolReads &symbols;
	NameWrites &names;
	ModuleFlagInputs &flags;
	NamedMetadataInputs &metadata;
	size_t &globalsReads;

  public:
	Observer(
		SymbolReads &symbols, NameWrites &names, ModuleFlagInputs &flags, NamedMetadataInputs &metadata, size_t &globalsReads
	)
		: symbols(symbols), names(names), flags(flags), metadata(metadata), globalsReads(globalsReads) {}
	void analysisRead(const llvm::AnalysisKey *key, const void *, unsigned) override {
		if (key == llvm::GlobalsAA::ID())
			++globalsReads;
	}
	void symbolRead(const llvm::Module &module, llvm::StringRef name, const llvm::GlobalValue *value) override {
		if (&module != &symbols.module)
			return;
		++symbols.queries;
		symbols.first.try_emplace(name, declarationState(value));
	}
	void namedMetadataRead(const llvm::Module &module, llvm::StringRef name, const llvm::NamedMDNode *node) override {
		metadata.read(module, name, node);
	}
	void moduleFlagRead(const llvm::Module &module, llvm::StringRef name, const llvm::Metadata *value) override {
		flags.read(module, name, value);
	}
	void namedMetadataChanging(
		const llvm::Module *module, llvm::StringRef name, NamedMetadataChange, unsigned, const llvm::MDNode *
	) override {
		metadata.write(module);
		if (name == "llvm.module.flags")
			flags.write(module);
	}
	void valueNameRequested(const llvm::ValueSymbolTable &table, const llvm::Value &value, llvm::StringRef name) override {
		if (&table == &names.table)
			names.append.push_back({const_cast<llvm::Value *>(&value), name.str()});
	}
	void valueNameAttempted(const llvm::ValueSymbolTable &table, llvm::StringRef name, bool occupied) override {
		if (&table == &names.table)
			names.attempts.try_emplace(name, occupied);
	}
	void valueNameRemoving(const llvm::ValueSymbolTable &table, llvm::StringRef) override {
		if (&table == &names.table)
			names.removed = true;
	}
};
} // namespace optimizer_replay

#include "optimizerReplay/optimizerPublication.inl"

#include "optimizerReplay/optimizerGlobals.inl"

class OptimizerReplayState {
	CachedAnalysisState &analysisState;
	std::unique_ptr<llvm::Module> saved, prior;
	std::optional<OptimizerSnapshotRows> carryRows;
	struct Inputs {
		llvm::StringRef function, globals, profile;
		llvm::MDNode *assumptions;
		llvm::StringRef probabilities, frequencies, functionAlias, targetLibrary, typeAlias;
	};
	llvm::StringMap<Inputs> inputs;
	llvm::StringMap<llvm::MDNode *> symbolInputs;
	llvm::StringMap<llvm::MDNode *> assumptionOutputs;
	optimizer_replay::ModuleFlagInputs moduleFlags;
	optimizer_replay::NamedMetadataInputs namedMetadata;
	OptimizerGlobalsState globals;
	size_t globalsReads = 0;
	size_t symbolQueries = 0, symbolNegative = 0, symbolMisses = 0;
	llvm::StringSet<> visited, noChange;
	std::optional<ModulePublication> publication;
	MetadataCopies replayedMetadata, recordedMetadata;
	OptimizerDebugOwnership debugOwnership;
	size_t snapshotCarried = 0, ran = 0, restored = 0, untouched = 0;
	double digestMs = 0;

	void captureBody(llvm::Function &function) {
		ModulePartitionCloneWork work;
		ModuleIRCloner clone(*saved, work, ModuleCloneReferences::Declarations, &recordedMetadata);
		auto &copy = llvm::cast<llvm::Function>(clone.reference(function));
		if (!copy.isDeclaration())
			unsupported("Duplicate optimizer snapshot body: " + function.getName());
		clone.copyFunction(function, copy, true);
		clone.finish();
	}

	bool equivalentSymbolReads(llvm::Function &function) {
		auto symbolRead = symbolInputs.find(function.getName());
		if (symbolRead == symbolInputs.end())
			return true;
		auto *entry = symbolRead->second;
		if (entry->getNumOperands() == 1) {
			++symbolMisses;
			return false;
		}
		auto &module = *function.getParent();
		for (unsigned i = 1; i < entry->getNumOperands(); i += 2) {
			auto name = llvm::cast<llvm::MDString>(entry->getOperand(i))->getString();
			auto prior = llvm::cast<llvm::MDString>(entry->getOperand(i + 1))->getString();
			if (optimizer_replay::declarationState(module.getNamedValue(name)) != prior) {
				++symbolMisses;
				return false;
			}
		}
		return true;
	}

	void recordSymbolReads(const llvm::Function &function, const optimizer_replay::SymbolReads &reads) {
		symbolQueries += reads.queries;
		if (reads.first.empty())
			return;
		llvm::LLVMContext &context = function.getContext();
		llvm::SmallVector<llvm::Metadata *, 16> row = {llvm::MDString::get(context, function.getName())};
		bool mutableOrUnsupported = false;
		for (const auto &entry : reads.first) {
			llvm::StringRef name = entry.getKey(), prior = entry.getValue();
			if (prior == "absent")
				++symbolNegative;
			else if (prior == "unsupported" || optimizer_replay::declarationState(reads.module.getNamedValue(name)) != prior)
				mutableOrUnsupported = true;
			row.push_back(llvm::MDString::get(context, name));
			row.push_back(llvm::MDString::get(context, prior));
		}
		if (mutableOrUnsupported)
			row.resize(1);
		saved->getOrInsertNamedMetadata("dynlex.optimizer.symbol-inputs")->addOperand(llvm::MDNode::get(context, row));
	}

  public:
	OptimizerReplayState(
		llvm::LLVMContext &context, const llvm::Module &live, llvm::StringRef snapshot, CachedAnalysisState &analysisState,
		llvm::StringRef pipelineKey
	)
		: analysisState(analysisState) {
		{
			saved = std::make_unique<llvm::Module>("cached-function-pipeline", context);
			saved->setTargetTriple(live.getTargetTriple());
			saved->setDataLayout(live.getDataLayout());
			debugOwnership.prepare(live, *saved, recordedMetadata);
			saved->getOrInsertNamedMetadata("dynlex.optimizer.pipeline-key")
				->addOperand(llvm::MDNode::get(context, llvm::MDString::get(context, pipelineKey)));
		}
		if (!snapshot.empty()) {
			// The pipeline key binds this exact layout. Reading our own product must
			// not apply LLVM's data-layout upgrades for historical bitcode.
			llvm::ParserCallbacks callbacks;
			callbacks.DataLayout = [&](llvm::StringRef, llvm::StringRef) -> std::optional<std::string> {
				return live.getDataLayoutStr();
			};
			auto candidate = parseCachedModule(snapshot, context, std::move(callbacks));
			const auto *key = candidate->getNamedMetadata("dynlex.optimizer.pipeline-key");
			if (!key || key->getNumOperands() != 1 || key->getOperand(0)->getNumOperands() != 1)
				unsupported("Invalid optimizer replay pipeline identity");
			if (llvm::cast<llvm::MDString>(key->getOperand(0)->getOperand(0))->getString() == pipelineKey &&
				candidate->getTargetTriple() == live.getTargetTriple() && candidate->getDataLayout() == live.getDataLayout())
				prior = std::move(candidate);
		}
		if (prior) {
			debugOwnership.load(*prior, live, replayedMetadata);
			moduleFlags.load(*prior);
			namedMetadata.load(*prior);
			if (auto *rows = prior->getNamedMetadata("dynlex.optimizer.inputs"))
				for (llvm::MDNode *row : rows->operands())
					inputs.try_emplace(
						llvm::cast<llvm::MDString>(row->getOperand(0))->getString(),
						Inputs{
							llvm::cast<llvm::MDString>(row->getOperand(1))->getString(),
							llvm::cast<llvm::MDString>(row->getOperand(2))->getString(),
							llvm::cast<llvm::MDString>(row->getOperand(3))->getString(),
							llvm::cast<llvm::MDNode>(row->getOperand(4)),
							llvm::cast<llvm::MDString>(row->getOperand(5))->getString(),
							llvm::cast<llvm::MDString>(row->getOperand(6))->getString(),
							llvm::cast<llvm::MDString>(row->getOperand(7))->getString(),
							llvm::cast<llvm::MDString>(row->getOperand(8))->getString(),
							llvm::cast<llvm::MDString>(row->getOperand(9))->getString()
						}
					);
			if (auto *rows = prior->getNamedMetadata("dynlex.optimizer.no-change"))
				for (llvm::MDNode *row : rows->operands())
					noChange.insert(llvm::cast<llvm::MDString>(row->getOperand(0))->getString());
			if (auto *rows = prior->getNamedMetadata("dynlex.optimizer.symbol-inputs"))
				for (llvm::MDNode *row : rows->operands())
					symbolInputs.try_emplace(llvm::cast<llvm::MDString>(row->getOperand(0))->getString(), row);
			if (auto *rows = prior->getNamedMetadata("dynlex.optimizer.assumption-outputs"))
				for (llvm::MDNode *row : rows->operands())
					assumptionOutputs.try_emplace(
						llvm::cast<llvm::MDString>(row->getOperand(0))->getString(),
						llvm::cast<llvm::MDNode>(row->getOperand(1))
					);
			carryRows.emplace(*prior);
		}
		publication.emplace(prior ? *prior : *saved);
	}

	llvm::PreservedAnalyses
	run(llvm::Function &function, llvm::FunctionAnalysisManager &analyses, llvm::FunctionPassManager &pipeline) {
		// Inlining can change the call graph and revisit an SCC. A snapshot holds
		// only the first simplification at each name. Run subsequent visits in full.
		if (!visited.insert(function.getName()).second) {
			++ran;
			return pipeline.run(function, analyses);
		}
		llvm::MDNode *assumptionsOutput = nullptr;
		const auto debugInputs = debugOwnership.input(function);
		const uint64_t generation = globals.revision(function, analyses);
		const auto aliasState = globals.snapshot(function, analyses);
		const auto start = Clock::now();
		const auto fingerprint = functionDigest(function);
		const auto functionAlias = functionAliasState(function, analyses);
		const auto libraryState = OptimizerLibraryFacts::read(function, analyses);
		const auto profile = analysisState.profile(function);
		const auto [probabilities, frequencies] = OptimizerBranchFacts::snapshot(function, analyses);
		auto *assumptionsInput = OptimizerAssumptions::snapshot(function, analyses);
		if (auto found = inputs.find(function.getName()); found != inputs.end()) {
			const auto &input = found->second;
			if (debugOwnership.compatible && fingerprint == input.function && aliasState == input.globals &&
				functionAlias == input.functionAlias && libraryState.libraries == input.targetLibrary &&
				libraryState.typeAlias == input.typeAlias && profile == input.profile && probabilities == input.probabilities &&
				frequencies == input.frequencies && moduleFlags.matches(function) && namedMetadata.matches(function) &&
				assumptionsInput == input.assumptions && publication->check(function) && equivalentSymbolReads(function)) {
				auto *output = assumptionOutputs.lookup(function.getName());
				if (!output)
					unsupported("Missing optimizer assumption product: " + function.getName());
				auto findGlobal = [&](llvm::StringRef name) -> const llvm::GlobalValue * {
					if (auto *current = function.getParent()->getNamedValue(name))
						return current;
					return publication->published(function, name);
				};
				if (OptimizerAssumptions::canRestore(*output, findGlobal) &&
					debugOwnership.remap(function, debugInputs, replayedMetadata))
					assumptionsOutput = output;
			}
		}
		digestMs += milliseconds(start);
		if (assumptionsOutput) {
			publication->materialize(function, *function.getParent(), true);
			const bool unchanged = noChange.contains(function.getName());
			carryRows->carry(function, *saved);
			publication->materialize(function, *saved, false);
			++snapshotCarried;
			if (unchanged) {
				OptimizerAssumptions::restore(*assumptionsOutput, function, analyses);
				++untouched;
				return llvm::PreservedAnalyses::all();
			}
			auto *original = prior->getFunction(function.getName());
			if (!original || original->isDeclaration())
				unsupported("Missing optimized body: " + function.getName());
			{
				ModulePartitionCloneWork work;
				ModuleIRCloner clone(*function.getParent(), work, ModuleCloneReferences::Existing, &replayedMetadata);
				clone.copyFunction(*original, function, true);
				clone.finish();
			}
			captureBody(function);
			debugOwnership.save(function, *saved, debugInputs, recordedMetadata);
			OptimizerAssumptions::restore(*assumptionsOutput, function, analyses);
			++restored;
			return llvm::PreservedAnalyses::none();
		}
		++ran;
		llvm::Module &module = *function.getParent();
		optimizer_replay::SymbolReads reads{module};
		moduleFlags.begin(module);
		namedMetadata.begin(module);
		optimizer_replay::NameWrites writes(module);
		optimizer_replay::Observer observer(reads, writes, moduleFlags, namedMetadata, globalsReads);
		llvm::PreservedAnalyses result;
		{
			llvm::ScopedIRDependencyObservation observe(&observer);
			result = pipeline.run(function, analyses);
		}
		{
			recordSymbolReads(function, reads);
			moduleFlags.finish(function, *saved);
			namedMetadata.finish(function, *saved);
			llvm::LLVMContext &context = function.getContext();
			auto *name = llvm::MDString::get(context, function.getName());
			auto *alias =
				llvm::MDString::get(context, generation == globals.revision(function, analyses) ? aliasState : "mutated");
			saved->getOrInsertNamedMetadata("dynlex.optimizer.inputs")
				->addOperand(
					llvm::MDNode::get(
						context, {name, llvm::MDString::get(context, fingerprint), alias, llvm::MDString::get(context, profile),
								  assumptionsInput, llvm::MDString::get(context, probabilities),
								  llvm::MDString::get(context, frequencies), llvm::MDString::get(context, functionAlias),
								  llvm::MDString::get(context, libraryState.libraries),
								  llvm::MDString::get(context, libraryState.typeAlias)}
					)
				);
			if (!publication->record(function, writes, *saved))
				return result;
			auto *output = OptimizerAssumptions::snapshot(function, analyses);
			saved->getOrInsertNamedMetadata("dynlex.optimizer.assumption-outputs")
				->addOperand(llvm::MDNode::get(context, {name, output}));
			if (result.areAllPreserved()) {
				saved->getOrInsertNamedMetadata("dynlex.optimizer.no-change")
					->addOperand(
						llvm::MDNode::get(function.getContext(), llvm::MDString::get(function.getContext(), function.getName()))
					);
			} else {
				captureBody(function);
				debugOwnership.save(function, *saved, debugInputs, recordedMetadata);
			}
		}
		return result;
	}

	LLVMOptimizerReplayProduct encode() const {
		const auto started = Clock::now();
		if (llvm::verifyModule(*saved, &llvm::errs()))
			unsupported("Invalid optimizer snapshot");
		std::string bytes = serializeCachedModule(*saved, true);
		// Keep the bytes independent of the LLVMContext and the pass managers.
		return {
			std::move(bytes),
			{snapshotCarried, ran, milliseconds(started), debugOwnership.replayedAnchors, debugOwnership.missedAnchors,
			 restored, untouched, digestMs, globals.snapshotMs, globals.snapshots, globals.reused, globalsReads, symbolQueries,
			 symbolNegative, symbolMisses}
		};
	}
};

// LLVM prepends operands to each value's use list. Reattach them in program
// order so that inlining, PHI construction and dead argument elimination see
// the same traversal order after cloning as after generating the body.
void orderInstructionUses(llvm::Function &function) {
	for (auto &instruction : llvm::instructions(function))
		for (llvm::Use &operand : instruction.operands())
			operand.set(operand.get());
}

struct LocalFunctionPipeline : llvm::RequiredPassInfoMixin<LocalFunctionPipeline> {
	llvm::FunctionPassManager passes;
	OptimizerReplayState *state;
	LocalFunctionPipeline(llvm::FunctionPassManager passes, OptimizerReplayState *state)
		: passes(std::move(passes)), state(state) {}
	llvm::PreservedAnalyses run(llvm::Function &function, llvm::FunctionAnalysisManager &analyses) {
		auto preserved = state ? state->run(function, analyses, passes) : passes.run(function, analyses);
		orderInstructionUses(function);
		return preserved;
	}
};

llvm::OptimizationLevel optimizerLevel(int level) {
	switch (level) {
	case 1:
		return llvm::OptimizationLevel::O1;
	case 2:
		return llvm::OptimizationLevel::O2;
	case 3:
		return llvm::OptimizationLevel::O3;
	}
	unsupported("Invalid LLVM optimization level");
}

std::string pipelineIdentity(
	const llvm::Module &module, const llvm::TargetMachine *machine, const LLVMOptimizerSettings &settings,
	const llvm::PipelineTuningOptions &tuning, std::string_view identity
) {
	std::string bytes;
	llvm::raw_string_ostream out(bytes);
	auto field = [&](llvm::StringRef value) {
		out << value.size() << ':' << value;
	};
	field(identity);
	field(module.getTargetTriple().str());
	field(module.getDataLayoutStr());
	if (machine) {
		field(machine->getTargetCPU());
		field(machine->getTargetFeatureString());
	}
	out << ':' << settings.optimizationLevel << ':' << settings.prepareThinLTO << ':' << tuning.LoopVectorization << ':'
		<< tuning.SLPVectorization << ':' << tuning.LoopUnrolling;
	return llvm::toHex(llvm::BLAKE3::hash(llvm::arrayRefFromStringRef(bytes)), true);
}
} // namespace

LLVMOptimizerReplayProduct runLLVMOptimizerPipeline(
	llvm::Module &module, llvm::TargetMachine *machine, const LLVMOptimizerSettings &settings,
	const LLVMOptimizerReplayInput *reuse
) {
	llvm::PipelineTuningOptions tuning;
	if (settings.loopVectorization)
		tuning.LoopVectorization = *settings.loopVectorization;
	if (settings.slpVectorization)
		tuning.SLPVectorization = *settings.slpVectorization;
	if (settings.loopUnrolling)
		tuning.LoopUnrolling = *settings.loopUnrolling;
	llvm::LoopAnalysisManager loops;
	llvm::FunctionAnalysisManager functions;
	llvm::CGSCCAnalysisManager sccs;
	llvm::ModuleAnalysisManager modules;
	llvm::PassBuilder builder(machine, tuning);
	builder.registerModuleAnalyses(modules);
	builder.registerCGSCCAnalyses(sccs);
	builder.registerFunctionAnalyses(functions);
	builder.registerLoopAnalyses(loops);
	builder.crossRegisterProxies(loops, functions, sccs, modules);
	CachedAnalysisState analysis(modules);
	std::unique_ptr<OptimizerReplayState> state;
	if (reuse) {
		const auto identity = pipelineIdentity(module, machine, settings, tuning, reuse->identity);
		state = std::make_unique<OptimizerReplayState>(module.getContext(), module, reuse->previous, analysis, identity);
	}
	builder.registerFunctionSimplificationPipelineTransformCallback([&](llvm::FunctionPassManager passes,
																		llvm::OptimizationLevel, llvm::ThinOrFullLTOPhase) {
		llvm::FunctionPassManager wrapped;
		wrapped.addPass(LocalFunctionPipeline(std::move(passes), state.get()));
		return wrapped;
	});
	auto level = optimizerLevel(settings.optimizationLevel);
	auto pipeline = settings.prepareThinLTO ? builder.buildThinLTOPreLinkDefaultPipeline(level)
											: builder.buildPerModuleDefaultPipeline(level);
	for (auto &function : module)
		orderInstructionUses(function);
	pipeline.run(module, modules);
	return state ? state->encode() : LLVMOptimizerReplayProduct{};
}
