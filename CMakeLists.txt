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

# 1) 核心引擎库（纯数据结构 ds/ + 领域与 IO core/ + 路线规划算法 algo/，零网络与界面依赖）
add_library(campus_courier_engine STATIC
    src/core/campus_map.cpp
    src/core/io_manager.cpp
    src/algo/validator.cpp
    src/algo/routing_heuristics.cpp
    src/algo/alns.cpp
    src/algo/planner.cpp
)

target_include_directories(campus_courier_engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9.0)
    target_link_libraries(campus_courier_engine PUBLIC stdc++fs)
endif()

# 2) 外围展示桥接与主程序（JSON 编解码 + 本地 HTTP 服务 + 启动入口）
add_executable(campus_courier
    src/server/json_codec.cpp
    src/server/http_server.cpp
    src/main.cpp
)
target_link_libraries(campus_courier PRIVATE campus_courier_engine)
if(WIN32)
    target_link_libraries(campus_courier PRIVATE ws2_32 shell32)
endif()
if(MINGW)
    target_link_options(campus_courier PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# 3) 全量自动化测试与 15 组场景独立审计（不依赖 HTTP 服务与 Web 前端）
enable_testing()
add_executable(test_campus_courier
    src/server/json_codec.cpp
    tests/test_core.cpp
)
target_link_libraries(test_campus_courier PRIVATE campus_courier_engine)
if(MINGW)
    target_link_options(test_campus_courier PRIVATE -static -static-libgcc -static-libstdc++)
endif()
add_test(NAME core_audit COMMAND test_campus_courier)
