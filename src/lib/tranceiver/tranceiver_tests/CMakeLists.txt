cmake_minimum_required(VERSION 3.18)
project(tranceiver_tests LANGUAGES C CXX)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    add_subdirectory(../../../vendor/etl etlcpp)
endif()
include(FetchContent)
FetchContent_Declare(Catch2 GIT_REPOSITORY https://github.com/catchorg/Catch2.git GIT_TAG v3.5.1)
FetchContent_MakeAvailable(Catch2)
function(add_transceiver_test name source)
    set(test_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    set(driver "${test_dir}/../lr2021driver")
    add_executable(${name}
        ${source}
        ${test_dir}/../../utils/ace/src/manchester.cpp
        ${test_dir}/../../core/ace/src/basemodule.cpp
        ${test_dir}/../../core/ace/src/coreutils.cpp
        ${test_dir}/../../core/ace/src/models.cpp
        ${test_dir}/../../tranceiver/ace/src/abstracttransceiver.cpp
        ${test_dir}/../../tranceiver/ace/src/radiohardware.cpp
        ${test_dir}/../../tranceiver/ace/src/rxdataframequeue.cpp
        ${test_dir}/../../tranceiver/ace/src/sx1262.cpp
        ${test_dir}/../../tranceiver/ace/src/sx1262_hal.cpp
        ${test_dir}/../../tranceiver/sx1262driver/src/sx126x.c
        ${test_dir}/../../tranceiver/ace/src/lr2021.cpp
        ${test_dir}/../../tranceiver/ace/src/lr2021_hal.cpp
        ${driver}/src/lr20xx_system.c
        ${driver}/src/lr20xx_regmem.c
        ${driver}/src/lr20xx_pram.c
        ${driver}/src/lr20xx_radio_common.c
        ${driver}/src/lr20xx_radio_fifo.c
        ${driver}/src/lr20xx_radio_fsk.c
        ${driver}/src/lr20xx_radio_lora.c
        ${driver}/src/lr20xx_radio_ook.c
        ${driver}/src/lr20xx_workarounds.c)
    target_compile_features(${name} PRIVATE cxx_std_20)
    target_compile_definitions(${name} PRIVATE GATAS_DEBUG=1 GATAS_MAXIMUM_TCP_CLIENTS=4
        GATAS_MAX_RADIOS=3 GATAS_MAX_SOURCE_PER_RADIO=3 GATAS_MODE_S=1)
    target_include_directories(${name} PRIVATE "${test_dir}" "${test_dir}/.."
        "${test_dir}/../../mocks" "${test_dir}/../../core" "${test_dir}/../../utils" "${driver}/inc")
    target_compile_options(${name} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-include${test_dir}/platform.hpp>")
    target_link_libraries(${name} PRIVATE Catch2WithMain etl)
    add_custom_command(TARGET ${name} POST_BUILD COMMAND ${name})
endfunction()

add_transceiver_test(tranceiver_test tranceiver_test.cpp)
