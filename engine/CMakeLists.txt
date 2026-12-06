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
FetchContent_Declare(
  nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
)
FetchContent_MakeAvailable(googletest nlohmann_json)

# ZeroMQ: libzmq (the C library) and cppzmq (header-only C++ wrapper). Like
# nlohmann_json, both stay an implementation detail of src/zmq_edge.cpp and
# never appear in public headers.
set(ZMQ_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WITH_PERF_TOOL OFF CACHE BOOL "" FORCE)
set(WITH_DOCS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(BUILD_STATIC ON CACHE BOOL "" FORCE)
set(CPPZMQ_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  libzmq
  URL https://github.com/zeromq/libzmq/releases/download/v4.3.5/zeromq-4.3.5.tar.gz
)
FetchContent_Declare(
  cppzmq
  URL https://github.com/zeromq/cppzmq/archive/refs/tags/v4.10.0.tar.gz
)
# libzmq 4.3.5 declares a cmake_minimum_required older than CMake 4 accepts
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
FetchContent_MakeAvailable(libzmq cppzmq)
unset(CMAKE_POLICY_VERSION_MINIMUM)

# zmq headers are third-party: compile them as system headers so our
# -Werror warning set applies to our code only
foreach(zmq_target libzmq-static cppzmq-static)
  set_target_properties(${zmq_target} PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
    $<TARGET_PROPERTY:${zmq_target},INTERFACE_INCLUDE_DIRECTORIES>)
endforeach()

set(CONDOR_WARNINGS -Wall -Wextra -Wpedantic -Werror)

add_library(engine_core
  src/version.cpp
  src/money.cpp
  src/enums.cpp
  src/mock_gateway.cpp
  src/state_machine.cpp
  src/risk.cpp
  src/order_book.cpp
  src/positions.cpp
  src/engine.cpp
  src/zmq_edge.cpp
)

# json and zmq stay an implementation detail: they are used only inside .cpp
# files, never in public headers
target_link_libraries(engine_core PRIVATE nlohmann_json::nlohmann_json cppzmq-static)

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
  tests/events_test.cpp
  tests/state_machine_test.cpp
  tests/risk_test.cpp
  tests/order_book_test.cpp
  tests/positions_test.cpp
  tests/engine_test.cpp
  tests/mock_gateway_test.cpp
  tests/zmq_edge_test.cpp
)
# tests assert on serialized payloads, so they parse JSON too; the socket
# loopback test drives a raw PUSH socket
target_link_libraries(engine_tests PRIVATE engine_core GTest::gtest_main
                      nlohmann_json::nlohmann_json cppzmq-static)
target_compile_options(engine_tests PRIVATE ${CONDOR_WARNINGS})
target_compile_definitions(engine_tests PRIVATE
  CONDOR_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")

include(GoogleTest)
gtest_discover_tests(engine_tests)

