#pragma once
#include "lsp/fileSystem.h"
#include "range.h"
#include <optional>
#include <string>
#include <string_view>

struct ParseContext;
struct SyntaxConfig;
enum class SourceLoadPurpose;

// Records the complete input closure, including unsuccessful resolution probes.
class RunFileSystem final : public lsp::FileSystem {
  public:
	explicit RunFileSystem(ParseContext &parent) : parent(parent) {}
	lsp::SourceFile *getFile(const std::string &path, lsp::FileReadPurpose purpose) override;

  private:
	ParseContext &parent;
};

struct RunDirective {
	std::string_view keyword;
	std::string_view argument;
	std::string_view filePath() const;
};

std::optional<RunDirective> findRunDirective(std::string_view text, const SyntaxConfig &syntax);
bool prepareRunProgram(
	ParseContext &parent, const std::string &path, const std::string &resolutionRoot, Range site, SourceLoadPurpose purpose
);
std::string runProgramCall(const std::string &path);
bool linkRunPrograms(ParseContext &parent);
