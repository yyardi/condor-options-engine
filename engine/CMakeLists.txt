cmake_minimum_required(VERSION 3.14)
project(condor)

# requires at least C++20
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/03597a01ee50ed33e9dfd640b249b4be3799d395.zip
)
# For Windows: Prevent overriding the parent project's compiler/linker settings
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

set(CONDOR_WARNINGS -Wall -Wextra -Wpedantic -Werror)

add_library(engine_core
  src/version.cpp
  src/money.cpp
  src/enums.cpp
)



target_include_directories(engine_core PUBLIC include)
target_compile_options(engine_core PRIVATE ${CONDOR_WARNINGS})

add_executable(engine src/main.cpp)
target_link_libraries(engine PRIVATE engine_core)
target_compile_options(engine PRIVATE ${CONDOR_WARNINGS})


enable_testing()
add_executable(engine_tests
  tests/version_test.cpp
  tests/money_test.cpp
  tests/enums_test.cpp
  tests/types_test.cpp
)
target_link_libraries(engine_tests PRIVATE engine_core GTest::gtest_main)
target_compile_options(engine_tests PRIVATE ${CONDOR_WARNINGS})

include(GoogleTest)
gtest_discover_tests(engine_tests)

