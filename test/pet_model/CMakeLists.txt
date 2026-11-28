add_executable(pet_model_tests
  PetModelTest.cpp
  ${REPO_ROOT}/src/activities/pet/PetModel.cpp
)
target_include_directories(pet_model_tests PRIVATE ${REPO_ROOT}/src/activities/pet)
target_link_libraries(pet_model_tests PRIVATE GTest::gtest_main)
gtest_discover_tests(pet_model_tests)
