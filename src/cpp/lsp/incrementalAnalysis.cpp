#include "compiler.h"
#include "compilerUtils.h"
#include "lspAnalysis.h"
#include "lspFileSystem.h"
#include "recordingFileSystem.h"
#include "sourceIdentity.h"
#include "sourceSyntax.h"

namespace lsp {
namespace {
std::shared_ptr<ParseContext>
createContext(const ParseContext::Options &options, std::unordered_map<std::string, std::unique_ptr<TextDocument>> &documents) {
	auto context = std::make_shared<ParseContext>();
	context->options = options;
	context->fileSystem = std::make_unique<RecordingFileSystem>(std::make_unique<LspFileSystem>(documents));
	return context;
}

void refreshDiagnostics(ParseContext &context) {
	for (auto &diagnostic : context.diagnostics) {
		if (diagnostic.configuredMessage)
			diagnostic.message = renderConfiguredDiagnosticMessage(context, *diagnostic.configuredMessage);
		for (auto &note : diagnostic.relatedInfo)
			if (note.configuredMessage)
				note.message = renderConfiguredDiagnosticMessage(context, *note.configuredMessage);
		for (auto &fix : diagnostic.quickFixes)
			if (fix.configuredTitle)
				fix.title = renderConfiguredDiagnosticMessage(context, *fix.configuredTitle);
	}
}

bool sameProgramSources(ParseContext &prior, RecordingFileSystem &files, const Json &previous) {
	for (const auto &[path, observation] : previous.items()) {
		const Json &current = files.observe(path);
		if (current == observation)
			continue;
		if (prior.runInputPaths.contains(path) || !prior.hasCompleted(ParseContext::CompilationStage::InferredTypes) ||
			current.is_null() || observation.is_null() || current.at("canonical") != observation.at("canonical") ||
			current.at("internal") != observation.at("internal"))
			return false;
		const SourceFile *oldFile = prior.importedFiles.at(observation.at("canonical").get<std::string>());
		const SourceFile *newFile = files.cachedFile(path);
		requireCompilerInvariant(oldFile && newFile, "recorded editor source has no snapshot");
		if (oldFile->lineCount() != newFile->lineCount())
			return false;
		const std::string &prefix = syntaxConfigForSourceFile(prior, oldFile).commentPrefix;
		for (int line = 0; line < oldFile->lineCount(); line++) {
			auto oldText = oldFile->getLine(line), newText = newFile->getLine(line);
			if (invalidSourceCharacterOffset(newText, prefix) ||
				sourceCodeWithoutComment(oldText, prefix) != sourceCodeWithoutComment(newText, prefix))
				return false;
		}
	}
	return true;
}
} // namespace

LspAnalysisResult analyzeLspDocument(
	const std::string &uri, const ParseContext::Options &options,
	std::unordered_map<std::string, std::unique_ptr<TextDocument>> &documents, const LspAnalysisResult *previous
) {
	if (previous && previous->profileCurrent &&
		previous->context->hasCompleted(ParseContext::CompilationStage::ImportedFiles)) {
		auto configuration = createContext(options, documents);
		auto &files = static_cast<RecordingFileSystem &>(*configuration->fileSystem);
		ParseContext &prior = *previous->context;
		if (initializeSyntaxConfigs(*configuration, uri) &&
			prior.builtinSyntax.nonMessageIdentity == configuration->builtinSyntax.nonMessageIdentity &&
			prior.projectSyntax.nonMessageIdentity == configuration->projectSyntax.nonMessageIdentity &&
			sameProgramSources(prior, files, previous->sources)) {
			prior.builtinSyntax.messages = std::move(configuration->builtinSyntax.messages);
			prior.projectSyntax.messages = std::move(configuration->projectSyntax.messages);
			prior.builtinSyntaxConfigPath = std::move(configuration->builtinSyntaxConfigPath);
			prior.projectSyntaxConfigPath = std::move(configuration->projectSyntaxConfigPath);
			refreshDiagnostics(prior);
			LspAnalysisResult result{
				previous->context, std::move(files.observations), std::move(files.configurationObservations), true, true
			};
			result.frontend.matcherProducts = previous->frontend.matcherProducts;
			result.frontend.matcherBytes = previous->frontend.matcherBytes;
			result.frontend.syntax.products = previous->frontend.syntax.products;
			result.frontend.syntax.bytes = previous->frontend.syntax.bytes;
			return result;
		}
	}
	auto context = createContext(options, documents);
	LspAnalysisResult result;
	result.context = context;
	result.frontend =
		compileIncrementalFrontend(uri, *result.context, previous && previous->profileCurrent ? &previous->frontend : nullptr);
	auto &files = static_cast<RecordingFileSystem &>(*context->fileSystem);
	result.sources = std::move(files.observations);
	result.configurations = std::move(files.configurationObservations);
	return result;
}

void addAnalysisTrackingForMain(ImportGraph &graph, const std::string &mainUri, const LspAnalysisResult &result) {
	graph[canonicalSourceKey(mainUri)].insert(mainUri);
	for (const Json *observations : {&result.sources, &result.configurations})
		for (const auto &[path, _] : observations->items())
			graph[canonicalSourceKey(path)].insert(mainUri);
}
} // namespace lsp
