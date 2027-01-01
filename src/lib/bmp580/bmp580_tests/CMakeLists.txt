add_executable(bmp580_test bmp580_test.cpp ../ace/src/bmp580.cpp
    ../../core/ace/src/basemodule.cpp ../../core/ace/src/coreutils.cpp ../../core/ace/src/models.cpp)
set_target_properties(bmp580_test PROPERTIES CXX_STANDARD 17)
target_compile_definitions(bmp580_test PRIVATE UNIT_TESTING CATCH_CONFIG_NO_POSIX_SIGNALS GATAS_MAXIMUM_TCP_CLIENTS=4)
target_include_directories(bmp580_test PRIVATE ../../mocks ../../core ../../utils ../ace)
target_link_libraries(bmp580_test PRIVATE Catch2WithMain etl)
if(NOT APPLE)
    target_link_libraries(bmp580_test PRIVATE atomic)
endif()
