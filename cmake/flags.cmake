# Warning and sanitizer flags, mirroring FeatherEngine's xmake/modules/feather_flags.lua.
# Applied per target so third-party code (atomic_queue) keeps its own flags.

option(FLIGHT_ENABLE_SANITIZERS "Build Debug with AddressSanitizer + UndefinedBehaviorSanitizer (non-MSVC)" OFF)
option(FLIGHT_ENABLE_TSAN "Build with ThreadSanitizer (non-MSVC); can't be combined with FLIGHT_ENABLE_SANITIZERS" OFF)

if (FLIGHT_ENABLE_SANITIZERS AND FLIGHT_ENABLE_TSAN)
    message(FATAL_ERROR "FLIGHT_ENABLE_SANITIZERS and FLIGHT_ENABLE_TSAN are mutually exclusive")
endif ()

function(flight_apply_flags target)
    if (MSVC)
        # clang-cl also sets MSVC; it takes the same /W4 spelling.
        # /EHsc explicitly: a CMAKE_CXX_FLAGS override drops CMake's default, leaving exceptions off.
        target_compile_options(${target} PRIVATE /W4 /wd4100 /permissive- /Zc:__cplusplus /EHsc)
        return()
    endif ()

    target_compile_options(${target} PRIVATE -Wall -Wextra -pedantic -Wno-unused-parameter)

    if (FLIGHT_ENABLE_SANITIZERS)
        target_compile_options(${target} PRIVATE $<$<CONFIG:Debug>:-fsanitize=address,undefined -fno-omit-frame-pointer>)
        target_link_options(${target} PUBLIC $<$<CONFIG:Debug>:-fsanitize=address,undefined>)
    elseif (FLIGHT_ENABLE_TSAN)
        target_compile_options(${target} PRIVATE -fsanitize=thread -fno-omit-frame-pointer)
        target_link_options(${target} PUBLIC -fsanitize=thread)
    endif ()
endfunction()
