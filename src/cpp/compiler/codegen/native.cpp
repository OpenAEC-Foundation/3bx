#include "native.h"
#include "compilerInstallation.h"
#include "fileOutput.h"
#include "nativeLibraries.h"
#include "nativeTarget.h"
#include "targetOptions.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/Module.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/FileUtilities.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Target/TargetOptions.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/SubtargetFeature.h"
#include "llvm/TargetParser/Triple.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

struct ProgramExecutionResult {
	int exitCode = 0;
	bool executionFailed = false;
	std::string executeError;
	std::string output;
};

struct NativeTargetConfiguration {
	std::string cpu;
	std::string tuneCPU;
	std::string features;
};

bool isKnownTargetFeature(const llvm::MCSubtargetInfo &subtargetInfo, llvm::StringRef feature) {
	llvm::StringRef featureName = llvm::SubtargetFeatures::StripFlag(feature);
	return std::any_of(
		subtargetInfo.getAllProcessorFeatures().begin(), subtargetInfo.getAllProcessorFeatures().end(),
		[featureName](const llvm::SubtargetFeatureKV &candidate) {
		return featureName == candidate.Key;
	}
	);
}

bool resolveNativeTargetConfiguration(
	ParseContext &context, const llvm::Target &target, const llvm::Triple &targetTriple,
	NativeTargetConfiguration &configuration, std::string &errorMessage
) {
	std::unique_ptr<llvm::MCSubtargetInfo> subtargetInfo(target.createMCSubtargetInfo(targetTriple, "", ""));
	if (!subtargetInfo) {
		errorMessage = "target does not provide processor information for '" + targetTriple.str() + "'";
		return false;
	}

	std::string hostCPU;
	auto resolveCPU = [&](const std::string &requestedCPU, std::string &resolvedCPU) {
		if (requestedCPU != "native") {
			resolvedCPU = requestedCPU;
			return true;
		}
		if (hostCPU.empty())
			hostCPU = llvm::sys::getHostCPUName().str();
		if (hostCPU.empty()) {
			errorMessage = "host CPU detection returned no processor name";
			return false;
		}
		resolvedCPU = hostCPU;
		return true;
	};

	if (!resolveCPU(context.options.targetCPU, configuration.cpu) ||
		!resolveCPU(context.options.targetTuneCPU, configuration.tuneCPU)) {
		return false;
	}
	if (!subtargetInfo->isCPUStringValid(configuration.cpu)) {
		errorMessage = "unknown target CPU '" + configuration.cpu + "' for '" + targetTriple.str() + "'";
		return false;
	}
	if (!configuration.tuneCPU.empty() && !subtargetInfo->isCPUStringValid(configuration.tuneCPU)) {
		errorMessage = "unknown tuning CPU '" + configuration.tuneCPU + "' for '" + targetTriple.str() + "'";
		return false;
	}

	llvm::SubtargetFeatures features;
	if (context.options.targetCPU == "native") {
		std::vector<std::pair<std::string, bool>> hostFeatures;
		for (const auto &[feature, enabled] : llvm::sys::getHostCPUFeatures())
			hostFeatures.emplace_back(feature.str(), enabled);
		std::sort(hostFeatures.begin(), hostFeatures.end());
		for (const auto &[feature, enabled] : hostFeatures)
			features.AddFeature(feature, enabled);
	}
	features.addFeaturesVector(llvm::SubtargetFeatures(context.options.targetFeatures).getFeatures());
	for (const std::string &feature : features.getFeatures()) {
		if (isKnownTargetFeature(*subtargetInfo, feature))
			continue;
		errorMessage = "unknown target feature '" + feature + "' for '" + targetTriple.str() + "'";
		return false;
	}
	configuration.features = features.getString();
	return true;
}

std::filesystem::path runtimeLibraryPath() {
	static const std::filesystem::path path = [] {
		const CompilerInstallation &installation = compilerInstallation();
		if (installation.installed)
			return installation.prefix / DYNLEX_RUNTIME_LIBRARY_INSTALL_DIR / DYNLEX_RUNTIME_LIBRARY_FILENAME;
		return std::filesystem::path(DYNLEX_RUNTIME_LIBRARY_BUILD_PATH);
	}();
	return path;
}

#ifdef _WIN32
struct WindowsToolchain {
	std::filesystem::path linker;
	std::filesystem::path targetLibraries;
	std::filesystem::path dependencyLibraries;
	std::filesystem::path runtimeLibraries;
};

WindowsToolchain windowsToolchain() {
	const CompilerInstallation &installation = compilerInstallation();
	if (installation.installed) {
		const std::filesystem::path root = installation.prefix / DYNLEX_WINDOWS_TOOLCHAIN_INSTALL_DIR;
		return {
			root / "bin" / "cc.exe",
			root / DYNLEX_WINDOWS_TARGET_TRIPLE / "lib",
			root / "dependencies" / "lib",
			root / "runtime",
		};
	}
	return {
		DYNLEX_WINDOWS_LINKER_BUILD_PATH,
		DYNLEX_WINDOWS_TARGET_LIBRARY_BUILD_DIR,
		DYNLEX_WINDOWS_DEPENDENCY_LIBRARY_BUILD_DIR,
		DYNLEX_WINDOWS_RUNTIME_LIBRARY_BUILD_DIR,
	};
}
#endif

#ifdef __APPLE__
std::optional<std::filesystem::path> macosDependencyDirectory() {
	const CompilerInstallation &installation = compilerInstallation();
	if (!installation.installed)
		return std::nullopt;
	return installation.prefix / DYNLEX_MACOS_DEPENDENCY_INSTALL_DIR;
}
#endif

std::optional<ProgramExecutionResult>
executeProgramAndCapture(llvm::StringRef program, llvm::ArrayRef<llvm::StringRef> arguments, std::string &setupError) {
	llvm::SmallString<128> stdoutPath;
	llvm::SmallString<128> stderrPath;
	if (std::error_code ec = llvm::sys::fs::createTemporaryFile("dynlex_program_stdout", "log", stdoutPath)) {
		setupError = "failed to create temporary program stdout file: " + ec.message();
		return std::nullopt;
	}
	if (std::error_code ec = llvm::sys::fs::createTemporaryFile("dynlex_program_stderr", "log", stderrPath)) {
		llvm::sys::fs::remove(stdoutPath);
		setupError = "failed to create temporary program stderr file: " + ec.message();
		return std::nullopt;
	}

	std::vector<std::optional<llvm::StringRef>> redirects = {
		std::nullopt,
		llvm::StringRef(stdoutPath),
		llvm::StringRef(stderrPath),
	};
	ProgramExecutionResult result;
	result.exitCode = llvm::sys::ExecuteAndWait(
		program, arguments, std::nullopt, redirects, 0, 0, &result.executeError, &result.executionFailed
	);

	auto readFile = [&](llvm::StringRef path) -> std::optional<std::string> {
		std::ifstream file(path.str(), std::ios::in | std::ios::binary);
		if (!file)
			return std::nullopt;
		return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	};
	std::optional<std::string> stdoutContents = readFile(stdoutPath);
	std::optional<std::string> stderrContents = readFile(stderrPath);
	llvm::sys::fs::remove(stdoutPath);
	llvm::sys::fs::remove(stderrPath);
	if (!stdoutContents || !stderrContents) {
		setupError = "failed to read captured program output";
		return std::nullopt;
	}
	result.output = std::move(*stdoutContents) + std::move(*stderrContents);
	return result;
}

bool requiresExternalRuntimeLibraries(const std::unordered_set<std::string> &libraries) {
	return libraries.contains("vulkan") || libraries.contains("glfw") || libraries.contains("freetype");
}

bool filesEqual(const std::filesystem::path &left, const std::filesystem::path &right) {
	std::error_code error;
	const std::uintmax_t leftSize = std::filesystem::file_size(left, error);
	if (error)
		return false;
	const std::uintmax_t rightSize = std::filesystem::file_size(right, error);
	if (error || leftSize != rightSize)
		return false;

	std::ifstream leftStream(left, std::ios::binary);
	std::ifstream rightStream(right, std::ios::binary);
	std::array<char, 64 * 1024> leftBuffer{};
	std::array<char, 64 * 1024> rightBuffer{};
	while (leftStream && rightStream) {
		leftStream.read(leftBuffer.data(), leftBuffer.size());
		rightStream.read(rightBuffer.data(), rightBuffer.size());
		if (leftStream.gcount() != rightStream.gcount() ||
			!std::equal(leftBuffer.begin(), leftBuffer.begin() + leftStream.gcount(), rightBuffer.begin()))
			return false;
	}
	return leftStream.eof() && rightStream.eof();
}

bool copyRuntimeDependencies(
	const std::filesystem::path &sourceDirectory, const std::filesystem::path &outputPath, std::string &errorMessage
) {
	std::error_code error;
	if (!std::filesystem::is_directory(sourceDirectory, error)) {
		errorMessage = "bundled runtime library directory is missing: " + sourceDirectory.string();
		return false;
	}
	const std::filesystem::path destinationDirectory =
		outputPath.has_parent_path() ? outputPath.parent_path() : std::filesystem::current_path();
	bool foundRuntimeLibrary = false;
	for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(sourceDirectory)) {
		if (!entry.is_regular_file())
			continue;
		std::string extension = entry.path().extension().string();
		std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character) {
			return static_cast<char>(std::tolower(character));
		});
#ifdef _WIN32
		if (extension != ".dll")
			continue;
#elif defined(__APPLE__)
		if (extension != ".dylib" && entry.path().filename() != "MoltenVK_icd.json")
			continue;
#else
		continue;
#endif
		foundRuntimeLibrary = true;
		const std::filesystem::path destination = destinationDirectory / entry.path().filename();
		if (std::filesystem::exists(destination)) {
			if (!filesEqual(entry.path(), destination)) {
				errorMessage = "refusing to overwrite a different runtime library: " + destination.string();
				return false;
			}
			continue;
		}
		std::filesystem::copy_file(entry.path(), destination, error);
		if (error) {
			errorMessage = "failed to copy runtime library '" + entry.path().string() + "': " + error.message();
			return false;
		}
	}
	if (!foundRuntimeLibrary) {
		errorMessage = "bundled runtime library directory contains no dynamic libraries: " + sourceDirectory.string();
		return false;
	}
	return true;
}

bool linkerReportsMissingLibrary(llvm::StringRef output, const std::vector<std::string> &arguments) {
	if (arguments.size() == 2 && arguments[0] == "-framework") {
		const std::string &framework = arguments[1];
		return output.contains("framework '" + framework + "' not found") ||
			   output.contains("framework not found " + framework);
	}

	for (const std::string &argument : arguments) {
		const llvm::StringRef argumentRef(argument);
		if (!argumentRef.starts_with("-l"))
			continue;
		const llvm::StringRef libraryName = argumentRef.drop_front(2);
		if (output.contains("cannot find " + argument) || output.contains("unable to find library " + argument) ||
			output.contains("library '" + libraryName.str() + "' not found"))
			return true;
	}
	return false;
}

} // namespace

std::unique_ptr<llvm::TargetMachine> createNativeTargetMachine(ParseContext &context, std::string &errorMessage) {
	llvm::InitializeNativeTarget();
	llvm::InitializeNativeTargetAsmPrinter();
	llvm::InitializeNativeTargetAsmParser();

#ifdef _WIN32
	llvm::Triple targetTriple = normalizedNativeTargetTriple(DYNLEX_WINDOWS_TARGET_TRIPLE);
#else
	llvm::Triple targetTriple = normalizedNativeTargetTriple(llvm::sys::getDefaultTargetTriple());
#endif
	context.llvmModule->setTargetTriple(targetTriple);
	const llvm::Target *target = llvm::TargetRegistry::lookupTarget(targetTriple, errorMessage);
	if (!target)
		return nullptr;

	NativeTargetConfiguration configuration;
	if (!resolveNativeTargetConfiguration(context, *target, targetTriple, configuration, errorMessage))
		return nullptr;
	context.resolvedTargetTuneCPU = configuration.tuneCPU;
	std::unique_ptr<llvm::TargetMachine> targetMachine(target->createTargetMachine(
		targetTriple, configuration.cpu, configuration.features, llvmTargetOptions(context.options), llvm::Reloc::PIC_,
		std::nullopt, codeGenerationOptimizationLevel(context.options)
	));
	if (!targetMachine)
		errorMessage = "failed to create target machine for '" + targetTriple.str() + "'";
	return targetMachine;
}

namespace {

void addNativeEmissionError(ParseContext &context, std::string message) {
	Diagnostic diagnostic;
	diagnostic.level = Diagnostic::Level::Error;
	diagnostic.range = Range();
	diagnostic.message = std::move(message);
	context.diagnostics.push_back(std::move(diagnostic));
}

std::string defaultNativeOutputStem(std::string inputPath) {
	if (inputPath.ends_with(".dl"))
		inputPath.resize(inputPath.size() - 3);
	return inputPath;
}

} // namespace

bool emitNativeObjectModule(ParseContext &context, llvm::Module &module, const std::string &objectPath) {
	requireCompilerInvariant(context.targetMachine != nullptr, "native emission requires an initialized target machine");
	llvm::TargetMachine &targetMachine = *context.targetMachine;
	const llvm::Triple parsedTargetTriple(module.getTargetTriple());
	const bool requiresNonMergeableDwarfStrings = context.options.emitDebugInfo && parsedTargetTriple.isOSBinFormatELF();
	std::optional<std::string> objectCopyProgram;
	if (requiresNonMergeableDwarfStrings) {
		objectCopyProgram = llvm::sys::Process::FindInEnvPath("PATH", "objcopy");
		if (!objectCopyProgram) {
			addNativeEmissionError(context, "failed to find required ELF object utility 'objcopy' on PATH");
			return false;
		}
	}

	{
		std::error_code ec;
		llvm::raw_fd_ostream dest(objectPath, ec, llvm::sys::fs::OF_None);
		if (ec) {
			context.diagnostics.push_back(
				Diagnostic(context, Diagnostic::Level::Error, "failed to open object file", Range(), "error", ec.message())
			);
			return false;
		}

		llvm::legacy::PassManager passManager;
		if (targetMachine.addPassesToEmitFile(passManager, dest, nullptr, llvm::CodeGenFileType::ObjectFile)) {
			context.diagnostics.push_back(
				Diagnostic(context, Diagnostic::Level::Error, "target machine cannot emit object file", Range())
			);
			return false;
		}

		passManager.run(module);
		dest.close();
		if (dest.has_error()) {
			context.addDiagnostic(Diagnostic(
				context, Diagnostic::Level::Error, "failed to write object file", Range(), "error", dest.error().message()
			));
			dest.clear_error();
			return false;
		}
	}

	if (!objectCopyProgram)
		return true;

	// GNU BFD suffix-merges SHF_MERGE debug strings without preserving the
	// string-boundary offsets required by DWARF 5. Keep the strings intact.
	std::vector<std::string> objectCopyStorage = {
		*objectCopyProgram,
		"--set-section-flags",
		".debug_str=readonly,debug",
		"--set-section-flags",
		".debug_line_str=readonly,debug",
		objectPath,
	};
	std::vector<llvm::StringRef> objectCopyArguments;
	objectCopyArguments.reserve(objectCopyStorage.size());
	for (const std::string &argument : objectCopyStorage)
		objectCopyArguments.push_back(argument);

	std::string setupError;
	std::optional<ProgramExecutionResult> result =
		executeProgramAndCapture(*objectCopyProgram, objectCopyArguments, setupError);
	if (!result) {
		addNativeEmissionError(context, setupError);
		return false;
	}
	if (!result->executeError.empty()) {
		addNativeEmissionError(context, "failed to execute ELF object utility: " + result->executeError);
		return false;
	}
	if (result->executionFailed || result->exitCode != 0) {
		std::string message = "preparing ELF debug information failed with exit code " + std::to_string(result->exitCode);
		if (!result->output.empty())
			message += "\nObject utility output:\n" + result->output;
		addNativeEmissionError(context, std::move(message));
		return false;
	}
	return true;
}

std::string nativeObjectPath(const ParseContext::Options &options) {
	return options.outputPath.empty() ? defaultNativeOutputStem(options.inputPath) + ".o" : options.outputPath;
}

bool writeNativeObject(ParseContext &context, std::string_view bytes) {
	return writeFileOutput(
		context, nativeObjectPath(context.options), bytes, "failed to open object file", "failed to write object file"
	);
}

bool emitNativeObject(ParseContext &context, std::string *emittedBytes) {
	std::string path = nativeObjectPath(context.options);
	const bool stream = path == "-";
	llvm::FileRemover removeTemporary;
	if (stream) {
		// Object writers seek, and ELF debug post-processing needs a named file.
		llvm::SmallString<256> temporary;
		if (std::error_code error = llvm::sys::fs::createTemporaryFile("dynlex-object", "o", temporary)) {
			addNativeEmissionError(context, "cannot create temporary object: " + error.message());
			return false;
		}
		removeTemporary.setFile(temporary);
		path = temporary.str().str();
	}
	if (!emitNativeObjectModule(context, *context.llvmModule, path))
		return false;
	if (stream || emittedBytes) {
		auto buffer = llvm::MemoryBuffer::getFile(path, false, false);
		if (!buffer) {
			addNativeEmissionError(context, "cannot read emitted object: " + buffer.getError().message());
			return false;
		}
		llvm::StringRef bytes = (*buffer)->getBuffer();
		if (stream && !writeNativeObject(context, bytes))
			return false;
		if (emittedBytes)
			emittedBytes->assign(bytes.data(), bytes.size());
	}
	return true;
}

bool emitNativeExecutable(ParseContext &context) {
	return emitNativeExecutableWithObjects(context, {}, orderedNativeLibraries(context.requiredLibraries));
}

std::string nativeExecutablePath(const ParseContext::Options &options) {
	if (!options.outputPath.empty())
		return options.outputPath;
	std::string path = defaultNativeOutputStem(options.inputPath);
#ifdef _WIN32
	if (llvm::sys::path::extension(path).empty())
		path += ".exe";
#endif
	return path;
}

bool emitNativeExecutableWithObjects(
	ParseContext &context, const std::vector<std::string> &objectPaths, const std::vector<std::string> &libraries
) {
	auto pushPlainError = [&](std::string message) {
		addNativeEmissionError(context, std::move(message));
	};

	requireCompilerInvariant(context.targetMachine != nullptr, "native emission requires an initialized target machine");
	const llvm::Triple parsedTargetTriple(context.llvmModule->getTargetTriple());

#ifdef _WIN32
	const WindowsToolchain toolchain = windowsToolchain();
	const std::string linkerProgram = toolchain.linker.string();
#elif defined(__APPLE__)
	const std::string linkerProgram = "/usr/bin/xcrun";
#else
	const llvm::StringRef linkerName = "cc";
	const std::optional<std::string> linkerProgramFromPath = llvm::sys::Process::FindInEnvPath("PATH", linkerName);
	if (!linkerProgramFromPath) {
		pushPlainError("failed to find linker '" + linkerName.str() + "' on PATH");
		return false;
	}
	const std::string linkerProgram = *linkerProgramFromPath;
#endif
	if (!std::filesystem::is_regular_file(linkerProgram)) {
		pushPlainError("configured native linker does not exist: " + linkerProgram);
		return false;
	}

	// Determine output path
	std::string outputPath = nativeExecutablePath(context.options);

	// Create object file path
	std::string objectPath = outputPath + ".o";

	if (objectPaths.empty() && !emitNativeObjectModule(context, *context.llvmModule, objectPath))
		return false;

	std::vector<std::string> commandStorage;
	commandStorage.reserve(12 + context.requiredLibraries.size() * 2);
	commandStorage.push_back(linkerProgram);
#ifdef _WIN32
	commandStorage.push_back("--target=" DYNLEX_WINDOWS_TARGET_TRIPLE);
	commandStorage.push_back("-Xlinker");
	commandStorage.push_back((runtimeLibraryPath().parent_path() / "windows-utf8.res").string());
	commandStorage.push_back("-L" + toolchain.targetLibraries.string());
	commandStorage.push_back("-L" + toolchain.dependencyLibraries.string());
#elif defined(__APPLE__)
	commandStorage.push_back("clang");
	if (const std::optional<std::filesystem::path> dependencies = macosDependencyDirectory()) {
		commandStorage.push_back("-L" + dependencies->string());
		commandStorage.push_back("-Wl,-rpath,@executable_path");
	}
#endif
	llvm::FileRemover responseCleanup;
	if (objectPaths.empty())
		commandStorage.push_back(objectPath);
	else if (objectPaths.size() == 1)
		commandStorage.push_back(objectPaths.front());
	else {
		llvm::SmallString<256> responsePath;
		int descriptor;
		if (std::error_code error = llvm::sys::fs::createTemporaryFile("dynlex-objects", "rsp", descriptor, responsePath)) {
			pushPlainError("failed to create linker response file: " + error.message());
			return false;
		}
		responseCleanup.setFile(responsePath);
		llvm::raw_fd_ostream response(descriptor, true);
		for (const std::string &path : objectPaths) {
			response << '"';
			for (char character : path) {
#ifdef _WIN32
				// Forward slashes are accepted by both Windows response parsers.
				if (character == '\\')
					character = '/';
#endif
				if (character == '\\' || character == '"')
					response << '\\';
				response << character;
			}
			response << "\"\n";
		}
		response.close();
		if (response.has_error()) {
			std::string message = response.error().message();
			response.clear_error();
			pushPlainError("failed to write linker response file: " + message);
			return false;
		}
		commandStorage.push_back("@" + responsePath.str().str());
	}
	commandStorage.push_back("-o");
	commandStorage.push_back(outputPath);
#ifdef _WIN32
	if (llvm::sys::path::extension(outputPath).empty()) {
		// Clang adds .exe to a suffixless -o before invoking the MinGW linker.
		// The linker takes the last output argument, which preserves the requested name.
		commandStorage.insert(commandStorage.end(), {"-Xlinker", "-o", "-Xlinker", outputPath});
	}
#endif

	if (context.options.emitDebugInfo)
		commandStorage.push_back("-g");

	for (const std::string &lib : libraries) {
		std::vector<std::string> arguments = nativeLibraryArguments(parsedTargetTriple, lib, runtimeLibraryPath().string());
		commandStorage.insert(
			commandStorage.end(), std::make_move_iterator(arguments.begin()), std::make_move_iterator(arguments.end())
		);
	}

	std::vector<llvm::StringRef> commandArgs;
	commandArgs.reserve(commandStorage.size());
	for (const std::string &arg : commandStorage)
		commandArgs.push_back(arg);

	std::string setupError;
	std::optional<ProgramExecutionResult> linkExecution = executeProgramAndCapture(linkerProgram, commandArgs, setupError);
	if (!linkExecution) {
		pushPlainError(setupError);
		return false;
	}
	if (!linkExecution->executeError.empty()) {
		pushPlainError("failed to execute linker: " + linkExecution->executeError);
		return false;
	}

	if (linkExecution->executionFailed || linkExecution->exitCode != 0) {
		Diagnostic diagnostic(
			context, Diagnostic::Level::Error, "linking failed", Range(), "exit_code", std::to_string(linkExecution->exitCode)
		);
		const SyntaxConfig &syntax = syntaxConfigForRange(context, Range());

		// Check which libraries are actually missing
		std::vector<std::string> missingLibs;
		for (const std::string &lib : libraries) {
			if (linkerReportsMissingLibrary(
					linkExecution->output, nativeLibraryArguments(parsedTargetTriple, lib, runtimeLibraryPath().string())
				)) {
				missingLibs.push_back(lib);
			}
		}

		if (!missingLibs.empty()) {
			std::string libraries;
			for (size_t i = 0; i < missingLibs.size(); i++) {
				if (i > 0)
					libraries += ", ";
				libraries += missingLibs[i];
			}
			diagnostic.message +=
				"\n" + renderConfiguredMessage(syntax, "linking failed", "missing libraries", {{"libraries", libraries}}) +
				"\n" + renderConfiguredMessage(syntax, "linking failed", "install hint");
		}
		if (!linkExecution->output.empty()) {
			if (linkExecution->output.back() == '\n')
				linkExecution->output.pop_back();
			diagnostic.message += "\nLinker output:\n" + linkExecution->output;
		}

		context.diagnostics.push_back(std::move(diagnostic));
		return false;
	}

	if (requiresExternalRuntimeLibraries(context.requiredLibraries)) {
		std::optional<std::filesystem::path> runtimeLibraryDirectory;
#ifdef _WIN32
		runtimeLibraryDirectory = toolchain.runtimeLibraries;
#elif defined(__APPLE__)
		runtimeLibraryDirectory = macosDependencyDirectory();
#endif
		std::string copyError;
		if (runtimeLibraryDirectory &&
			!copyRuntimeDependencies(*runtimeLibraryDirectory, std::filesystem::path(outputPath), copyError)) {
			std::filesystem::remove(outputPath);
			pushPlainError(copyError);
			return false;
		}
	}

	// Clean up object file
	if (objectPaths.empty())
		std::filesystem::remove(objectPath);

	return true;
}
