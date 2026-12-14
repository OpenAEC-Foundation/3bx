if (previous) {
	auto payloadStart = Clock::now();
	for (const char *field : {"section_dependency_graph", "inference_summaries", "generated_ir", "root_grouping"})
		statistics.cachePayloadsLoaded += hydrateProgramField(*previous, retainedPayloads, field);
	if (context.options.emitDebugInfo)
		statistics.cachePayloadsLoaded += hydrateProgramField(*previous, retainedPayloads, "debug_ir_inputs");
	statistics.cachePayloadLoadMilliseconds += elapsedMilliseconds(payloadStart);
}
priorInference = selectInferenceState(
	previous ? &*previous : nullptr, previousFailure ? &*previousFailure : nullptr, directory, retainedPayloads, statistics
);
if (priorInference) {
	products.compareWith(priorInference->at("inference_summaries"));
	const Json &prior = priorInference->at("all_function_projection");
	const Json &graph = priorInference->at("section_dependency_graph");
	if (prior.at("final_matcher_tree") != finalMatcherTree ||
		prior.at("declarations") != resolvedFunctionProjection.at("declarations"))
		inferenceReads.validate(context, graph.at("callable_lookups"));
}
auto constraintPrepareStart = Clock::now();
priorConstraints = selectConstraintReuseState(
	priorInference, previousFailure ? &*previousFailure : nullptr, directory, retainedPayloads, statistics
);
if (priorConstraints.source && compatibleObservations(*priorConstraints.source, recording->observations, context)) {
	auto changed = inferenceReads.changedKeys();
	if (!priorInference || priorConstraints.graph != &priorInference->at("section_dependency_graph"))
		changed = inferenceReads.validate(context, priorConstraints.graph->at("callable_lookups"));
	prepareConstraintProbeReuse(
		context, *priorConstraints.projection, resolvedFunctionProjection, *priorConstraints.graph, sections, changed
	);
}
statistics.constraintPrepareMilliseconds += elapsedMilliseconds(constraintPrepareStart);
if (priorInference) {
	const Json *nativePrevious = previous ? &*previous : nullptr;
	auto controller = std::make_shared<IncrementalInferenceController>(
		*priorInference, nativePrevious, recording->observations, resolvedFunctionProjection, sectionPaths, inferenceReads,
		frontendDiagnosticRecords, statistics, functionReuse, inferenceReuse, graphStable, inferenceInputFingerprints,
		summaryStore, &products.references(), products.sourceIndex(), products.globalInputs(), products
	);
	context.runIncrementalPreinference = [controller](
											 ParseContext &inferred,
											 const std::function<bool(const ParseContext::IncrementalFunctionRequest &)> &infer
										 ) {
		controller->run(inferred, infer);
	};
}
