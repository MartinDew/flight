export module flight:assert;

import std;

export namespace flight {

inline void
fassert(bool condition, std::string_view message, std::source_location loc = std::source_location::current()) {
	if (!condition) {
		std::println(std::cerr, "Assertion failed ({}:{}) : {}", loc.file_name(), loc.line(), message);
		std::terminate();
	}
}

inline void fassert(bool condition, std::source_location loc = std::source_location::current()) {
	if (!condition) {
		std::println(std::cerr, "Assertion failed ({}:{})", loc.file_name(), loc.line());
		std::terminate();
	}
}

} //namespace flight
