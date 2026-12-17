cmake_minimum_required(VERSION 3.24)
project(govwatch LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# ---------------------------------------------------------------------------
# Third-party code: pinned release tarballs, verified by SHA-256 so a
# compromised mirror or tag rewrite fails the build instead of shipping.
# ---------------------------------------------------------------------------
include(FetchContent)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
  URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa)

set(SECP256K1_ENABLE_MODULE_RECOVERY ON CACHE BOOL "" FORCE)
set(SECP256K1_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SECP256K1_BUILD_EXHAUSTIVE_TESTS OFF CACHE BOOL "" FORCE)
set(SECP256K1_BUILD_BENCHMARK OFF CACHE BOOL "" FORCE)
set(SECP256K1_BUILD_CTIME_TESTS OFF CACHE BOOL "" FORCE)
set(SECP256K1_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SECP256K1_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(secp256k1
  URL https://github.com/bitcoin-core/secp256k1/releases/download/v0.8.0/libsecp256k1-0.8.0.tar.gz
  URL_HASH SHA256=dd685546f9e717b9adde329acd5a4cd8083d40f710fdb0a603ee5a83f908132b)

FetchContent_MakeAvailable(json secp256k1)

find_package(CURL 7.85 REQUIRED)
find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------
# Hardening flags (stack protector, fortify, full RELRO, PIE).
# ---------------------------------------------------------------------------
set(GW_WARN -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
set(GW_HARDEN -fstack-protector-strong -fPIE)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  list(APPEND GW_HARDEN -D_FORTIFY_SOURCE=3 -fstack-clash-protection)
  set(GW_LINK_HARDEN -pie -Wl,-z,relro,-z,now -Wl,-z,noexecstack)
endif()

add_library(govwatch_core STATIC
  src/classifier.cpp
  src/config.cpp
  src/crypto/keccak.cpp
  src/engine.cpp
  src/http.cpp
  src/hyperliquid.cpp
  src/notifier.cpp
  src/sources/discourse.cpp
  src/sources/snapshot.cpp
  src/sources/source.cpp
  src/state.cpp
  src/util.cpp)
target_include_directories(govwatch_core PUBLIC src)
target_compile_options(govwatch_core PRIVATE ${GW_WARN} ${GW_HARDEN})
target_link_libraries(govwatch_core PUBLIC
  nlohmann_json::nlohmann_json secp256k1 CURL::libcurl Threads::Threads)

add_executable(govwatch src/main.cpp)
target_compile_options(govwatch PRIVATE ${GW_WARN} ${GW_HARDEN})
target_link_options(govwatch PRIVATE ${GW_LINK_HARDEN})
target_link_libraries(govwatch PRIVATE govwatch_core)

add_executable(govwatch_selftest tests/selftest.cpp)
target_compile_options(govwatch_selftest PRIVATE ${GW_WARN})
target_compile_definitions(govwatch_selftest PRIVATE
  SELFTEST_EXAMPLE_CONFIG="${CMAKE_CURRENT_SOURCE_DIR}/config.example.json")
target_link_libraries(govwatch_selftest PRIVATE govwatch_core)

enable_testing()
add_test(NAME selftest COMMAND govwatch_selftest)
