cmake_minimum_required(VERSION 3.18)
project(gatas_minmea_tests C)

include(FetchContent)
FetchContent_Declare(check
    GIT_REPOSITORY https://github.com/libcheck/check.git
    GIT_TAG 11970a7e112dfe243a2e68773f014687df2900e8
)
FetchContent_MakeAvailable(check)

set(MINMEA_DIR "${CMAKE_CURRENT_LIST_DIR}/..")
add_executable(minmea_tests "${MINMEA_DIR}/tests.c" "${MINMEA_DIR}/minmea.c")
target_include_directories(minmea_tests PRIVATE "${MINMEA_DIR}")
target_compile_features(minmea_tests PRIVATE c_std_99)
target_link_libraries(minmea_tests PRIVATE Check::check)
if(UNIX)
    target_link_libraries(minmea_tests PRIVATE m)
endif()
enable_testing()
add_test(NAME minmea_upstream COMMAND minmea_tests)
