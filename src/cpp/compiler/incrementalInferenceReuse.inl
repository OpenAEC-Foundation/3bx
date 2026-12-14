// Reuse requires unchanged source inputs and validated dependency results for
// this concrete instantiation. Other instantiations follow ordinary inference.
bool hasNoGlobalAccess(const Section *section) {
	if (!section->globalVariables.empty())
		return false;
	for (const Section *child : section->children) {
		if (child->runsInEnclosingBody() && !hasNoGlobalAccess(child))
			return false;
	}
	return true;
}

Json encodePureReturnValues(const Instantiation &instantiation, const InferenceValueIdentities &identities) {
	Json results = Json::array();
	if (instantiation.purity != InstantiationPurity::Pure)
		return results;
	for (const auto &[arguments, value] : instantiation.pureReturnValuesByArguments) {
		auto encodedValue = encodeInferenceValue(value, identities);
		if (!encodedValue)
			continue;
		Json encodedArguments = Json::array();
		for (const CompileTimeValue &argument : arguments) {
			auto encoded = encodeInferenceValue(argument, identities);
			if (!encoded)
				break;
			encodedArguments.push_back(std::move(*encoded));
		}
		if (encodedArguments.size() == arguments.size())
			results.push_back(Json::array({std::move(encodedArguments), std::move(*encodedValue)}));
	}
	// In-memory function and type values can be ordered by address. Persist
	// observations in the same portable argument order used when merging trials.
	std::ranges::sort(results.get_ref<Json::array_t &>(), {}, [](const Json &observation) -> const Json & {
		return observation.at(0);
	});
	return results;
}

using PureReturnValues = std::map<std::vector<CompileTimeValue>, CompileTimeValue>;
std::optional<PureReturnValues> decodePureReturnValues(const Json &encoded, const InferenceValueIdentities &identities) {
	PureReturnValues results;
	for (const Json &entry : encoded) {
		std::vector<CompileTimeValue> arguments;
		for (const Json &argument : entry.at(0)) {
			auto value = decodeInferenceValue(argument, identities);
			if (!value)
				return std::nullopt;
			arguments.push_back(std::move(*value));
		}
		auto value = decodeInferenceValue(entry.at(1), identities);
		if (!value)
			return std::nullopt;
		results.emplace(std::move(arguments), std::move(*value));
	}
	return results;
}

bool canPersistInferenceSummary(const Section *section, const InstantiationKey &key, const Instantiation &instantiation) {
	bool callable = (section->type == SectionType::Function && !section->isFlex) || section->type == SectionType::Retain ||
					section->type == SectionType::Release;
	if (!callable || instantiation.inferring || instantiation.needsReinfer)
		return false;
	if (instantiation.failure) {
		for (const auto &name : instantiation.requiredCompileTimeParameters)
			if (std::ranges::none_of(key.compileTimeParameters, [&](const auto &entry) {
				return entry.first == name && isCompileTimeKnown(entry.second);
			}))
				return false;
		return true;
	}
	if (!instantiation.valid || !instantiation.returnType.isDeduced())
		return false;
	requireCompilerInvariant(instantiation.storageScope != nullptr, "inferred unit has no storage scope");
	return instantiation.argumentTypes == key.argumentTypes &&
		   (!instantiation.returnType.isMetaType() || instantiation.purity == InstantiationPurity::Pure) &&
		   !instantiation.memoryViolation;
}

bool inferenceSummaryHasValueState(const Json &summary) {
	return !summary.at("failed").get<bool>() &&
		   summary.at("purity").get<int>() == static_cast<int>(InstantiationPurity::Pure) &&
		   (summary.at("observed_values").get<bool>() || !summary.at("pure_values_complete").get<bool>());
}

struct CapturedInferenceSummary {
	std::string identity;
	Json record;
};

std::optional<CapturedInferenceSummary> captureInferenceSummary(
	const Section *section, const InstantiationKey &key, const Instantiation &instantiation,
	const InferenceValueIdentities &identities, InferenceStorageIdentities &storage, InferenceGlobalInputs &globals,
	const InferenceSourceIndex &sourceIndex, InferenceSummaryStore &summaryStore,
	const IncrementalUnitSelection *skipped = nullptr
) {
	if (!canPersistInferenceSummary(section, key, instantiation))
		return std::nullopt;
	std::optional<Json> returnType;
	if (!instantiation.failure) {
		std::set<std::pair<const ClassDefinition *, int>> visiting;
		returnType = inferenceTypeIdentity(instantiation.returnType, identities.classes, visiting);
		if (!returnType)
			return std::nullopt;
	}
	auto encodedKey = encodeInferenceKey(key, identities);
	if (!encodedKey)
		return std::nullopt;
	std::string identity = digest(encodedKey->dump());
	if (skipped && skipped->contains(section, identity))
		return std::nullopt;
	Json grouping = encodeGroupingProduct(instantiation.groupingProduct, sourceIndex, summaryStore);
	if (grouping.is_null())
		return std::nullopt;
	auto globalInputs = globals.capture(instantiation);
	if (!globalInputs)
		return std::nullopt;
	if (instantiation.failure) {
		Json record = std::move(*encodedKey);
		record["invocation"] = encodeInferenceInvocation(*section, instantiation, globals.declaration(*section));
		record["global_inputs"] = std::move(*globalInputs);
		record["grouping"] = std::move(grouping);
		record["grouping_checked"] = instantiation.groupingAmbiguityRequested;
		return CapturedInferenceSummary{std::move(identity), std::move(record)};
	}
	auto parameters = encodeInferenceParameters(instantiation, identities);
	if (!parameters)
		return std::nullopt;
	auto globalEffects = encodeGlobalEffects(instantiation, storage);
	if (!globalEffects)
		return std::nullopt;
	auto returnProvenance = storage.encodeProvenance(instantiation.returnAddressProvenance);
	if (!returnProvenance)
		return std::nullopt;
	Json pureValues = encodePureReturnValues(instantiation, identities);
	Json valueInputs =
		instantiation.purity == InstantiationPurity::Pure && instantiation.returnType.kind != DataType::Kind::Void
			? globals.captureQuery(instantiation.storageScope)
			: Json(nullptr);
	bool pureValuesComplete =
		instantiation.pureReturnValuesComplete && pureValues.size() == instantiation.pureReturnValuesByArguments.size();
	Json record = std::move(*encodedKey);
	record["invocation"] = encodeInferenceInvocation(*section, instantiation, globals.declaration(*section));
	record["grouping"] = std::move(grouping);
	record["grouping_checked"] = instantiation.groupingAmbiguityRequested;
	record.update(
		Json{
			{"failure", nullptr},
			{"parameters", std::move(*parameters)},
			{"return_type", std::move(*returnType)},
			{"purity", static_cast<int>(instantiation.purity)},
			{"has_return_address_provenance", instantiation.hasReturnAddressProvenance},
			{"return_provenance", std::move(*returnProvenance)},
			{"return_storage_parameter", instantiation.returnPointerStorageParameterName
											 ? Json(*instantiation.returnPointerStorageParameterName)
											 : Json(nullptr)},
			{"return_storage_ambiguous", instantiation.returnPointerStorageAmbiguous},
			{"falls_through", instantiation.fallsThrough},
			{"return_intrinsic", instantiation.hasReturnIntrinsic},
			{"unknown_write", instantiation.writesThroughUnknownAddress},
			{"unknown_escape", instantiation.externallyEscapesUnknownAddress},
			{"global_inputs", std::move(*globalInputs)},
			{"pure_values", std::move(pureValues)},
			{"pure_value_inputs", std::move(valueInputs)},
			{"pure_values_complete", pureValuesComplete},
			{"global_effects", std::move(*globalEffects)}
		}
	);
	return CapturedInferenceSummary{std::move(identity), std::move(record)};
}

Json captureInferenceClasses(
	const std::set<std::string> &required, const InferenceValueIdentities &identities, InferenceClassSnapshot &classSnapshot
) {
	Json records = Json::object();
	std::stack<std::string> pending;
	for (const auto &path : required)
		pending.push(path);
	while (!pending.empty()) {
		std::string path = std::move(pending.top());
		pending.pop();
		if (records.contains(path))
			continue;
		auto *definition = static_cast<ClassSection *>(identities.sections.at(path))->classDefinition;
		const Json &state = classSnapshot.instances(definition);
		records[path] = classSnapshot.reference(definition);
		for (const auto &dependency : classInstantiationDependencies(state))
			pending.push(dependency);
	}
	return records;
}

Json captureInferenceFactClasses(
	const Json &summary, const InferenceValueIdentities &identities, InferenceClassSnapshot &classSnapshot
) {
	std::set<std::string> required;
	forEachInferenceSummaryType(summary, [&](const Json &type) {
		collectInferenceClassDependencies(type, required);
	});
	return captureInferenceClasses(required, identities, classSnapshot);
}

// Observations belong to the same immutable pure query even when successive
// rejected trials restore its earlier in-memory argument table.
void mergeInferenceObservedValues(Json &current, const Json &prior) {
	if (!current.at("failure").is_null() || !prior.at("failure").is_null() ||
		current.at("purity") != static_cast<int>(InstantiationPurity::Pure) || current.at("purity") != prior.at("purity") ||
		current.at("pure_value_inputs").is_null() || current.at("pure_value_inputs") != prior.at("pure_value_inputs") ||
		!sameGroupingLayouts(current.at("grouping").at("groupings"), prior.at("grouping").at("groupings")) ||
		current.at("return_type") != prior.at("return_type"))
		return;
	std::map<Json, Json> observations;
	for (const Json *record : std::array<const Json *, 2>{&prior, &current})
		for (const Json &entry : record->at("pure_values")) {
			auto [found, inserted] = observations.emplace(entry.at(0), entry.at(1));
			requireCompilerInvariant(inserted || found->second == entry.at(1), "pure query produced inconsistent observations");
		}
	current["pure_values"] = Json::array();
	for (auto &[arguments, value] : observations)
		current["pure_values"].push_back(Json::array({arguments, value}));
	current["pure_values_complete"] =
		current.at("pure_values_complete").get<bool>() && prior.at("pure_values_complete").get<bool>();
}

SymbolicInferenceUnits nativeInferenceUnits(const Json &functions, const Json &keys) {
	SymbolicInferenceUnits result;
	for (const auto &[name, owner] : functions.items())
		result.emplace(owner.get<std::string>(), keys.at(name).get<std::string>());
	return result;
}

Json captureInferenceSummaries(
	ParseContext &context, const InferenceSourceIndex &sourceIndex, const std::map<const Section *, std::string> &sectionPaths,
	InferenceGlobalInputs &globals, InferenceSummaryStore &summaryStore, const SymbolicInferenceUnits &native,
	const IncrementalUnitSelection *skipped = nullptr, const Json *prior = nullptr, bool keepBodies = false,
	const Json *frozen = nullptr
) {
	Json summaries = frozen ? *frozen : Json::object();
	InferenceValueIdentities identities(sectionPaths);
	InferenceStorageIdentities storage(context, sectionPaths, identities, sourceIndex);
	InferenceClassSnapshot classSnapshot(identities, [&](const Json &state) {
		summaryStore.recordClassSnapshotCapture();
		return summaryStore.saveClass(state);
	});
	std::unique_ptr<InferenceBodySources> sources;
	auto sourceRecords = [&]() -> InferenceBodySources & {
		if (!sources)
			sources = std::make_unique<InferenceBodySources>(context, identities);
		return *sources;
	};
	for (const auto &[section, path] : sectionPaths) {
		std::map<std::string, std::pair<const Instantiation *, Json>> variants;
		for (const auto &[key, instance] : section->instantiations)
			if (auto captured = captureInferenceSummary(
					section, key, instance, identities, storage, globals, sourceIndex, summaryStore, skipped
				))
				variants.insert_or_assign(std::move(captured->identity), std::pair{&instance, std::move(captured->record)});
		for (auto &[key, captured] : variants) {
			const auto &instance = *captured.first;
			Json &summary = captured.second;
			if (instance.failure)
				summary["failure"] = captureInferenceFailure(*instance.failure, sourceRecords());
			const Json *previous = nullptr;
			if (summaries.contains(path) && summaries.at(path).contains(key)) {
				previous = &summaries.at(path).at(key);
				const Json *retained = summaryStore.load(*previous);
				requireCompilerInvariant(retained, "newly captured inference observations disappeared");
				mergeInferenceObservedValues(summary, *retained);
			} else if (prior && prior->contains(path) && prior->at(path).contains(key))
				previous = &prior->at(path).at(key);
			auto diagnostics = captureInferenceDiagnostics(context, instance.storageScope, sourceRecords, storage);
			if (!diagnostics)
				continue;
			Json body = nullptr;
			bool needsBody =
				!instance.failure &&
				((instance.purity == InstantiationPurity::Pure && instance.returnType.kind != DataType::Kind::Void) ||
				 keepBodies || !native.contains({path, key}));
			if (needsBody && instance.inferenceReusedFromCache && previous)
				body = previous->at("body");
			else if (needsBody && instance.bodyInferred) {
				InferenceBodyWriter writer(identities, sourceRecords(), storage, classSnapshot);
				Json encodedBody = writer.capture(instance);
				body = summaryStore.saveBody(
					std::move(encodedBody), writer.valueReferenceCount(), writer.instantiationReferenceCount(),
					writer.captureMilliseconds(), previous
				);
			}
			Json classes = captureInferenceFactClasses(summary, identities, classSnapshot);
			summaries[path][key] =
				summaryStore.save(key, summary, std::move(body), std::move(classes), std::move(*diagnostics), previous);
		}
	}
	return summaries;
}

class IncrementalInferenceReuse {
#include "incrementalInferenceQueryInputs.inl"
#include "incrementalInferenceRestoration.inl"
  public:
	IncrementalInferenceReuse(
		ParseContext &context, const Json &summaries, const Json &units, const Json &selections,
		InferenceGlobalInputs &globalInputs, const IncrementalIRReuse *irReuse,
		const std::map<const Section *, std::string> &sectionPaths, std::shared_ptr<IncrementalUnitSelection> eligible,
		InferenceSummaryStore &summaryStore, const InferenceSourceIndex &sourceIndex, const Json *frozen = nullptr,
		const Json *native = nullptr
	)
		: context(context), summaries(summaries), units(units), selections(selections), globalInputs(globalInputs),
		  irReuse(irReuse), eligible(std::move(eligible)), sectionPaths(sectionPaths), identities(sectionPaths),
		  storage(context, sectionPaths, identities, sourceIndex), sourceIndex(sourceIndex), summaryStore(summaryStore),
		  frozen(frozen), native(native) {
		identities.restoreFunction = [this](const Json &encoded) {
			requireCompilerInvariant(restoration, "function value decoded outside a restoration transaction");
			return restoration->function(encoded);
		};
		identities.stagedFunction = [this](const CompileTimeFunction &function) -> std::optional<Json> {
			return restoration ? restoration->identity(function) : std::nullopt;
		};
	}

	bool reuse(
		Section *section, const InstantiationKey &key, Instantiation &instantiation, ParseContext::InferenceReuseUse use,
		InferenceContext *caller, const std::vector<CompileTimeValue> *values = nullptr
	) {
		auto keyText = inferenceSummaryKey(key, identities);
		if (!keyText || (!eligible->contains(section, *keyText) && !refreshed(sectionPaths.at(section), *keyText)))
			return false;
		auto unit = std::pair{sectionPaths.at(section), *keyText};
		const Json *current = reference(unit);
		if (!current)
			return false;
		if (instantiation.inferenceReusedFromCache && instantiation.inferenceProductIdentity == productIdentity(unit) &&
			(use == ParseContext::InferenceReuseUse::SymbolicReference ||
			 inferenceInstanceAvailable(context, instantiation.storageScope, caller))) {
			if (instantiation.failure)
				return true;
			auto unit = std::pair{static_cast<const Section *>(section), *keyText};
			if ((use == ParseContext::InferenceReuseUse::RuntimeCall || use == ParseContext::InferenceReuseUse::Callable) &&
				!runtimeValidated.contains(unit)) {
				bool hasIR = irReuse && irReuse->hasReusableIRForInstantiation(section, *keyText);
				instantiation.needsReinfer |= !hasIR && !instantiation.bodyInferred;
				if (hasIR)
					runtimeValidated.insert(std::move(unit));
			}
			if (instantiation.needsReinfer)
				loadBody(section, key, instantiation, caller);
			return true;
		}
		bool execute = use != ParseContext::InferenceReuseUse::SymbolicReference &&
					   !inferenceInstanceAvailable(context, context.storageScopeForInstantiation(section, key), caller);
		{
			Restoration transaction(*this, caller, execute);
			if (!transaction.prepare(section, key, instantiation, use, values) || !transaction.finish())
				return false;
		}
		if (instantiation.needsReinfer)
			loadBody(section, key, instantiation, caller);
		if (!instantiation.needsReinfer && instantiation.groupingProduct->providedInstances.empty())
			context.availableInferenceInstances.insert(instantiation.storageScope);
		if (!instantiation.needsReinfer && execute)
			requireCompilerInvariant(
				applyGroupingProduct(context, instantiation.groupingProduct, caller),
				"inference preparation changed grouping inputs"
			);
		return true;
	}

	bool loadBody(Section *section, Instantiation &instance, InferenceContext *caller) {
		for (const auto &[key, slot] : section->instantiations)
			if (&slot == &instance)
				return loadBody(section, key, instance, caller);
		crashCompilerBug("inferred body request has no owning instantiation");
	}
	bool loadBody(Section *section, const InstantiationKey &key, Instantiation &instance, InferenceContext *caller) {
		if (instance.bodyInferred)
			return true;
		auto identity = inferenceSummaryKey(key, identities);
		if (!identity || (!eligible->contains(section, *identity) && !refreshed(sectionPaths.at(section), *identity)))
			return false;
		const auto &reference = *this->reference({sectionPaths.at(section), *identity});
		auto start = Clock::now();
		auto record = summaryStore.loadBody(reference.at("body"));
		if (!record)
			return false;
		if (context.demandBodyResolution)
			context.demandBodyResolution(section);
		if (!bodySources)
			bodySources = std::make_unique<InferenceBodySources>(context, identities);
		Restoration transaction(*this, caller);
		std::set<std::string> classPaths;
		for (const auto &[path, _] : reference.at("body").at("classes").items())
			classPaths.insert(path);
		if (!transaction.classes(reference.at("body").at("classes"), classPaths))
			return false;
		InferenceBodyReader reader(
			context, identities, *bodySources, storage, [&](Section *owner, const InstantiationKey &arguments) {
			return transaction.instance(owner, arguments);
		}
		);
		std::shared_ptr<InstantiatedSectionBody> body;
		try {
			body = reader.restore(*record);
		} catch (const UnavailableInferenceBody &) {
			return false;
		}
		if (!transaction.finish())
			return false;
		reader.commit();
		recordInferenceRestoration(caller, section, key);
		requireCompilerInvariant(body->storageScope == instance.storageScope, "restored body changed its unit scope");
		instance.body = std::move(body);
		instance.bodyInferred = true;
		instance.needsReinfer = false;
		context.inferenceBodiesLoaded++;
		context.inferenceBodyLoadMilliseconds += elapsedMilliseconds(start);
		return true;
	}

	bool decodeValues(
		const Json &summary, const Json &reference, const std::function<bool(const InferenceValueIdentities &)> &decode
	) {
		Restoration transaction(*this, nullptr);
		return transaction.types(summary, reference) && decode(identities) && transaction.finish();
	}
	bool restoreRootClasses(const Json &records) {
		if (records.size() != identities.classes.size())
			return false;
		for (const auto &[definition, path] : identities.classes)
			if (!records.contains(path) || definition->instantiations.size() > records.at(path).at("instances").size())
				return false;
		Restoration transaction(*this, nullptr);
		return transaction.classRecords(records) && transaction.finish();
	}
	std::optional<DataType> decodeTypeOutput(const Json &type, const Json &classes) {
		std::set<std::string> required;
		collectInferenceClassDependencies(type, required);
		Restoration transaction(*this, nullptr);
		if (!transaction.classes(classes, required))
			return {};
		auto decoded = decodeInferenceTypeIdentity(type, identities.classes);
		return decoded && transaction.finish() ? decoded : std::nullopt;
	}

	size_t reusedCount() const { return count; }
	size_t currentRestoredCount() const { return currentCount; }
	Json snapshot(
		const std::map<const Section *, std::string> &paths, const Json &functions, const Json &functionKeys,
		size_t *reusedSections = nullptr, bool keepBodies = false
	) const {
		auto native = nativeInferenceUnits(functions, functionKeys);
		IncrementalUnitSelection skipped;
		for (const auto &[section, path] : paths)
			for (const auto &[key, instantiation] : section->instantiations)
				if (instantiation.inferenceReusedFromCache && !instantiation.valueSummaryChanged)
					if (auto identity = inferenceSummaryKey(key, identities);
						identity && (eligible->contains(section, *identity) || refreshed(path, *identity)) &&
						instantiation.inferenceProductIdentity == productIdentity({path, *identity}))
						skipped.insert(section, *identity);
		Json result = captureInferenceSummaries(
			context, sourceIndex, paths, globalInputs, summaryStore, native, &skipped, &summaries, keepBodies, frozen
		);
		std::set<std::string> freshSections, copiedSections;
		for (const auto &[path, _] : result.items())
			freshSections.insert(path);
		for (const auto &[section, keys] : eligible->sections()) {
			const std::string &path = sectionPaths.at(section);
			if (summaries.contains(path)) {
				bool encodedCurrentVariants = result.contains(path) && !result.at(path).empty();
				bool copied = false;
				for (const auto &[key, summary] : summaries.at(path).items()) {
					if (!keys.contains(key))
						continue;
					if (!summary.at("failed").get<bool>() && !native.contains({path, key}) && summary.at("body").is_null() &&
						!inferenceSummaryHasValueState(summary))
						continue;
					if ((!result.contains(path) || !result.at(path).contains(key)) && summaryStore.retain(summary)) {
						result[path][key] = summary;
						copied = true;
					}
				}
				if (copied && !encodedCurrentVariants)
					copiedSections.insert(path);
			}
		}
		std::map<std::string, const Section *> sections;
		for (const auto &[section, path] : paths)
			sections.emplace(path, section);
		for (auto &[path, variants] : result.items())
			for (auto &[key, reference] : variants.items())
				if (!reference.at("failed").get<bool>() && reference.at("body").is_null() &&
					eligible->contains(sections.at(path), key) && summaries.contains(path) &&
					summaries.at(path).contains(key) && reference.at("payload") == summaries.at(path).at(key).at("payload") &&
					globalInputClosureUnchanged(path, key))
					reference["body"] = summaries.at(path).at(key).at("body");
		auto retireBody = [&](const std::string &path, const std::string &key, Json &reference) {
			if (!keepBodies && native.contains({path, key}) && !reference.at("body").is_null() &&
				!reference.at("body").at("for_values").get<bool>())
				reference["body"] = nullptr;
		};
		for (auto &[path, variants] : result.items())
			for (auto &[key, reference] : variants.items())
				retireBody(path, key, reference);
		std::stack<std::pair<std::string, std::string>> pending;
		for (const auto &target : referencedInferenceFunctions(result))
			pending.push(target);
		SymbolicInferenceUnits visited;
		while (!pending.empty()) {
			auto [path, key] = pending.top();
			pending.pop();
			if (!visited.emplace(path, key).second)
				continue;
			if (!result.contains(path) || !result.at(path).contains(key)) {
				auto section = sections.find(path);
				// A reference describes a dependency, not a guarantee that its
				// independently evictable facts remain available in the cache.
				if (section == sections.end() || !eligible->contains(section->second, key) || !summaries.contains(path) ||
					!summaries.at(path).contains(key))
					continue;
				const Json &reference = summaries.at(path).at(key);
				if (!summaryStore.retain(reference))
					continue;
				result[path][key] = reference;
				retireBody(path, key, result[path][key]);
				if (!freshSections.contains(path))
					copiedSections.insert(path);
			}
			for (const Json &target : result.at(path).at(key).at("symbolic_dependencies"))
				pending.emplace(target.at(0).get<std::string>(), target.at(1).get<std::string>());
			if (!result.at(path).at(key).at("body").is_null())
				for (const Json &target : result.at(path).at(key).at("body").at("dependencies"))
					pending.emplace(target.at(0).get<std::string>(), target.at(1).get<std::string>());
		}
		if (reusedSections)
			*reusedSections += copiedSections.size();
		return result;
	}

  private:
	bool globalInputClosureUnchanged(const std::string &path, const std::string &key) const {
		auto proof = inputProof({path, key});
		return proof && globalInputs.unchanged(*proof);
	}
	ParseContext &context;
	const Json &summaries;
	const Json &units;
	const Json &selections;
	InferenceGlobalInputs &globalInputs;
	const IncrementalIRReuse *irReuse;
	std::shared_ptr<IncrementalUnitSelection> eligible;
	const std::map<const Section *, std::string> &sectionPaths;
	InferenceValueIdentities identities;
	InferenceStorageIdentities storage;
	const InferenceSourceIndex &sourceIndex;
	InferenceSummaryStore &summaryStore;
	const Json *frozen;
	const Json *native;
	std::unique_ptr<InferenceBodySources> bodySources;
	Restoration *restoration = nullptr;
	std::set<std::pair<const Section *, std::string>> runtimeValidated;
	size_t count = 0, currentCount = 0;
};
