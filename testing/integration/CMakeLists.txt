set(firmware_lib ${CMAKE_CURRENT_SOURCE_DIR}/../../src/lib)
set(CMAKE_CXX_STANDARD 17)

add_subdirectory(dump1090)
add_subdirectory(tranceiver)

set(core_sources
    ${firmware_lib}/core/ace/src/basemodule.cpp
    ${firmware_lib}/core/ace/src/coreutils.cpp
    ${firmware_lib}/core/ace/src/models.cpp)
set(config_sources
    ${firmware_lib}/config/ace/src/config.cpp
    ${firmware_lib}/config/ace/src/inidocument.cpp
    ${firmware_lib}/utils/ace/src/moreutils.cpp)
set(cobs_source ${firmware_lib}/utils/ace/src/cobs.cpp)
set(connect_source ${firmware_lib}/gatasconnect/ace/src/gatasconnect.cpp)

function(add_integration_test name)
    add_executable(${name} ${name}.cpp ${core_sources} ${ARGN})
    target_compile_definitions(${name} PRIVATE UNIT_TESTING GATAS_MAXIMUM_TCP_CLIENTS=4 CATCH_CONFIG_NO_POSIX_SIGNALS)
    target_include_directories(${name} PRIVATE ${firmware_lib} ${firmware_lib}/core
        ${firmware_lib}/core/ace ${firmware_lib}/utils ${firmware_lib}/mocks)
    target_link_libraries(${name} PRIVATE Catch2WithMain etl)
endfunction()


add_integration_test(config_device_integration_test ${config_sources} ${cobs_source} ${connect_source}
    ${firmware_lib}/idle/ace/src/idle.cpp)
target_include_directories(config_device_integration_test PRIVATE ${firmware_lib}/config/ace)
target_compile_definitions(config_device_integration_test PRIVATE GATAS_FLASH_SIGNATURE=250801
    MOCK_REAL_MUTEXES __flash_binary_end=0x4000000 XIP_BASE=0x6000000 $<$<CONFIG:Debug>:GATAS_DEBUG=1>)

add_integration_test(adsb_config_integration_test ${config_sources}
    ${firmware_lib}/adsbdecoder/ace/src/adsbdecoder.cpp
    ${firmware_lib}/adsbdecoder/ace/src/cpr.cpp)
target_include_directories(adsb_config_integration_test PRIVATE ${firmware_lib}/adsbdecoder/ace)
target_compile_definitions(adsb_config_integration_test PRIVATE GATAS_MODE_S=1
    GATAS_FLASH_SIGNATURE=250801 GATAS_EMAFLOAT_K_FACTOR_5PS=1.9f)
target_link_libraries(adsb_config_integration_test PRIVATE libmodes)
if(NOT APPLE)
    target_link_libraries(adsb_config_integration_test PRIVATE atomic)
endif()
