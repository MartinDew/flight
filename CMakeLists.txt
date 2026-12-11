cmake_minimum_required(VERSION 4.4)

# CMake 4.4 gates `import std` behind this per-release UUID, read when CXX is enabled; 4.5 made it stable.
if (CMAKE_VERSION VERSION_LESS 4.5 AND NOT CMAKE_EXPERIMENTAL_CXX_IMPORT_STD)
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "f35a9ac6-8463-4d38-8eec-5d6008153e7d")
endif ()
project(flight VERSION 0.1.1 LANGUAGES CXX)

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
        PUBLIC
        FILE_SET HEADERS
        BASE_DIRS inc
        FILES
        inc/flight/defs.h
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
add_library(flight::flight ALIAS flight)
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

option(FLIGHT_INSTALL "Generate install rules and the flight CMake package" ${PROJECT_IS_TOP_LEVEL})

if (FLIGHT_INSTALL)
    include(GNUInstallDirs)
    include(CMakePackageConfigHelpers)

    set(FLIGHT_INSTALL_CMAKEDIR ${CMAKE_INSTALL_LIBDIR}/cmake/flight)

    install(TARGETS flight
            EXPORT flightTargets
            FILE_SET HEADERS
            FILE_SET CXX_MODULES DESTINATION ${CMAKE_INSTALL_LIBDIR}/cxx/miu/flight)
    install(EXPORT flightTargets
            NAMESPACE flight::
            DESTINATION ${FLIGHT_INSTALL_CMAKEDIR}
            CXX_MODULES_DIRECTORY cxx-modules)

    write_basic_package_version_file(
            ${CMAKE_CURRENT_BINARY_DIR}/flightConfigVersion.cmake
            COMPATIBILITY SameMajorVersion)
    configure_package_config_file(
            ${CMAKE_CURRENT_SOURCE_DIR}/cmake/flightConfig.cmake.in
            ${CMAKE_CURRENT_BINARY_DIR}/flightConfig.cmake
            INSTALL_DESTINATION ${FLIGHT_INSTALL_CMAKEDIR})
    install(FILES
            ${CMAKE_CURRENT_BINARY_DIR}/flightConfig.cmake
            ${CMAKE_CURRENT_BINARY_DIR}/flightConfigVersion.cmake
            DESTINATION ${FLIGHT_INSTALL_CMAKEDIR})
endif ()
