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
  src/replay.cpp
  src/zmq_edge.cpp
  src/ibkr_order_flow.cpp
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
  tests/replay_test.cpp
  tests/zmq_edge_test.cpp
  tests/ibkr_order_flow_test.cpp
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

# ---- IBKR gateway (opt-in) ----------------------------------------------------
# Needs the IB TWS API C++ client and Intel's decimal library; both are pulled
# into engine/third_party/ (git-ignored) by scripts/fetch_tws_api.sh.
option(CONDOR_WITH_IBKR "Build the IBKR gateway (run scripts/fetch_tws_api.sh first)" OFF)
if(CONDOR_WITH_IBKR)
  set(CONDOR_TWS_API_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/twsapi"
      CACHE PATH "Directory containing the TWS API client/ sources")
  set(CONDOR_INTEL_BID_LIB "${CMAKE_CURRENT_SOURCE_DIR}/third_party/intelbid/libbid.a"
      CACHE FILEPATH "Intel RDFP decimal static library")
  file(GLOB TWSAPI_SOURCES "${CONDOR_TWS_API_DIR}/client/*.cpp")
  if(NOT TWSAPI_SOURCES)
    message(FATAL_ERROR
      "CONDOR_WITH_IBKR=ON but ${CONDOR_TWS_API_DIR}/client has no sources - run scripts/fetch_tws_api.sh")
  endif()

  # The 10.x client ships protoc-3.12-generated message code; only the 3.12.x
  # runtime accepts it (3.20 and 21.x both raised the generated-code floor).
  set(protobuf_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(protobuf_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  set(protobuf_INSTALL OFF CACHE BOOL "" FORCE)
  set(protobuf_WITH_ZLIB OFF CACHE BOOL "" FORCE)
  set(protobuf_BUILD_PROTOC_BINARIES OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    protobuf
    URL https://github.com/protocolbuffers/protobuf/archive/refs/tags/v3.12.4.tar.gz
    SOURCE_SUBDIR cmake  # 3.x keeps its CMakeLists there
    PATCH_COMMAND ""
  )
  set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
  FetchContent_MakeAvailable(protobuf)
  unset(CMAKE_POLICY_VERSION_MINIMUM)

  file(GLOB TWSAPI_PB_SOURCES "${CONDOR_TWS_API_DIR}/client/protobufUnix/*.pb.cc")
  add_library(twsapi_client STATIC ${TWSAPI_SOURCES} ${TWSAPI_PB_SOURCES})
  # third-party code: its headers compile as system headers, its own warnings stay off
  target_include_directories(twsapi_client SYSTEM PUBLIC
    "${CONDOR_TWS_API_DIR}/client" "${CONDOR_TWS_API_DIR}/client/protobufUnix")
  target_link_libraries(twsapi_client PUBLIC "${CONDOR_INTEL_BID_LIB}" protobuf::libprotobuf)
  target_compile_options(twsapi_client PRIVATE -w)

  target_sources(engine_core PRIVATE src/ibkr_gateway.cpp)
  target_compile_definitions(engine PRIVATE CONDOR_WITH_IBKR)
  target_link_libraries(engine_core PRIVATE twsapi_client)
  target_sources(engine_tests PRIVATE tests/ibkr_gateway_test.cpp)
  target_link_libraries(engine_tests PRIVATE twsapi_client)
endif()

