#pragma once

#include <cstdio>
#include <exception>

// Always-on assertion: prints the location and message, then terminates. A macro so __FILE__ and __LINE__ name the
// caller, and so it expands in module interfaces without exporting anything.
#define FLIGHT_ASSERT(condition, ...)                                                                                  \
	do {                                                                                                               \
		if (!(condition)) {                                                                                            \
			std::fprintf(                                                                                              \
					stderr,                                                                                            \
					"Assertion failed (%s:%d)" __VA_OPT__(" : %s") "\n",                                               \
					__FILE__,                                                                                          \
					__LINE__ __VA_OPT__(, __VA_ARGS__)                                                                 \
			);                                                                                                         \
			std::terminate();                                                                                          \
		}                                                                                                              \
	}                                                                                                                  \
	while (false)
