template <typename Visit> void forEachSemanticLine(const lsp::SourceFile &source, std::string_view commentPrefix, Visit visit) {
	for (int lineIndex = 0; lineIndex < source.lineCount(); lineIndex++) {
		std::string_view text = source.getLineWithTerminator(lineIndex);
		std::string_view line = sourceCodeWithoutComment(text, commentPrefix);
		// The source loader checks the reserved argument byte even in comments.
		if (text.substr(line.size()).contains(argumentChar))
			line = source.getLine(lineIndex);
		if (!line.empty())
			visit(line, lineIndex);
	}
}

std::string semanticSourceDigest(const lsp::SourceFile &source, std::string_view commentPrefix) {
	std::string semantic;
	semantic.reserve(source.content.size());
	forEachSemanticLine(source, commentPrefix, [&](std::string_view line, int) {
		semantic.append(line);
		semantic.push_back('\n');
	});
	return digest(semantic);
}

std::vector<int> semanticLineNumbers(const lsp::SourceFile &source, std::string_view commentPrefix) {
	std::vector<int> lines;
	forEachSemanticLine(source, commentPrefix, [&](std::string_view, int index) {
		lines.push_back(index);
	});
	return lines;
}

Json configuredMessageRecord(const ConfiguredDiagnosticMessage &message) {
	Json nested = Json::array();
	for (const ConfiguredDiagnosticMessage &replacement : message.nestedPlaceholders)
		nested.push_back(configuredMessageRecord(replacement));
	return Json{
		{"key", message.key},
		{"variant", message.variant},
		{"internal", message.internal},
		{"placeholders", message.placeholders},
		{"name", message.placeholderName},
		{"nested", std::move(nested)}
	};
}

ConfiguredDiagnosticMessage restoreConfiguredMessage(const Json &record) {
	ConfiguredDiagnosticMessage message{
		record.at("key").get<std::string>(),
		record.at("variant").get<std::string>(),
		record.at("placeholders").get<std::vector<std::pair<std::string, std::string>>>(),
		record.at("internal").get<bool>(),
		record.at("name").get<std::string>(),
		{}
	};
	for (const Json &nested : record.at("nested"))
		message.nestedPlaceholders.push_back(restoreConfiguredMessage(nested));
	return message;
}

Json cachedDiagnosticText(std::string_view text, const std::shared_ptr<const ConfiguredDiagnosticMessage> &configured) {
	return Json{{"text", text}, {"configured", configured ? configuredMessageRecord(*configured) : Json(nullptr)}};
}

std::string renderCachedDiagnosticText(const ParseContext &context, const Json &record) {
	if (record.at("configured").is_null())
		return record.at("text").get<std::string>();
	return renderConfiguredDiagnosticMessage(context, restoreConfiguredMessage(record.at("configured")));
}

Json captureDiagnosticRange(
	const ParseContext &context, const Range &range, std::set<std::string> &sources,
	std::unordered_map<const lsp::SourceFile *, std::vector<int>> &lineNumbers
) {
	Json record{{"text", range.toString()}, {"source", nullptr}};
	SourceLocation start = range.sourceStart();
	SourceLocation end = range.sourceEnd();
	if (end.sourceFile)
		sources.insert(end.sourceFile->uri);
	if (!start.sourceFile)
		return record;
	const lsp::SourceFile *source = start.sourceFile;
	sources.insert(source->uri);
	auto [found, inserted] = lineNumbers.try_emplace(source);
	if (inserted) {
		const std::string &prefix =
			source->isInternal ? context.builtinSyntax.commentPrefix : context.projectSyntax.commentPrefix;
		found->second = semanticLineNumbers(*source, prefix);
	}
	auto line = std::lower_bound(found->second.begin(), found->second.end(), start.sourceFileLineIndex);
	int ordinal =
		line != found->second.end() && *line == start.sourceFileLineIndex ? static_cast<int>(line - found->second.begin()) : -1;
	record["source"] = source->uri;
	record["ordinal"] = ordinal;
	record["start_column"] = start.column;
	record["end_column"] = end.column;
	return record;
}

Json captureCachedDiagnostics(const ParseContext &context, std::string &rendered, std::set<std::string> &sources) {
	Json records = Json::array();
	std::unordered_map<const lsp::SourceFile *, std::vector<int>> lineNumbers;
	for (const Diagnostic &diagnostic : context.diagnostics) {
		Json related = Json::array();
		for (const RelatedInfo &note : diagnostic.relatedInfo)
			related.push_back(
				Json{
					{"message", cachedDiagnosticText(note.message, note.configuredMessage)},
					{"range", captureDiagnosticRange(context, note.range, sources, lineNumbers)}
				}
			);
		records.push_back(
			Json{
				{"level", enumToString(diagnostic.level)},
				{"message", cachedDiagnosticText(diagnostic.message, diagnostic.configuredMessage)},
				{"range", captureDiagnosticRange(context, diagnostic.range, sources, lineNumbers)},
				{"related", std::move(related)}
			}
		);
		rendered += diagnostic.toString();
		rendered.push_back('\n');
	}
	return records;
}

// Resolution reuse can suppress diagnostics from the skipped body, not from
// unrelated definitions which happen to share its source file. Include enclosing
// definitions and note locations so a nested diagnostic cannot escape its unit.
Json captureFrontendDiagnosticUnits(const ParseContext &context) {
	Json units = Json::object();
	auto capture = [&](const Range &range) {
		if (!range.line)
			return; // Diagnostics without source positions belong to outer stages.
		Section *scope = range.line->sectionOpening ? range.line->sectionOpening : range.section();
		for (; scope; scope = scope->parent)
			if (!scope->patternDefinitions.empty())
				units[digest(sectionIdentity(*scope).dump())] = true;
	};
	for (const Diagnostic &diagnostic : context.diagnostics) {
		capture(diagnostic.range);
		for (const RelatedInfo &note : diagnostic.relatedInfo)
			capture(note.range);
	}
	return units;
}

std::optional<std::string> renderCachedRange(
	const Json &record, RecordingFileSystem &files, const Json &prefixes, const std::set<std::string> &changedSources,
	std::unordered_map<std::string, std::vector<int>> &lineNumbers
) {
	if (record.at("source").is_null())
		return record.at("text").get<std::string>();
	const std::string &uri = record.at("source").get_ref<const std::string &>();
	if (!changedSources.contains(uri))
		return record.at("text").get<std::string>();
	int ordinal = record.at("ordinal").get<int>();
	if (ordinal < 0)
		return std::nullopt;
	auto found = lineNumbers.find(uri);
	if (found == lineNumbers.end()) {
		lsp::SourceFile *source = files.cachedFile(uri);
		requireCompilerInvariant(source != nullptr, "cached diagnostic source disappeared");
		const std::string &prefix = source->isInternal ? prefixes.at("builtin").get_ref<const std::string &>()
													   : prefixes.at("project").get_ref<const std::string &>();
		found = lineNumbers.emplace(uri, semanticLineNumbers(*source, prefix)).first;
	}
	requireCompilerInvariant(
		static_cast<size_t>(ordinal) < found->second.size(), "semantically equal diagnostic source lost a code line"
	);
	return pathutil::toDisplayPath(uri) + ":" + std::to_string(found->second[ordinal] + 1) + ":" +
		   std::to_string(record.at("start_column").get<int>() + 1) + "-" +
		   std::to_string(record.at("end_column").get<int>() + 1);
}

std::optional<std::string> renderCachedDiagnostics(
	const Json &previous, RecordingFileSystem &files, const ParseContext &context, const std::set<std::string> &changedSources
) {
	std::unordered_map<std::string, std::vector<int>> lineNumbers;
	std::string rendered;
	for (const Json &diagnostic : previous.at("diagnostic_records")) {
		std::optional<std::string> range =
			renderCachedRange(diagnostic.at("range"), files, previous.at("comment_prefixes"), changedSources, lineNumbers);
		if (!range)
			return std::nullopt;
		rendered += *range + ": " + diagnostic.at("level").get<std::string>() + ": " +
					renderCachedDiagnosticText(context, diagnostic.at("message"));
		for (const Json &note : diagnostic.at("related")) {
			range = renderCachedRange(note.at("range"), files, previous.at("comment_prefixes"), changedSources, lineNumbers);
			if (!range)
				return std::nullopt;
			rendered += "\n  note: " + renderCachedDiagnosticText(context, note.at("message")) + " " + *range;
		}
		rendered.push_back('\n');
	}
	return rendered;
}

void recordSemanticSources(Json &result, RecordingFileSystem &files, const ParseContext &context) {
	std::set<std::string> previousRunInputs;
	if (context.mainSourceFile || !result.contains("run_inputs"))
		result["run_inputs"] = context.runInputPaths;
	else
		result.at("run_inputs").get_to(previousRunInputs);
	const auto &runInputs = context.mainSourceFile ? context.runInputPaths : previousRunInputs;
	result["comment_prefixes"] =
		Json{{"builtin", context.builtinSyntax.commentPrefix}, {"project", context.projectSyntax.commentPrefix}};
	result["configuration_files"] = files.configurationObservations;
	result["syntax_structure"] =
		Json::array({context.builtinSyntax.nonMessageIdentity, context.projectSyntax.nonMessageIdentity});
	for (auto &[path, observation] : result["files"].items()) {
		if (observation.is_null() || fs::path(path).extension() != ".dl" || runInputs.contains(path))
			continue;
		lsp::SourceFile *file = files.cachedFile(path);
		if (!file)
			throw std::runtime_error("recorded source disappeared: " + path);
		const std::string &prefix =
			file->isInternal ? context.builtinSyntax.commentPrefix : context.projectSyntax.commentPrefix;
		observation["semantic"] = semanticSourceDigest(*file, prefix);
	}
}

void recordFailureDiagnostics(Json &result, RecordingFileSystem &files, const ParseContext &context) {
	std::string diagnostics;
	std::set<std::string> sources;
	result["files"] = files.observations;
	result["diagnostic_records"] = captureCachedDiagnostics(context, diagnostics, sources);
	result["diagnostics"] = std::move(diagnostics);
	result["diagnostic_sources"] = std::move(sources);
	recordSemanticSources(result, files, context);
}
