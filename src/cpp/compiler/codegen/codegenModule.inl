#include "codegenStaticReferences.inl"

bool initializeTargetLayout(ParseContext &context) {
	requireCompilerInvariant(
		!context.llvmContext && !context.llvmModule && !context.targetMachine, "target layout was initialized twice"
	);
	context.llvmContext = new llvm::LLVMContext();
	context.llvmModule = new llvm::Module("dynlex_module", *context.llvmContext);
	std::string error;
	std::string targetKind;
	if (context.options.emitSPIRV) {
		targetKind = "spirv";
		context.targetMachine = createSPIRVTargetMachine(context, error);
	} else if (context.options.emitWASM) {
		targetKind = "wasm";
		context.targetMachine = createWASMTargetMachine(context, error);
	} else {
#ifdef DYNLEX_WEB
		targetKind = "wasm";
		context.targetMachine = createWASMTargetMachine(context, error);
#else
		targetKind = "native";
		context.targetMachine = createNativeTargetMachine(context, error);
#endif
	}
	if (!context.targetMachine) {
		std::string message = targetKind + " target not available";
		if (!error.empty())
			message += ": " + error;
		context.addDiagnostic(Diagnostic(context, Diagnostic::Level::Error, std::move(message), Range()));
		return false;
	}
	context.llvmModule->setDataLayout(context.targetMachine->createDataLayout());
	if (!context.options.noMain && !context.options.emitSPIRV && !context.options.emitWASM) {
		auto *integerType = llvm::Type::getInt32Ty(*context.llvmContext);
		auto *pointerType = llvm::PointerType::get(*context.llvmContext, 0);
		context.commandLineArgumentCountGlobal = new llvm::GlobalVariable(
			*context.llvmModule, integerType, false, llvm::GlobalValue::InternalLinkage, llvm::ConstantInt::get(integerType, 0),
			"dynlex.command_line_argument_count"
		);
		context.commandLineArgumentValuesGlobal = new llvm::GlobalVariable(
			*context.llvmModule, pointerType, false, llvm::GlobalValue::InternalLinkage,
			llvm::Constant::getNullValue(pointerType), "dynlex.command_line_argument_values"
		);
	}
	return true;
}

static void applyTargetFunctionAttributes(ParseContext &context) {
	requireCompilerInvariant(context.targetMachine != nullptr, "target attributes require an initialized target machine");
	llvm::StringRef targetCPU = context.targetMachine->getTargetCPU();
	llvm::StringRef targetFeatures = context.targetMachine->getTargetFeatureString();
	for (llvm::Function &function : *context.llvmModule) {
		if (function.isDeclaration())
			continue;
		if (!targetCPU.empty())
			function.addFnAttr("target-cpu", targetCPU);
		if (!targetFeatures.empty())
			function.addFnAttr("target-features", targetFeatures);
		if (!context.resolvedTargetTuneCPU.empty())
			function.addFnAttr("tune-cpu", context.resolvedTargetTuneCPU);
		if (context.options.fastMath) {
			static constexpr llvm::StringLiteral fastMathAttributes[] = {
				"approx-func-fp-math",	   "no-infs-fp-math",  "no-nans-fp-math",
				"no-signed-zeros-fp-math", "no-trapping-math", "unsafe-fp-math",
			};
			for (llvm::StringLiteral attribute : fastMathAttributes)
				function.addFnAttr(attribute, "true");
		}
		if (context.options.optimizationSize != ParseContext::OptimizationSize::None)
			function.addFnAttr(llvm::Attribute::OptimizeForSize);
		if (context.options.optimizationSize == ParseContext::OptimizationSize::Smallest)
			function.addFnAttr(llvm::Attribute::MinSize);
	}
}

static llvm::OptimizationLevel optimizationLevel(const ParseContext::Options &options) {
	switch (options.optimizationLevel) {
	case 1:
		return llvm::OptimizationLevel::O1;
	case 2:
		return llvm::OptimizationLevel::O2;
	case 3:
		return llvm::OptimizationLevel::O3;
	}
	crashCompilerBug("invalid IR optimization level");
}

void optimizeLLVMModule(ParseContext &context, llvm::Module &module, bool prepareThinLTO) {
	llvm::LoopAnalysisManager lam;
	llvm::FunctionAnalysisManager fam;
	llvm::CGSCCAnalysisManager cgam;
	llvm::ModuleAnalysisManager mam;

	llvm::PipelineTuningOptions pipelineTuningOptions;
	if (context.options.loopVectorization)
		pipelineTuningOptions.LoopVectorization = *context.options.loopVectorization;
	if (context.options.slpVectorization)
		pipelineTuningOptions.SLPVectorization = *context.options.slpVectorization;
	if (context.options.loopUnrolling)
		pipelineTuningOptions.LoopUnrolling = *context.options.loopUnrolling;
	llvm::PassBuilder pb(context.targetMachine.get(), pipelineTuningOptions);
	pb.registerModuleAnalyses(mam);
	pb.registerCGSCCAnalyses(cgam);
	pb.registerFunctionAnalyses(fam);
	pb.registerLoopAnalyses(lam);
	pb.crossRegisterProxies(lam, fam, cgam, mam);

	llvm::OptimizationLevel level = optimizationLevel(context.options);
	llvm::ModulePassManager mpm =
		prepareThinLTO ? pb.buildThinLTOPreLinkDefaultPipeline(level) : pb.buildPerModuleDefaultPipeline(level);
	mpm.run(module, mam);
}

bool generateCode(ParseContext &context, const std::function<bool(ParseContext &)> &outputEmitter) {
	requireCompilerInvariant(
		context.llvmContext && context.llvmModule && !context.llvmBuilder,
		"code generation requires one initialized target layout"
	);
	initializeSectionSymbolIdentities(context);
	context.llvmBuilder = new llvm::IRBuilder<>(*context.llvmContext);

	auto &builder = static_cast<llvm::IRBuilder<> &>(*context.llvmBuilder);
	llvm::FastMathFlags fastMathFlags;
	if (context.options.fastMath)
		fastMathFlags.setFast();
	fastMathFlags.setAllowContract(context.options.floatingPointContract == ParseContext::FloatingPointContract::Fast);
	builder.setFastMathFlags(fastMathFlags);
	if (context.flexBindingFrames.empty())
		context.flexBindingFrames.pushFrame(BindingFrame{});

	// Initialize debug info builder (skip for SPIR-V — no DWARF in SPIR-V)
	if (context.options.emitDebugInfo && !context.options.emitSPIRV) {
		context.diBuilder = new llvm::DIBuilder(*context.llvmModule);
		llvm::DIFile *mainFile = getOrCreateDIFile(context, context.mainSourceFile);
		context.diCompileUnit = context.diBuilder->createCompileUnit(
			llvm::dwarf::DW_LANG_C, mainFile, "DynLex Compiler", context.options.optimizationLevel > 0, "", 0
		);
		context.currentDebugScope = context.diCompileUnit;

		context.llvmModule->addModuleFlag(llvm::Module::Warning, "Dwarf Version", 5);
		context.llvmModule->addModuleFlag(llvm::Module::Warning, "Debug Info Version", llvm::DEBUG_METADATA_VERSION);
	}

	// No first pass — non-flex functions are generated on-demand via monomorphization.
	const bool generatesMain = !context.options.noMain;
	const bool supportsCommandLineArguments = generatesMain && !context.options.emitSPIRV && !context.options.emitWASM;

	// In SPIR-V mode, declare shader I/O globals before generating code.
	llvm::GlobalVariable *shaderInputGlobal = nullptr;
	llvm::GlobalVariable *shaderOutputGlobal = nullptr;
	if (generatesMain && context.options.emitSPIRV && context.options.shaderStage != ParseContext::ShaderStage::Compute) {
		constexpr unsigned spirvInputAddressSpace = 7;
		constexpr unsigned spirvOutputAddressSpace = 8;
		llvm::Type *vec4Ty = llvm::FixedVectorType::get(builder.getFloatTy(), 4);
		bool isVertex = context.options.shaderStage == ParseContext::ShaderStage::Vertex;

		// Vertex inputs are declared when their typed intrinsic is used. A vertex
		// shader is not required to consume a conventional position at location zero.
		if (!isVertex) {
			shaderInputGlobal = new llvm::GlobalVariable(
				*context.llvmModule, vec4Ty, false, llvm::GlobalValue::ExternalLinkage, nullptr, "gl_FragCoord", nullptr,
				llvm::GlobalValue::NotThreadLocal, spirvInputAddressSpace
			);
			shaderInputGlobal->setInitializer(llvm::Constant::getNullValue(vec4Ty));
		}

		// Output global (address space 8 = SPIR-V Output storage class)
		std::string outputName = isVertex ? "gl_Position" : "gl_FragColor";
		shaderOutputGlobal = new llvm::GlobalVariable(
			*context.llvmModule, vec4Ty, false, llvm::GlobalValue::ExternalLinkage, nullptr, outputName, nullptr,
			llvm::GlobalValue::NotThreadLocal, spirvOutputAddressSpace
		);
		shaderOutputGlobal->setInitializer(llvm::Constant::getNullValue(vec4Ty));

		// Shader uniform globals are created lazily during codegen when
		// "shader uniform" intrinsics are encountered (see generateIntrinsicCode).
	}

	// Create main function: void main() for shaders, int main() for WASM,
	// and int main(int, char **) for native programs. Definition-only output
	// intentionally emits no entry point or entry-point state.
	llvm::Function *mainFunc = nullptr;
	if (!generatesMain) {
		context.mainLLVMFunction = nullptr;
	} else if (context.options.emitSPIRV) {
		llvm::FunctionType *mainType = llvm::FunctionType::get(builder.getVoidTy(), false);
		mainFunc = llvm::Function::Create(mainType, llvm::Function::ExternalLinkage, "main", context.llvmModule);
	} else if (context.options.emitWASM) {
		llvm::FunctionType *mainType = llvm::FunctionType::get(builder.getInt32Ty(), false);
		mainFunc = llvm::Function::Create(mainType, llvm::Function::ExternalLinkage, "main", context.llvmModule);
	} else {
		llvm::FunctionType *mainType =
			llvm::FunctionType::get(builder.getInt32Ty(), {builder.getInt32Ty(), builder.getPtrTy()}, false);
		mainFunc = llvm::Function::Create(mainType, llvm::Function::ExternalLinkage, "main", context.llvmModule);
		auto argument = mainFunc->arg_begin();
		argument->setName("argument_count");
		(++argument)->setName("argument_values");
	}

	// Create debug info subprogram for main.
	if (mainFunc && context.diBuilder) {
		llvm::DIFile *mainFile = getOrCreateDIFile(context, context.mainSourceFile);
		unsigned mainLine = 1;
		std::vector<llvm::Metadata *> mainTypeMetadata;
		mainTypeMetadata.push_back(context.options.emitSPIRV ? nullptr : getDIType(context, {DataType::Kind::Int, 4}));
		if (supportsCommandLineArguments) {
			mainTypeMetadata.push_back(getDIType(context, {DataType::Kind::Int, 4}));
			DataType argumentValuesType{DataType::Kind::Int, 1};
			argumentValuesType.pointerDepth = 2;
			mainTypeMetadata.push_back(getDIType(context, argumentValuesType));
		}
		auto *mainFuncDIType =
			context.diBuilder->createSubroutineType(context.diBuilder->getOrCreateTypeArray(mainTypeMetadata));
		auto *mainSP = context.diBuilder->createFunction(
			mainFile, "main", "main", mainFile, mainLine, mainFuncDIType, mainLine, llvm::DINode::FlagPrototyped,
			llvm::DISubprogram::SPFlagDefinition
		);
		mainFunc->setSubprogram(mainSP);
		context.currentDebugScope = mainSP;
	}

	if (mainFunc && !context.reuseRootExecution) {
		llvm::BasicBlock *entry = llvm::BasicBlock::Create(*context.llvmContext, "entry", mainFunc);
		builder.SetInsertPoint(entry);
	}
	if (supportsCommandLineArguments && !context.reuseRootExecution) {
		auto argument = mainFunc->arg_begin();
		llvm::Value *rawArgumentCount = &*argument++;
		llvm::Value *rawArgumentValues = &*argument;
		llvm::Value *userArgumentCount = rawArgumentCount;
		llvm::Value *userArgumentValues = rawArgumentValues;
		if (!context.runParent) {
			llvm::Value *hasExecutableName =
				builder.CreateICmpSGT(rawArgumentCount, builder.getInt32(0), "has_executable_name");
			userArgumentCount = builder.CreateSelect(
				hasExecutableName, builder.CreateSub(rawArgumentCount, builder.getInt32(1)), builder.getInt32(0),
				"user_argument_count"
			);
			llvm::Value *firstUserArgument =
				builder.CreateGEP(builder.getPtrTy(), rawArgumentValues, builder.getInt32(1), "first_user_argument");
			userArgumentValues =
				builder.CreateSelect(hasExecutableName, firstUserArgument, rawArgumentValues, "user_argument_values");
		}
		builder.CreateStore(userArgumentCount, context.commandLineArgumentCountGlobal);
		builder.CreateStore(userArgumentValues, context.commandLineArgumentValuesGlobal);
	}
	context.mainLLVMFunction = mainFunc;
	if (mainFunc && !context.reuseRootExecution) {
		context.mainCleanupBlock = llvm::BasicBlock::Create(*context.llvmContext, "main.cleanup", mainFunc);
		if (!context.options.emitSPIRV)
			context.mainReturnStorage = builder.CreateAlloca(builder.getInt32Ty(), nullptr, "main.return");

		if (!generateSectionCode(context, context.mainSection))
			return false;
	}

	if (!generateExposedFunctions(context, context.mainSection))
		return false;
	for (const auto &request : context.incrementalReplacementFunctions) {
		Section *section = request.section;
		auto instantiation = section->instantiations.find(request.key);
		requireCompilerInvariant(
			instantiation != section->instantiations.end(), "incremental replacement lost its inferred instantiation"
		);
		std::vector<std::pair<std::string, Expression *>> bindings;
		std::vector<llvm::Value *> arguments;
		for (const std::string &name : request.parameterNames) {
			bindings.emplace_back(name, nullptr);
		}
		arguments.assign(
			collectRuntimeParameterIndices(instantiation->second, bindings).size(), llvm::UndefValue::get(builder.getPtrTy())
		);
		if (!generateSpecializedFunction(context, section, bindings, instantiation->second, arguments))
			return false;
	}

	if (mainFunc && !context.reuseRootExecution) {
		if (!builder.GetInsertBlock()->hasTerminator()) {
			if (!context.options.emitSPIRV)
				builder.CreateStore(builder.getInt32(0), context.mainReturnStorage);
			builder.CreateBr(context.mainCleanupBlock);
		}
		builder.SetInsertPoint(context.mainCleanupBlock);
		if (!releaseAllManagedStorage(context))
			return false;
		if (context.options.emitSPIRV)
			builder.CreateRetVoid();
		else
			builder.CreateRet(builder.CreateLoad(builder.getInt32Ty(), context.mainReturnStorage, "main.return.value"));
	}

	// Add SPIR-V metadata for shader execution model and decorations
	if (mainFunc && context.options.emitSPIRV) {
		llvm::LLVMContext &ctx = *context.llvmContext;

		// spirv.ExecutionMode: OriginUpperLeft (required for Fragment only)
		if (context.options.shaderStage == ParseContext::ShaderStage::Fragment) {
			llvm::Metadata *execModeOps[] = {
				llvm::ValueAsMetadata::get(mainFunc),
				llvm::ConstantAsMetadata::get(builder.getInt32(7)), // OriginUpperLeft
			};
			llvm::MDNode *execModeNode = llvm::MDNode::get(ctx, execModeOps);
			context.llvmModule->getOrInsertNamedMetadata("spirv.ExecutionMode")->addOperand(execModeNode);
		}
	}
	// Complete current metadata graphs before LLVM maps cached graphs into them.
	if (context.diBuilder)
		context.diBuilder->finalize();
	if (context.importReusedFunctions && !context.importReusedFunctions(context))
		return false;
	if (!linkRunPrograms(context))
		return false;
	sortDebugTypeProducts(*context.llvmModule);
	stabilizeStaticReferenceIdentities(*context.llvmModule);
	applyTargetFunctionAttributes(context);

	// Verify
	std::string error;
	llvm::raw_string_ostream errorStream(error);
	if (llvm::verifyModule(*context.llvmModule, &errorStream)) {
		llvm::errs() << "\n=== Invalid LLVM IR (for debugging) ===\n";
		context.llvmModule->print(llvm::errs(), nullptr);
		llvm::errs() << "=== End Invalid LLVM IR ===\n\n";
		context.addDiagnostic(
			Diagnostic(context, Diagnostic::Level::Error, "llvm verification failed", Range(), "error", error)
		);
		return false;
	}

	// The incremental output producer owns optimization and lowering.
	if (outputEmitter)
		return outputEmitter(context);
	// Match the incremental IR producer's input order for whole-module outputs.
	if (context.options.emitLLVM || context.options.emitObject || context.options.emitWASM)
		sortModuleSymbols(*context.llvmModule);
	if (context.options.emitWASM)
		return emitWASMModule(context);
	if (context.options.optimizationLevel > 0)
		optimizeLLVMModule(context, *context.llvmModule);

	if (context.options.emitSPIRV) {
		if (!emitSPIRVModule(context))
			return false;
#ifdef DYNLEX_WEB
	} else {
		crashCompilerBug("web code generation reached an unsupported output mode");
	}
#else
	} else if (context.options.emitLLVM) {
		return writeLLVMOutput(context, renderLLVMOutput(*context.llvmModule));
	} else if (context.options.emitObject) {
		if (!emitNativeObject(context))
			return false;
	} else {
		if (!emitNativeExecutable(context))
			return false;
	}
#endif

	return true;
}
