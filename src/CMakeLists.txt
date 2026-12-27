cmake_minimum_required(VERSION 3.10)
project(MasterProject)
enable_testing()
include(${CMAKE_CURRENT_LIST_DIR}/gatas_version.cmake)

message("===============================================================================")
message("== Build and run unit tests                                                  ==")
message("===============================================================================")

# Add cmake modules
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/vendor/etl etlcpp)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/vendor/gdl90 GDL90)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/vendor/libcrc libcrc)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/vendor/libmodes libmodes)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/vendor/FLARM flarm::flarm)

# Add subdirectories for each project
add_subdirectory(lib/adsbdecoder/adsbdecoder_tests)
add_subdirectory(lib/flarmgatas/flarm_tests)
add_subdirectory(lib/core/core_tests)
add_subdirectory(lib/utils/utils_tests)
add_subdirectory(lib/radiotuner/radiotuner_tests)
add_subdirectory(lib/aircrafttracker/aircrafttracker_tests)
add_subdirectory(lib/config/config_tests)
add_subdirectory(lib/gdl90service/gdl90service_tests)
add_subdirectory(lib/gps/gps_tests)
add_subdirectory(lib/adslace/adslace_tests)

add_subdirectory(lib/airconnect/airconnect_tests)
add_subdirectory(lib/gatasconnect/gatasconnect_tests)

add_subdirectory(lib/dump1090Client/dump1090client_tests)
add_subdirectory(lib/tranceiver/tranceiver_tests)
add_subdirectory(lib/bmp580/bmp580_tests)

add_subdirectory(../testing/integration integration)

add_library(gatas_test_main OBJECT tests/poolexhaustion_main.cpp)
target_compile_features(gatas_test_main PRIVATE cxx_std_17)
target_link_libraries(gatas_test_main PRIVATE Catch2::Catch2)

# Register every desktop test executable, including targets without a POST_BUILD
# hook, and rerun them with CTest even when Ninja has nothing to rebuild.
function(register_desktop_tests directory)
    get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(type "${target}" TYPE)
        if(type STREQUAL "EXECUTABLE" AND (directory MATCHES "^${CMAKE_CURRENT_SOURCE_DIR}/lib/" OR directory MATCHES "/testing/integration(/|$)"))
            # Supply a test main that verifies the pool counter for each Catch2 case.
            target_sources("${target}" PRIVATE $<TARGET_OBJECTS:gatas_test_main>)
            target_compile_definitions("${target}" PRIVATE GATAS_TEST_POOL_EXHAUSTION)
            add_test(NAME "${target}" COMMAND "$<TARGET_FILE:${target}>")
            set_tests_properties("${target}" PROPERTIES WORKING_DIRECTORY "$<TARGET_FILE_DIR:${target}>")
        endif()
    endforeach()
    get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(child IN LISTS children)
        register_desktop_tests("${child}")
    endforeach()
endfunction()

register_desktop_tests("${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME gatas_version_test COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/gatas_version_test.cmake")
