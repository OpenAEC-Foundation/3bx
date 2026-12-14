#include "codegen/codegen.h"
#include "compiler/compiler.h"
#include "compiler/incrementalCompilation.h"
#include "compiler/runProgram.h"
#include "dap/dapServer.h"
#include "lsp/completion.h"
#include "lsp/dynlexServer.h"
#include "lsp/fileSystem.h"
#include "lsp/stdioTransport.h"
#include "parseContext.h"
#include "syntaxConfig.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/ManagedStatic.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/Program.h"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifndef DYNLEX_VERSION
#define DYNLEX_VERSION "dev"
#endif

namespace {

constexpr std::string_view commandWrapperPath = "<command-wrapper>";
constexpr std::string_view commandSourcePath = "<command-line>";

void printUsage(std::ostream &output) {
	output << "Usage:\n"
		   << "  dynlex <file.dl> [compiler options]\n"
		   << "  dynlex <source...> [-- program-arguments...]\n"
		   << "  dynlex -- <source...>\n\n"
		   << "Compiler options:\n"
		   << "  --emit-llvm | --emit-object | --emit-wasm | --emit-spirv  --no-main\n"
		   << "  --check=needed|project|all  (default: needed)\n"
		   << "  --emit-completions line:column  --dump-purity  --dump-dependencies\n"
		   << "  --shader-stage=vertex|fragment|compute  -O0|-O1|-O2|-O3|-Os|-Oz|-Ofast (default: -O2)\n"
		   << "  -ffast-math|-fno-fast-math  -ffp-contract=fast|off\n"
		   << "  -march=native|<cpu>  -mcpu=<cpu>  -mtune=<cpu>  -mattr=<features>\n"
		   << "  -fvectorize|-fno-vectorize  -fslp-vectorize|-fno-slp-vectorize\n"
		   << "  -funroll-loops|-fno-unroll-loops\n"
		   << "  -o <output>  -g|--debug  --trace-execution\n"
		   << "  --no-incremental  --cache-dir <directory>  --incremental-stats\n"
		   << "  --lsp [--port PORT]  --stdio  --dap  --lsp-trace[=PATH]\n"
		   << "  --version  --help\n\n"
		   << "Native executable file builds use the system user cache automatically.\n";
}

std::optional<std::string> defaultCacheDirectory() {
	llvm::SmallString<256> directory;
	bool useHomeCache = false;
#if !defined(_WIN32) && !defined(__APPLE__)
	// XDG specifies that empty and relative hints are ignored. LLVM returns
	// those hints verbatim, so select the standard home-based path explicitly.
	const auto requested = llvm::sys::Process::GetEnv("XDG_CACHE_HOME");
	useHomeCache = requested && !llvm::sys::path::is_absolute(*requested);
#endif
	bool found = useHomeCache ? llvm::sys::path::home_directory(directory) : llvm::sys::path::cache_directory(directory);
	if (!found || !llvm::sys::path::is_absolute(directory))
		return std::nullopt;
	if (useHomeCache)
		llvm::sys::path::append(directory, ".cache");
	llvm::sys::path::append(directory, "dynlex", "compiler");
	return directory.str().str();
}

bool hasErrors(const ParseContext &context) {
	return std::any_of(context.diagnostics.begin(), context.diagnostics.end(), [](const Diagnostic &diagnostic) {
		return diagnostic.level == Diagnostic::Level::Error;
	});
}

void printDependencies(const ParseContext &context, bool complete) {
	std::set<std::string> sources, configurations;
	auto collect = [&](auto &self, const ParseContext &program) -> void {
		for (const auto &[path, source] : program.importedFiles)
			sources.insert(path);
		for (const auto &path : {program.builtinSyntaxConfigPath, program.projectSyntaxConfigPath})
			if (!path.empty())
				configurations.insert(std::filesystem::weakly_canonical(path).string());
		for (const auto &[_, child] : program.runPrograms)
			self(self, *child);
	};
	collect(collect, context);
	std::cout << nlohmann::json({{"complete", complete}, {"sources", sources}, {"configurations", configurations}}).dump(2)
			  << '\n';
}

bool isFileArgument(const std::string &argument) {
	std::error_code error;
	if (std::filesystem::exists(argument, error))
		return true;
	if (!argument.ends_with(".dl") || argument.find_first_of("\n\r") != std::string::npos)
		return false;
	if (argument.find_first_of(" \t") == std::string::npos)
		return true;

	ParseContext syntaxContext;
	syntaxContext.fileSystem = std::make_unique<lsp::LocalFileSystem>();
	if (!initializeSyntaxConfigs(syntaxContext, std::string(commandSourcePath)))
		return false; // Source compilation reports the configuration error.
	const SyntaxConfig &syntax = syntaxContext.projectSyntax;
	return !findRunDirective(argument, syntax) && !extractDirectiveArgument(argument, syntax.importKeyword);
}

std::string joinSourceArguments(std::span<const std::string> arguments) {
	std::string source;
	for (const std::string &word : arguments) {
		if (!source.empty())
			source += ' ';
		source += word;
	}
	return source;
}

int executeProgram(const std::string &programPath, std::span<const std::string> programArguments) {
	std::vector<llvm::StringRef> arguments = {programPath};
	arguments.insert(arguments.end(), programArguments.begin(), programArguments.end());
	std::string executionError;
	bool executionFailed = false;
	int exitCode = llvm::sys::ExecuteAndWait(programPath, arguments, std::nullopt, {}, 0, 0, &executionError, &executionFailed);
	if (executionFailed || exitCode < 0) {
		std::cerr << "Failed to execute compiled command";
		if (!executionError.empty())
			std::cerr << ": " << executionError;
		std::cerr << std::endl;
		return 1;
	}
	return exitCode;
}

int compileAndExecuteCommand(std::string source, std::span<const std::string> arguments, ParseContext &context) {
	auto fileSystem = std::make_unique<lsp::MemoryFileSystem>(std::make_unique<lsp::LocalFileSystem>());
	fileSystem->setFile(std::string(commandSourcePath), std::move(source));
	context.fileSystem = std::move(fileSystem);
	if (!initializeSyntaxConfigs(context, std::string(commandSourcePath))) {
		context.printDiagnostics();
		return 1;
	}
	static_cast<lsp::MemoryFileSystem *>(context.fileSystem.get())
		->setFile(
			std::string(commandWrapperPath), context.projectSyntax.importKeyword + " lib/commands.dl\n" +
												 context.projectSyntax.importKeyword + " " + std::string(commandSourcePath) +
												 "\n"
		);

	llvm::SmallString<128> temporaryDirectory;
	if (std::error_code error = llvm::sys::fs::createUniqueDirectory("dynlex-command", temporaryDirectory)) {
		std::cerr << "Failed to create temporary command directory: " << error.message() << std::endl;
		return 1;
	}

	std::filesystem::path outputPath = std::filesystem::path(temporaryDirectory.str().str()) / "command";
#ifdef _WIN32
	outputPath += ".exe";
#endif
	context.options.inputPath = std::string(commandSourcePath);
	context.options.outputPath = outputPath.string();

	int result = 1;
	bool compileSucceeded = compile(std::string(commandWrapperPath), context);
	bool codegenSucceeded = compileSucceeded && generateCode(context);
	context.printDiagnostics();
	if (codegenSucceeded && !hasErrors(context))
		result = executeProgram(outputPath.string(), arguments);

	std::error_code cleanupError;
	std::filesystem::remove_all(std::filesystem::path(temporaryDirectory.str().str()), cleanupError);
	if (cleanupError) {
		std::cerr << "Failed to remove temporary command directory: " << cleanupError.message() << std::endl;
		return 1;
	}
	return result;
}

} // namespace

static bool parseOneBasedLineColumn(std::string_view text, int &outLine, int &outColumn) {
	size_t colon = text.find(':');
	if (colon == std::string_view::npos)
		return false;

	std::string lineText(text.substr(0, colon));
	std::string columnText(text.substr(colon + 1));
	if (lineText.empty() || columnText.empty())
		return false;

	try {
		outLine = std::stoi(lineText);
		outColumn = std::stoi(columnText);
	} catch (const std::exception &) {
		return false;
	}

	return outLine > 0 && outColumn > 0;
}

// possible invocation: dynlex main.dl
// will compile DynLex to an executable named main
// to execute that executable: ./main
// the compiler will always receive one source file, since that file imports all other files
// non-file positional arguments are joined as source, compiled, and executed
// --lsp flag starts the language server on TCP port 5007 by default
// --stdio flag starts the language server on stdin/stdout (for MCP integration)
// --emit-llvm outputs .ll, --emit-wasm outputs a wasm artifact, otherwise native executable
// --version prints DynLex version and exits
int main(int argumentCount, char *argumentValues[]) {
	llvm::llvm_shutdown_obj llvmShutdown;
	std::vector<std::string> args(argumentValues + 1, argumentValues + argumentCount);

	ParseContext context{};
	bool runLSP = false;
	bool runDAP = false;
	bool useStdio = false;
	bool waitDebugger = false;
	bool emitCompletions = false;
	bool dumpPurity = false;
	bool dumpDependencies = false;
	std::optional<BodyCheckMode> bodyCheckMode;
	bool incrementalStatistics = false;
	bool disableIncremental = false;
	std::string incrementalDirectory;
	bool enableLspTrace = false;
	bool showHelp = false;
	bool explicitShaderStage = false;
	int completionLine = 0;
	int completionColumn = 0;
	int lspPort = 5007;
	std::string inputFile;
	std::string lspTracePath;
	std::optional<size_t> commandSourceStart;

	// Parse arguments
	for (size_t argumentIndex = 0; argumentIndex < args.size(); ++argumentIndex) {
		const std::string &arg = args[argumentIndex];
		if (arg == "--") {
			if (!inputFile.empty()) {
				std::cerr << "Cannot combine file input with command-line source" << std::endl;
				return 1;
			}
			commandSourceStart = argumentIndex + 1;
			break;
		} else if (arg == "--help" || arg == "-h") {
			showHelp = true;
		} else if (arg == "--cache-dir") {
			if (++argumentIndex >= args.size() || args[argumentIndex].empty() || args[argumentIndex].starts_with("-")) {
				std::cerr << "Missing cache directory for --cache-dir" << std::endl;
				return 1;
			}
			incrementalDirectory = args[argumentIndex];
		} else if (arg.starts_with("--check=")) {
			bodyCheckMode = parseBodyCheckMode(std::string_view(arg).substr(std::string_view("--check=").size()));
			if (!bodyCheckMode) {
				std::cerr << "Invalid --check value. Expected needed, project, or all." << std::endl;
				return 1;
			}
		} else if (arg == "--no-incremental") {
			disableIncremental = true;
		} else if (arg == "--incremental-stats") {
			incrementalStatistics = true;
		} else if (arg == "--wait-debugger") {
			waitDebugger = true;
		} else if (arg == "--dap") {
			runDAP = true;
		} else if (arg == "--lsp") {
			runLSP = true;
		} else if (arg == "--lsp-trace") {
			enableLspTrace = true;
		} else if (arg.starts_with("--lsp-trace=")) {
			enableLspTrace = true;
			lspTracePath = arg.substr(std::string("--lsp-trace=").size());
		} else if (arg == "--version") {
			std::cout << DYNLEX_VERSION << std::endl;
			return 0;
		} else if (arg == "--port") {
			if (argumentIndex + 1 >= args.size()) {
				std::cerr << "Missing value for --port" << std::endl;
				return 1;
			}
			try {
				lspPort = std::stoi(args[++argumentIndex]);
			} catch (const std::exception &) {
				std::cerr << "Invalid --port value: " << args[argumentIndex] << std::endl;
				return 1;
			}
			if (lspPort <= 0 || lspPort > 65535) {
				std::cerr << "Port out of range: " << lspPort << std::endl;
				return 1;
			}
		} else if (arg == "--stdio") {
			useStdio = true;
		} else if (arg.starts_with("--emit-completions")) {
			std::string value;
			if (arg.size() > std::string("--emit-completions").size() && arg[std::string("--emit-completions").size()] == '=') {
				value = arg.substr(std::string("--emit-completions=").size());
			} else if (argumentIndex + 1 < args.size()) {
				value = args[++argumentIndex];
			}

			if (!parseOneBasedLineColumn(value, completionLine, completionColumn)) {
				std::cerr << "Invalid --emit-completions value. Expected line:column with 1-based indices." << std::endl;
				return 1;
			}
			emitCompletions = true;
		} else if (arg == "--dump-purity") {
			dumpPurity = true;
		} else if (arg == "--dump-dependencies") {
			dumpDependencies = true;
		} else if (arg == "--emit-llvm") {
			context.options.emitLLVM = true;
		} else if (arg == "--emit-object") {
			context.options.emitObject = true;
		} else if (arg == "--emit-wasm") {
			context.options.emitWASM = true;
		} else if (arg == "--emit-spirv") {
			context.options.emitSPIRV = true;
		} else if (arg == "--no-main") {
			context.options.noMain = true;
		} else if (arg == "--shader-stage=vertex") {
			explicitShaderStage = true;
			context.options.shaderStage = ParseContext::ShaderStage::Vertex;
		} else if (arg == "--shader-stage=fragment") {
			explicitShaderStage = true;
			context.options.shaderStage = ParseContext::ShaderStage::Fragment;
		} else if (arg == "--shader-stage=compute") {
			explicitShaderStage = true;
			context.options.shaderStage = ParseContext::ShaderStage::Compute;
		} else if (arg == "-g" || arg == "--debug") {
			context.options.emitDebugInfo = true;
		} else if (arg == "--trace-execution") {
			context.options.traceExecution = true;
		} else if (arg == "-O0") {
			context.options.optimizationLevel = 0;
			context.options.optimizationSize = ParseContext::OptimizationSize::None;
		} else if (arg == "-O1") {
			context.options.optimizationLevel = 1;
			context.options.optimizationSize = ParseContext::OptimizationSize::None;
		} else if (arg == "-O2") {
			context.options.optimizationLevel = 2;
			context.options.optimizationSize = ParseContext::OptimizationSize::None;
		} else if (arg == "-O3") {
			context.options.optimizationLevel = 3;
			context.options.optimizationSize = ParseContext::OptimizationSize::None;
		} else if (arg == "-Os") {
			context.options.optimizationLevel = 2;
			context.options.optimizationSize = ParseContext::OptimizationSize::Size;
		} else if (arg == "-Oz") {
			context.options.optimizationLevel = 2;
			context.options.optimizationSize = ParseContext::OptimizationSize::Smallest;
		} else if (arg == "-Ofast") {
			context.options.optimizationLevel = 3;
			context.options.optimizationSize = ParseContext::OptimizationSize::None;
			context.options.fastMath = true;
			context.options.floatingPointContract = ParseContext::FloatingPointContract::Fast;
		} else if (arg == "-ffast-math") {
			context.options.fastMath = true;
			context.options.floatingPointContract = ParseContext::FloatingPointContract::Fast;
		} else if (arg == "-fno-fast-math") {
			context.options.fastMath = false;
			context.options.floatingPointContract =
				context.options.explicitFloatingPointContract.value_or(ParseContext::FloatingPointContract::Off);
		} else if (arg == "-ffp-contract=fast") {
			context.options.floatingPointContract = ParseContext::FloatingPointContract::Fast;
			context.options.explicitFloatingPointContract = ParseContext::FloatingPointContract::Fast;
		} else if (arg == "-ffp-contract=off") {
			context.options.floatingPointContract = ParseContext::FloatingPointContract::Off;
			context.options.explicitFloatingPointContract = ParseContext::FloatingPointContract::Off;
		} else if (arg.starts_with("-ffp-contract=")) {
			std::cerr << "Invalid -ffp-contract value; expected fast or off" << std::endl;
			return 1;
		} else if (arg == "-fvectorize") {
			context.options.loopVectorization = true;
		} else if (arg == "-fno-vectorize") {
			context.options.loopVectorization = false;
		} else if (arg == "-fslp-vectorize") {
			context.options.slpVectorization = true;
		} else if (arg == "-fno-slp-vectorize") {
			context.options.slpVectorization = false;
		} else if (arg == "-funroll-loops") {
			context.options.loopUnrolling = true;
		} else if (arg == "-fno-unroll-loops") {
			context.options.loopUnrolling = false;
		} else if (arg.starts_with("-march=")) {
			context.options.targetCPU = arg.substr(std::string("-march=").size());
			if (context.options.targetCPU.empty()) {
				std::cerr << "Missing value for -march" << std::endl;
				return 1;
			}
			context.options.hasExplicitTargetConfiguration = true;
		} else if (arg.starts_with("-mcpu=")) {
			context.options.targetCPU = arg.substr(std::string("-mcpu=").size());
			if (context.options.targetCPU.empty()) {
				std::cerr << "Missing value for -mcpu" << std::endl;
				return 1;
			}
			context.options.hasExplicitTargetConfiguration = true;
		} else if (arg.starts_with("-mtune=")) {
			context.options.targetTuneCPU = arg.substr(std::string("-mtune=").size());
			if (context.options.targetTuneCPU.empty()) {
				std::cerr << "Missing value for -mtune" << std::endl;
				return 1;
			}
			context.options.hasExplicitTargetConfiguration = true;
		} else if (arg.starts_with("-mattr=")) {
			std::string features = arg.substr(std::string("-mattr=").size());
			if (features.empty()) {
				std::cerr << "Missing value for -mattr" << std::endl;
				return 1;
			}
			for (size_t start = 0; start <= features.size();) {
				size_t end = features.find(',', start);
				std::string_view feature =
					std::string_view(features).substr(start, end == std::string::npos ? std::string::npos : end - start);
				if (feature.size() < 2 || (feature.front() != '+' && feature.front() != '-')) {
					std::cerr << "Invalid -mattr value; expected comma-separated +feature or -feature entries" << std::endl;
					return 1;
				}
				if (end == std::string::npos)
					break;
				start = end + 1;
			}
			if (!context.options.targetFeatures.empty())
				context.options.targetFeatures += ',';
			context.options.targetFeatures += features;
			context.options.hasExplicitTargetConfiguration = true;
		} else if (arg.starts_with("-o")) {
			if (arg.size() > 2) {
				context.options.outputPath = arg.substr(2);
			} else {
				if (argumentIndex + 1 >= args.size()) {
					std::cerr << "Missing value for -o" << std::endl;
					return 1;
				}
				context.options.outputPath = args[++argumentIndex];
			}
		} else if (arg.starts_with("-")) {
			std::cerr << "Unknown option: " << arg << std::endl;
			return 1;
		} else if (!inputFile.empty()) {
			std::cerr << "Only one input file can be compiled" << std::endl;
			return 1;
		} else if (isFileArgument(arg)) {
			inputFile = arg;
		} else {
			commandSourceStart = argumentIndex;
			break;
		}
	}

	if (showHelp) {
		printUsage(std::cout);
		return 0;
	}

	int explicitOutputModes = 0;
	explicitOutputModes += context.options.emitLLVM ? 1 : 0;
	explicitOutputModes += context.options.emitObject ? 1 : 0;
	explicitOutputModes += context.options.emitWASM ? 1 : 0;
	explicitOutputModes += context.options.emitSPIRV ? 1 : 0;
	if (explicitOutputModes > 1) {
		std::cerr << "Choose at most one explicit output mode: --emit-llvm, --emit-object, --emit-wasm, or --emit-spirv"
				  << std::endl;
		return 1;
	}
	if (dumpDependencies &&
		(inputFile.empty() || explicitOutputModes != 0 || context.options.noMain || emitCompletions || dumpPurity ||
		 explicitShaderStage || !context.options.outputPath.empty() || !incrementalDirectory.empty() || incrementalStatistics ||
		 runLSP || runDAP || useStdio || enableLspTrace || commandSourceStart || bodyCheckMode)) {
		std::cerr << "--dump-dependencies requires a .dl file and cannot be combined with output or server modes" << std::endl;
		return 1;
	}
	if (context.options.noMain && !context.options.emitLLVM && !context.options.emitObject) {
		std::cerr << "--no-main requires --emit-llvm or --emit-object" << std::endl;
		return 1;
	}
	if ((context.options.emitWASM || context.options.emitSPIRV) && context.options.hasExplicitTargetConfiguration) {
		std::cerr << "CPU target options require native or LLVM output" << std::endl;
		return 1;
	}
	if (commandSourceStart) {
		if (*commandSourceStart >= args.size()) {
			std::cerr << "No command-line source was provided after --" << std::endl;
			return 1;
		}
		if (runLSP || runDAP || useStdio || enableLspTrace) {
			std::cerr << "Cannot combine a language or debug server with command-line source" << std::endl;
			return 1;
		}
		if (explicitOutputModes != 0 || context.options.noMain || emitCompletions || dumpPurity || explicitShaderStage ||
			!context.options.outputPath.empty()) {
			std::cerr << "Command-line source supports native execution options only; use a .dl file when emitting output"
					  << std::endl;
			return 1;
		}
	}

	if (bodyCheckMode && (runLSP || runDAP || useStdio || (inputFile.empty() && !commandSourceStart))) {
		std::cerr << "--check requires source to compile" << std::endl;
		return 1;
	}
	if ((emitCompletions || dumpPurity) && bodyCheckMode && *bodyCheckMode != BodyCheckMode::All) {
		std::cerr << "Completion and purity inspection require --check=all" << std::endl;
		return 1;
	}
	context.options.bodyCheckMode =
		bodyCheckMode.value_or(emitCompletions || dumpPurity ? BodyCheckMode::All : BodyCheckMode::Needed);

	if (disableIncremental && (!incrementalDirectory.empty() || incrementalStatistics)) {
		std::cerr << "--no-incremental cannot be combined with --cache-dir or --incremental-stats" << std::endl;
		return 1;
	}
	const bool incrementalFileBuild = !inputFile.empty() && !runLSP && !runDAP && !useStdio && !commandSourceStart &&
									  !context.options.emitSPIRV && !emitCompletions && !dumpPurity && !dumpDependencies;
	if ((!incrementalDirectory.empty() || incrementalStatistics) && !incrementalFileBuild) {
		std::cerr << "Cache options require a .dl file and native, LLVM or WebAssembly output" << std::endl;
		return 1;
	}

	if (waitDebugger) {
		std::cerr << "Waiting for debugger to attach (PID: " << llvm::sys::Process::getProcessId() << ")..." << std::endl;
		std::this_thread::sleep_for(std::chrono::seconds(10));
		std::cerr << "Continuing..." << std::endl;
	}

	std::unique_ptr<lsp::StdioTransport> stdioTransport;
	if (runDAP || useStdio) {
		try {
			stdioTransport = std::make_unique<lsp::StdioTransport>();
		} catch (const std::system_error &error) {
			std::cerr << "Failed to configure stdio transport: " << error.what() << std::endl;
			return 1;
		}
	}

	if (runDAP) {
		dap::DapServer server(std::move(stdioTransport), argumentValues[0]);
		server.run();
		return 0;
	}

	if (runLSP || useStdio) {
		if (useStdio) {
			lsp::DynLexServer server(std::move(stdioTransport));
			if (enableLspTrace && !server.enableTrace(lspTracePath)) {
				std::cerr << "Failed to open LSP trace output: " << lspTracePath << std::endl;
				return 1;
			}
			return server.run() ? 0 : 1;
		} else {
			lsp::DynLexServer server(lspPort);
			if (enableLspTrace && !server.enableTrace(lspTracePath)) {
				std::cerr << "Failed to open LSP trace output: " << lspTracePath << std::endl;
				return 1;
			}
			return server.run() ? 0 : 1;
		}
	}

	if (commandSourceStart) {
		std::span<const std::string> words = std::span(args).subspan(*commandSourceStart);
		auto separator = std::ranges::find(words, "--");
		auto sourceLength = static_cast<size_t>(separator - words.begin());
		return compileAndExecuteCommand(
			joinSourceArguments(words.first(sourceLength)),
			separator == words.end() ? std::span<const std::string>{} : words.subspan(sourceLength + 1), context
		);
	}

	if (!inputFile.empty()) {
		context.options.inputPath = inputFile;
		if (incrementalFileBuild && !disableIncremental) {
			if (incrementalDirectory.empty()) {
				auto directory = defaultCacheDirectory();
				if (!directory) {
					std::cerr << "Cannot determine the user cache directory; use --cache-dir <directory> or --no-incremental"
							  << std::endl;
					return 1;
				}
				incrementalDirectory = std::move(*directory);
			}
			bool succeeded = compileIncrementally(context, incrementalDirectory, argumentValues[0], incrementalStatistics);
			context.printDiagnostics();
			return succeeded && !hasErrors(context) ? 0 : 1;
		}
		context.fileSystem = std::make_unique<lsp::LocalFileSystem>();
		if (dumpDependencies) {
			bool loaded = loadSourceFiles(inputFile, context, SourceLoadPurpose::Dependencies);
			context.printDiagnostics();
			bool complete = loaded && !hasErrors(context);
			printDependencies(context, complete);
			return complete ? 0 : 1;
		}
		bool compileSucceeded = compile(inputFile, context);
		if (emitCompletions) {
			std::cout << lsp::renderCompletionDebugReport(
				context, std::filesystem::absolute(inputFile).string(), completionLine - 1, completionColumn - 1
			);
		} else if (compileSucceeded) {
			if (dumpPurity)
				std::cout << renderPurityReport(context);
			generateCode(context);
		}
		context.printDiagnostics();
		if (hasErrors(context))
			return 1;
	} else {
		printUsage(std::cerr);
	}

	return 0;
}
