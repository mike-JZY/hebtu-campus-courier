/**
 * @file main.cpp
 * @brief 校园无人驾驶快递车路线规划系统主入口（启动纯 C++17 核心引擎并自动弹出可视化图形界面）。
 */

#include <cstdlib>               // 标准通用工具（如程序退出码常量等）
#include <iostream>              // 标准控制台输入输出流（std::cout / std::cerr）
#include <string>                // C++ 标准字符串 std::string 与 std::stoi

#include "courier/server/http_server.hpp" // 本地微型 HTTP 图形界面服务入口 run_gui_server
#include "courier/core/io_manager.hpp"  // 项目根目录定位工具 resolve_project_root

#ifdef _WIN32                    // 仅在 Windows 平台编译下方头文件
#ifndef NOMINMAX
#define NOMINMAX                 // 阻止 <windows.h> 定义 min/max 宏，避免与 std::min/std::max 冲突
#endif
#include <windows.h>             // 提供 SetConsoleOutputCP / SetConsoleCP 设置 UTF-8 控制台编码
#endif

// 程序唯一入口：argc 为命令行参数个数，argv 为参数字符串数组（argv[0] 通常是可执行文件路径）
int main(int argc, char* argv[]) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8); // 将 Windows 控制台输出代码页切换为 UTF-8，避免中文乱码
    SetConsoleCP(CP_UTF8);       // 将 Windows 控制台输入代码页切换为 UTF-8
#endif

    int port = 8080;             // 默认监听的本地 HTTP 端口号
    bool auto_open = true;       // 启动服务后是否自动调用系统默认浏览器打开界面

    // 遍历所有用户传入的命令行参数（从下标 1 开始，跳过 argv[0] 程序名）
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];          // 将当前 C 风格字符串参数转为 std::string 方便比较
        if (arg == "--no-open") {           // 参数 --no-open：仅启动后台服务，不自动弹浏览器
            auto_open = false;
        } else if (arg == "--port" && i + 1 < argc) { // 参数 --port <端口号>：自定义监听端口
            try {
                port = std::stoi(argv[++i]); // 取出下一个参数并转换为整数端口号
            } catch (...) {
                port = 8080;                 // 若用户传入非数字端口，则安全回退到默认端口 8080
            }
        }
    }

    // 自动探测包含 data/tests/ 与 web/ 的项目根目录（兼容从任意工作目录启动）
    auto project_root = courier::resolve_project_root(argc > 0 ? argv[0] : "");
    // 启动阻塞式本地 HTTP/1.1 图形界面服务，返回进程退出码（0 表示正常退出）
    return courier::run_gui_server(project_root, port, auto_open);
}
