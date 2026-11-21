cmake_minimum_required(VERSION 4.4)
project(flight)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(cmake/deps.cmake)

# Use `import std;` (needs the Ninja generator and a std-module-capable toolchain).
# Set after deps so third-party targets are unaffected.
set(CMAKE_CXX_MODULE_STD ON)

add_library(flight src/library.cpp
        inc/flight/library.h
        inc/flight/defs.h)

# Public headers live in inc/ (included as <flight/...>); make them available to anything that links flight.
target_include_directories(flight PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_link_libraries(flight PUBLIC max0x7ba::atomic_queue)

option(FLIGHT_BUILD_EXAMPLES "Build the flight examples" ON)

# Provides the BUILD_TESTING option and enable_testing().
include(CTest)

if (BUILD_TESTING)
    add_subdirectory(tests)
endif ()

if (FLIGHT_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif ()
