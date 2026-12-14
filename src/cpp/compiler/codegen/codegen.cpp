#include "codegen.h"
#include "bindingResolution.h"
#include "classDefinition.h"
#include "classSection.h"
#include "codegenInternal.h"
#include "compileTimeValue.h"
#include "compiler.h"
#include "compilerUtils.h"
#include "debugScope.h"
#include "debugTypeProducts.h"
#include "executionTrace.h"
#include "expression.h"
#include "functionCodegenScope.h"
#include "intrinsicInfo.h"
#include "llvmOutput.h"
#include "native.h"
#include "nativeScalarABI.h"
#include "numberScopeRules.h"
#include "patternDefinition.h"
#include "patternReference.h"
#include "runtimeConstantCall.h"
#include "sectionFlexBody.h"
#include "sectionIdentity.h"
#include "spirv.h"
#include "type.h"
#include "variable.h"
#include "wasm.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/DIBuilder.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/SHA256.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/TargetParser/Host.h"
#include <algorithm>
#include <bit>
#include <cctype>
#include <limits>
#include <unordered_map>
#include <unordered_set>

#include "codegenFunctionIdentities.inl"

static std::vector<size_t> collectRuntimeParameterIndices(
	const Instantiation &instantiation, const std::vector<std::pair<std::string, Expression *>> &paramBindings
) {
	std::vector<size_t> runtimeIndices;
	runtimeIndices.reserve(paramBindings.size());
	size_t bindingCount = std::min(paramBindings.size(), instantiation.argumentTypes.size());
	for (size_t i = 0; i < bindingCount; i++) {
		if (parameterRequiresCompileTimeInstantiationValue(
				instantiation.requiredCompileTimeParameters, paramBindings[i].first, instantiation.argumentTypes[i]
			))
			continue;
		runtimeIndices.push_back(i);
	}
	return runtimeIndices;
}

namespace {
struct ScopedActiveFlexDefinition {
	ParseContext &context;
	ScopedActiveFlexDefinition(ParseContext &ctx, Section *section) : context(ctx) {
		requireCompilerInvariant(section != nullptr, "ScopedActiveFlexDefinition requires a section");
		context.activeFlexDefinitionStack.push_back(section);
	}
	~ScopedActiveFlexDefinition() {
		requireCompilerInvariant(!context.activeFlexDefinitionStack.empty(), "Missing active flex definition to pop");
		context.activeFlexDefinitionStack.pop_back();
	}
};
struct ScopedFlexCallSiteSection {
	ParseContext &context;
	bool pushed = false;
	ScopedFlexCallSiteSection(ParseContext &ctx, Section *callSiteSection) : context(ctx) {
		if (!callSiteSection)
			return;
		context.flexCallSiteSectionStack.push_back(callSiteSection);
		pushed = true;
	}
	~ScopedFlexCallSiteSection() {
		if (!pushed)
			return;
		requireCompilerInvariant(!context.flexCallSiteSectionStack.empty(), "Missing flex call-site section to pop");
		context.flexCallSiteSectionStack.pop_back();
	}
};
struct ScopedFlexCallSiteRange {
	ParseContext &context;
	ScopedFlexCallSiteRange(ParseContext &ctx, const Range &callRange) : context(ctx) {
		Range diagnosticRange = callRange;
		Section *callSection = callRange.line ? callRange.line->section : nullptr;
		if (!context.flexCallSiteRangeStack.empty() && !context.activeFlexDefinitionStack.empty() &&
			sectionIsDescendantOrSame(callSection, context.activeFlexDefinitionStack.back())) {
			diagnosticRange = context.flexCallSiteRangeStack.back();
		}
		context.flexCallSiteRangeStack.push_back(diagnosticRange);
	}
	~ScopedFlexCallSiteRange() {
		requireCompilerInvariant(!context.flexCallSiteRangeStack.empty(), "Missing flex call-site range to pop");
		context.flexCallSiteRangeStack.pop_back();
	}
};
} // namespace

// Generate a monomorphized LLVM function for a pattern definition with specific argument types.
// Cache each storage ABI before generating its body, enabling recursive calls.
llvm::Function *generateSpecializedFunction(
	ParseContext &context, Section *section, const std::vector<std::pair<std::string, Expression *>> &paramBindings,
	Instantiation &instantiation, const std::vector<llvm::Value *> &arguments
) {
	std::vector<unsigned> parameterAddressSpaces;
	parameterAddressSpaces.reserve(arguments.size());
	for (llvm::Value *argument : arguments)
		parameterAddressSpaces.push_back(argument->getType()->getPointerAddressSpace());
	auto generated = instantiation.llvmFunctionsByParameterAddressSpaces.find(parameterAddressSpaces);
	if (generated != instantiation.llvmFunctionsByParameterAddressSpaces.end())
		return generated->second;
	auto &builder = static_cast<llvm::IRBuilder<> &>(*context.llvmBuilder);
	auto instIt = std::find_if(section->instantiations.begin(), section->instantiations.end(), [&](const auto &entry) {
		return &entry.second == &instantiation;
	});
	requireCompilerInvariant(
		instIt != section->instantiations.end(), "selected codegen instantiation is not owned by its section"
	);
	const InstantiationKey &instantiationKey = instIt->first;
	Instantiation &activeInst = instIt->second;
	const std::vector<DataType> &argTypes = activeInst.argumentTypes;
	requireCompilerInvariant(activeInst.valid, "invalid function instantiation reached codegen");
	requireCompilerInvariant(!activeInst.inferring, "in-progress function instantiation reached codegen");
	requireCompilerInvariant(!activeInst.needsReinfer, "unfinished function instantiation reached codegen");
	requireCompilerInvariant(activeInst.returnType.isDeduced(), "function without a deduced return type reached codegen");
	std::vector<size_t> runtimeParameterIndices = collectRuntimeParameterIndices(activeInst, paramBindings);
	std::vector<std::string> runtimeParameterNames;
	runtimeParameterNames.reserve(runtimeParameterIndices.size());
	for (size_t runtimeParameterIndex : runtimeParameterIndices)
		runtimeParameterNames.push_back(paramBindings[runtimeParameterIndex].first);

	requireCompilerInvariant(arguments.size() == runtimeParameterIndices.size(), "function storage ABI argument count changed");
	std::vector<llvm::Type *> paramTypes;
	paramTypes.reserve(parameterAddressSpaces.size());
	for (unsigned addressSpace : parameterAddressSpaces)
		paramTypes.push_back(llvm::PointerType::get(*context.llvmContext, addressSpace));
	llvm::Type *returnType = getLLVMType(context, activeInst.returnType);

	llvm::FunctionType *funcType = llvm::FunctionType::get(returnType, paramTypes, false);

	// Name includes type signature for uniqueness
	std::string funcName = getPatternName(section);
	for (const DataType &t : argTypes) {
		funcName += "_" + encodeLLVMNameComponent(t.toString());
	}
	funcName += encodeInstantiationKeyForFunctionName(context, instantiationKey);
	if (std::ranges::any_of(parameterAddressSpaces, [](unsigned addressSpace) {
		return addressSpace != 0;
	})) {
		funcName += "_as";
		for (unsigned addressSpace : parameterAddressSpaces)
			funcName += "_" + std::to_string(addressSpace);
	}

	appendInternalFunctionIdentity(context, section, argTypes, funcName);
	llvm::Function *func = llvm::Function::Create(funcType, llvm::Function::InternalLinkage, funcName, context.llvmModule);
	activeInst.llvmFunctionsByParameterAddressSpaces.emplace(std::move(parameterAddressSpaces), func);
	if (context.recordGeneratedFunction)
		context.recordGeneratedFunction(section, instantiationKey, func, false);
	if (context.reuseGeneratedFunction && context.reuseGeneratedFunction(section, activeInst, func)) {
		func->setLinkage(llvm::GlobalValue::ExternalLinkage);
		return func;
	}
	requireCompilerInvariant(activeInst.bodyInferred, "function codegen has no typed executable body");

	size_t argIdx = 0;
	for (auto &arg : func->args()) {
		arg.setName(runtimeParameterNames[argIdx++]);
	}

	// Create debug info subprogram
	llvm::DIScope *savedDebugScope = context.currentDebugScope;
	if (context.diBuilder && !section->codeLines.empty()) {
		CodeLine *firstLine = section->codeLines[0];
		llvm::DIFile *diFile = getOrCreateDIFile(context, firstLine->sourceFile);
		unsigned line = firstLine->sourceFileLineIndex + 1;
		auto *funcDIType = context.diBuilder->createSubroutineType(
			context.diBuilder->getOrCreateTypeArray(llvm::ArrayRef<llvm::Metadata *>{})
		);
		auto *sp = context.diBuilder->createFunction(
			diFile, funcName, funcName, diFile, line, funcDIType, line, llvm::DINode::FlagPrototyped,
			llvm::DISubprogram::SPFlagDefinition
		);
		func->setSubprogram(sp);
		context.currentDebugScope = sp;
	}

	llvm::BasicBlock *entry = llvm::BasicBlock::Create(*context.llvmContext, "entry", func);

	FunctionCodegenScope functionScope(context, savedDebugScope);
	builder.SetInsertPoint(entry);
	builder.SetCurrentDebugLocation({});

	requireCompilerInvariant(
		activeInst.body != nullptr, "inferred function instantiation is missing its owned expression body"
	);

	// Set up parameter bindings by declaration identity.
	requireCompilerInvariant(activeInst.argumentTypes == argTypes, "Codegen argTypes diverged from instantiation signature");
	std::vector<VariableReference *> parameterDefinitions(paramBindings.size());
	for (size_t parameterIndex = 0; parameterIndex < paramBindings.size(); parameterIndex++) {
		const std::string &parameterName = paramBindings[parameterIndex].first;
		if (parameterName == managedLifecycleParameterName)
			continue;
		auto definition = section->variableDefinitions.find(parameterName);
		requireCompilerInvariant(
			definition != section->variableDefinitions.end() && definition->second,
			"function parameter has no declaration identity"
		);
		parameterDefinitions[parameterIndex] = normalizeBindingReference(definition->second);
		context.codegenParameterDefinitions.insert(parameterDefinitions[parameterIndex]);
	}
	argIdx = 0;
	for (auto &arg : func->args()) {
		size_t parameterIndex = runtimeParameterIndices[argIdx];
		const std::string &parameterName = paramBindings[parameterIndex].first;
		if (parameterName == managedLifecycleParameterName) {
			requireCompilerInvariant(
				context.managedLifecycleValueBinding == nullptr, "managed lifecycle function has multiple value parameters"
			);
			context.managedLifecycleValueBinding = &arg;
		} else {
			requireCompilerInvariant(
				parameterDefinitions[parameterIndex] != nullptr, "runtime function parameter has no declaration identity"
			);
			context.codegenParameterBindings[parameterDefinitions[parameterIndex]] = &arg;
			// The callable ABI owns parameter types even when all reads are
			// captured inside a compile-time argument pack.
			context.finalizedVariableTypes[variableStorageKey(parameterDefinitions[parameterIndex], activeInst.body.get())] =
				argTypes[parameterIndex];
		}
		argIdx++;
	}
	context.currentCodegenInstantiation = &activeInst;

	// Generate function body
	// Parameters this call's match did not bind (their choice alternative was
	// not taken) live as locals of this instantiation and need storage here;
	// Bound parameters are skipped because they resolve through codegenParameterBindings.
	bool ownerVariablesAllocated = false;
	bool bodySucceeded = true;
	section->forEachDefinitionBodySection([&](Section *bodySection) {
		if (bodySection != section && !ownerVariablesAllocated) {
			allocateSectionVariables(context, section, activeInst.body.get());
			ownerVariablesAllocated = true;
		}
		InstantiatedSectionBody *body =
			bodySection == section ? activeInst.body.get() : activeInst.body->bodyForChild(bodySection);
		requireCompilerInvariant(body, "instantiated function body is missing a definition body section");
		bodySucceeded = generateSectionCode(context, bodySection, body);
		return bodySucceeded;
	});

	// Add implicit void return if the function returns void
	if (bodySucceeded && activeInst.returnType.kind == DataType::Kind::Void && !builder.GetInsertBlock()->hasTerminator()) {
		bodySucceeded = emitManagedFunctionReturn(context);
	}

	// Restore all codegen state
	if (bodySucceeded)
		bodySucceeded = finalizeManagedFunctionReturn(context);
	return bodySucceeded ? func : nullptr;
}

#include "callableCodegen.inl"

static bool generateExposedFunctions(ParseContext &context, Section *section) {
	if (!section)
		return true;

	if (section->isExposed) {
		if (section->type != SectionType::Function || section->isFlex || section->patternDefinitions.empty()) {
			context.addDiagnostic(Diagnostic(
				context, Diagnostic::Level::Error, "exposed applies only to non-flex functions",
				section->openingLine ? Range(section->openingLine, section->openingLine->patternText) : Range()
			));
			return false;
		}
		llvm::Function *generatedFunction = nullptr;
		PatternDefinition *definition = section->patternDefinitions.front();
		requireCompilerInvariant(
			definition->indexedPaths.size() == 1, "exposed function with multiple pattern paths reached code generation"
		);
		requireCompilerInvariant(
			definition->callableInstantiation, "exposed function reached code generation without its inferred instantiation"
		);
		if (!ensureCallableFunctionGenerated(
				context, {definition, 0}, *definition->callableInstantiation, true, generatedFunction
			))
			return false;
	}

	for (Section *child : section->children) {
		if (!generateExposedFunctions(context, child))
			return false;
	}
	return true;
}

ParseContext::SectionFlexBodyFrame &activeSectionFlexBodyFrame(ParseContext &context) {
	requireCompilerInvariant(!context.sectionFlexBodyFrames.empty(), "control-flow intrinsic has no section-flex frame");
	ParseContext::SectionFlexBodyFrame &frame = context.sectionFlexBodyFrames.back();
	requireCompilerInvariant(frame.bodySection == context.currentBodySection, "section-flex body frame and section diverged");
	requireCompilerInvariant(
		frame.instantiatedBody == context.currentBodyInstantiation, "section-flex body frame and instantiated body diverged"
	);
	return frame;
}

static void finalizeFlexBodySectionControlFlow(ParseContext &context, ParseContext::SectionFlexBodyFrame &frame) {
	auto &builder = static_cast<llvm::IRBuilder<> &>(*context.llvmBuilder);
	if (frame.continuationBlock) {
		requireCompilerInvariant(
			!frame.exitBlock && !frame.branchBackBlock, "borrowed section continuation also owns control-flow blocks"
		);
		llvm::BasicBlock *continuationBlock = frame.continuationBlock;
		frame.continuationBlock = nullptr;
		if (!builder.GetInsertBlock()->hasTerminator() && builder.GetInsertBlock() != continuationBlock)
			builder.CreateBr(continuationBlock);
		return;
	}
	if (frame.exitBlock) {
		if (!builder.GetInsertBlock()->hasTerminator() && builder.GetInsertBlock() != frame.exitBlock) {
			llvm::BasicBlock *target = frame.branchBackBlock ? frame.branchBackBlock : frame.exitBlock;
			builder.CreateBr(target);
		}
		// `else if` merge blocks only forward to the chain exit; drop the ones no branch reaches.
		for (llvm::BasicBlock *forward = frame.branchBackBlock;
			 forward && forward != frame.exitBlock && llvm::pred_empty(forward);) {
			llvm::BasicBlock *next = forward->getSingleSuccessor();
			requireCompilerInvariant(
				next && forward->size() == 1, "unreachable section branch-back block is not a forwarding block"
			);
			forward->eraseFromParent();
			forward = next;
		}
		if (llvm::pred_empty(frame.exitBlock)) {
			requireCompilerInvariant(frame.exitBlock->empty(), "unreachable section exit block contains instructions");
			frame.exitBlock->eraseFromParent();
			frame.exitBlock = nullptr;
			frame.branchBackBlock = nullptr;
			return;
		}
		builder.SetInsertPoint(frame.exitBlock);
		frame.exitBlock = nullptr;
		frame.branchBackBlock = nullptr;
	}
}

bool emitSectionFlexCallerBody(
	ParseContext &context, ParseContext::SectionFlexBodyFrame &frame, Section *executionSection, bool finalizeControlFlow
) {
	requireCompilerInvariant(
		frame.definitionSection && frame.definitionBody && frame.bodySection, "section flex codegen body frame is incomplete"
	);
	requireCompilerInvariant(!frame.bodyEmitted, "section flex caller body was emitted twice");
	BindingFrame bindings =
		sectionFlexCallerVariableBindings(frame.definitionSection, frame.definitionBody, executionSection, frame.bodySection);
	bool pushedBindings = !bindings.empty();
	if (pushedBindings)
		pushBindingScope(context.flexBindingFrames, std::move(bindings));
	auto frameIterator = std::find_if(
		context.sectionFlexBodyFrames.begin(), context.sectionFlexBodyFrames.end(),
		[&](const ParseContext::SectionFlexBodyFrame &candidate) {
		return &candidate == &frame;
	}
	);
	requireCompilerInvariant(frameIterator != context.sectionFlexBodyFrames.end(), "section-flex body frame is not active");
	size_t frameIndex = static_cast<size_t>(std::distance(context.sectionFlexBodyFrames.begin(), frameIterator));
	Section *bodySection = frame.bodySection;
	InstantiatedSectionBody *instantiatedBody = frame.instantiatedBody;
	Section *definitionSection = frame.definitionSection;
	frame.bodyEmitted = true;
	bool succeeded = true;
	if (frame.openingExpression->staticLoopBodies) {
		const auto iterations = *frame.openingExpression->staticLoopBodies;
		for (const auto &iteration : iterations) {
			if (!generateSectionCode(context, bodySection, iteration.get())) {
				succeeded = false;
				break;
			}
		}
	} else {
		succeeded = generateSectionCode(context, bodySection, instantiatedBody);
	}
	if (succeeded) {
		requireCompilerInvariant(
			frameIndex < context.sectionFlexBodyFrames.size() &&
				context.sectionFlexBodyFrames[frameIndex].definitionSection == definitionSection,
			"section-flex body frame stack changed while emitting its body"
		);
		if (finalizeControlFlow)
			finalizeFlexBodySectionControlFlow(context, context.sectionFlexBodyFrames[frameIndex]);
	}
	if (pushedBindings)
		context.flexBindingFrames.popFrame();
	return succeeded;
}

#include "codegenLiteralValues.inl"

// Generate code for an expression
#include "dataValueCodegen.inl"

CodegenResult generateExpressionCode(ParseContext &context, Expression *expr) {
	if (!expr)
		return nullptr;

	auto &builder = static_cast<llvm::IRBuilder<> &>(*context.llvmBuilder);

	switch (expr->kind) {
	case Expression::Kind::Literal: {
		if (std::optional<NumericLiteralValue> number = numericLiteralValueOf(*expr)) {
			DataType numType = finalizedExpressionType(context, expr);
			llvm::Type *llvmType = getLLVMType(context, numType);
			if (const auto *floatingPoint = std::get_if<double>(&*number)) {
				requireCompilerInvariant(numType.kind == DataType::Kind::Float, "floating-point literal has a non-float type");
				return llvm::ConstantFP::get(llvmType, *floatingPoint);
			}
			const auto *minimumMagnitude = std::get_if<MinimumSignedIntegerMagnitude>(&*number);
			requireCompilerInvariant(
				!minimumMagnitude || minimumMagnitude->identity != nullptr,
				"minimum integer magnitude reached literal codegen without an identity"
			);
			CompileTimeValue value = numericLiteralCompileTimeValue(*number);
			// A number rule can make an integer literal floating-point; inference proved the value exact.
			if (numType.kind == DataType::Kind::Float)
				return llvm::ConstantFP::get(llvmType, *getCompileTimeNumericValue(value));
			requireCompilerInvariant(numType.isInteger(), "integer literal has a non-integer finalized type");
			unsigned bitWidth = static_cast<unsigned>(numType.numericSize * 8);
			return llvm::ConstantInt::get(llvmType, *getCompileTimeIntegerBits(value, bitWidth));
		}
		if (auto *strVal = std::get_if<std::string>(&expr->literalValue)) {
			return generateStringConstant(context, *strVal);
		}
		// Unknown literal variant type - should never reach here after type inference
		crashCompilerBug("Unknown literal type in codegen");
	}

	case Expression::Kind::ArgumentPack:
		return nullptr;
	case Expression::Kind::ArrayLiteral: {
		DataType arrayType = finalizedExpressionType(context, expr);
		if (arrayType.kind != DataType::Kind::Array || !arrayType.arrayElementType)
			return nullptr;
		llvm::Type *llvmArrayType = getLLVMType(context, arrayType);
		llvm::Value *aggregate = llvm::Constant::getNullValue(llvmArrayType);
		for (size_t i = 0; i < expr->arguments.size(); i++) {
			CodegenResult element = generateExpressionCode(context, expr->arguments[i]);
			if (!element)
				return element;
			llvm::Value *elementValue = element.value;
			DataType fromType = finalizedExpressionType(context, expr->arguments[i]);
			elementValue = ensureType(context, elementValue, fromType, *arrayType.arrayElementType);
			if (typeHasManagedLifecycle(*arrayType.arrayElementType) &&
				!managedExpressionResultIsOwned(context, expr->arguments[i]) &&
				!retainManagedValue(context, *arrayType.arrayElementType, elementValue))
				return CodegenResult::failure();
			aggregate = builder.CreateInsertValue(aggregate, elementValue, {static_cast<unsigned>(i)}, "array_element");
		}
		return aggregate;
	}

	case Expression::Kind::Variable: {
		ResolvedBindingLayers resolved = resolveCodegenVariableBinding(context, expr);
		if (resolved.expression != expr) {
			FlexBindingScope scope(context, std::move(resolved.bindingFrameStack));
			return generateExpressionCode(context, resolved.expression);
		}

		requireCompilerInvariant(expr->variable != nullptr, "Variable expression reached codegen without a resolved variable");
		std::string varName = expr->variable->name;
		VariableReference *definition = normalizeBindingReference(expr->variable);
		Variable *dataVariable = expr->range.section()->findVariable(expr->variable);
		if (dataVariable && dataVariable->dataInitializer) {
			Expression *initializer = dataVariable->dataInitializer;
			if (dataVariable->isGlobal) {
				if (auto constant = context.dataLLVMValues.find(initializer); constant != context.dataLLVMValues.end())
					return constant->second;
				if (context.staticReferenceDepth || !context.mainLLVMFunction)
					return generateExpressionCode(context, initializer);
				return loadGlobalDataValue(context, dataVariable, finalizedExpressionType(context, expr), true);
			}
			// Resolve the declaration's storage owner, not the reader's body:
			// replacements can read original main data from a cloned expression.
			// Instance-local declarations instead require their inferred clone.
			if (variableStorageKey(expr).scope) {
				Expression *instantiatedInitializer = nullptr;
				for (auto *scope = expr->owningSectionBody; scope && !instantiatedInitializer; scope = scope->parentBody)
					instantiatedInitializer = scope->findCloneOf(initializer);
				requireCompilerInvariant(
					instantiatedInitializer, "local data read has no inferred declaration in its lexical scope"
				);
				initializer = instantiatedInitializer;
			}
			if (!context.localDataLLVMValues.contains(initializer)) {
				if (!generateExpressionCode(context, initializer))
					return CodegenResult::failure();
			}
			return loadLocalDataValue(context, initializer, true);
		}

		// Determine this variable's type for loading
		DataType varType = finalizedExpressionType(context, expr);
		if (context.currentCodegenInstantiation && context.codegenParameterDefinitions.contains(definition) &&
			context.currentCodegenInstantiation->requiredCompileTimeParameters.contains(varName)) {
			auto valueIt = context.currentCodegenInstantiation->constantParameterValues.find(varName);
			requireCompilerInvariant(
				valueIt != context.currentCodegenInstantiation->constantParameterValues.end(),
				"compile-time parameter reached codegen without its instantiation value"
			);
			return generateCompileTimeRuntimeValue(context, valueIt->second, varType);
		}

		auto loadOwnedValue = [&](llvm::Value *address, const std::string &valueName) -> CodegenResult {
			llvm::Value *value = loadLLVMValue(context, varType, address, valueName);
			if (typeHasManagedLifecycle(varType) && !retainManagedValue(context, varType, value))
				return CodegenResult::failure();
			return value;
		};

		// Pattern parameter: load from generated function parameter pointer.
		auto bindingIt = context.codegenParameterBindings.find(definition);
		if (bindingIt != context.codegenParameterBindings.end())
			return loadOwnedValue(bindingIt->second, varName + "_val");

		auto storage = context.variableStorage.find(variableStorageKey(expr));
		if (storage != context.variableStorage.end())
			return loadOwnedValue(storage->second, varName + "_val");

		crashCompilerBug("Variable '" + varName + "' reached codegen without storage");
	}

	case Expression::Kind::PatternCall: {
		requireCompilerInvariant(
			expr->patternMatch && expr->patternMatch->matchedEndNode,
			"pattern call reached codegen without its resolved pattern match"
		);

		auto &defs = expr->patternMatch->matchingDefinitions;
		requireCompilerInvariant(!defs.empty(), "pattern call reached codegen without matching definitions");

		PatternDefinition *matchedDef = finalizedPatternDefinition(context, expr);
		requireCompilerInvariant(matchedDef != nullptr, "Pattern call missing overload selection from type inference");
		requireCompilerInvariant(
			std::find(defs.begin(), defs.end(), matchedDef) != defs.end(), "Selected overload no longer matches call"
		);

		Section *matchedSection = matchedDef->section;
		requireCompilerInvariant(matchedSection != nullptr, "Selected overload has no section");
		if (matchedSection->dataSection && expr->dataDeclaration) {
			Variable *variable = expr->dataDeclaration->range.section()->findVariable(expr->dataDeclaration->variable);
			requireCompilerInvariant(variable, "data declaration has no variable during codegen");
			if (variable->isGlobal) {
				if (auto constant = context.dataLLVMValues.find(expr); constant != context.dataLLVMValues.end())
					return constant->second;
			} else if (context.localDataLLVMValues.contains(expr)) {
				return loadLocalDataValue(context, expr, false);
			}
		}

		const DataInstructionSnapshot dataInstructions =
			expr->dataDeclaration ? currentDataInstructions(context) : DataInstructionSnapshot{};

		// Non-flex class type references are compile-time only — no runtime code.
		// Flex class sections (primitive type definitions) fall through to flex expansion.
		if (matchedSection->type == SectionType::Class && !matchedSection->isFlex) {
			return nullptr;
		}

		// Build parameter name → argument expression mapping
		std::vector<std::pair<std::string, Expression *>> paramBindings;
		collectPatternCallBindingPairs(expr, matchedDef, paramBindings);
		if (matchedSection->isFlex) {
			if (finalizedExpressionType(context, expr).kind == DataType::Kind::Void)
				emitExecutionTrace(context, expr->range);
			// Flex: inline the body with expression substitution.
			// Push current bindings and set only this flex's parameters (scoped).
			pushPatternCallBindingScope(context.flexBindingFrames, expr, matchedDef);
			ScopedFlexCallSiteRange callSiteRangeScope(context, expr->range);
			ScopedActiveFlexDefinition activeFlexScope(context, matchedSection);
			Section *callSiteSection = expr->range.line ? expr->range.line->section : nullptr;
			ScopedFlexCallSiteSection callSiteScope(context, callSiteSection);
			Section *savedBodySection = context.currentBodySection;
			InstantiatedSectionBody *savedBodyInstantiation = context.currentBodyInstantiation;
			// Scope switch state to this expansion and its body, so a nested
			// match inside a case body cannot capture the outer match's cases.
			llvm::SwitchInst *savedSwitchInst = context.currentSwitchInst;
			llvm::BasicBlock *savedSwitchExitBlock = context.currentSwitchExitBlock;

			// Only section-type flexes (like "if condition:", "loop while condition:")
			// should pick up and process the body section opened by this line.
			// Function flexes (like "not value:", "a + b") must NOT process
			// the body section, even if they appear on a line that opens one.
			Section *bodySection = nullptr;
			InstantiatedSectionBody *bodyInstantiation = nullptr;
			if (matchedSection->type == SectionType::Section && !matchedSection->dataSection) {
				bodySection = expr->range.line ? expr->range.line->sectionOpening : nullptr;
				bodyInstantiation = context.currentInstantiatedSectionBody && bodySection
										? context.currentInstantiatedSectionBody->bodyForChild(bodySection)
										: nullptr;
				context.currentBodySection = bodySection;
				context.currentBodyInstantiation = bodyInstantiation;
				if (bodySection) {
					context.sectionFlexBodyFrames.push_back({
						.definitionSection = matchedSection,
						.definitionBody = expr->inferredFlexBody.get(),
						.bodySection = bodySection,
						.instantiatedBody = bodyInstantiation,
						.openingExpression = expr,
						.bodyEmitted = !expr->sectionBodyReachable,
					});
				}
			}

			llvm::Value *result = nullptr;
			requireCompilerInvariant(
				static_cast<bool>(expr->inferredFlexBody), "section flex reached codegen without its inferred replacement body"
			);
			// The declaration scope owns parameters omitted by a choice path.
			// Allocate its unbound locals as well as the replacement scopes.
			allocateSectionVariables(context, matchedSection, expr->inferredFlexBody.get());
			bool succeeded = true;
			matchedSection->forEachDefinitionBodySection([&](Section *definitionBodySection) {
				InstantiatedSectionBody *definitionBody = definitionBodySection == matchedSection
															  ? expr->inferredFlexBody.get()
															  : expr->inferredFlexBody->bodyForChild(definitionBodySection);
				requireCompilerInvariant(definitionBody, "section flex inferred body is missing a definition section");
				llvm::Value *definitionResult = nullptr;
				if (!generateSectionCode(context, definitionBodySection, definitionBody, &definitionResult)) {
					succeeded = false;
					return false;
				}
				result = definitionResult;
				return true;
			});

			if (bodySection && succeeded) {
				requireCompilerInvariant(
					!context.sectionFlexBodyFrames.empty(), "Missing section flex body frame when leaving section flex"
				);
				ParseContext::SectionFlexBodyFrame &frame = context.sectionFlexBodyFrames.back();
				requireCompilerInvariant(
					frame.definitionSection == matchedSection,
					"Section flex body frame stack diverged from active flex expansion"
				);
				if (!frame.bodyEmitted) {
					Section *executionSection = expr->inferredFlexExpansion->range.line
													? expr->inferredFlexExpansion->range.line->section
													: matchedSection;
					succeeded = emitSectionFlexCallerBody(context, frame, executionSection);
				} else {
					finalizeFlexBodySectionControlFlow(context, frame);
				}
			}
			if (bodySection) {
				requireCompilerInvariant(
					!context.sectionFlexBodyFrames.empty(), "Missing section flex body frame when leaving section flex"
				);
				context.sectionFlexBodyFrames.pop_back();
			}

			if (succeeded && !releaseManagedStorageForSection(context, matchedSection))
				succeeded = false;

			popBindingScopeOrFail(context.flexBindingFrames, "Missing flex binding scope after flex pattern call");
			context.currentBodySection = savedBodySection;
			context.currentBodyInstantiation = savedBodyInstantiation;
			context.currentSwitchInst = savedSwitchInst;
			context.currentSwitchExitBlock = savedSwitchExitBlock;
			if (!succeeded)
				return CodegenResult::failure();
			if (matchedSection->dataSection && expr->dataDeclaration) {
				Variable *variable = expr->dataDeclaration->range.section()->findVariable(expr->dataDeclaration->variable);
				bool stored = variable->isGlobal ? storeGlobalDataValue(context, expr, variable, result, dataInstructions)
												 : storeLocalDataValue(context, expr, result);
				if (!stored)
					return CodegenResult::failure();
			}
			return result;
		}

		// Pure calls with constant operands can materialize their inferred result.
		Instantiation *inst = expr->selectedInstantiation;
		requireCompilerInvariant(inst != nullptr, "non-flex call reached codegen without its selected instantiation");
		CompileTimeValue knownResult = runtimeConstantCallValue(expr, context.flexBindingFrames);
		if (inst->returnType.isMetaType()) {
			if (isCompileTimeKnown(knownResult))
				return nullptr;
			context.diagnostics.push_back(
				Diagnostic(context, Diagnostic::Level::Error, "compile time type value used at runtime", expr->range)
			);
			return CodegenResult::failure();
		}
		const std::vector<DataType> &argTypes = inst->argumentTypes;
		requireCompilerInvariant(
			argTypes.size() == paramBindings.size(), "selected instantiation argument count diverged from the call"
		);
		// Build call arguments: pass variable pointers or temp allocas
		std::vector<size_t> runtimeParameterIndices = collectRuntimeParameterIndices(*inst, paramBindings);
		std::vector<llvm::Value *> args;
		std::vector<llvm::Value *> managedTemporaryArguments;
		args.reserve(runtimeParameterIndices.size());
		bool constantArguments = true;
		for (size_t runtimeParameterIndex : runtimeParameterIndices) {
			Expression *argExpr = paramBindings[runtimeParameterIndex].second;
			LValueAddressResult lvalue = generateLValueAddress(context, argExpr);
			if (lvalue.status == LValueAddressStatus::Failed)
				return CodegenResult::failure();
			if (lvalue.status == LValueAddressStatus::Addressable) {
				constantArguments = false;
				requireCompilerInvariant(lvalue.address != nullptr, "addressable call argument produced no address");
				args.push_back(lvalue.address);
			} else {
				CodegenResult generatedArgument = generateExpressionCode(context, argExpr);
				if (!generatedArgument)
					return generatedArgument;
				llvm::Value *argVal = generatedArgument.value;
				requireCompilerInvariant(argVal != nullptr, "runtime call argument produced no value");
				constantArguments &= llvm::isa<llvm::Constant>(argVal);
				llvm::AllocaInst *tempAlloca = createEntryAlloca(context, "tmp", argTypes[runtimeParameterIndex]);
				const DataType &argumentType = argTypes[runtimeParameterIndex];
				if (typeHasManagedLifecycle(argumentType)) {
					// The call releases its argument temporaries after all operands have
					// been evaluated. A nested expansion of the same flex definition
					// must not clean up an outer call's arguments by source section.
					Section *ownerSection = currentFunctionLifetimeSection(context);
					requireCompilerInvariant(ownerSection != nullptr, "managed call temporary has no owning function");
					if (!managedExpressionResultIsOwned(context, argExpr) && !retainManagedValue(context, argumentType, argVal))
						return CodegenResult::failure();
					registerManagedStorage(context, tempAlloca, argumentType, ownerSection);
					initializeManagedStorage(context, tempAlloca, argumentType, argVal);
					managedTemporaryArguments.push_back(tempAlloca);
				} else {
					builder.CreateAlignedStore(argVal, tempAlloca, getLLVMABIAlignment(context, argumentType));
				}
				args.push_back(tempAlloca);
			}
		}

		llvm::Value *result = nullptr;
		if (constantArguments && isCompileTimeKnown(knownResult)) {
			// Argument evaluation above still owns its effects and temporary lifetimes.
			CodegenResult generated =
				generateCompileTimeRuntimeValue(context, knownResult, finalizedExpressionType(context, expr));
			if (!generated)
				return generated;
			result = generated.value;
		} else {
			llvm::Function *func = generateSpecializedFunction(context, matchedSection, paramBindings, *inst, args);
			if (!func)
				return CodegenResult::failure();
			if (finalizedExpressionType(context, expr).kind == DataType::Kind::Void)
				emitExecutionTrace(context, expr->range);
			result = builder.CreateCall(func, args);
		}
		for (auto iterator = managedTemporaryArguments.rbegin(); iterator != managedTemporaryArguments.rend(); iterator++)
			if (!releaseManagedTemporaryStorage(context, *iterator))
				return CodegenResult::failure();
		return result;
	}

	case Expression::Kind::IntrinsicCall: {
		return generateIntrinsicCode(
			context, expr, expr->intrinsicName, expr->arguments, finalizedExpressionType(context, expr)
		);
	}

	case Expression::Kind::Pending:
		crashCompilerBug("Pending expression reached codegen");

	case Expression::Kind::TypedPlaceholder:
		crashCompilerBug("Typed placeholder reached codegen");
	}

	return nullptr;
}

// Generate code for a section (process pattern references)
bool generateSectionCode(ParseContext &context, Section *section, InstantiatedSectionBody *body, llvm::Value **generatedValue) {
	requireCompilerInvariant(!body || body->sourceSection == section, "active codegen body does not match section");
	llvm::Value *lastGeneratedValue = nullptr;
	InstantiatedSectionBody *savedInstantiatedBody = context.currentInstantiatedSectionBody;
	context.currentInstantiatedSectionBody = body;
	struct InstantiatedBodyRestore {
		ParseContext &context;
		InstantiatedSectionBody *saved;
		~InstantiatedBodyRestore() { context.currentInstantiatedSectionBody = saved; }
	} instantiatedBodyRestore{context, savedInstantiatedBody};
	allocateSectionVariables(context, section, body);

	std::optional<size_t> terminatingRuntimeChainEnd;
	for (size_t i = 0; i < section->codeLines.size(); i++) {
		CodeLine *line = section->codeLines[i];
		Expression *lineExpression = body ? body->lineExpression(i) : line->expression;
		if (lineExpression && !lineExpression->executionFallsThrough.has_value())
			break;
		if (lineExpression && line->sectionOpening &&
			lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Switch) {
			requireCompilerInvariant(
				lineExpression->branchSelection.has_value(),
				"switch reached codegen without finalized branch-selection metadata"
			);
			const Expression::BranchSelection &selection = *lineExpression->branchSelection;
			if (selection.known) {
				if (selection.selectedBranchIndex >= 0) {
					requireCompilerInvariant(line->sectionOpening, "selected switch has no body section");
					Section *switchSection = line->sectionOpening;
					requireCompilerInvariant(
						selection.selectedBranchIndex < static_cast<int>(switchSection->codeLines.size()),
						"finalized switch branch index is out of range"
					);
					CodeLine *selectedLine = switchSection->codeLines[selection.selectedBranchIndex];
					if (selectedLine->sectionOpening) {
						InstantiatedSectionBody *switchBody = body ? body->bodyForChild(switchSection) : nullptr;
						InstantiatedSectionBody *selectedBody =
							switchBody ? switchBody->bodyForChild(selectedLine->sectionOpening) : nullptr;
						if (!generateSectionCode(context, selectedLine->sectionOpening, selectedBody, &lastGeneratedValue))
							return false;
					}
				}
				if (!*lineExpression->executionFallsThrough)
					break;
				continue;
			}
		}
		if (lineExpression && lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Conditional) {
			size_t chainEnd = i;
			while (chainEnd + 1 < section->codeLines.size()) {
				CodeLine *next = section->codeLines[chainEnd + 1];
				Expression *nextExpression = body ? body->lineExpression(chainEnd + 1) : next->expression;
				if (!nextExpression)
					break;
				Expression::SectionOutcome::Kind nextKind = nextExpression->sectionOutcome.read().kind;
				if (nextKind != Expression::SectionOutcome::Kind::AlternativeConditional &&
					nextKind != Expression::SectionOutcome::Kind::Alternative) {
					break;
				}
				chainEnd++;
			}

			requireCompilerInvariant(
				lineExpression && lineExpression->branchSelection,
				"if chain reached codegen without finalized branch-selection metadata"
			);
			const Expression::BranchSelection &selection = *lineExpression->branchSelection;
			if (selection.known) {
				lastGeneratedValue = nullptr;
				if (context.options.traceExecution) {
					auto &builder = static_cast<llvm::IRBuilder<> &>(*context.llvmBuilder);
					const size_t lastTest = selection.selectedBranchIndex < 0 ? chainEnd : selection.selectedBranchIndex;
					for (size_t branch = i; branch <= lastTest; ++branch) {
						Expression *header = body ? body->lineExpression(branch) : section->codeLines[branch]->expression;
						if (header->sectionOutcome.read().kind != Expression::SectionOutcome::Kind::Alternative)
							emitExecutionTrace(
								context, header->range,
								builder.getInt1(static_cast<int>(branch) == selection.selectedBranchIndex)
							);
					}
				}
				if (selection.selectedBranchIndex >= 0) {
					requireCompilerInvariant(
						selection.selectedBranchIndex < static_cast<int>(section->codeLines.size()),
						"finalized if-chain branch index is out of range"
					);
					CodeLine *selectedLine = section->codeLines[selection.selectedBranchIndex];
					if (selectedLine->sectionOpening) {
						InstantiatedSectionBody *selectedBody =
							body ? body->bodyForChild(selectedLine->sectionOpening) : nullptr;
						if (!generateSectionCode(context, selectedLine->sectionOpening, selectedBody, &lastGeneratedValue))
							return false;
					}
				}
				i = chainEnd;
				if (!*lineExpression->executionFallsThrough)
					break;
				continue;
			}
			if (!*lineExpression->executionFallsThrough)
				terminatingRuntimeChainEnd = chainEnd;
		}
		if (lineExpression && !lineExpression->sectionBodyReachable && !lineExpression->inferredFlexBody &&
			(lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Conditional ||
			 lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::AlternativeConditional ||
			 lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Alternative ||
			 lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Loop ||
			 lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Case ||
			 lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::DefaultCase)) {
			continue;
		}

		if (lineExpression) {
			if (context.diBuilder && line->sourceFile && context.currentDebugScope) {
				auto &builder = static_cast<llvm::IRBuilder<> &>(*context.llvmBuilder);
				// Use a DILexicalBlockFile scope when the code line's source file
				// differs from the current scope's file (e.g., imported code in main)
				llvm::DIFile *lineFile = getOrCreateDIFile(context, line->sourceFile);
				llvm::DIScope *scope = debugScopeForFile(context, lineFile);
				builder.SetCurrentDebugLocation(
					llvm::DILocation::get(*context.llvmContext, line->sourceFileLineIndex + 1, 0, scope)
				);
			}
			CodegenResult generatedLine = generateExpressionCode(context, lineExpression);
			if (!generatedLine)
				return false;
			lastGeneratedValue = generatedLine.value;
		}
		if (lineExpression && line->sectionOpening && line->sectionOpening->runsInEnclosingBody() &&
			lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::None &&
			lineExpression->sectionBodyExecution == Expression::SectionBodyExecution::None) {
			InstantiatedSectionBody *openedBody = body ? body->bodyForChild(line->sectionOpening) : nullptr;
			if (!generateSectionCode(context, line->sectionOpening, openedBody))
				return false;
			if (!*lineExpression->executionFallsThrough)
				break;
		}
		if (lineExpression && lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::FunctionReturn) {
			break;
		}
		if (lineExpression && lineExpression->sectionOutcome.read().kind == Expression::SectionOutcome::Kind::Switch &&
			lineExpression->branchSelection && !*lineExpression->executionFallsThrough)
			break;
		if (terminatingRuntimeChainEnd && i == *terminatingRuntimeChainEnd)
			break;
	}

	if (!releaseManagedStorageForSection(context, section))
		return false;
	if (generatedValue)
		*generatedValue = lastGeneratedValue;
	return true;
}

#include "codegenModule.inl"
