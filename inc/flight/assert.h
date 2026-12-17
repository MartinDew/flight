#pragma once

#include <cstdio>
#include <exception>

// Always-on assertion: prints the location and message, then terminates. A macro so __FILE__ and __LINE__ name the
// caller, and so it expands in module interfaces without exporting anything. No variadics: MSVC's default
// preprocessor lacks __VA_OPT__.
#define FLIGHT_ASSERT(condition, message)                                                                              \
	do {                                                                                                               \
		if (!(condition)) {                                                                                            \
			std::fprintf(stderr, "Assertion failed (%s:%d) : %s\n", __FILE__, __LINE__, message);                      \
			std::terminate();                                                                                          \
		}                                                                                                              \
	}                                                                                                                  \
	while (false)
