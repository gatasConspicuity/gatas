add_executable(dump1090_integration_test
    dump1090_integration_test.cpp
    ../ace/src/dump1090client.cpp
    ../../adsbdecoder/ace/src/adsbdecoder.cpp
    ../../adsbdecoder/ace/src/cpr.cpp
    ../../core/ace/src/basemodule.cpp
    ../../core/ace/src/coreutils.cpp
    ../../core/ace/src/models.cpp
)
set_target_properties(dump1090_integration_test PROPERTIES CXX_STANDARD 17)
target_compile_definitions(dump1090_integration_test PRIVATE
    CATCH_CONFIG_NO_POSIX_SIGNALS UNIT_TESTING GATAS_EMAFLOAT_K_FACTOR_5PS=1.9f
    GATAS_MAXIMUM_TCP_CLIENTS=4 ETL_ARRAY_VIEW_IS_MUTABLE=1
)
target_include_directories(dump1090_integration_test PRIVATE
    ../../utils/utils_tests/network_mocks
    ../../mocks
    ../../core
    ../../utils
    ../../adsbdecoder/ace
)
target_link_libraries(dump1090_integration_test PRIVATE Catch2WithMain etl libmodes)
if(NOT APPLE)
    target_link_libraries(dump1090_integration_test PRIVATE atomic)
endif()
