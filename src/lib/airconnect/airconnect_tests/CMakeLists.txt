add_executable(airconnect_test
    airconnect_test.cpp
    ../ace/src/airconnect.cpp
    ../../core/ace/src/basemodule.cpp
    ../../core/ace/src/coreutils.cpp
    ../../core/ace/src/models.cpp)
target_compile_features(airconnect_test PRIVATE cxx_std_17)
target_compile_definitions(airconnect_test PRIVATE UNIT_TESTING GATAS_MAXIMUM_TCP_CLIENTS=4 CATCH_CONFIG_NO_POSIX_SIGNALS)
target_include_directories(airconnect_test PRIVATE
    ../../utils/utils_tests/network_mocks ../../core ../../utils ../../mocks)
target_link_libraries(airconnect_test PRIVATE Catch2WithMain etl)
