# ArduinoJson is fetched by hermes_protocol, which test/CMakeLists.txt adds first.
add_executable(maatje_protocol_tests
  MaatjeProtocolTest.cpp
  MaatjeOfflineTest.cpp
  PetOtaVersionTest.cpp
  MaatjeChatsTest.cpp
  ${REPO_ROOT}/src/activities/apps/maatje/MaatjeProtocol.cpp
  ${REPO_ROOT}/src/activities/apps/maatje/MaatjeOffline.cpp
  ${REPO_ROOT}/src/activities/apps/maatje/MaatjeChats.cpp
)
target_include_directories(maatje_protocol_tests PRIVATE ${REPO_ROOT}/src/activities/apps/maatje ${REPO_ROOT}/src/network)
target_link_libraries(maatje_protocol_tests PRIVATE crosspoint_test_common ArduinoJson GTest::gtest_main)
gtest_discover_tests(maatje_protocol_tests)
