//
// Created by mrtndew on 2026-11-21.
//

#ifndef FLIGHT_DEFS_H
#define FLIGHT_DEFS_H

// FLIGHT_API controls symbol visibility for the flight library.
//
// - Building the library itself: define FLIGHT_BUILD (exports symbols).
// - Using the library from outside: leave FLIGHT_BUILD undefined (imports symbols).
// - Building/linking statically: define FLIGHT_STATIC (no decoration).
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

#endif //FLIGHT_DEFS_H
