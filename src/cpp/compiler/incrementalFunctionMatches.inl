template <typename Visitor> void forEachInferenceSourceScope(const Section &section, const Visitor &visit) {
	visit(section);
	for (const Section *child : section.children)
		if (child->patternDefinitions.empty() && !hasCodegenSectionIdentity(*child))
			forEachInferenceSourceScope(*child, visit);
}

template <typename Visitor> void forEachInferenceSourceReference(const Section &section, const Visitor &visit) {
	forEachInferenceSourceScope(section, [&](const Section &scope) {
		for (PatternReference *reference : scope.patternReferences)
			visit(reference);
	});
}

std::string sourceMatchInputs(const Json &projection, const std::string &path) {
	std::string products;
	for (const auto &[kind, outputs] : std::array{
			 std::pair{'M', &projection.at("matches")},
			 std::pair{'U', &projection.at("matcher_projection").at("source_match_results")}
		 })
		if (auto result = outputs->find(path); result != outputs->end()) {
			products.push_back(kind);
			products += result->get_ref<const std::string &>();
		}
	return products;
}

// Stream the canonical JSON used by the on-disk fingerprint. Object members
// follow Json's sorted key order. A trie node has one immutable path during
// projection, even when many nested matches refer to it.
class ResolvedMatchWriter {
  public:
	explicit ResolvedMatchWriter(const std::map<const Section *, std::string> &paths) : paths(paths) {}

	std::string fingerprint(const PatternReference &reference) {
		bytes.clear();
		bytes += '[';
		string(reference.pattern.text);
		bytes += ',';
		number(static_cast<int>(reference.patternType));
		bytes += ',';
		number(static_cast<int>(reference.purpose));
		bytes += ',';
		if (reference.match)
			match(*reference.match);
		else {
			bytes += "null";
			if (reference.patternElements.size() == 1 &&
				reference.patternElements.front().type == PatternElement::Type::Variable) {
				bytes += ',';
				string(reference.patternElements.front().text);
			}
		}
		bytes += ']';
		return digest(bytes);
	}

  private:
	template <class T> void number(T value) {
		char buffer[std::numeric_limits<T>::digits10 + 3];
		auto result = std::to_chars(std::begin(buffer), std::end(buffer), value);
		bytes.append(buffer, result.ptr);
	}

	void string(std::string_view value) {
		// Delegate escaping and UTF-8 validation to the cache's JSON codec.
		if (std::ranges::any_of(value, [](unsigned char ch) {
			return ch < 0x20 || ch >= 0x80 || ch == '"' || ch == '\\';
		})) {
			bytes += Json(value).dump();
			return;
		}
		bytes += '"';
		bytes += value;
		bytes += '"';
	}

	template <typename Range, typename Write> void array(const Range &values, Write write) {
		bytes += '[';
		bool first = true;
		for (const auto &value : values) {
			if (!first)
				bytes += ',';
			first = false;
			write(value);
		}
		bytes += ']';
	}

	void node(const PatternTreeNode *value) {
		auto [entry, added] = nodePaths.try_emplace(value);
		if (added) {
			Json path = Json::array();
			for (auto *current = value; current && current->parentNode; current = current->parentNode)
				path.push_back(Json::array({static_cast<int>(current->type), current->text, current->isArgumentPack}));
			std::reverse(path.begin(), path.end());
			entry->second = path.dump();
		}
		bytes += entry->second;
	}

	void match(const PatternMatch &value) {
		bytes += R"({"arguments":)";
		array(value.orderedArguments, [&](const MatchedArgument &argument) {
			bytes += '[';
			number(argument.argumentIndex);
			bytes += ',';
			number(static_cast<int>(argument.kind));
			bytes += ',';
			number(argument.itemIndex);
			bytes += argument.isPackElement ? ",true," : ",false,";
			if (argument.expression) {
				Range range = argument.expression.range();
				bytes += '[';
				number(range.start());
				bytes += ',';
				number(range.end());
				bytes += ',';
				string(range.subString);
				bytes += ']';
			} else
				bytes += "null";
			bytes += ']';
		});
		bytes += R"(,"children":)";
		array(value.subMatches, [&](const PatternMatch &child) {
			match(child);
		});
		bytes += R"(,"definitions":)";
		array(value.matchingDefinitions, [&](const PatternDefinition *definition) {
			auto [entry, added] = definitions.try_emplace(definition);
			if (added)
				entry->second = Json::array({paths.at(definition->section), definition->toString()}).dump();
			bytes += entry->second;
		});
		bytes += R"(,"end":)";
		node(value.matchedEndNode);
		bytes += R"(,"finish":)";
		number(value.lineEndPos);
		bytes += R"(,"literals":)";
		array(value.acceptedLiterals, [&](const AcceptedLiteralMatch &literal) {
			node(literal.node);
		});
		bytes += R"(,"passed":)";
		array(value.nodesPassed, [&](const PatternTreeNode *passed) {
			node(passed);
		});
		bytes += R"(,"start":)";
		number(value.lineStartPos);
		bytes += R"(,"variables":)";
		array(value.discoveredVariables, [&](const VariableMatch &variable) {
			bytes += '[';
			string(variable.name);
			bytes += ',';
			number(variable.lineStartPos);
			bytes += ',';
			number(variable.lineEndPos);
			bytes += ']';
		});
		bytes += '}';
	}

	const std::map<const Section *, std::string> &paths;
	std::unordered_map<const PatternTreeNode *, std::string> nodePaths;
	std::unordered_map<const PatternDefinition *, std::string> definitions;
	std::string bytes;
};

struct ResolvedReferenceMatches {
	std::string fingerprint;
	std::string entries;
};

ResolvedReferenceMatches resolvedReferenceMatches(
	const std::vector<PatternReference *> &references, const std::map<const Section *, std::string> &paths,
	IncrementalMatcherCache &matcherCache, const Json *priorEntries, const Json *priorFingerprint, size_t *reused
) {
	auto oldEntries = priorEntries ? matcherCache.restoreReferenceKeys(priorEntries->get_ref<const std::string &>()) : nullptr;
	auto oldIdentities =
		priorFingerprint ? matcherCache.restoreMatchIdentities(priorFingerprint->get_ref<const std::string &>()) : std::nullopt;
	std::unordered_map<std::string_view, size_t> priorByKey;
	if (oldEntries && oldIdentities) {
		requireCompilerInvariant(oldEntries->size() == oldIdentities->size(), "cached match identities have different shapes");
		for (size_t index = 0; index < oldEntries->size(); index++) {
			const auto &entry = oldEntries->at(index);
			if (entry.finalKey.empty())
				continue;
			auto [found, inserted] = priorByKey.emplace(entry.finalKey, index);
			if (!inserted) {
				const auto &other = oldEntries->at(found->second);
				requireCompilerInvariant(
					oldIdentities->at(found->second) == oldIdentities->at(index) && other.pattern == entry.pattern &&
						other.patternType == entry.patternType && other.purpose == entry.purpose,
					"identical matcher keys have different resolved references"
				);
			}
		}
	}
	std::vector<std::string> newIdentities;
	std::vector<std::string_view> identities;
	newIdentities.reserve(references.size());
	identities.reserve(references.size());
	ResolvedMatchWriter writer(paths);
	for (const PatternReference *reference : references) {
		std::optional<std::string_view> key = reference->match ? matcherCache.resultKey(reference) : std::nullopt;
		auto old = key ? priorByKey.find(*key) : priorByKey.end();
		if (old != priorByKey.end()) {
			const auto &saved = oldEntries->at(old->second);
			if (saved.pattern == reference->pattern.text && saved.patternType == static_cast<int>(reference->patternType) &&
				saved.purpose == static_cast<int>(reference->purpose)) {
				identities.push_back(oldIdentities->at(old->second));
				if (reused)
					(*reused)++;
				continue;
			}
		}
		newIdentities.push_back(writer.fingerprint(*reference));
		identities.push_back(newIdentities.back());
	}
	return {matcherCache.recordMatchIdentities(identities), matcherCache.recordReferenceKeys(references)};
}

ResolvedReferenceMatches resolvedProjectionMatches(
	const std::vector<PatternReference *> &references, const std::map<const Section *, std::string> &paths,
	IncrementalMatcherCache &matcherCache, const std::string &path, const Json *prior, size_t *reused
) {
	const Json *entries = prior && prior->at("match_entries").contains(path) ? &prior->at("match_entries").at(path) : nullptr;
	return resolvedReferenceMatches(
		references, paths, matcherCache, entries, entries ? &prior->at("matches").at(path) : nullptr, reused
	);
}

bool compatibleFunctionProjection(const Json &prior, const Json &current) {
	if (current.at("declarations") == prior.at("declarations") &&
		sourceProjectionsEqual(current.at("sources"), prior.at("sources")) && current.at("inactive") == prior.at("inactive"))
		return true;
	return current.at("ambient_declarations") == prior.at("ambient_declarations") &&
		   sourceProjectionsEqual(current.at("ambient_sources"), prior.at("ambient_sources"));
}

bool compatibleGlobalFreeProjection(const Json &prior, const Json &current) {
	return current.at("ambient_declarations") == prior.at("ambient_declarations") &&
		   sourceProjectionsEqual(current.at("ambient_nonexecution_sources"), prior.at("ambient_nonexecution_sources"));
}

// Resolution units are independent of native function emission: flexes, section
// declarations and class bodies also own references and lexical bindings.
bool reusableResolutionSection(const Section &section) {
	return (!section.patternDefinitions.empty() || section.type == SectionType::Retain ||
			section.type == SectionType::Release) &&
		   !containsNestedDefinition(section);
}

const std::vector<IncrementalMatcherCache::ReferenceMatchKeys> *
savedReferenceKeys(const Json &projection, IncrementalMatcherCache &matcherCache, const std::string &path) {
	const Json &overrides = projection.at("matcher_projection").at("match_overrides");
	if (overrides.contains(path))
		return matcherCache.restoreReferenceKeys(overrides.at(path).get_ref<const std::string &>());
	if (projection.at("match_entries").contains(path))
		return matcherCache.restoreReferenceKeys(projection.at("match_entries").at(path).get_ref<const std::string &>());
	const Json &outlines = projection.at("matcher_projection").at("on_demand_outlines");
	return outlines.contains(path) ? matcherCache.restoreReferenceKeys(outlines.at(path).get_ref<const std::string &>())
								   : nullptr;
}
