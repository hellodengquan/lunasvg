enable_testing()

add_executable(group_opacity_test group_opacity_test.cpp)
target_link_libraries(group_opacity_test PRIVATE lunasvg::lunasvg)
set_target_properties(group_opacity_test PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
)

add_test(NAME group_opacity_test COMMAND group_opacity_test)
