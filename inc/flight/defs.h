#pragma once

// FLIGHT_API controls symbol visibility for the flight library. CMake defines FLIGHT_BUILD when building it shared
// and FLIGHT_STATIC (propagated to users) when building it static.
#if defined(FLIGHT_STATIC)
#define FLIGHT_API
#elif defined(_WIN32) || defined(__CYGWIN__)
#if defined(FLIGHT_BUILD)
#define FLIGHT_API __declspec(dllexport)
#else
#define FLIGHT_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define FLIGHT_API __attribute__((visibility("default")))
#else
#define FLIGHT_API
#endif
