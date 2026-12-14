#include "patternDefinitionTreeType.inl"

struct ClassificationWork {
	size_t unitsReused = 0;
	size_t headerOnlyUnitsReused = 0;
	size_t parametersReused = 0;
	size_t parametersRecorded = 0;
	size_t unitsInvalidated = 0;
	size_t inputUnitsReused = 0, inputUnitsBuilt = 0;
	size_t queryUnitsReused = 0;
	size_t queryUnitsBuilt = 0;
	size_t dependencyUnitsReused = 0;
	size_t edges = 0;
	size_t candidateChecks = 0;
	size_t unitsPotentiallyInvalidated = 0, unitsReactivated = 0, cascadesStopped = 0;
	double milliseconds = 0;
	double loadMilliseconds = 0, inputMilliseconds = 0, environmentMilliseconds = 0, scopeMilliseconds = 0;
	double dependencyMilliseconds = 0, restoreMilliseconds = 0, saveMilliseconds = 0;
};

class IncrementalClassification {
	enum Field {
		Path,
		Input,
		Queries,
		Provides,
		Outputs,
		Edges,
		HasCandidates,
		Environment,
		Export,
		BodyInput,
		SourceLocality,
		SourceUnit
	};
	struct Unit {
		std::string path, input, queries, provides, outputs, exportKey, bodyInput;
		Section *section;
		const Json *old = nullptr;
		bool hasCandidates = false;
		bool environment = false;
		bool selected = false;
		bool headerOnly = false;
		std::optional<bool> sourceLocality;
		const Section *sourceUnit = nullptr;
		std::vector<PatternReference *> references;
		std::vector<size_t> partialBodyEagerIndices;
		size_t referenceCount = 0;
		std::vector<size_t> edges;
	};
	struct Timer {
		ClassificationWork &work;
		double *stage = nullptr;
		Clock::time_point started = Clock::now();
		~Timer() {
			double elapsed = elapsedMilliseconds(started);
			work.milliseconds += elapsed;
			if (stage)
				*stage += elapsed;
		}
	};

  public:
	IncrementalClassification(
		ParseContext &context, IncrementalMatcherCache &cache, const Json *previous, const Json &observations,
		InitialParameterCounts &counts, ClassificationWork &work
	)
		: context(context), cache(cache), previous(previous), observations(observations), counts(counts), work(work) {}

	std::vector<Section *> select(std::unordered_set<const PatternReference *> &keepEager) {
		Timer timer{work};
		prepare();
		std::vector<Section *> result;
		if (!prior || context.options.traceExecution)
			return result;
		auto restoreStarted = Clock::now();
		for (size_t index = 0; index < units.size(); index++) {
			Unit &unit = units[index];
			Section &section = *unit.section;
			if (!eligible[index] || evaluate[index])
				continue;
			const Json &outputs = data(unit.old->at(Outputs).get_ref<const std::string &>());
			std::map<std::string, Range> bindings;
			for (const Json &output : outputs) {
				PatternDefinition *definition = section.patternDefinitions.at(output.at(0).get<size_t>());
				size_t wanted = output.at(1).get<size_t>(), index = 0;
				const auto lines = sourceOwnerLines(section);
				Range use = [&]() {
					if (!unit.headerOnly)
						return Range(lines.at(output.at(2).get<size_t>()), output.at(3).get<int>(), output.at(4).get<int>());
					PatternReference &reference = *unit.references.at(output.at(5).get<size_t>());
					const Range &range = reference.range();
					return Range(
						range.line, range.start() + static_cast<int>(reference.pattern.getLinePos(output.at(6).get<size_t>())),
						range.start() + static_cast<int>(reference.pattern.getLinePos(output.at(7).get<size_t>()))
					);
				}();
				forEachLeafElement(definition->patternElements, [&](DefinitionPatternElement &element) {
					if (index++ != wanted)
						return;
					promoteImplicitPatternParameter(context, *definition, element, use);
					bindings.emplace(element.text, use);
				});
			}
			for (const auto &[name, use] : bindings)
				requireCompilerInvariant(
					section.resolvePatternParameterBinding(context, name, use), "cached parameter has no binding"
				);
			unit.selected = true;
			validationNeeded |= dirty.contains(unit.path);
			unit.outputs = unit.old->at(Outputs).get<std::string>();
			work.unitsReused++;
			work.parametersReused += outputs.size();
			if (unit.headerOnly)
				work.headerOnlyUnitsReused++;
			else {
				result.push_back(&section);
				for (size_t referenceIndex : unit.partialBodyEagerIndices)
					keepEager.insert(unit.references.at(referenceIndex));
			}
		}
		for (Unit &unit : units)
			if (!unit.selected && context.retainedSourceOwners.contains(unit.section))
				context.materializeSourceOwnerReferences(unit.section);
		work.restoreMilliseconds += elapsedMilliseconds(restoreStarted);
		return result;
	}

	void sourceReferencesPublished(Section *section, const std::vector<PatternReference *> &references) {
		// Before preparation, the input collector will observe these references
		// directly. Reactivation afterward publishes into its existing unit.
		if (!prepared)
			return;
		Unit &unit = units.at(sectionUnits.at(section));
		requireCompilerInvariant(references.size() == unit.referenceCount, "classification source reference count changed");
		unit.references = references;
	}

	std::vector<Section *> invalidated();

	void recordOutputs() {
		Timer timer{work, &work.saveMilliseconds};
		requireCompilerInvariant(prepared, "classification boundary precedes its inputs");
		work.parametersRecorded = 0;
		for (Unit &unit : units) {
			unit.exportKey = exported(unit);
			if (unit.selected) {
				work.parametersRecorded += data(unit.outputs).size();
				work.cascadesStopped += dirty.contains(unit.path);
				continue;
			}
			Json outputs = Json::array();
			if (!unit.environment && unit.section->parent == context.mainSection && reusableResolutionSection(*unit.section))
				for (size_t definitionIndex = 0; definitionIndex < unit.section->patternDefinitions.size(); definitionIndex++) {
					PatternDefinition *definition = unit.section->patternDefinitions[definitionIndex];
					size_t leaf = 0;
					forEachLeafElement(definition->patternElements, [&](const DefinitionPatternElement &element) {
						size_t index = leaf++;
						if (!element.promotedFromVariableLike || !counts.snapshot().contains(unit.path) ||
							!counts.snapshot().at(unit.path).contains(element.text))
							return;
						const Range &use = element.firstImplicitPromotionUseRange;
						const auto lines = sourceOwnerLines(*unit.section);
						auto line = std::ranges::find(lines, use.line);
						requireCompilerInvariant(line != lines.end(), "parameter promotion has no owner source anchor");
						auto reference = std::ranges::find_if(unit.references, [&](const PatternReference *candidate) {
							const Range &range = candidate->range();
							return range.line == use.line && range.start() <= use.start() && range.end() >= use.end();
						});
						requireCompilerInvariant(
							reference != unit.references.end(), "parameter promotion has no source expression"
						);
						PatternReference &expression = **reference;
						outputs.push_back(
							Json::array(
								{definitionIndex, index, line - lines.begin(), use.start(), use.end(),
								 reference - unit.references.begin(),
								 expression.pattern.getPatternPos(use.start() - expression.range().start()),
								 expression.pattern.getPatternPos(use.end() - expression.range().start())}
							)
						);
					});
				}
			work.parametersRecorded += outputs.size();
			unit.outputs = save(std::move(outputs));
		}
		captured = true;
	}

	std::string snapshot() {
		Timer timer{work, &work.saveMilliseconds};
		requireCompilerInvariant(captured, "classification snapshot has no resolved boundary");
		Json entries = Json::array();
		for (const Unit &unit : units) {
			for (const std::string *key : {&unit.queries, &unit.provides, &unit.outputs})
				if (cache.contains(*key))
					cache.retain(*key);
				else
					requireCompilerInvariant(known.contains(*key), "classification unit was not recorded");
			entries.push_back(
				Json::array(
					{unit.path, unit.input, unit.queries, unit.provides, unit.outputs, unit.edges, unit.hasCandidates,
					 unit.environment, unit.exportKey, unit.bodyInput,
					 unit.sourceLocality ? Json(*unit.sourceLocality) : Json(nullptr),
					 unit.sourceUnit ? Json(sectionUnits.at(unit.sourceUnit)) : Json(nullptr)}
				)
			);
		}
		return cache.recordClassificationData(
			Json{
				{"units", std::move(entries)},
				{"sources", std::move(sources)},
				{"rules", std::move(rules)},
				{"zero_width_functions", zeroWidthFunctions}
			}
		);
	}

  private:
	std::string save(Json value) {
		std::string key = cache.recordClassificationData(value);
		known.try_emplace(key, std::move(value));
		return key;
	}
	const Json &data(const std::string &key) {
		auto found = known.find(key);
		if (found != known.end())
			return found->second;
		auto restored = cache.restoreClassificationData(key);
		requireCompilerInvariant(restored.has_value(), "classification topology lost a referenced unit");
		return known.emplace(key, std::move(*restored)).first->second;
	}
	bool sameBody(const std::string &path) const {
		const Json &before = previous->at("all_function_projection").at("matcher_projection").at("bodies");
		return before.contains(path) && before.at(path) == counts.bodies().at(path);
	}
	bool canReuse(Unit &unit);
	bool unchangedSourceInputs(const Unit &unit) const;
	std::string classificationBodyInput(const Unit &unit) const;
	std::string exported(const Unit &unit) const;
	void preparePropagation(std::vector<std::vector<size_t>> reverse, const std::vector<bool> &inputsChanged);
	static std::string encoded(std::string_view text) { return llvm::toHex(llvm::StringRef(text), true); }
	static std::array<SectionType, 2> queryTrees(const PatternReference &reference) {
		// Captures can contain function calls even when the outer lookup uses
		// another tree, such as a custom section header.
		return {reference.patternType, SectionType::Function};
	}
	std::string declarationInput(const Unit &unit) const {
		const Section &section = *unit.section;
		Json definitions = Json::array();
		for (PatternDefinition *definition : section.patternDefinitions) {
			// File-local visibility belongs to the declaration's interface, even
			// when an imported patterns block moves without changing its text.
			Json source = section.isLocal ? Json(definition->range.line->sourceFile->uri) : Json(nullptr);
			if (definition->hasPrebuiltPatternElements) {
				definitions.push_back(
					Json::array({std::move(source), resolvedDefinitionElements(definition->patternElements)})
				);
				continue;
			}
			Json promoted = Json::array();
			size_t index = 0;
			forEachLeafElement(definition->patternElements, [&](const DefinitionPatternElement &element) {
				if (element.promotedFromVariableLike)
					promoted.push_back(index);
				index++;
			});
			// The source and configured parser determine every authored element;
			// only explicit body references may have promoted a word at this point.
			definitions.push_back(
				Json::array({std::move(source), std::string(definition->range.subString), std::move(promoted)})
			);
		}
		return Json::array({unit.path, std::move(definitions), section.isLocal, section.isFlex, section.isExposed,
							section.isConversion, section.isImplicitConversion, static_cast<int>(section.returnContract),
							section.beforePatterns, section.afterPatterns, static_cast<int>(section.associativity),
							section.dataSection ? Json(section.dataSection->declarationParameter) : Json(nullptr),
							section.dataFieldOwner ? sectionIdentity(*section.dataFieldOwner) : Json(nullptr)})
			.dump();
	}
	Json provided(const Unit &unit) const {
		std::set<std::pair<std::vector<std::string>, size_t>> paths;
		for (const PatternDefinition *definition : unit.section->patternDefinitions)
			for (const auto &path : canonicalPatternPaths(definition->patternElements)) {
				std::set<std::string> required;
				for (const DefinitionPatternElement &element : path) {
					if (element.type == PatternElement::Type::Variable ||
						(unit.section->canPromoteImplicitParameter(*definition, element) &&
						 unit.section->variableLikeCounts.at(element.text) != 0))
						continue;
					if (element.type == PatternElement::Type::VariableLike)
						required.insert(encoded(element.text));
					else
						for (size_t index = 0; index < element.text.size(); index++)
							if (!std::isspace(static_cast<unsigned char>(element.text[index])))
								required.insert(encoded(std::string_view(element.text).substr(index, 1)));
				}
				paths.emplace(std::vector<std::string>(required.begin(), required.end()), matcherTokenCount(path));
			}
		return paths;
	}
	Json queried(const Unit &unit) const {
		std::unordered_set<std::string_view> literals;
		std::set<std::string> result;
		std::set<int> types;
		Json sources = Json::object();
		size_t capacity = 0;
		for (const PatternReference *reference : unit.references) {
			size_t referenceCapacity = matcherTokenCount(reference->patternElements);
			for (SectionType type : queryTrees(*reference)) {
				types.insert(static_cast<int>(type));
				sources[reference->range().line->sourceFile->uri][std::to_string(static_cast<int>(type))] = true;
			}
			addMatcherStartLiterals(reference->pattern.text, literals);
			if (reference->expression)
				for (size_t index = 0; index < reference->expression.argumentCount(); index++)
					if (auto spelling = numericPatternArgumentSpelling(reference, index)) {
						size_t numericTokens = matcherTokenCount(getPatternElements(*spelling));
						if (numericTokens > 1)
							referenceCapacity += numericTokens - 1;
						std::unordered_set<std::string_view> numeric;
						addMatcherStartLiterals(*spelling, numeric);
						for (std::string_view literal : numeric)
							result.insert(encoded(literal));
					}
			capacity = std::max(capacity, referenceCapacity);
		}
		for (std::string_view literal : literals)
			result.insert(encoded(literal));
		return Json{
			{"types", std::move(types)},
			{"sources", std::move(sources)},
			{"literals", std::move(result)},
			{"capacity", capacity},
			{"unbounded", zeroWidthFunctions}
		};
	}
	bool couldReadQueries(const Json &queries, const Unit &reader, const Unit &target) {
		if (reader.referenceCount == 0)
			return false;
		SectionType treeType = definitionPatternTreeType(target.section);
		const Json &types = queries.at("types");
		if (!std::binary_search(types.begin(), types.end(), Json(static_cast<int>(treeType))))
			return false;
		work.candidateChecks++;
		const Json &paths = data(target.provides);
		const Json &literals = queries.at("literals");
		for (const Json &path : paths)
			if ((queries.at("unbounded").get<bool>() || path.at(1).get<size_t>() <= queries.at("capacity").get<size_t>()) &&
				std::ranges::all_of(path.at(0), [&](const Json &literal) {
				return std::binary_search(literals.begin(), literals.end(), literal);
			})) {
				if (!target.section->isLocal)
					return true;
				for (const auto &[sourceUri, sourceTypes] : queries.at("sources").items()) {
					if (!sourceTypes.contains(std::to_string(static_cast<int>(treeType))))
						continue;
					const lsp::SourceFile *source = nullptr;
					for (const auto &[_, file] : context.importedFiles)
						if (file->uri == sourceUri) {
							source = file;
							break;
						}
					requireCompilerInvariant(source, "classification query lost its imported source");
					if (std::ranges::any_of(target.section->patternDefinitions, [&](const PatternDefinition *definition) {
						return isPatternDefinitionVisibleFromSource(*definition, *source);
					}))
						return true;
				}
				return false;
			}
		return false;
	}
	bool couldRead(const Unit &unit, const Unit &target) { return couldReadQueries(data(unit.queries), unit, target); }

	void prepare();
	void prepareEnvironments();
	void dependencies();
	ParseContext &context;
	IncrementalMatcherCache &cache;
	const Json *previous;
	const Json &observations;
	InitialParameterCounts &counts;
	ClassificationWork &work;
	bool prepared = false, captured = false;
	std::optional<Json> prior;
	std::vector<Unit> units;
	std::unordered_map<std::string, size_t> indices;
	std::unordered_map<const Section *, size_t> sectionUnits;
	std::unordered_map<const Section *, size_t> environmentUnits;
	std::unordered_map<std::string, const Json *> oldUnits;
	std::unordered_map<std::string, Json> known;
	std::unordered_set<std::string> dirty;
	std::vector<std::vector<size_t>> reverseEdges, components;
	std::vector<size_t> componentOf;
	std::vector<bool> eligible, evaluate;
	std::vector<std::string> observedExports;
	bool removedExportsObserved = false;
	bool validationNeeded = false;
	bool zeroWidthFunctions = false;
	Json sources, rules;
};

#include "incrementalClassificationGraph.inl"
#include "incrementalClassificationInputs.inl"
#include "incrementalClassificationPropagation.inl"
#include "incrementalClassificationScopes.inl"
