add_executable(flight_tests test_library.cpp)
target_link_libraries(flight_tests PRIVATE flight)

add_test(NAME flight.hello COMMAND flight_tests)
