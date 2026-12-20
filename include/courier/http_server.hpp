#pragma once

/**
 * @file http_server.hpp
 * @brief 零第三方依赖的跨平台轻量 HTTP/1.1 本地服务（托管图形界面 + REST API）。
 *
 * 工程思维示例：
 * - 将所有 OS 网络差异（Windows WinSock2 vs Linux/macOS POSIX Socket）封装在本模块内部；
 * - 仅监听 127.0.0.1 本地回环地址，自动挑选空闲端口并调用系统默认浏览器打开图形界面。
 */

#include <filesystem>

namespace courier {

/// 启动本地图形界面 HTTP 服务（阻塞运行，Ctrl+C 或关闭窗口退出）
int run_gui_server(
    const std::filesystem::path& project_root,
    int preferred_port = 8080,
    bool auto_open_browser = true
);

}  // namespace courier
