cmake_minimum_required(VERSION 3.24)

project(
    vanta
    VERSION 0.1.0
    DESCRIPTION "Vanta: Alpaca market-data recorder and paper delta-hedger"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(VANTA_BUILD_TESTS "Build the Vanta test suite" ON)
option(VANTA_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(VANTA_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(VANTA_ENABLE_THREAD_SANITIZER "Enable ThreadSanitizer" OFF)

# ThreadSanitizer shares shadow-memory machinery with AddressSanitizer and the
# two cannot be linked into the same binary, so they get separate presets.
if(VANTA_ENABLE_SANITIZERS AND VANTA_ENABLE_THREAD_SANITIZER)
    message(
        FATAL_ERROR
            "VANTA_ENABLE_SANITIZERS and VANTA_ENABLE_THREAD_SANITIZER are mutually exclusive. "
            "Use the debug preset for ASan/UBSan or the tsan preset for ThreadSanitizer.")
endif()

find_package(Threads REQUIRED)
find_package(ixwebsocket CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)

# ---------------------------------------------------------------------------
# Compiler warnings
# ---------------------------------------------------------------------------
add_library(vanta_warnings INTERFACE)
target_compile_options(
    vanta_warnings
    INTERFACE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
              -Wall
              -Wextra
              -Wpedantic
              -Wshadow
              -Wconversion
              -Wsign-conversion
              -Wdouble-promotion
              -Wfloat-equal
              -Wold-style-cast
              -Wcast-align
              -Wnon-virtual-dtor
              -Woverloaded-virtual
              -Wnull-dereference
              -Wformat=2
              -Wunused>
              $<$<CXX_COMPILER_ID:MSVC>:/W4
              /permissive->)

if(VANTA_WARNINGS_AS_ERRORS)
    target_compile_options(
        vanta_warnings INTERFACE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Werror>
                                 $<$<CXX_COMPILER_ID:MSVC>:/WX>)
endif()

# ---------------------------------------------------------------------------
# Sanitizers (debug preset)
# ---------------------------------------------------------------------------
add_library(vanta_sanitizers INTERFACE)

if(VANTA_ENABLE_SANITIZERS OR VANTA_ENABLE_THREAD_SANITIZER)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        if(VANTA_ENABLE_THREAD_SANITIZER)
            set(VANTA_SANITIZER_FLAGS -fsanitize=thread -fno-omit-frame-pointer)
        else()
            set(VANTA_SANITIZER_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer
                                      -fno-sanitize-recover=undefined)
        endif()
        target_compile_options(vanta_sanitizers INTERFACE ${VANTA_SANITIZER_FLAGS} -g)
        target_link_options(vanta_sanitizers INTERFACE ${VANTA_SANITIZER_FLAGS})
    else()
        message(WARNING "A sanitizer was requested but none are configured for compiler "
                        "${CMAKE_CXX_COMPILER_ID}; continuing without them.")
    endif()
endif()

# ---------------------------------------------------------------------------
# Libraries
#
# vanta_recording: the queue and the NDJSON file writer. No networking.
# vanta_alpaca:    Alpaca config, protocol, WebSocket wrapper, recorder client.
# vanta_pricing:   Standalone Black-Scholes price and Greeks.
# vanta_hedge:     The delta hedger: its settings, delta tracking and thread.
# ---------------------------------------------------------------------------
add_library(vanta_recording STATIC src/recording/raw_recorder.cpp)
target_include_directories(vanta_recording PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(
    vanta_recording
    PUBLIC vanta_warnings vanta_sanitizers Threads::Threads
    PRIVATE nlohmann_json::nlohmann_json)

add_library(
    vanta_alpaca STATIC
    src/alpaca/broker.cpp
    src/alpaca/config.cpp
    src/alpaca/ix_http.cpp
    src/alpaca/protocol.cpp
    src/alpaca/quote.cpp
    src/alpaca/recorder.cpp
    src/alpaca/ix_websocket.cpp)
target_link_libraries(
    vanta_alpaca
    PUBLIC vanta_recording
    PRIVATE nlohmann_json::nlohmann_json spdlog::spdlog ixwebsocket::ixwebsocket)

add_library(vanta_pricing STATIC src/pricing/black_scholes.cpp)
target_include_directories(vanta_pricing PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(vanta_pricing PUBLIC vanta_warnings vanta_sanitizers)

add_library(vanta_hedge STATIC src/hedge/config.cpp src/hedge/decision.cpp src/hedge/executor.cpp
                               src/hedge/delta_tracker.cpp
                               src/hedge/hedger.cpp src/hedge/paper_executor.cpp src/hedge/risk.cpp src/hedge/trading.cpp)
target_link_libraries(vanta_hedge PUBLIC vanta_alpaca vanta_pricing)

# ---------------------------------------------------------------------------
# Executable
# ---------------------------------------------------------------------------
add_executable(vanta_recorder src/recorder_main.cpp)
target_link_libraries(vanta_recorder PRIVATE vanta_hedge vanta_alpaca spdlog::spdlog)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(VANTA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
