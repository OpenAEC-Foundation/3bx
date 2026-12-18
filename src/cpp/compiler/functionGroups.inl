// Run on normalized declarations. The transform belongs to the source file,
// while the section it calls is resolved in the ordinary DynLex pattern tree.
namespace {

struct FunctionGroup {
	Range header;
	int depth;
	bool local;
	std::string_view transform;
	bool hasMember = false;
};

struct GroupParameter {
	std::string name;
	std::string pack;
	size_t start, end;
};

class FunctionGroupExpansion {
  public:
	explicit FunctionGroupExpansion(ParseContext &context) : context(context) {}

	bool run() {
		output.reserve(context.codeLines.size());
		if (context.sourceTransformHooks)
			lexical.reserve(context.codeLines.size());
		for (size_t i = 0; i < context.codeLines.size(); ++i) {
			CodeLine *line = context.codeLines[i];
			const SyntaxConfig &syntax = syntaxConfigForSourceFile(context, line->sourceFile);
			SectionLineSyntax lex =
				context.sourceTransformHooks ? context.sourceTransformHooks->sectionLines[i] : sectionLineSyntax(*line, syntax);
			if (line->rightTrimmedText.empty()) {
				emit(line, lex);
				continue;
			}
			auto indent = line->rightTrimmedText.substr(0, lex.patternStart);
			auto measured = measureIndent(indentation, indent);
			int depth = measured.physicalIndentLevel + line->logicalIndentOffset;
			auto &stack = groups[line->sourceFile];
			while (!stack.empty() && stack.back().depth >= depth) {
				if (!stack.back().hasMember)
					return invalidMember(stack.back().header);
				stack.pop_back();
			}
			auto text = line->rightTrimmedText.substr(lex.patternStart, lex.patternLength);
			bool member = !stack.empty() && depth == stack.back().depth + 1;
			if (!stack.empty() && !member && !stack.back().hasMember)
				return invalidMember(stack.back().header);
			if (member)
				stack.back().hasMember = true;
			if (lex.opensSection && line->definitionShorthand == DefinitionShorthand::None) {
				bool local = text == syntax.localFunctionGroup;
				std::string_view transform;
				if (auto clause = extractDirectiveArgument(text, syntax.localFunctionGroupTransform)) {
					local = true;
					transform = *clause;
				} else if (auto clause = extractDirectiveArgument(text, syntax.functionGroup))
					transform = *clause;
				else if (auto clause = extractDirectiveArgument(text, syntax.shortFunctionGroup))
					transform = *clause;
				if (local || !transform.empty()) {
					Range header(line, text);
					context.addSourceToken(header, ParseContext::SourceTokenKind::Keyword);
					stack.push_back({header, depth, local, transform});
					continue;
				}
			}
			if (stack.empty()) {
				emit(line, lex);
				continue;
			}
			// Remove only group indentation. Preserve original source columns
			// even when a group or one of its members is an inline section.
			size_t remove = std::min(indent.size(), stack.size() * indentation.indentString.size());
			size_t physical = std::min(stack.size(), static_cast<size_t>(measured.physicalIndentLevel));
			LogicalLineBuilder builder(context, *line);
			builder.appendSource(remove, line->rightTrimmedText.size());
			bool inlineBodyFollows = line->inlineBodyFollows;
			line = builder.finish(
				indent.substr(remove), line->logicalIndentOffset - int(stack.size() - physical), line->definitionShorthand,
				line->synthetic
			);
			line->inlineBodyFollows = inlineBodyFollows;
			lex.patternStart -= remove;
			if (member) {
				if (!lex.opensSection)
					return invalidMember(Range(line, textFrom(*line, lex)));
				if (!expandMember(line, lex, stack, syntax))
					return false;
			}
			emit(line, lex);
		}
		for (const auto &[_, stack] : groups)
			if (!stack.empty() && !stack.back().hasMember)
				return invalidMember(stack.back().header);
		context.codeLines = std::move(output);
		if (context.sourceTransformHooks)
			context.sourceTransformHooks->sectionLines = std::move(lexical);
		return true;
	}

  private:
	ParseContext &context;
	IndentData indentation;
	std::unordered_map<lsp::SourceFile *, std::vector<FunctionGroup>> groups;
	std::vector<CodeLine *> output;
	std::vector<SectionLineSyntax> lexical;

	static std::string_view textFrom(const CodeLine &line, SectionLineSyntax lex) {
		return line.rightTrimmedText.substr(lex.patternStart, lex.patternLength);
	}

	void emit(CodeLine *line, SectionLineSyntax lex) {
		output.push_back(line);
		if (context.sourceTransformHooks)
			lexical.push_back(lex);
	}

	bool invalidMember(Range range) {
		context.addDiagnostic(Diagnostic(context, Diagnostic::Level::Error, "expected grouped function", range));
		return false;
	}

	bool
	expandMember(CodeLine *line, SectionLineSyntax lex, const std::vector<FunctionGroup> &stack, const SyntaxConfig &syntax) {
		auto pattern = textFrom(*line, lex);
		if (line->definitionShorthand == DefinitionShorthand::None) {
			bool isFlex = false;
			std::string_view keyword;
			while (true) {
				keyword = pattern.substr(0, pattern.find_first_of(" \t"));
				if (keyword != syntax.localName && keyword != syntax.publicName && keyword != syntax.flexName &&
					keyword != syntax.exposedName && keyword != syntax.implicitName)
					break;
				isFlex = isFlex || keyword == syntax.flexName;
				pattern = trimSourceIndent(pattern.substr(keyword.size()));
			}
			auto explicitPattern = extractDirectiveArgument(pattern, syntax.functionName);
			if (explicitPattern || keyword == syntax.functionName)
				pattern = explicitPattern.value_or(std::string_view{});
			else if (!isFlex || keyword == syntax.sectionName || keyword == syntax.className ||
					 keyword == syntax.conversionName)
				return invalidMember(Range(line, pattern));
		}
		line->groupedLocal = std::ranges::any_of(stack, &FunctionGroup::local);
		std::vector<std::string> sections;
		std::vector<GroupParameter> parameters;
		for (auto &group : stack) {
			if (group.transform.empty())
				continue;
			if (line->definitionShorthand != DefinitionShorthand::Action &&
				(line->definitionShorthand != DefinitionShorthand::None || pattern.empty())) {
				context.addDiagnostic(
					Diagnostic(context, Diagnostic::Level::Error, "expected grouped action", Range(line, textFrom(*line, lex)))
				);
				return false;
			}
			if (!bind(group, syntax, parameters, sections.emplace_back()))
				return false;
		}
		if (sections.empty())
			return true;
		return makeOverload(line, lex, syntax, pattern, parameters, sections);
	}

	bool bind(
		const FunctionGroup &group, const SyntaxConfig &syntax, std::vector<GroupParameter> &parameters, std::string &section
	) {
		auto text = group.transform;
		size_t start = 0;
		const auto previous = parameters.size();
		auto missingName = [&]() {
			context.addDiagnostic(Diagnostic(
				context, Diagnostic::Level::Error, "expected group binding", group.header, "binding", syntax.groupBinding
			));
			return false;
		};
		for (size_t cursor = 0; cursor < text.size();) {
			size_t at = text.find(syntax.groupBinding, cursor);
			if (at == text.npos)
				break;
			cursor = at + syntax.groupBinding.size();
			if ((at && text[at - 1] != ' ') || (cursor < text.size() && text[cursor] != ' '))
				continue;
			size_t nameStart = text.find_first_not_of(' ', cursor);
			if (nameStart == text.npos)
				return missingName();
			size_t end = nameStart;
			while (end < text.size() && sourceWordCharacter(text[end]))
				++end;
			if (end == nameStart)
				return missingName();
			auto name = text.substr(nameStart, end - nameStart);
			if (std::ranges::find(parameters, name, &GroupParameter::name) != parameters.end()) {
				context.addDiagnostic(
					Diagnostic(context, Diagnostic::Level::Error, "duplicate group parameter", group.header, "name", name)
				);
				return false;
			}
			auto &parameter = parameters.emplace_back(
				std::string(name), "group arguments " + std::to_string(parameters.size()), text.npos, text.npos
			);
			section += text.substr(start, nameStart - start);
			section += "{" + parameter.name + "} " + syntax.groupSource + " " + parameter.pack;
			start = cursor = end;
		}
		if (parameters.size() == previous)
			return missingName();
		section += text.substr(start);
		return true;
	}

	bool makeOverload(
		CodeLine *line, SectionLineSyntax lex, const SyntaxConfig &syntax, std::string_view pattern,
		std::vector<GroupParameter> &parameters, const std::vector<std::string> &sections
	) {
		Range range(line, pattern);
		std::vector<DefinitionPatternElement> elements;
		if (!parsePatternElements(context, range, pattern, elements))
			return false;
		std::string call;
		std::vector<std::string> shared;
		for (const auto &element : elements) {
			bool capture = element.type == PatternElement::Variable;
			bool candidate = capture || (element.type == PatternElement::VariableLike && !element.isExplicitLiteral);
			auto found = std::ranges::find(parameters, element.text, &GroupParameter::name);
			if (element.type == PatternElement::Choice || element.isArgumentPack) {
				context.addDiagnostic(Diagnostic(context, Diagnostic::Level::Error, "expected grouped action", range));
				return false;
			}
			if (candidate && found != parameters.end() && found->start == pattern.npos) {
				found->start = capture ? pattern.rfind('{', element.startPos) : element.startPos;
				found->end = capture ? pattern.find('}', element.startPos) + 1 : element.startPos + element.text.size();
				call += element.text;
			} else if (capture) {
				std::string temporary = "group input " + std::to_string(shared.size());
				shared.push_back("@intrinsic(\"store\", {" + temporary + "}, " + element.text + ")");
				call += temporary;
			} else
				call += element.text;
		}
		std::ranges::sort(parameters, {}, &GroupParameter::start);
		size_t cursor = 0;
		std::string grouped;
		for (const auto &parameter : parameters) {
			if (parameter.start == pattern.npos) {
				context.addDiagnostic(
					Diagnostic(context, Diagnostic::Level::Error, "unknown group parameter", range, "name", parameter.name)
				);
				return false;
			}
			grouped += pattern.substr(cursor, parameter.start - cursor);
			// A scalar prefix must reach the next pack before a nested
			// conjunction can consume its arguments as one expression.
			if (&parameter != &parameters.back())
				grouped += "[{" + parameter.pack + "}|{arguments:" + parameter.pack + "}]";
			else
				grouped += "{arguments:" + parameter.pack + "}";
			cursor = parameter.end;
		}
		grouped += pattern.substr(cursor);
		auto generate = [&](const std::string &text, int level) {
			LogicalLineBuilder builder(context, *line);
			builder.appendSource(0, lex.patternStart);
			builder.appendSynthetic(text, range.start());
			auto result = builder.finish(
				line->rightTrimmedText.substr(0, lex.patternStart), line->logicalIndentOffset + level,
				DefinitionShorthand::None, true
			);
			emit(result, sectionLineSyntax(*result, syntax));
			return result;
		};
		generate(syntax.functionName + " " + grouped + syntax.sectionOpener, 0)->groupedLocal = line->groupedLocal;
		generate(syntax.replacementSectionName + syntax.sectionOpener, 1);
		for (const auto &input : shared)
			generate(input, 2);
		int level = 2;
		for (const auto &section : sections)
			generate(section + syntax.sectionOpener, level++);
		generate(call, level);
		return true;
	}
};
} // namespace
