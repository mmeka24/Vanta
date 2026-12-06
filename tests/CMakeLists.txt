find_package(Catch2 3 CONFIG REQUIRED)

add_executable(
    vanta_tests
    bounded_queue_test.cpp
    raw_recorder_test.cpp
    alpaca_config_test.cpp
    alpaca_protocol_test.cpp
    alpaca_recorder_test.cpp
    black_scholes_test.cpp)
target_link_libraries(vanta_tests PRIVATE vanta_alpaca vanta_pricing nlohmann_json::nlohmann_json
                                          Catch2::Catch2WithMain)

include(Catch)
catch_discover_tests(vanta_tests)
