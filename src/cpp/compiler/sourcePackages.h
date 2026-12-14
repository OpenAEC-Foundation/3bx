#pragma once

#include "parseContext.h"
#include <optional>
#include <string>
#include <string_view>

struct PackageImport {
	std::string path;
	std::string root;
};

bool isInstalledPackageSource(std::string_view canonicalPath);

// A handled import must not continue through the filesystem search paths.
bool resolvePackageImport(
	const std::string &requested, const std::string &importer, ParseContext &context, lsp::FileSystem &files,
	std::optional<PackageImport> &resolved, bool &handled, Range site
);
