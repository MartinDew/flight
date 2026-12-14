include(GoogleTest)

add_executable(flight_scheduler_tests test_scheduler.cpp job_holder.cpp)
target_sources(flight_scheduler_tests PRIVATE FILE_SET CXX_MODULES FILES job_holder.cppm)
target_link_libraries(flight_scheduler_tests PRIVATE flight GTest::gtest_main)
flight_apply_flags(flight_scheduler_tests)

# PRE_TEST lists the cases when ctest runs, not at build time, so sanitizer and cross builds still build.
gtest_discover_tests(flight_scheduler_tests DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 120)

# Compile-fail checks: each target is excluded from the normal build, and the test passes only if building it fails.
# The control target must build, so a broken setup can't make every case pass vacuously.
foreach (case CONTROL RVALUE_REFERENCE NON_MOVABLE SCHEDULE_NOT_CALLABLE)
    string(TOLOWER ${case} name)
    set(target flight_compile_fail_${name})
    add_executable(${target} EXCLUDE_FROM_ALL compile_fail.cpp)
    target_link_libraries(${target} PRIVATE flight)
    if (NOT case STREQUAL "CONTROL")
        target_compile_definitions(${target} PRIVATE FLIGHT_CF_${case})
    endif ()
    add_test(NAME flight.compile_fail.${name}
            COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target ${target} --config $<CONFIG>)
    set_tests_properties(flight.compile_fail.${name} PROPERTIES RUN_SERIAL TRUE)
    if (NOT case STREQUAL "CONTROL")
        set_tests_properties(flight.compile_fail.${name} PROPERTIES WILL_FAIL TRUE)
    endif ()
endforeach ()
