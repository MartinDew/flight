cmake_minimum_required(VERSION 4.4)
project(flight LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# One output dir so Windows finds flight.dll next to the test and example executables.
if (NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
endif ()

# Provides the BUILD_TESTING option and enable_testing(); before deps so GoogleTest is only fetched when testing.
include(CTest)

include(cmake/deps.cmake)
include(cmake/flags.cmake)

find_package(Threads REQUIRED)

# Use `import std;` (needs the Ninja generator and a std-module-capable toolchain).
# Set after deps so third-party targets are unaffected.
set(CMAKE_CXX_MODULE_STD ON)

add_library(flight)
target_sources(flight
        PRIVATE
        src/scheduler.cpp
        src/sync.cpp
        inc/flight/defs.h
        PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS src
        FILES
        src/flight.cppm
        src/assert.cppm
        src/job.cppm
        src/scheduler.cppm
        src/sync.cppm
        src/task.cppm
        src/when_all.cppm)

# Public headers live in inc/ (included as <flight/...>); make them available to anything that links flight.
target_include_directories(flight PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_link_libraries(flight PUBLIC max0x7ba::atomic_queue Threads::Threads)

# FLIGHT_API in inc/flight/defs.h: export when building shared, no decoration when static.
if (BUILD_SHARED_LIBS)
    # Default visibility, like FeatherEngine: GCC warns on coroutine frames instantiated from hidden-visibility BMIs.
    target_compile_definitions(flight PRIVATE FLIGHT_BUILD)
else ()
    target_compile_definitions(flight PUBLIC FLIGHT_STATIC)
endif ()

flight_apply_flags(flight)

option(FLIGHT_BUILD_EXAMPLES "Build the flight examples" ON)

if (BUILD_TESTING)
    add_subdirectory(tests)
endif ()

if (FLIGHT_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif ()
