# Tests run by the Windows workflow. Built in tests/ so that the package step
# does not ship them.
add_executable(imageio_test imageio_test.cpp)
target_link_libraries(imageio_test Qt5::Core image tnzcore tp_tiff)
set_target_properties(imageio_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/tests)
