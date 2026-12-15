#include "incrementalCompilation.h"
#include "bindingResolution.h"
#include "cachedCbor.h"
#include "classInstantiationRequest.h"
#include "codegen/codegen.h"
#include "codegen/debugTypeProducts.h"
#include "codegen/llvmOutput.h"
#include "codegen/native.h"
#include "codegen/nativeLibraries.h"
#include "codegen/targetOptions.h"
#include "codegen/wasm.h"
#include "compileTimeValue.h"
#include "compiler.h"
#include "compilerIdentity.h"
#include "conversionLookup.h"
#include "dataSections.h"
#include "expression.h"
#include "expressionCapture.h"
#include "incrementalCacheEntry.h"
#include "incrementalClassRestoration.h"
#include "incrementalDebugIR.h"
#include "incrementalGraphCodec.h"
#include "incrementalIRReuse.h"
#include "incrementalMatcherCache.h"
#include "incrementalModuleBitcode.h"
#include "incrementalModulePartition.h"
#include "incrementalUnitSelection.h"
#include "inferenceFailure.h"
#include "inferenceProductHooks.h"
#include "inferenceRecordIdentity.h"
#include "inferenceSummaryTypes.h"
#include "lsp/fileSystem.h"
#include "lsp/sourceFile.h"
#include "numberScopeRules.h"
#include "pathUtils.h"
#include "patternTreeNode.h"
#include "recordingFileSystem.h"
#include "section.h"
#include "section/classSection.h"
#include "section/variable.h"
#include "sectionIdentity.h"
#include "sourceIdentity.h"
#include "sourceLineIdentity.h"
#include "sourcePreparation.h"
#include "sourcePreprocessing.h"
#include "sourceReferenceOrder.h"
#include "sourceSyntax.h"
#include "syntaxConfig.h"
#include "validation.h"
#include "variableBindings.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Analysis/ModuleSummaryAnalysis.h"
#include "llvm/Analysis/ProfileSummaryInfo.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DiagnosticInfo.h"
#include "llvm/IR/DiagnosticPrinter.h"
#include "llvm/IR/GlobalAlias.h"
#include "llvm/IR/GlobalIFunc.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Mangler.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/LTO/LTO.h"
#include "llvm/Linker/Linker.h"
#include "llvm/Object/ModuleSymbolTable.h"
#include "llvm/Object/ObjectFile.h"
#include "llvm/Support/BLAKE3.h"
#include "llvm/Support/Caching.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/SHA256.h"
#include "llvm/Support/Threading.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/Transforms/IPO/StripDeadPrototypes.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <charconv>
#include <chrono>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <queue>
#include <set>
#include <stack>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <variant>
namespace {
using Json = nlohmann::json;
using dynlex::incremental::forEachInferenceSummaryType;
using dynlex::incremental::remapInferenceSummaryTypes;
using dynlex::incremental::sameInferenceRecord;
namespace fs = std::filesystem;
constexpr uintmax_t maximumEntryBytes = IncrementalCacheEntry::maximumBytes;
using Clock = std::chrono::steady_clock;

double elapsedMilliseconds(Clock::time_point start) {
	return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

#include "incrementalProjectionFields.inl"
#include "incrementalWorkTimer.inl"

double processCPUMilliseconds() {
	llvm::sys::TimePoint<> elapsed;
	std::chrono::nanoseconds user, system;
	llvm::sys::Process::GetTimeUsage(elapsed, user, system);
	return std::chrono::duration<double, std::milli>(user + system).count();
}

#include "incrementalCompilerIdentity.inl"

std::string readFile(const fs::path &path) {
	uintmax_t size = fs::file_size(path);
	if (size > maximumEntryBytes)
		throw std::runtime_error("cache entry exceeds the size limit: " + path.string());
	std::ifstream input(path, std::ios::binary);
	if (!input)
		throw std::runtime_error("cannot read " + path.string());
	std::string result(size, '\0');
	input.read(result.data(), result.size());
	if (static_cast<size_t>(input.gcount()) != result.size())
		throw std::runtime_error("incomplete read: " + path.string());
	return result;
}

bool recordCacheAccess(const fs::path &path) {
	std::error_code error;
	fs::last_write_time(path, fs::file_time_type::clock::now(), error);
	if (error && error != std::errc::no_such_file_or_directory)
		throw fs::filesystem_error("cannot record cache access", path, error);
	return !error;
}

std::optional<std::string> readEntry(const fs::path &path) {
	auto entry = IncrementalCacheEntry::open(path);
	if (!entry)
		return std::nullopt;
	(void)recordCacheAccess(path);
	return std::string(entry->payload());
}

void writeEntry(const fs::path &path, std::string_view payload) { IncrementalCacheDirectory::current().publish(path, payload); }

#include "incrementalProgramCache.inl"

#include "incrementalDiagnosticCache.inl"
#include "incrementalParsedExpressionCache.inl"
#include "incrementalParserProductIndex.inl"
#include "incrementalSourceLineCodec.inl"
#include "incrementalSourcePreparation.inl"
#include "incrementalSourceTransforms.inl"

bool containsNestedDefinition(const Section &section) {
	for (const Section *child : section.children) {
		if (!child->patternDefinitions.empty() || containsNestedDefinition(*child))
			return true;
	}
	return false;
}

Json inactiveFunctionSections(const ParseContext &context, const std::map<std::string, Section *> &sections) {
	// Generated bodies outside the merged source stream cannot mask any input.
	std::unordered_set<const Section *> sourceOwners;
	for (const CodeLine *line : context.codeLines) {
		const Section *owner = line->section;
		while (owner && sourceOwners.insert(owner).second)
			owner = owner->parent;
	}
	Json inactive = Json::object();
	for (const auto &[path, section] : sections) {
		if (section->type != SectionType::Function || section->patternDefinitions.empty() || section->isExposed ||
			!section->instantiations.empty() || containsNestedDefinition(*section) || !sourceOwners.contains(section))
			continue;
		// Snapshot capture removes owners consumed by inference, constraint
		// probes or retained IR, including flexes with no native instantiation.
		inactive[path] = sectionIdentity(*section);
	}
	return inactive;
}

#include "incrementalDeclarationCodec.inl"
#include "incrementalResolvedDeclaration.inl"
#include "incrementalSectionIdentity.inl"

bool reusableCodegenSection(const Section &section) {
	if (section.type == SectionType::Retain || section.type == SectionType::Release)
		return !containsNestedDefinition(section);
	return section.type == SectionType::Function && !section.patternDefinitions.empty() && !section.isFlex &&
		   !containsNestedDefinition(section);
}

bool sourceProjectionsEqual(const Json &left, const Json &right);

// These implementation fragments depend on declarations from earlier fragments.
// clang-format off
#include "incrementalFunctionMatches.inl"
#include "incrementalMatcherTreeSignature.inl"
#include "incrementalPrecedenceRules.inl"
#include "incrementalDeclarationDigest.inl"
#include "incrementalSourceProjection.inl"
#include "incrementalInactiveProjection.inl"

bool hasNoGlobalAccess(const Section *section);

#include "incrementalFunctionProjection.inl"
#include "incrementalExecutionProjection.inl"
#include "incrementalClassificationLiterals.inl"
#include "incrementalMatcherProjection.inl"
// clang-format on

#include "incrementalInferenceReads.inl"
#include "incrementalSectionDependencies.inl"

bool compatibleObservations(const Json &previous, const Json &current, const ParseContext &context);

#include "incrementalRootBindings.inl"

bool compatibleObservations(const Json &previous, const Json &current, const ParseContext &context) {
	const Json &before = previous.at("files");
	if (before.size() != current.size() ||
		previous.at("syntax_structure") !=
			Json::array({context.builtinSyntax.nonMessageIdentity, context.projectSyntax.nonMessageIdentity}))
		return false;
	std::set<std::string> imported;
	for (const auto &[canonical, _] : context.importedFiles)
		imported.insert(canonical);
	for (const auto &[path, observation] : before.items()) {
		if (!current.contains(path))
			return false;
		Json old = observation;
		if (old.is_object())
			old.erase("semantic");
		if (old == current.at(path))
			continue;
		if (!old.is_object() || !current.at(path).is_object() ||
			!imported.contains(current.at(path).at("canonical").get<std::string>()))
			return false;
		old.erase("content");
		Json now = current.at(path);
		now.erase("content");
		if (old != now)
			return false;
	}
	return true;
}

#include "incrementalDeferredMatchReplay.inl"
#include "incrementalInactiveFunctionProjection.inl"
#include "incrementalInitialParameterCounts.inl"
// clang-format off
#include "incrementalClassification.inl"
// clang-format on
#include "incrementalObservationReuse.inl"

#include "incrementalOptions.inl"

std::string renderModule(const llvm::Module &module) {
	std::string result;
	llvm::raw_string_ostream output(result);
	module.print(output, nullptr);
	return result;
}

#include "incrementalLinkedOutput.inl"

// clang-format off: these fragments share declarations in this order.
#include "incrementalNativeObjects.inl"
#include "incrementalSourceScopes.inl"
#include "incrementalVariableBindings.inl"
#include "incrementalBodyDemand.inl"
#include "incrementalInferenceSymbolDependencies.inl"
#include "incrementalClassDependencies.inl"
#include "incrementalInferenceSummaryStore.inl"
#include "incrementalNativeLayout.inl"
#include "incrementalNativeSymbols.inl"
#include "incrementalNativeDependencies.inl"
#include "incrementalCompilationPartitions.inl"
#include "incrementalClassIdentityPaths.inl"
#include "incrementalConstraintValue.inl"
#include "incrementalInferenceTypes.inl"
#include "incrementalInferenceIdentities.inl"
#include "incrementalOptimizationInputs.inl"
#include "incrementalOptimization.inl"
#include "incrementalLLVMOptimization.inl"
#include "incrementalLLVMArtifact.inl"
#include "incrementalOptimizedNativeUnits.inl"
#include "incrementalInferenceValues.inl"
#include "incrementalInferenceKeys.inl"
#include "incrementalInferenceEffects.inl"
#include "incrementalInferenceDeclarations.inl"
#include "incrementalInferenceGlobalInputs.inl"
#include "incrementalInferenceParameterState.inl"
#include "incrementalClassRequests.inl"
#include "incrementalClassInstantiations.inl"
#include "incrementalInferenceClassSnapshot.inl"
#include "incrementalBodySources.inl"
#include "incrementalInferenceDiagnostics.inl"
#include "incrementalInferenceFailure.inl"
#include "incrementalValidation.inl"
#include "incrementalBodySchema.inl"
#include "incrementalBodyReferences.inl"
#include "incrementalBodyWriter.inl"
#include "incrementalBodyReader.inl"
#include "incrementalGroupingProducts.inl"
#include "incrementalInferenceReuse.inl"
#include "incrementalInferenceProducts.inl"

#include "incrementalInferenceUnitInputs.inl"
#include "incrementalInferenceUnitGraph.inl"
#include "incrementalDependencyGraph.inl"
#include "incrementalConstraintProbeReuse.inl"
#include "incrementalConstraintState.inl"
#include "incrementalInferenceUnitCheck.inl"
#include "incrementalRootExecution.inl"
#include "incrementalGlobalTypeProducers.inl"
#include "incrementalInferenceController.inl"
#include "incrementalInferenceState.inl"
// clang-format on

#include "incrementalStatisticsReport.inl"
} // namespace

bool compileIncrementally(
	ParseContext &context, const std::string &cacheDirectory, const std::string &compilerPath, bool showStatistics
) {
	try {
		auto compileStart = Clock::now();
		context.storageScopeOrigins = std::make_unique<ParseContext::StorageScopeOrigins>();
		fs::path directory = fs::absolute(cacheDirectory) / "native-v1";
		IncrementalCacheDirectory storage(directory);
		std::string compilerIdentity = compilerBuildIdentity(compilerPath);
		Json options = optionIdentity(context.options);
		std::string programKey = digest(compilerIdentity + options.dump());
		fs::path programEntry = directory / ("program-" + programKey + ".entry");
		fs::path failedEntry = directory / ("errors-" + programKey + ".entry");
		fs::path parserIndexEntry = directory / (std::string(parserIndexPrefix) + programKey + ".entry");
		auto files = std::make_unique<RecordingFileSystem>();
		RecordingFileSystem *recording = files.get();
		context.fileSystem = std::move(files);
		BuildStatistics statistics;
		statistics.measureDependencyGraph = showStatistics;
		statistics.measureInferenceQueries = showStatistics;
		InferenceSummaryStore summaryStore(directory, statistics);
		statistics.cacheDirectory = directory.string();
		statistics.cacheEntry = programEntry.string();
		statistics.parserIndexEntry = parserIndexEntry.string();
		bool success = false;
		std::optional<Json> previous;
		ProgramPayloads retainedPayloads;
		std::optional<Json> previousFailure;
		bool reusePreviousFrontend = false;
		bool reuseFailedFrontend = false;
		bool configOnlyChange = false;
		std::string cachedDiagnostics;
		std::string previousMatches;
		std::string previousMatcherKey;
		if (auto cached = readEntry(failedEntry)) {
			auto failure = Json::parse(*cached);
			if (runInputsMatch(failure, *recording))
				previousFailure = std::move(failure);
		}
		if (previousFailure) {
			if (const auto &state = previousFailure->at("inference_state"); !state.is_null())
				summaryStore.observe(
					state.at("inference_summary_keys"), state.at("inference_body_keys"), state.at("inference_class_keys")
				);
			if (!initializeSyntaxConfigs(context, context.options.inputPath))
				return false;
			reuseFailedFrontend =
				observationsStillEquivalent(*previousFailure, *recording, context, cachedDiagnostics, configOnlyChange);
			if (!reuseFailedFrontend)
				previousMatcherKey = previousFailure->at("matcher_key").get<std::string>();
		}
		if (!reuseFailedFrontend) {
			if (auto cached = readProgramManifest(programEntry, retainedPayloads);
				cached && runInputsMatch(*cached, *recording)) {
				summaryStore.observe(
					cached->at("inference_summary_keys"), cached->at("inference_body_keys"), cached->at("inference_class_keys")
				);
				previous = std::move(*cached);
				if (!previousFailure && !initializeSyntaxConfigs(context, context.options.inputPath))
					return false;
				reusePreviousFrontend =
					observationsStillEquivalent(*previous, *recording, context, cachedDiagnostics, configOnlyChange);
				if (!reusePreviousFrontend && previousMatcherKey.empty())
					previousMatcherKey = previous->at("matcher_key").get<std::string>();
			}
		}
		if (previous && context.options.emitLLVM)
			statistics.llvmOutputKey = previous->at("llvm_output_key").get<std::string>();
		statistics.cacheLoadMilliseconds = elapsedMilliseconds(compileStart);
		if (reuseFailedFrontend) {
			statistics.reusedFrontend = true;
			std::cerr << cachedDiagnostics;
			if (configOnlyChange) {
				(*previousFailure)["files"] = recording->observations;
				(*previousFailure)["diagnostics"] = cachedDiagnostics;
				recordSemanticSources(*previousFailure, *recording, context);
				writeEntry(failedEntry, previousFailure->dump());
			}
		} else if (reusePreviousFrontend) {
			statistics.reusedFrontend = true;
			std::cerr << cachedDiagnostics;
			if (compilerOutputUnchanged(context, *previous)) {
				success = true;
				statistics.objectKeys = previous->at("object_keys").get<std::vector<std::string>>();
			} else {
				std::vector<std::string> libraries = previous->at("libraries").get<std::vector<std::string>>();
				context.requiredLibraries.insert(libraries.begin(), libraries.end());
				success = restoreCompilerOutput(
					context, directory, retainedPayloads, programEntry, compilerIdentity, options, libraries, statistics,
					*previous, false, true
				);
			}
			if (success &&
				(configOnlyChange || !statistics.nativeUnits.is_null() || !compilerOutputUnchanged(context, *previous))) {
				Json result = *previous;
				recordCompilerOutput(result, statistics, &*previous);
				result["compiler_output"] = compilerOutputIdentity(context);
				if (configOnlyChange) {
					result["files"] = recording->observations;
					result["diagnostics"] = cachedDiagnostics;
					recordSemanticSources(result, *recording, context);
				}
				writeProgramEntry(programEntry, std::move(result), &*previous);
			}
		} else {
			if (previous) {
				auto payloadStart = Clock::now();
				statistics.cachePayloadsLoaded += hydrateProgramField(*previous, retainedPayloads, "all_function_projection");
				statistics.cachePayloadLoadMilliseconds += elapsedMilliseconds(payloadStart);
			}
			const Json *frontendState = selectFrontendReuseState(
				previous ? &*previous : nullptr, previousFailure ? &*previousFailure : nullptr, directory, retainedPayloads,
				statistics
			);
			auto restoreStart = Clock::now();
			recording->observations = Json::object();
			if (!previousMatcherKey.empty()) {
				fs::path matcherEntry = directory / ("matcher-" + previousMatcherKey + ".entry");
				if (auto cached = readEntry(matcherEntry)) {
					if (digest(*cached) != previousMatcherKey)
						throw std::runtime_error("corrupt matcher cache entry: " + matcherEntry.string());
					previousMatches = std::move(*cached);
				}
			}
			ParserProductIndex parserIndex(directory, parserIndexEntry);
			std::string previousParsedExpressions = parserIndex.load();
			IncrementalParsedExpressionCache parserCache(context, previousParsedExpressions);
			IncrementalSourcePreparation sourcePreparation(context, parserCache, *recording);
			IncrementalSourceTransforms sourceTransforms(context, parserCache, *recording, showStatistics);
			context.deferParsedLine = [&](Section *section, CodeLine *line, SectionType type) {
				return parserCache.defer(section, line, type);
			};
			context.reuseParsedExpression = [&](Section *section, Range range, SectionType patternType,
												bool registerReferences) {
				return parserCache.reuse(section, range, patternType, registerReferences);
			};
			context.recordParsedExpression = [&](Range range, SectionType patternType, bool registerReferences,
												 const Expression *expression) {
				parserCache.record(range, patternType, registerReferences, expression);
			};
			context.retainParsedTemporaryExpression = [&](Range range, SectionType patternType) {
				parserCache.retainTemporary(range, patternType);
			};
			context.reuseParsedDefinition = [&](Range range, std::vector<DefinitionPatternElement> &elements) {
				return parserCache.reuseDefinition(range, elements);
			};
			context.recordParsedDefinition = [&](Range range, const std::vector<DefinitionPatternElement> &elements) {
				parserCache.recordDefinition(range, elements);
			};
			IncrementalMatcherCache matcherCache(context, previousMatches, [&](std::string_view key) {
				return readEntry(directory / ("matcher-segment-" + std::string(key) + ".entry"));
			});
#include "incrementalFrontendSetup.inl"
			statistics.cacheRestoreMilliseconds = elapsedMilliseconds(restoreStart);
			auto saveMatcher = [&](IncrementalMatcherCache::SnapshotScope scope) {
				auto saveStart = Clock::now();
				auto phaseStart = saveStart;
				double phaseCPU = processCPUMilliseconds();
				auto recordPhase = [&](double &wall, double &cpu) {
					wall += elapsedMilliseconds(phaseStart);
					cpu += processCPUMilliseconds() - phaseCPU;
					phaseStart = Clock::now();
					phaseCPU = processCPUMilliseconds();
				};
				auto snapshot = matcherCache.snapshot(scope);
				const std::string &payload = snapshot.index;
				statistics.matcherSnapshotBytes += payload.size();
				for (const auto &[key, bytes] : snapshot.segments)
					statistics.matcherSnapshotBytes += bytes.size();
				statistics.matcherStorage = matcherCache.storageStatistics();
				recordPhase(statistics.matcherSerializeMilliseconds, statistics.matcherSerializeCPUMilliseconds);
				std::string key = digest(payload);
				recordPhase(statistics.matcherDigestMilliseconds, statistics.matcherDigestCPUMilliseconds);
				for (const auto &[segmentKey, bytes] : snapshot.segments)
					writeEntry(directory / ("matcher-segment-" + segmentKey + ".entry"), bytes);
				writeEntry(directory / ("matcher-" + key + ".entry"), payload);
				recordPhase(statistics.matcherStoreMilliseconds, statistics.matcherStoreCPUMilliseconds);
				statistics.matcherSnapshotMilliseconds += elapsedMilliseconds(saveStart);
				return key;
			};
			IncrementalSourceScopes sourceScopes(context);
			IncrementalVariableBindings bindings(
				context, matcherCache, statistics, sourceScopes, initialMatcherProjection, previous ? &*previous : nullptr,
				previousFailure ? &*previousFailure : nullptr
			);
			IncrementalValidation validation(context, statistics, sourceScopes, [&]() {
				Json records = Json::object();
				if (previous) {
					auto start = Clock::now();
					statistics.cachePayloadsLoaded += hydrateProgramField(*previous, retainedPayloads, "validation_units");
					statistics.cachePayloadLoadMilliseconds += elapsedMilliseconds(start);
					records = previous->at("validation_units");
				}
				if (previousFailure)
					for (const auto &[path, record] : previousFailure->at("validation_units").items())
						records[path] = record;
				return records;
			}, [&](const Section *section) {
				return bodyDemand.hasValidatedFinalBody(section);
			});
			auto stageStart = Clock::now();
			bool compiled = compileBeforeTypeInference(context.options.inputPath, context, [&]() {
				return bodyDemand.restoreFinalBodies() && validation.run();
			});
			statistics.frontendMilliseconds = elapsedMilliseconds(stageStart);
			std::map<std::string, Section *> sections;
			std::string finalMatcherTree;
			if (compiled) {
				sections = sourceScopes.canonical();
				finalMatcherTree = matcherTreeSignature(context);
				matcherPaths.retain(finalMatcherTree, context);
			}
			std::string frontendDiagnosticText;
			std::set<std::string> frontendDiagnosticSources;
			Json frontendDiagnosticRecords =
				compiled ? captureCachedDiagnostics(context, frontendDiagnosticText, frontendDiagnosticSources) : Json::array();
			Json frontendDiagnosticUnits = captureFrontendDiagnosticUnits(context);
			Json inactiveProjection;
			const bool compatibleFrontendSyntax =
				compiled && frontendState && compatibleObservations(*frontendState, recording->observations, context);
			ResolvedDeclarationUnits declarationUnits(
				sections, frontendState ? &frontendState->at("all_function_projection") : nullptr,
				statistics.declarationProjection
			);
			stageStart = Clock::now();
			bool reuseTypeInference = compiled && previous &&
									  canReuseInactiveBodies(
										  *previous, recording->observations, context, sections, declarationUnits,
										  frontendDiagnosticRecords, inactiveProjection, &statistics.sourceProjectionWork
									  );
			statistics.inactiveProjectionMilliseconds = elapsedMilliseconds(stageStart);
			stageStart = Clock::now();
			std::optional<Json> refreshedProjection;
			if (reuseTypeInference) {
				const Json &prior = previous->at("all_function_projection");
				if (initialMatcherTree == prior.at("initial_matcher_tree").get_ref<const std::string &>() &&
					finalMatcherTree == prior.at("final_matcher_tree").get_ref<const std::string &>())
					refreshedProjection = refreshInactiveFunctionProjection(
						context, recording->observations, sections, matcherCache, prior, previous->at("inactive_projection"),
						statistics.inactiveProjectionMatchesRechecked, statistics.sourceProjectionWork.matchEntriesReused,
						statistics.projectionCopy, showStatistics ? &statistics.matcherProjection.inactiveCopy : nullptr
					);
			}
			if (compiled && !refreshedProjection && compatibleFrontendSyntax)
				refreshedProjection = refreshTopLevelExecutionProjection(
					context, recording->observations, sections, declarationUnits, matcherCache, initialMatcherTree,
					frontendState->at("all_function_projection"), &statistics.sourceProjectionWork,
					statistics.topLevelProjectionSectionsReused, statistics.projectionCopy
				);
			Json resolvedFunctionProjection = nullptr;
			if (compiled && refreshedProjection)
				resolvedFunctionProjection = std::move(*refreshedProjection);
			else if (compiled)
				resolvedFunctionProjection = captureAllFunctionProjection(
					context, recording->observations, sections, declarationUnits, matcherCache, initialMatcherTree,
					finalMatcherTree, frontendState, &statistics.sourceProjectionWork, compatibleFrontendSyntax
				);
			if (compiled) {
				auto projectionStart = Clock::now();
				{
					auto timer = initialMatcherProjection.measure(&MatcherProjectionWork::bindings);
					resolvedFunctionProjection["binding_units"] = bindings.snapshot();
					resolvedFunctionProjection["initial_parameter_counts"] = initialParameterCounts.snapshot();
				}
				resolvedFunctionProjection["matcher_projection"] =
					initialMatcherProjection.finish(context, resolvedFunctionProjection, matcherCache, sections);
				initialMatcherProjection.published = &resolvedFunctionProjection["matcher_projection"];
				{
					auto timer = initialMatcherProjection.measure(&MatcherProjectionWork::classifications);
					resolvedFunctionProjection["matcher_projection"]["classifications"] = classification.snapshot();
				}
				statistics.matcherProjectionMilliseconds += elapsedMilliseconds(projectionStart);
			}
			statistics.projectionMilliseconds = elapsedMilliseconds(stageStart);
			std::map<const Section *, std::string> sectionPaths;
			for (const auto &[path, section] : sections)
				sectionPaths.emplace(section, path);
			IncrementalInferenceReads inferenceReads(sectionPaths);
			IncrementalInferenceProducts products(context, sectionPaths, sections, summaryStore, inferenceReads, statistics);
			InferenceValueIdentities valueIdentities(sectionPaths);
			// Signatures and scope rules are finalized before preinference. Their
			// source inputs stay immutable through body inference and persistence.
			std::map<std::string, std::string> inferenceInputFingerprints;
			context.publishMatchedBody = [&](const Section &section) {
				initialMatcherProjection.publishMatchedBody(
					section, resolvedFunctionProjection, sectionPaths, matcherCache,
					showStatistics ? &statistics.sourceProjectionWork.matchEntriesReused : nullptr
				);
				forEachInferenceSourceScope(section, [&](const Section &scope) {
					inferenceInputFingerprints.erase(sectionPaths.at(&scope));
				});
			};
			std::unique_ptr<IncrementalIRReuse> functionReuse;
			std::unique_ptr<IncrementalInferenceReuse> inferenceReuse;
			std::unordered_set<const Section *> graphStable;
			Json *priorInference = previous ? &*previous : nullptr;
			ConstraintReuseState priorConstraints;
			if (previousFailure && !previousFailure->at("inference_state").is_null())
				priorInference = &previousFailure->at("inference_state");
			if (compiled && !reuseTypeInference) {
				context.recordInferenceDependency = [&](const auto &owner, const auto &dependency, const auto &scope) {
					inferenceReads.recordDependency(owner, dependency, scope);
				};
				context.recordInferenceValue = [&](const auto &owner, const auto &dependency, const auto &scope,
												   const auto &arguments, const auto &value) {
					inferenceReads.recordValue(
						owner, dependency, scope, captureInferenceValueQuery(arguments, value, valueIdentities)
					);
				};
				context.recordCallableLookup = [&](const auto &owner, const auto &source, auto signature, const auto &matches) {
					inferenceReads.record(owner, source, signature, matches);
				};
#include "incrementalInferenceSetup.inl"
			}
			stageStart = Clock::now();
			if (compiled && !reuseTypeInference)
				compiled = finishTypeInference(context);
			statistics.inferenceMilliseconds = elapsedMilliseconds(stageStart);
			context.publishMatchedBody = {};
			statistics.reusedRootExecution = context.reuseRootExecution;
			auto constraintSnapshotStart = Clock::now();
			Json constraintState = captureCurrentConstraintState(
				context, *recording, resolvedFunctionProjection, sectionPaths, inferenceReads, frontendDiagnosticUnits,
				priorConstraints, compiled, reuseTypeInference, previous ? &*previous : nullptr, statistics
			);
			statistics.constraintSnapshotMilliseconds += elapsedMilliseconds(constraintSnapshotStart);
			statistics.expressionParseHits = parserCache.hits();
			statistics.temporaryExpressionParseHits = parserCache.temporaryHitCount();
			statistics.expressionParseMisses = parserCache.missCount();
			statistics.definitionParseHits = parserCache.definitionHitCount();
			statistics.definitionParseMisses = parserCache.definitionMissCount();
			context.sourceOwnerReferencesPublished = {};
			context.prepareSourceOutlines = {};
			context.deferParsedLine = {};
			context.reuseParsedExpression = {};
			context.recordParsedExpression = {};
			context.retainParsedTemporaryExpression = {};
			context.reuseParsedDefinition = {};
			context.recordParsedDefinition = {};
			statistics.reusedInferenceInstantiations = inferenceReuse ? inferenceReuse->reusedCount() : 0;
			statistics.restoredCurrentInferenceProducts = inferenceReuse ? inferenceReuse->currentRestoredCount() : 0;
			context.reuseInferredInstantiation = {};
			context.restoreInferredBody = {};
			context.runIncrementalPreinference = {};
			context.recordCallableLookup = {};
			context.recordInferenceDependency = {};
			context.recordInferenceValue = {};
			statistics.callableLookupsObserved = inferenceReads.observedCount();
			statistics.failedCallableLookupsObserved = inferenceReads.failedCount();
			statistics.callableLookupsChecked = inferenceReads.checkedCount();
			statistics.callableLookupsChanged = inferenceReads.changedKeys().size();
			statistics.matcherCacheHits = matcherCache.hits();
			statistics.referenceMetadataUnitsLoaded = matcherCache.referenceMetadataLoads();
			statistics.referenceMetadataUnitsReused = matcherCache.referenceMetadataReuses();
			statistics.matcherPathSnapshotsBuilt = matcherPaths.pathsBuilt();
			statistics.matcherPathSnapshotsLoaded = matcherPaths.pathsLoaded();
			statistics.deferredMatchKeysReplayed = matcherCache.deferredKeyReplays();
			statistics.precedenceMatchKeysReplayed = matcherCache.precedenceKeyReplays();
			statistics.precedenceMatcherCacheHits = matcherCache.precedenceHits();
			statistics.matcherKeyMilliseconds = matcherCache.keyTimeMilliseconds();
			statistics.matcherKeyComputations = matcherCache.keyComputations();
			statistics.matcherSignatureLookups = matcherCache.signatureLookups();
			statistics.matcherRestoreMilliseconds = matcherCache.restoreTimeMilliseconds();
			context.reuseMatcherResult = {};
			context.recordMatcherResult = {};
			context.commitMatcherResult = {};
			context.prepareDeferredMatcherReplay = {};
			context.restoreDeferredBodyUnits = {};
			context.preparePrecedenceMatcherReplay = {};
			if (reuseTypeInference) {
				statistics.reusedTypeInference = true;
				std::vector<std::string> libraries = previous->at("libraries").get<std::vector<std::string>>();
				context.requiredLibraries.insert(libraries.begin(), libraries.end());
				if (compilerOutputUnchanged(context, *previous)) {
					success = true;
					statistics.objectKeys = previous->at("object_keys").get<std::vector<std::string>>();
				} else {
					success = restoreCompilerOutput(
						context, directory, retainedPayloads, programEntry, compilerIdentity, options, libraries, statistics,
						*previous
					);
				}
				if (success) {
					auto diagnostics = renderCachedDiagnostics(*previous, *recording, context, {});
					requireCompilerInvariant(diagnostics.has_value(), "unchanged diagnostic sources lost their ranges");
					std::cerr << *diagnostics;
					context.diagnostics.clear();
					statistics.reusedDiagnosticRecords = previous->at("diagnostic_records").size();
					auto copyTimer = initialMatcherProjection.measure(&MatcherProjectionWork::publishCopy);
					Json result = copyProjectionFields(
						*previous, {"all_function_projection", "validation_units", "inactive_projection"},
						statistics.projectionCopy
					);
					copyTimer.stop();
					result["diagnostics"] = std::move(*diagnostics);
					result["validation_units"] = validation.snapshot();
					result["files"] = recording->observations;
					result["inactive_projection"] = std::move(inactiveProjection);
					result["all_function_projection"] = std::move(resolvedFunctionProjection);
					result["all_function_projection"]["binding_units"] = bindings.snapshot();
					result["frontend_diagnostic_records"] = std::move(frontendDiagnosticRecords);
					result["frontend_diagnostic_units"] = std::move(frontendDiagnosticUnits);
					result["matcher_key"] = saveMatcher(IncrementalMatcherCache::SnapshotScope::Complete);
					recordCompilerOutput(result, statistics, &*previous);
					recordSemanticSources(result, *recording, context);
					result["compiler_output"] = compilerOutputIdentity(context);
					auto writeStart = Clock::now();
					writeProgramEntry(
						programEntry, std::move(result), &*previous, showStatistics ? &statistics.payloadWrite : nullptr
					);
					statistics.cacheWriteMilliseconds = elapsedMilliseconds(writeStart);
				}
			} else if (compiled) {
				std::map<std::string, std::string> functionSections;
				Json callableFunctions = Json::object();
				Json functionInstantiations = Json::object();
				InferenceValueIdentities functionIdentities(sectionPaths);
				for (const auto &[section, path] : sectionPaths)
					if (hasCodegenSectionIdentity(*section))
						context.functionSymbolIdentities.emplace(section, sectionIdentityDigest(path));
				context.recordGeneratedFunction = [&](Section *section, const InstantiationKey &key, llvm::Function *function,
													  bool callable) {
					std::string name = function->getName().str();
					functionSections.emplace(name, sectionPaths.at(section));
					if (callable)
						callableFunctions[name] = true;
					functionInstantiations[name] = inferenceSummaryKey(key, functionIdentities).value_or(aggregateGraphVariant);
				};
				if (functionReuse) {
					context.reuseGeneratedFunction = [&](Section *section, Instantiation &, llvm::Function *function) {
						return functionReuse->reuse(section, function, functionInstantiations);
					};
					context.importReusedFunctions = [&](ParseContext &compiled) {
						return functionReuse->import(compiled, functionInstantiations);
					};
				}
				stageStart = Clock::now();
				success = generateCode(context, [&](ParseContext &compiled) {
					statistics.irGenerationMilliseconds = elapsedMilliseconds(stageStart);
					auto irStart = Clock::now();
					sortModuleSymbols(*compiled.llvmModule);
					std::string generatedIR = serializeCachedModule(*compiled.llvmModule);
					statistics.generatedIRSnapshotMilliseconds = elapsedMilliseconds(irStart);
					auto snapshotStart = Clock::now();
					std::vector<std::string> libraries = orderedNativeLibraries(compiled.requiredLibraries);
					std::string diagnostics;
					std::set<std::string> diagnosticSources;
					Json diagnosticRecords = captureCachedDiagnostics(compiled, diagnostics, diagnosticSources);
					Json result{
						{"files", recording->observations},
						{"generated_ir", std::move(generatedIR)},
						{"module_id", compiled.llvmModule->getModuleIdentifier()},
						{"libraries", libraries},
						{"diagnostics", diagnostics},
						{"diagnostic_records", diagnosticRecords},
						{"diagnostic_sources", diagnosticSources}
					};
					result["debug_ir_inputs"] = captureDebugIRInputs(compiled, sectionPaths);
					result["matcher_key"] = saveMatcher(IncrementalMatcherCache::SnapshotScope::Complete);
					result["all_function_projection"] = std::move(resolvedFunctionProjection);
					result["all_function_projection"]["binding_units"] = bindings.snapshot();
					result["validation_units"] = validation.snapshot();
					result["frontend_diagnostic_records"] = std::move(frontendDiagnosticRecords);
					result["frontend_diagnostic_units"] = std::move(frontendDiagnosticUnits);
					if (functionReuse) {
						for (const std::string &name : functionReuse->reusedFunctionNames()) {
							functionSections.emplace(name, previous->at("function_sections").at(name).get<std::string>());
							if (previous->at("callable_functions").contains(name))
								callableFunctions[name] = true;
							functionInstantiations[name] = previous->at("function_instantiations").at(name);
						}
					}
					result["function_sections"] = functionSections;
					result["callable_functions"] = callableFunctions;
					result["function_instantiations"] = std::move(functionInstantiations);
					std::set<std::string> generatedFunctionPaths;
					for (const auto &[_, path] : functionSections)
						generatedFunctionPaths.insert(path);
					const Json *priorInactiveSources = previous ? &previous->at("inactive_projection").at("sources") : nullptr;
					std::set<std::string> retainedActivePaths =
						retainedActiveFunctionPaths(functionReuse.get(), previous ? &*previous : nullptr);
					Json globalTypes = compiled.reuseRootExecution
										   ? previous->at("global_types")
										   : captureGlobalTypeProjection(sectionPaths).value_or(Json(nullptr));
					result["global_types"] = globalTypes;
					result["global_storage"] = captureGlobalStorage(compiled);
					result["inference_summaries"] =
						inferenceReuse
							? inferenceReuse->snapshot(
								  sectionPaths, result.at("function_sections"), result.at("function_instantiations"),
								  &statistics.reusedInferenceSummarySections, compiled.options.emitDebugInfo
							  )
							: captureInferenceSummaries(
								  compiled, products.sourceIndex(), sectionPaths, products.globalInputs(), summaryStore,
								  nativeInferenceUnits(result.at("function_sections"), result.at("function_instantiations")),
								  nullptr, nullptr, compiled.options.emitDebugInfo, &products.references()
							  );
					result["root_diagnostics"] =
						captureRootInferenceDiagnostics(compiled, sectionPaths, products.sourceIndex());
					result["root_grouping"] =
						compiled.reuseRootExecution
							? previous->at("root_grouping")
							: encodeGroupingProduct(compiled.rootGroupingProduct, products.sourceIndex(), summaryStore);
					result["section_dependency_graph"] = captureSectionDependencyGraph(
						compiled, result, sectionPaths, inferenceReads,
						result.at("all_function_projection").at("constraint_probe_schedule").at("callable_lookups"), statistics,
						inferenceInputFingerprints, products.globalInputs(),
						priorInference ? &priorInference->at("section_dependency_graph") : nullptr, graphStable,
						retainedGraphVariants(functionReuse.get(), previous ? &*previous : nullptr), &products,
						priorMatchedDependencies(priorConstraints, priorInference)
					);
					retainInferenceInputPaths(
						result.at("all_function_projection").at("constraint_probe_schedule"),
						result.at("section_dependency_graph"), retainedActivePaths
					);
					result["inactive_projection"] = captureInactiveProjection(
						[&]() {
						return result.at("all_function_projection").at("declarations");
					}, compiled, recording->observations, nullptr, &generatedFunctionPaths, &sections, priorInactiveSources,
						&statistics.sourceProjectionWork, nullptr, &retainedActivePaths
					);
					recordSemanticSources(result, *recording, compiled);
					statistics.snapshotMilliseconds = elapsedMilliseconds(snapshotStart);
					bool emitted;
					if (previous && previous->at("generated_ir") == result.at("generated_ir")) {
						if (previous->at("libraries") == libraries && compilerOutputUnchanged(compiled, *previous)) {
							statistics.objectKeys = previous->at("object_keys").get<std::vector<std::string>>();
							emitted = true;
						} else
							emitted = restoreCompilerOutput(
								compiled, directory, retainedPayloads, programEntry, compilerIdentity, options, libraries,
								statistics, *previous, true
							);
					} else
						emitted = buildCompilerOutput(
							compiled, directory, retainedPayloads, compilerIdentity, options, libraries, statistics,
							result.at("generated_ir").get_ref<const std::string &>(), previous ? &*previous : nullptr,
							functionReuse.get()
						);
					if (!emitted)
						return false;
					recordCompilerOutput(result, statistics, previous ? &*previous : nullptr);
					result["compiler_output"] = compilerOutputIdentity(compiled);
					auto writeStart = Clock::now();
					writeProgramEntry(
						programEntry, std::move(result), previous ? &*previous : nullptr,
						showStatistics ? &statistics.payloadWrite : nullptr,
						showStatistics ? &statistics.graphEncoding : nullptr
					);
					statistics.cacheWriteMilliseconds = elapsedMilliseconds(writeStart);
					return true;
				});
				statistics.codegenMilliseconds = elapsedMilliseconds(stageStart);
				if (functionReuse)
					recordIRReuseStatistics(statistics, *functionReuse, *previous, sectionPaths);
				context.recordGeneratedFunction = {};
				context.reuseGeneratedFunction = {};
				context.importReusedFunctions = {};
			} else if (context.compilationStage >= ParseContext::CompilationStage::ImportedFiles &&
					   !context.diagnostics.empty()) {
				auto failureWriteStart = Clock::now();
				Json savedBindings = bindings.snapshot();
				Json result{
					{"binding_units", std::move(savedBindings)},
					{"matcher_key", saveMatcher(IncrementalMatcherCache::SnapshotScope::Partial)}
				};
				recordFailureDiagnostics(result, *recording, context);
				result["validation_units"] = validation.snapshot();
				if (constraintState.is_null() && previousFailure)
					constraintState = previousFailure->at("constraint_state");
				result["constraint_state"] =
					constraintState.is_null() ? Json(nullptr) : constraintStateManifest(directory, std::move(constraintState));
				Json state = nullptr;
				if (context.hasCompleted(ParseContext::CompilationStage::InferredConstraints)) {
					auto snapshotStart = Clock::now();
					state = inferenceStateManifest(
						directory, captureFailedInferenceState(
									   context, *recording, resolvedFunctionProjection, sectionPaths, inferenceReads,
									   inferenceReuse.get(), summaryStore, statistics, inferenceInputFingerprints,
									   priorInference, graphStable, previous ? &*previous : nullptr, products,
									   priorMatchedDependencies(priorConstraints, priorInference)
								   )
					);
					statistics.snapshotMilliseconds += elapsedMilliseconds(snapshotStart);
				} else if (priorInference)
					state = inferenceStateManifest(directory, *priorInference);
				result["inference_state"] = std::move(state);
				writeEntry(failedEntry, result.dump());
				statistics.cacheWriteMilliseconds += elapsedMilliseconds(failureWriteStart);
			} else if (!context.diagnostics.empty() && !recording->observations.empty()) {
				// Source observations begin after valid configuration. Keep
				// previous semantic products through this early failure.
				auto failureWriteStart = Clock::now();
				Json result = previousFailure ? std::move(*previousFailure)
											  : Json{
													{"binding_units", Json::object()},
													{"validation_units", Json::object()},
													{"matcher_key", ""},
													{"constraint_state", nullptr},
													{"inference_state", nullptr}
												};
				if (Json &constraints = result.at("constraint_state"); !constraints.is_null())
					for (const char *field : constraintStateFields)
						constraints.erase(field);
				recordFailureDiagnostics(result, *recording, context);
				writeEntry(failedEntry, result.dump());
				statistics.cacheWriteMilliseconds += elapsedMilliseconds(failureWriteStart);
			}
			auto parserSaveStart = Clock::now();
			parserIndex.publish(
				parserCache, compiled ? IncrementalParsedExpressionCache::SnapshotScope::Complete
									  : IncrementalParsedExpressionCache::SnapshotScope::Partial
			);
			statistics.parserSnapshotMilliseconds += elapsedMilliseconds(parserSaveStart);
			statistics.bodySyntaxUnitsParsed = parserCache.bodyAssemblyCount();
			statistics.bodySyntaxUnitsRestored = parserCache.bodyRestorationCount();
			statistics.bodySyntaxUnitsSkipped = parserCache.bodySkippedCount();
			statistics.sourcePreparation = sourcePreparation.work;
			statistics.sourceTransforms = sourceTransforms.work;
			statistics.sectionAnalysis = sourceTransforms.sectionAnalysis;
		}
		auto finalizeStart = Clock::now();
		if (success)
			storage.remove(failedEntry);
		statistics.cacheTrimWork = storage.trim();
		statistics.cacheFinalizeMilliseconds = elapsedMilliseconds(finalizeStart);
		statistics.fileObservationRequests = recording->observationRequests();
		statistics.fileObservationsComputed = recording->observationsComputed();
		statistics.fileObservationsReused = recording->observationsReused();
		statistics.inferenceStorageOriginsIndexed =
			context.storageScopeOrigins->instantiations.rowsIndexed() + context.storageScopeOrigins->invocations.rowsIndexed();
		statistics.inferenceStorageIndicesBuilt = statistics.inferenceStorageOriginsIndexed ? 1 : 0;
		statistics.totalMilliseconds = elapsedMilliseconds(compileStart);
		if (showStatistics)
			emitIncrementalStatistics(context, statistics);
		return success;
	} catch (const std::exception &error) {
		std::cerr << "Incremental compilation failed: " << error.what() << '\n';
		return false;
	}
}
