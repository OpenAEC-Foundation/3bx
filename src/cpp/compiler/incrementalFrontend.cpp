#include "incrementalFrontend.h"
#include "compiler.h"
#include "incrementalMatcherCache.h"
#include "llvm/ADT/ScopeExit.h"

struct FrontendMatcherProducts {
	IncrementalMatcherCache::MemorySnapshot snapshot;
	bool complete = false;
	std::shared_ptr<const FrontendMatcherProducts> lastComplete;
};

IncrementalFrontendResult
compileIncrementalFrontend(const std::string &uri, ParseContext &context, const IncrementalFrontendResult *previous) {
	IncrementalFrontendResult result;
	const auto *saved = previous ? previous->matcherProducts.get() : nullptr;
	IncrementalMatcherCache matcher(context, saved ? &saved->snapshot : nullptr);
	std::unique_ptr<IncrementalMatcherCache> completeMatcher;
	if (saved && saved->lastComplete)
		completeMatcher = std::make_unique<IncrementalMatcherCache>(context, &saved->lastComplete->snapshot);
	context.reuseMatcherResult = [&](PatternReference *reference, MatchOptions options, MatchDependencies *dependencies) {
		auto match = matcher.reuse(reference, options, dependencies);
		if (match || !completeMatcher)
			return match;
		match = completeMatcher->reuse(reference, options, dependencies);
		if (match)
			matcher.record(reference, options, *match, dependencies);
		return match;
	};
	context.recordMatcherResult = [&](PatternReference *reference, MatchOptions options, const PatternMatch *match,
									  const MatchDependencies *dependencies) {
		result.matcherComputations++;
		matcher.record(reference, options, match, dependencies);
	};
	context.commitMatcherResult = [&](PatternReference &reference) {
		matcher.commit(reference);
	};
	auto detach = llvm::scope_exit([&]() {
		context.reuseMatcherResult = {};
		context.recordMatcherResult = {};
		context.commitMatcherResult = {};
	});
	result.syntax = compileWithParsedSyntaxProducts(context, previous ? previous->syntax.products : nullptr, [&] {
		return compile(uri, context);
	});
	bool complete = result.syntax.success;
	// Keep only queries used by this analysis. A failed analysis also retains
	// the last complete product set, without chaining historical failed lookups.
	auto products = std::make_shared<FrontendMatcherProducts>();
	products->complete = complete;
	if (!complete && saved)
		products->lastComplete = saved->complete ? previous->matcherProducts : saved->lastComplete;
	result.matcherHits = matcher.hits() + (completeMatcher ? completeMatcher->hits() : 0);
	products->snapshot = std::move(matcher).takeMemorySnapshot();
	result.matcherBytes = products->snapshot.bytes;
	if (products->lastComplete)
		result.matcherBytes += products->lastComplete->snapshot.bytes;
	result.matcherProducts = std::move(products);
	return result;
}
