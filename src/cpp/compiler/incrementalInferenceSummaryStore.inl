// The manifest contains small references; type tables and observed values are
// decoded only for the concrete variants consumed by this build.
class InferenceSummaryStore {
  public:
	InferenceSummaryStore(const fs::path &directory, BuildStatistics &statistics)
		: directory(directory), statistics(statistics) {}
	struct BodyTransferWindow {
		InferenceSummaryStore &store;
		BodyTransferWindow *previous;
		std::map<std::string, Json> bodies;
		explicit BodyTransferWindow(InferenceSummaryStore &store) : store(store), previous(store.bodyTransfers) {
			store.bodyTransfers = this;
		}
		BodyTransferWindow(const BodyTransferWindow &) = delete;
		BodyTransferWindow &operator=(const BodyTransferWindow &) = delete;
		~BodyTransferWindow() {
			requireCompilerInvariant(store.bodyTransfers == this, "inferred body transfer scopes closed out of order");
			store.bodyTransfers = previous;
		}
	};

	void retainReplacementBody(const Json &reference) {
		if (reference.is_null())
			return;
		const auto &key = reference.at("payload").get_ref<const std::string &>();
		if (replacementBodies.contains(key))
			return;
		for (auto *window = bodyTransfers; window; window = window->previous) {
			auto product = window->bodies.extract(key);
			if (!product.empty()) {
				replacementBodies.insert(std::move(product));
				return;
			}
		}
	}
	void releaseReplacementBodies() { replacementBodies.clear(); }
	void observe(const Json &keys, const Json &bodies, const Json &classes) {
		for (const Json &key : keys) {
			const std::string &identity = key.get_ref<const std::string &>();
			observeEntry(inferenceSummaryPath(directory, identity));
		}
		for (const Json &key : bodies) {
			const std::string &identity = key.get_ref<const std::string &>();
			observeEntry(bodyPath(identity));
		}
		for (const Json &key : classes) {
			const auto &identity = key.get_ref<const std::string &>();
			observeEntry(classPath(identity));
		}
	}
	Json saveBody(
		Json body, size_t valueReferences, size_t instantiationReferences, double captureMilliseconds, const Json *previous
	) {
		auto start = Clock::now();
		statistics.inferenceBodyCaptureMilliseconds += captureMilliseconds;
		Json reference{
			{"dependencies", body.at("dependencies")}, {"classes", body.at("classes")}, {"for_values", body.at("for_values")}
		};
		std::string key;
		if (previous && !previous->at("body").is_null()) {
			const auto &priorBody = previous->at("body");
			const auto &priorKey = priorBody.at("payload").get_ref<const std::string &>();
			if (priorBody.at("dependencies") == reference.at("dependencies") &&
				priorBody.at("classes") == reference.at("classes") &&
				priorBody.at("for_values") == reference.at("for_values") && snapshots.available(bodyPath(priorKey)) &&
				dynlex::incremental::StoredInferenceBody(bodyPayload(priorKey)).matches(body))
				key = priorKey;
		}
		if (key.empty()) {
			std::string payload = body.dump();
			key = digest(payload);
			statistics.inferenceBodiesEncoded++;
			statistics.inferenceBodyValuesEncoded += body.at("values").size();
			statistics.inferenceBodyValueReferences += valueReferences;
			statistics.inferenceBodyInstantiationsEncoded += body.at("instances").size();
			statistics.inferenceBodyInstantiationReferences += instantiationReferences;
			auto path = bodyPath(key);
			if (!recordCacheAccess(path)) {
				writeEntry(path, payload);
				statistics.inferenceBodiesWritten++;
			}
			snapshots.retainProduced(path, payload);
		} else {
			republish(bodyPath(key), statistics.inferenceBodiesWritten);
		}
		reference["payload"] = key;
		if (bodyTransfers)
			bodyTransfers->bodies.try_emplace(key, std::move(body));
		statistics.inferenceBodyEncodeMilliseconds += captureMilliseconds + elapsedMilliseconds(start);
		return reference;
	}
	std::optional<Json> loadClasses(const Json &references, const std::set<std::string> &required) {
		Json result = Json::object();
		std::stack<std::string> pending;
		for (const auto &path : required)
			pending.push(path);
		while (!pending.empty()) {
			std::string path = std::move(pending.top());
			pending.pop();
			if (result.contains(path))
				continue;
			if (!references.contains(path))
				return std::nullopt;
			const auto &reference = references.at(path);
			const auto &key = reference.at("payload").get_ref<const std::string &>();
			if (!snapshots.available(classPath(key)))
				return std::nullopt;
			if (!loadedClasses.contains(key)) {
				auto payload = snapshots.payload(classPath(key));
				if (digest(payload) != key)
					throw std::runtime_error("corrupt inferred class: " + key);
				loadedClasses[key] = Json::parse(payload);
				statistics.inferenceClassesLoaded++;
			}
			result[path] = loadedClasses.at(key);
			for (const Json &dependency : reference.at("dependencies"))
				pending.push(dependency.get<std::string>());
		}
		return result;
	}
	void recordClassRestored() { statistics.inferenceClassesRestored++; }
	void recordClassSnapshotCapture() { statistics.inferenceClassStatesCaptured++; }
	std::optional<Json> loadBody(const Json &reference) {
		if (reference.is_null())
			return std::nullopt;
		const auto &key = reference.at("payload").get_ref<const std::string &>();
		if (!snapshots.available(bodyPath(key)))
			return std::nullopt;
		auto replacement = replacementBodies.extract(key);
		if (!replacement.empty()) {
			statistics.inferenceBodyTransfers++;
			return std::move(replacement.mapped());
		}
		for (auto *window = bodyTransfers; window; window = window->previous) {
			auto product = window->bodies.extract(key);
			if (!product.empty()) {
				statistics.inferenceBodyTransfers++;
				return std::move(product.mapped());
			}
		}
		return Json::parse(bodyPayload(key));
	}

	const Json *load(const Json &reference) { return loadPayload(reference.at("payload").get_ref<const std::string &>()); }

	const Json *loadPayload(const std::string &key) {
		if (auto found = loaded.find(key); found != loaded.end())
			return &found->second;
		if (!snapshots.available(inferenceSummaryPath(directory, key)))
			return nullptr;
		auto start = Clock::now();
		auto payload = snapshots.payload(inferenceSummaryPath(directory, key));
		if (digest(payload) != key)
			throw std::runtime_error("corrupt inference summary: " + key);
		Json summary = decodeInferenceSummary(Json::parse(payload));
		statistics.inferenceSummaryUnitsLoaded++;
		statistics.inferenceSummaryLoadMilliseconds += elapsedMilliseconds(start);
		return &loaded.emplace(key, std::move(summary)).first->second;
	}

	bool retain(const Json &reference) const {
		return snapshots.available(inferenceSummaryPath(directory, reference.at("payload").get_ref<const std::string &>()));
	}

	const std::string &saveGroupingScope(const std::string &identity) {
		if (auto found = groupingScopeKeys.find(identity); found != groupingScopeKeys.end())
			return *found->second;
		auto record = groupingScopes.try_emplace(digest(identity), identity).first;
		fs::path path = programPayloadPath(directory, record->first);
		if (!recordCacheAccess(path))
			writeEntry(path, identity);
		groupingScopeKeys.emplace(record->second, &record->first);
		return record->first;
	}

	const std::string *loadGroupingScope(const std::string &key) {
		if (auto found = groupingScopes.find(key); found != groupingScopes.end())
			return &found->second;
		auto identity = readEntry(programPayloadPath(directory, key));
		if (!identity)
			return nullptr;
		if (digest(*identity) != key)
			throw std::runtime_error("corrupt grouping scope: " + key);
		auto record = groupingScopes.emplace(key, std::move(*identity)).first;
		groupingScopeKeys.emplace(record->second, &record->first);
		return &record->second;
	}

	Json
	save(const std::string &variant, const Json &summary, Json body, Json classes, Json diagnostics, const Json *previous) {
		auto start = Clock::now();
		std::string key;
		if (previous) {
			const Json *prior = load(*previous);
			if (prior && sameInferenceRecord(*prior, summary))
				key = previous->at("payload").get_ref<const std::string &>();
		}
		// Different trials can revisit an earlier state of the same invocation.
		// The index narrows candidates; only equality of the complete facts permits reuse.
		auto &candidates = summaryCandidates[{variant, summary.at("invocation").at(3).get<std::string>()}];
		if (key.empty())
			for (const auto &candidate : candidates)
				if (sameInferenceRecord(*loadPayload(candidate), summary)) {
					key = candidate;
					break;
				}
		if (key.empty()) {
			std::string payload = encodeInferenceSummary(summary).dump();
			key = digest(payload);
			statistics.inferenceSummaryUnitsEncoded++;
			fs::path path = inferenceSummaryPath(directory, key);
			if (!recordCacheAccess(path)) {
				writeEntry(path, payload);
				statistics.inferenceSummaryUnitsWritten++;
			}
			snapshots.retainProduced(path, payload);
		} else {
			republish(inferenceSummaryPath(directory, key), statistics.inferenceSummaryUnitsWritten);
		}
		if (std::ranges::find(candidates, key) == candidates.end())
			candidates.push_back(key);
		statistics.inferenceSummaryEncodeMilliseconds += elapsedMilliseconds(start);
		SymbolicInferenceUnits dependencies;
		for (const Json &target : captureSymbolicInferenceDependencies(summary))
			dependencies.emplace(target.at(0).get<std::string>(), target.at(1).get<std::string>());
		for (const Json &reference : classes)
			for (const Json &target : reference.at("symbolic_dependencies"))
				dependencies.emplace(target.at(0).get<std::string>(), target.at(1).get<std::string>());
		Json result{
			{"diagnostics", std::move(diagnostics)},
			{"body", std::move(body)},
			{"classes", std::move(classes)},
			{"payload", std::move(key)},
			{"global_inputs", summary.at("global_inputs")},
			{"symbolic_dependencies", dependencies},
			{"failed", !summary.at("failure").is_null()}
		};
		if (summary.at("failure").is_null())
			result.update(
				Json{
					{"purity", summary.at("purity")},
					{"observed_values", !summary.at("pure_values").empty()},
					{"pure_values_complete", summary.at("pure_values_complete")}
				}
			);
		return result;
	}

	Json saveClass(const Json &state) {
		auto started = Clock::now();
		statistics.inferenceClassRecordRequests++;
		if (auto found = classReferences.find(state); found != classReferences.end()) {
			statistics.inferenceClassRecordMilliseconds += elapsedMilliseconds(started);
			return found->second;
		}
		std::string payload = state.dump(), key = digest(payload);
		auto dependencies = classInstantiationDependencies(state);
		SymbolicInferenceUnits symbolic;
		if (!state.at("requests").is_null())
			for (const Json &request : state.at("requests"))
				for (const Json &parameter : request.at(0))
					collectSymbolicInferenceValue(parameter.at(2), symbolic);
		if (!recordCacheAccess(classPath(key))) {
			writeEntry(classPath(key), payload);
			statistics.inferenceClassesWritten++;
		}
		snapshots.retainProduced(classPath(key), payload);
		Json reference{{"payload", key}, {"dependencies", dependencies}, {"symbolic_dependencies", symbolic}};
		classReferences.emplace(state, reference);
		statistics.inferenceClassRecordMilliseconds += elapsedMilliseconds(started);
		return reference;
	}

  private:
	std::string_view bodyPayload(const std::string &key) const {
		auto payload = snapshots.payload(bodyPath(key));
		if (digest(payload) != key)
			throw std::runtime_error("corrupt inferred body: " + key);
		return payload;
	}
	void republish(const fs::path &path, size_t &written) {
		if (!recordCacheAccess(path)) {
			writeEntry(path, snapshots.payload(path));
			written++;
		}
	}
	void observeEntry(const fs::path &path) {
		if (snapshots.observe(path))
			(void)recordCacheAccess(path);
	}
	fs::path classPath(const std::string &key) const { return directory / ("inference-class-" + key + ".entry"); }
	fs::path bodyPath(const std::string &key) const { return directory / ("inference-body-" + key + ".entry"); }
	const fs::path &directory;
	BuildStatistics &statistics;
	BodyTransferWindow *bodyTransfers = nullptr;
	std::map<std::string, Json> replacementBodies;
	std::map<std::pair<std::string, std::string>, std::vector<std::string>> summaryCandidates;
	std::map<std::string, Json> loaded;
	IncrementalCacheSnapshots snapshots;
	std::map<std::string, Json> loadedClasses;
	std::map<Json, Json> classReferences;
	std::map<std::string, std::string> groupingScopes;
	// Views point into the immutable entries owned by groupingScopes.
	std::unordered_map<std::string_view, const std::string *> groupingScopeKeys;
};
