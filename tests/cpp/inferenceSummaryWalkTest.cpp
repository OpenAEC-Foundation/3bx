#include "compiler/inferenceRecordIdentity.h"
#include "compiler/inferenceSummaryTypes.h"
#include <cstdlib>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
thread_local bool countAllocations = false;
thread_local size_t allocatedBytes = 0;
using Json = nlohmann::json;

void require(bool condition) {
	if (!condition)
		throw std::runtime_error("inference summary type traversal changed");
}
} // namespace

void *operator new(size_t size) {
	if (countAllocations)
		allocatedBytes += size;
	if (void *result = std::malloc(size ? size : 1))
		return result;
	throw std::bad_alloc();
}
void *operator new[](size_t size) { return ::operator new(size); }
void operator delete(void *pointer) noexcept { std::free(pointer); }
void operator delete[](void *pointer) noexcept { std::free(pointer); }
void operator delete(void *pointer, size_t) noexcept { std::free(pointer); }
void operator delete[](void *pointer, size_t) noexcept { std::free(pointer); }

void testInferenceSummaryWalk() {
	// Parsing a payload can change the integer tag. Signed zero, integral
	// floats and the extreme integer values still have distinct cache bytes.
	const Json scalars = Json::array(
		{-1, UINT64_MAX, 0, 0u, -0.0, 0.0, 1.0, 1, nullptr, true, false, "café", "a\\b", "a\tb", "a\"b", Json::array()}
	);
	for (const Json &a : scalars)
		for (const Json &b : scalars) {
			Json left{{"facts", Json::array({a})}}, right{{"facts", Json::array({b})}};
			bool same = left.dump() == right.dump();
			require(dynlex::incremental::sameInferenceRecord(left, right) == same);
			require(dynlex::incremental::StoredInferenceBody(left.dump()).matches(right) == same);
		}

	Json scope{
		{"owner", "owner"},
		{"argument_types", Json::array({"scope"})},
		{"compile_time_parameters",
		 Json::array({Json::array(
			 {"value", Json::array({"type", "scope-value", Json::array({nullptr, Json::array({"scope-layout"})})})}
		 )})}
	};
	Json provenance{
		{"targets", Json::array({Json::array({nullptr, Json{{"parent", scope}, {"site", "site"}, {"iteration", 0}}})})},
		{"null", false},
		{"unknown", false},
		{"static", false}
	};
	Json summary{
		{"argument_types", Json::array({"argument"})},
		{"compile_time_parameters",
		 Json::array(
			 {Json::array({"value", Json::array({"constraint", Json::array({nullptr, Json::array({"constraint-layout"})})})})}
		 )},
		{"global_effects",
		 Json{
			 {"writes", Json{{"value", provenance}}},
			 {"constants",
			  Json{
				  {"value", Json::array({"type", "global-constant", Json::array({nullptr, Json::array({"global-layout"})})})}
			  }},
			 {"escaped", provenance},
			 {"accessed", Json::array({"value"})},
			 {"taken", Json::array()}
		 }},
		{"parameters",
		 Json{
			 {"types", Json{{"a", "parameter"}}},
			 {"outputs", Json{{"b", "output"}}},
			 {"constants",
			  Json{{"c", Json::array({"function", "owner", 0, 0, Json::array({"function-argument"}), "function-result"})}}},
			 {"required_compile_time", Json::array({"c"})}
		 }},
		{"pure_values",
		 Json::array({Json::array(
			 {Json::array({Json::array({"type", "pure-argument", Json::array({nullptr, Json::array({"pure-layout"})})})}),
			  Json::array({"text", "unchanged"})}
		 )})},
		{"return_provenance", provenance},
		{"return_type", "return"},
		{"unrelated_payload", std::string(1024 * 1024, 'x')}
	};
	const std::vector<std::string> expected{
		"argument",
		"constraint-layout",
		"scope",
		"scope-value",
		"scope-layout",
		"global-constant",
		"global-layout",
		"scope",
		"scope-value",
		"scope-layout",
		"parameter",
		"output",
		"function-argument",
		"function-result",
		"pure-argument",
		"pure-layout",
		"scope",
		"scope-value",
		"scope-layout",
		"return"
	};
	size_t visited = 0;
	allocatedBytes = 0;
	countAllocations = true;
	dynlex::incremental::forEachInferenceSummaryType(summary, [&](const Json &type) {
		require(visited < expected.size() && type.get_ref<const std::string &>() == expected[visited]);
		++visited;
	});
	countAllocations = false;
	require(visited == expected.size());
	if (allocatedBytes)
		throw std::runtime_error(
			"read-only inference summary traversal allocated " + std::to_string(allocatedBytes) + " bytes"
		);

	size_t mapped = 0;
	Json encoded = dynlex::incremental::remapInferenceSummaryTypes(summary, [&](const Json &type) {
		require(type == expected.at(mapped));
		return mapped++;
	});
	size_t restored = 0;
	Json decoded = dynlex::incremental::remapInferenceSummaryTypes(encoded, [&](const Json &index) {
		require(index == restored);
		return expected.at(restored++);
	});
	require(mapped == expected.size() && restored == expected.size() && decoded == summary);
}
