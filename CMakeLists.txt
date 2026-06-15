cmake_minimum_required(VERSION 3.14)
project(executor LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
option(ENABLE_TESTING "Build tests with Catch2" OFF)

add_library(${PROJECT_NAME} src/executor.cpp src/task.cpp src/watchdog.cpp)

target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_SOURCE_DIR} src/ include/)
target_link_libraries(${PROJECT_NAME} PRIVATE pthread)

if (ENABLE_TESTING)
  enable_testing()
  include(FetchContent)
  FetchContent_Declare(Catch2 GIT_REPOSITORY https://github.com/catchorg/Catch2.git GIT_TAG v3.4.0)
  FetchContent_MakeAvailable(Catch2)
  include(Catch)

  # Tests
  file(GLOB_RECURSE TEST_SOURCES CONFIGURE_DEPENDS src/tests/*.cpp)
  add_executable(run_tests ${TEST_SOURCES} src/common.cpp)
  target_include_directories(run_tests PRIVATE ${CMAKE_SOURCE_DIR} src/ include/)
  target_link_libraries(run_tests PRIVATE ${PROJECT_NAME} Catch2::Catch2WithMain)
  catch_discover_tests(run_tests)

  # Benchmarks
  file(GLOB_RECURSE BENCHMARK_SOURCES CONFIGURE_DEPENDS src/benchmarks/*.cpp)
  add_executable(run_benchmarks ${BENCHMARK_SOURCES})
  target_link_libraries(run_benchmarks PRIVATE ${PROJECT_NAME} Catch2::Catch2WithMain)
  catch_discover_tests(run_benchmarks)

endif()