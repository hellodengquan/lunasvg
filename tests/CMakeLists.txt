add_executable(pattern_test pattern_test.cpp)
target_link_libraries(pattern_test PRIVATE lunasvg)
set_target_properties(pattern_test PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
)

add_test(NAME pattern_test COMMAND pattern_test)
