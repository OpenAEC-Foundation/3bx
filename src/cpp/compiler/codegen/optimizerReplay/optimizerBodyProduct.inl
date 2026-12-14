std::string functionDigest(const llvm::Function &function) {
	llvm::Module isolated("optimizer-function-input", function.getContext());
	MetadataCopies debug;
	OptimizerDebugOwnership::copyUnitHeaders(*function.getParent(), isolated, debug, false);
	const bool preserveOrder = !debug.empty();
	ModulePartitionCloneWork work;
	{
		ModuleIRCloner clone(isolated, work, ModuleCloneReferences::GlobalInitializers, &debug);
		auto &copy = llvm::cast<llvm::Function>(clone.declareGlobal(function, true));
		clone.copyFunction(function, copy, preserveOrder);
		clone.finish();
	}
	auto bytes = captureLLVMModuleNameState(isolated);
	{
		llvm::raw_string_ostream output(bytes);
		llvm::BitcodeWriter writer(output);
		writer.writeModule(isolated, llvm::BitcodeWriter::RegistryMode::Referenced, true);
		writer.writeStrtab();
	}
	return llvm::toHex(llvm::BLAKE3::hash(llvm::arrayRefFromStringRef(bytes)), true);
}
