cmake_minimum_required(VERSION 3.15)
project(campus_courier VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/utf-8 /W4)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_library(campus_courier_core STATIC
    src/campus_map.cpp
    src/io_manager.cpp
    src/validator.cpp
    src/alns.cpp
    src/planner.cpp
    src/json_codec.cpp
    src/http_server.cpp
)

target_include_directories(campus_courier_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(WIN32)
    target_link_libraries(campus_courier_core PUBLIC ws2_32 shell32)
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9.0)
    target_link_libraries(campus_courier_core PUBLIC stdc++fs)
endif()

add_executable(campus_courier
    src/main.cpp
)
target_link_libraries(campus_courier PRIVATE campus_courier_core)

enable_testing()
add_executable(test_campus_courier
    tests/test_core.cpp
)
target_link_libraries(test_campus_courier PRIVATE campus_courier_core)
add_test(NAME core_audit COMMAND test_campus_courier)
