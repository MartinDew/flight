include(FetchContent)

# atomic_queue: only downloaded if find_package(atomic_queue) fails.
FetchContent_Declare(
        atomic_queue
        GIT_REPOSITORY https://github.com/max0x7ba/atomic_queue.git
        GIT_TAG v1.9.4
        GIT_SHALLOW TRUE
        FIND_PACKAGE_ARGS NAMES atomic_queue CONFIG
)

# A fetched copy needs install rules, or flight's exported target would reference an unexported dependency.
set(ATOMIC_QUEUE_ENABLE_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(atomic_queue)

# Upstream's alias is max0x7ba::atomic_queue; an installed package exports atomic_queue::atomic_queue instead
# (an alias can't be aliased, so a fetched copy's real target comes first).
if (NOT TARGET max0x7ba::atomic_queue)
    if (TARGET atomic_queue)
        add_library(max0x7ba::atomic_queue ALIAS atomic_queue)
    elseif (TARGET atomic_queue::atomic_queue)
        add_library(max0x7ba::atomic_queue ALIAS atomic_queue::atomic_queue)
    endif ()
endif ()

# GoogleTest: tests only. Always built from source: a system copy may use another standard library (libstdc++ vs
# libc++) or lack the sanitizer flags.
if (BUILD_TESTING)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    # Match the MSVC runtime flight uses (/MD), or test executables fail to link.
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
            googletest
            GIT_REPOSITORY https://github.com/google/googletest.git
            GIT_TAG v1.18.0
            GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(googletest)
endif ()
