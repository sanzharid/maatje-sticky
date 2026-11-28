# ArduinoJson is fetched by hermes_protocol, which test/CMakeLists.txt adds first.
add_executable(maatje_protocol_tests
  MaatjeProtocolTest.cpp
  ${REPO_ROOT}/src/activities/apps/maatje/MaatjeProtocol.cpp
)
target_include_directories(maatje_protocol_tests PRIVATE ${REPO_ROOT}/src/activities/apps/maatje)
target_link_libraries(maatje_protocol_tests PRIVATE crosspoint_test_common ArduinoJson GTest::gtest_main)
gtest_discover_tests(maatje_protocol_tests)
