cmake_minimum_required(VERSION 3.16)
project(futures_bt_cpp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_library(fbt_match
    src/allocator.cpp
    src/queue.cpp
    src/engine.cpp
)
target_include_directories(fbt_match PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

add_executable(fbt_demo examples/main.cpp)
target_link_libraries(fbt_demo PRIVATE fbt_match)

add_executable(fbt_test tests/test_matching.cpp)
target_link_libraries(fbt_test PRIVATE fbt_match)

enable_testing()
add_test(NAME matching COMMAND fbt_test)
