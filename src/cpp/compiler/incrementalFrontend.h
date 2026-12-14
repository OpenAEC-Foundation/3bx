#pragma once
#include "parsedSyntaxProducts.h"
#include <string>

struct FrontendMatcherProducts;

// Pointer-free syntax and match snapshots are shared by editor analysis and
// interactive builds. No parse trees or LLVM state survive through these slots.
struct IncrementalFrontendResult {
	std::shared_ptr<const FrontendMatcherProducts> matcherProducts = {};
	size_t matcherComputations = 0, matcherHits = 0, matcherBytes = 0;
	ParsedSyntaxResult syntax{};
};

IncrementalFrontendResult
compileIncrementalFrontend(const std::string &uri, ParseContext &context, const IncrementalFrontendResult *previous);
