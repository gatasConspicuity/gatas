cmake_minimum_required(VERSION 3.18)
project(adsb_tests)
include(FetchContent)
include(${CMAKE_CURRENT_LIST_DIR}/../../../gatas_version.cmake)

message(STATUS "Building tests.")

add_definitions(-DCATCH_CONFIG_NO_POSIX_SIGNALS)
add_definitions(-DUNIT_TESTING)
add_definitions(-DGATAS_EMAFLOAT_K_FACTOR_5PS=1.9f)
add_definitions(-DGATAS_MAXIMUM_TCP_CLIENTS=4)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# Pull in the Catch2 framework.
FetchContent_Declare(
  Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG v3.5.1)
FetchContent_MakeAvailable(Catch2)

# Add this module
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/../ace")

# Add Mocks
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/../../../lib/mocks")

# Add other modules (usually lib or core)
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/../../../lib/core")
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/../../../lib/utils")

# Add cmake modules
if(${CMAKE_SOURCE_DIR} STREQUAL ${PROJECT_SOURCE_DIR})
    # This project is part of a larger build
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../vendor/etl etlcpp)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../vendor/libmodes libmodes)
endif()


# These examples use the standard separate compilation
set(SOURCES_IDIOMATIC_EXAMPLES # Tests
    adsb_test.cpp
    mode_s_test.cpp
    addresscache_test.cpp
    adsbdatacollector_test.cpp
    cpr_test.cpp
)

string(REPLACE ".cpp" "" BASENAMES_IDIOMATIC_EXAMPLES
               "${SOURCES_IDIOMATIC_EXAMPLES}")
set(TARGETS_IDIOMATIC_EXAMPLES ${BASENAMES_IDIOMATIC_EXAMPLES})

set(ACE_SOURCE_FILES
        ../../core/ace/src/basemodule.cpp
        ../../core/ace/src/coreutils.cpp
        ../../core/ace/src/models.cpp
        ../ace/src/adsbdecoder.cpp
        ../ace/src/cpr.cpp)

foreach(name ${TARGETS_IDIOMATIC_EXAMPLES})
  add_executable(${name} ${ACE_SOURCE_FILES} ${name}.cpp)

  # Run test for each target
  set(UNIT_TEST ${name})
  add_custom_command(
    TARGET ${UNIT_TEST}
    COMMENT "Run tests"
    POST_BUILD
    COMMAND ${UNIT_TEST})
endforeach()

target_compile_definitions(mode_s_test PRIVATE GATAS_MODE_S=1 GATAS_FLASH_SIGNATURE=250801)
target_include_directories(mode_s_test PRIVATE ../../utils)
target_sources(mode_s_test PRIVATE ../../config/ace/src/config.cpp ../../config/ace/src/inidocument.cpp
                                   ../../utils/ace/src/moreutils.cpp)
target_sources(adsb_test PRIVATE ../../dump1090Client/ace/src/dump1090client.cpp)
target_include_directories(adsb_test BEFORE PRIVATE ../../utils/utils_tests/network_mocks)
target_compile_definitions(adsb_test PRIVATE ETL_ARRAY_VIEW_IS_MUTABLE=1)

configure_file(adsb.txt adsb.txt COPYONLY)

set(ALL_EXAMPLE_TARGETS ${TARGETS_IDIOMATIC_EXAMPLES})

foreach( name ${ALL_EXAMPLE_TARGETS} )
  target_link_libraries( 
    ${name}  PRIVATE
    Catch2WithMain 
    etl
    libmodes
    )
  if(NOT APPLE)
    target_link_libraries(${name} PRIVATE atomic)
  endif()
endforeach()

list(APPEND CATCH_WARNING_TARGETS ${ALL_EXAMPLE_TARGETS})
set(CATCH_WARNING_TARGETS
    ${CATCH_WARNING_TARGETS}
    PARENT_SCOPE)
