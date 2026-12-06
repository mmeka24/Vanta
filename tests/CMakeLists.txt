find_package(Catch2 3 CONFIG REQUIRED)

add_executable(
    vanta_tests
    bounded_queue_test.cpp
    raw_recorder_test.cpp
    alpaca_config_test.cpp
    alpaca_protocol_test.cpp
    alpaca_recorder_test.cpp
    black_scholes_test.cpp
    utc_time_test.cpp
    tick_queue_test.cpp
    quote_test.cpp
    hedge_config_test.cpp
    delta_tracker_test.cpp
    hedger_test.cpp
    decision_test.cpp
    executor_test.cpp
    hedger_decision_test.cpp
    alpaca_broker_test.cpp
    ix_http_test.cpp
    risk_test.cpp
    paper_executor_test.cpp
    trading_test.cpp
    integration_test.cpp)
target_include_directories(vanta_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(vanta_tests PRIVATE vanta_hedge vanta_alpaca vanta_pricing
                                          nlohmann_json::nlohmann_json ixwebsocket::ixwebsocket
                                          Catch2::Catch2WithMain)

include(Catch)
catch_discover_tests(vanta_tests)
