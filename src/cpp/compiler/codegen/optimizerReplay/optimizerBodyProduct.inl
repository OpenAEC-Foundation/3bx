std::string functionDigest(const llvm::Function &function) {
	llvm::Module isolated("optimizer-function-input", function.getContext());
	MetadataCopies debug;
	OptimizerDebugOwnership::copyUnitHeaders(*function.getParent(), isolated, debug, false);
	ModulePartitionCloneWork work;
	{
		ModuleIRCloner clone(isolated, work, ModuleCloneReferences::GlobalInitializers, &debug);
		auto &copy = llvm::cast<llvm::Function>(clone.declareGlobal(function, true));
		clone.copyFunction(function, copy, true);
		clone.finish();
	}
	const auto bytes = serializeLLVMPartitionInput(isolated);
	return llvm::toHex(llvm::BLAKE3::hash(llvm::arrayRefFromStringRef(bytes)), true);
}
