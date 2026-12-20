/**
 * @file main.cpp
 * @brief 校园无人驾驶快递车路线规划系统主入口（启动纯 C++17 核心引擎并自动弹出可视化图形界面）。
 */

#include <cstdlib>
#include <iostream>
#include <string>

#include "courier/http_server.hpp"
#include "courier/io_manager.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

int main(int argc, char* argv[]) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif

    int port = 8080;
    bool auto_open = true;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--no-open") {
            auto_open = false;
        } else if (arg == "--port" && i + 1 < argc) {
            try {
                port = std::stoi(argv[++i]);
            } catch (...) {
                port = 8080;
            }
        }
    }

    auto project_root = courier::resolve_project_root(argc > 0 ? argv[0] : "");
    return courier::run_gui_server(project_root, port, auto_open);
}
