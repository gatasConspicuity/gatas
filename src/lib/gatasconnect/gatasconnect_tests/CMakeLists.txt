foreach(test_name IN ITEMS gatasconnect_test cobs_pressure_test cobs_deviceactions_test)
    add_executable(${test_name}
        ${test_name}.cpp
        ../../core/ace/src/basemodule.cpp
        ../../core/ace/src/coreutils.cpp
        ../../core/ace/src/models.cpp
        ../../utils/ace/src/cobs.cpp)
    target_compile_features(${test_name} PRIVATE cxx_std_17)
    target_compile_definitions(${test_name} PRIVATE UNIT_TESTING GATAS_MAXIMUM_TCP_CLIENTS=4 CATCH_CONFIG_NO_POSIX_SIGNALS)
    target_include_directories(${test_name} PRIVATE ../../core ../../core/ace ../../utils ../../mocks)
    target_link_libraries(${test_name} PRIVATE Catch2WithMain etl)
endforeach()

target_sources(gatasconnect_test PRIVATE ../ace/src/gatasconnect.cpp)
