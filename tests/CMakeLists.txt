set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(path_marker_test path_marker_test.cpp)
target_link_libraries(path_marker_test lunasvg)

add_test(NAME path_marker_test COMMAND path_marker_test)
