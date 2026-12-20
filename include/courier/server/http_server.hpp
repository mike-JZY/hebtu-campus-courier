#pragma once  // 头文件保护指令：避免同一编译单元重复包含本头文件

/**
 * @file http_server.hpp
 * @brief 零第三方依赖的跨平台轻量 HTTP/1.1 本地服务（托管图形界面 + REST API）。
 *
 * 工程思维示例：
 * - 将所有 OS 网络差异（Windows WinSock2 vs Linux/macOS POSIX Socket）封装在本模块内部；
 * - 仅监听 127.0.0.1 本地回环地址，自动挑选空闲端口并调用系统默认浏览器打开图形界面。
 */

#include <filesystem>  // C++17 标准路径类型 std::filesystem::path

namespace courier {

/**
 * @brief 启动本地图形界面 HTTP/1.1 服务（阻塞运行，直到收到 Ctrl+C/SIGTERM 或关闭终端窗口）
 * @param project_root 项目根目录路径（用于定位 web/ 静态页面与 data/ 测试数据、底图及输出目录）
 * @param preferred_port 首选监听端口（默认 8080；若已被占用则自动顺延尝试后续 20 个端口）
 * @param auto_open_browser 服务就绪后是否自动调用系统默认浏览器打开界面（默认 true）
 * @return 进程退出码（0 表示优雅退出，非 0 表示网络初始化或端口绑定失败）
 */
int run_gui_server(
    const std::filesystem::path& project_root,
    int preferred_port = 8080,
    bool auto_open_browser = true
);

}  // namespace courier
