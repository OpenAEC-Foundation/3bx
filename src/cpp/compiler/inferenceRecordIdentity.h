#pragma once
#include <algorithm>
#include <bit>
#include <charconv>
#include <nlohmann/json.hpp>
#include <string_view>
#include <utility>

namespace dynlex::incremental {
using Json = nlohmann::json;

// Compare the values which determine serialized record bytes. JSON's numeric
// equality also equates integral floats and wraps large unsigned integers.
inline bool sameInferenceRecord(const Json &left, const Json &right) {
	if (left.type() != right.type()) {
		if (left.type() == Json::value_t::number_integer && right.is_number_unsigned())
			return std::cmp_equal(left.get<int64_t>(), right.get<uint64_t>());
		if (left.is_number_unsigned() && right.type() == Json::value_t::number_integer)
			return std::cmp_equal(left.get<uint64_t>(), right.get<int64_t>());
		return false;
	}
	if (left.is_object()) {
		const auto &a = left.get_ref<const Json::object_t &>(), &b = right.get_ref<const Json::object_t &>();
		return std::ranges::equal(a, b, [](const auto &x, const auto &y) {
			return x.first == y.first && sameInferenceRecord(x.second, y.second);
		});
	}
	if (left.is_array())
		return std::ranges::equal(left, right, sameInferenceRecord);
	if (left.is_number_float())
		return std::bit_cast<uint64_t>(left.get<double>()) == std::bit_cast<uint64_t>(right.get<double>());
	return left == right;
}

// Match a fresh body against the canonical JSON already owned by its cache
// snapshot. Stop at the first differing token without materializing another tree.
class StoredInferenceBody {
  public:
	explicit StoredInferenceBody(std::string_view bytes) : remaining(bytes) {}

	bool matches(const Json &body) { return value(body) && remaining.empty(); }

  private:
	bool consume(std::string_view token) {
		if (!remaining.starts_with(token))
			return false;
		remaining.remove_prefix(token.size());
		return true;
	}
	bool string(const std::string &text) {
		// In the common case the stored string has no escapes. Its closing
		// quote determines the boundary even when the candidate contains quotes.
		if (!remaining.starts_with('"'))
			return false;
		auto contents = remaining.substr(1);
		size_t end = contents.find_first_of(R"(\")");
		if (end == std::string_view::npos)
			return false;
		if (contents[end] == '\\')
			return consume(Json(text).dump());
		if (contents.substr(0, end) != text)
			return false;
		remaining.remove_prefix(end + 2);
		return true;
	}
	template <typename T> bool integer(T expected) {
		T stored;
		auto parsed = std::from_chars(remaining.data(), remaining.data() + remaining.size(), stored);
		if (parsed.ec != std::errc{} || stored != expected)
			return false;
		remaining.remove_prefix(parsed.ptr - remaining.data());
		return true;
	}
	bool value(const Json &current) {
		switch (current.type()) {
		case Json::value_t::string:
			return string(current.get_ref<const std::string &>());
		case Json::value_t::number_integer:
			return integer(current.get<int64_t>());
		case Json::value_t::number_unsigned:
			return integer(current.get<uint64_t>());
		case Json::value_t::boolean:
			return consume(current.get<bool>() ? "true" : "false");
		case Json::value_t::null:
			return consume("null");
		case Json::value_t::object:
		case Json::value_t::array: {
			const bool object = current.is_object();
			if (!consume(object ? "{" : "["))
				return false;
			for (auto it = current.begin(); it != current.end(); ++it) {
				if (it != current.begin() && !consume(","))
					return false;
				if (object && (!string(it.key()) || !consume(":")))
					return false;
				if (!value(*it))
					return false;
			}
			return consume(object ? "}" : "]");
		}
		default:
			return consume(current.dump());
		}
	}
	std::string_view remaining;
};
} // namespace dynlex::incremental
