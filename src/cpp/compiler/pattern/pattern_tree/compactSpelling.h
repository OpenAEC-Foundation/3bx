#pragma once

#include <cctype>
#include <string_view>

inline size_t compactDecimalPrefix(std::string_view text) {
	size_t length = 0;
	while (length < text.size() && std::isdigit(static_cast<unsigned char>(text[length])))
		++length;
	return length;
}

// A declaration can consume the letter run before an adjacent decimal capture.
inline size_t compactLiteralPrefix(std::string_view text) {
	size_t length = 0;
	while (length < text.size() && std::isalpha(static_cast<unsigned char>(text[length])))
		++length;
	if (length != 0 && length < text.size() && std::isdigit(static_cast<unsigned char>(text[length])))
		return length;
	return 0;
}
