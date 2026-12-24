#include "courier/server/http_server.hpp"

#include <algorithm>  // std::min / std::max（参数范围限幅与分片发送大小计算）
#include <cctype>     // std::tolower（HTTP 请求头键名转小写）
#include <csignal>    // std::signal / std::sig_atomic_t（捕获 Ctrl+C 与终止信号）
#include <cstdlib>    // std::system（macOS/Linux 调用默认浏览器）
#include <cstring>    // C 字符串底层工具
#include <iostream>   // 控制台日志输出 std::cout / std::cerr
#include <map>        // 有序映射 std::map（存储查询参数、请求头与包裹查找表）
#include <optional>   // C++17 std::optional（缓存最近一次规划结果与对比指标）
#include <sstream>    // 内存字符串流（解析请求行/请求头与组装响应报文）
#include <string>     // 标准字符串 std::string
#include <vector>     // 动态数组 std::vector

#include "courier/core/campus_map.hpp"  // 校园路网与动态路况预设
#include "courier/core/io_manager.hpp"  // 文件读取、包裹解析、测试集扫描与 Markdown 导出
#include "courier/server/json_codec.hpp"  // JSON 解析与领域模型序列化
#include "courier/core/models.hpp"      // 仿真参数与结果数据结构
#include "courier/algo/planner.hpp"     // 路线规划与三算法对比核心引擎
#include "courier/algo/validator.hpp"   // 行程约束独立审计器（audit_trip_plan）

// 跨平台 Socket 适配层：抹平 Windows WinSock2 与 Linux/macOS POSIX Socket 的头文件和类型差异
#ifdef _WIN32
// 阻止 <windows.h> 定义 min/max 宏，以免与标准库 std::min / std::max 冲突
#ifndef NOMINMAX
#define NOMINMAX
#endif
// 注意顺序：<winsock2.h> 必须在 <windows.h> 之前包含，避免旧版 winsock.h 重复定义冲突
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>  // 提供 ShellExecuteA，用于唤醒 Windows 默认浏览器打开网页
using SocketHandle = SOCKET;                         // Windows 下套接字句柄为无符号整型 SOCKET
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;  // Windows 无效套接字常量
inline void close_socket(SocketHandle s) { closesocket(s); }  // Windows 专用关闭套接字 API
#else
#include <arpa/inet.h>   // htonl / htons 字节序转换
#include <netinet/in.h>  // sockaddr_in / INADDR_LOOPBACK
#include <sys/select.h>  // select() 多路复用轮询与 fd_set 宏
#include <sys/socket.h>  // socket / bind / listen / accept / setsockopt / recv / send
#include <sys/time.h>    // timeval 超时结构体
#include <unistd.h>      // close() 关闭文件描述符
using SocketHandle = int;                         // POSIX 下套接字即为普通整型文件描述符 fd
constexpr SocketHandle kInvalidSocket = -1;       // POSIX 无效描述符为 -1
inline void close_socket(SocketHandle s) { close(s); }  // POSIX 关闭套接字
#endif

namespace courier {

// 匿名命名空间：隐藏 HTTP 协议解析、路由分发与跨平台网络辅助函数
namespace {

namespace fs = std::filesystem;

// 信号安全停止标志：volatile 防止编译器优化缓存到寄存器，sig_atomic_t 保证信号回调内读写原子性
volatile std::sig_atomic_t g_stop_requested = 0;

/// SIGINT (Ctrl+C) / SIGTERM 信号处理回调：仅置位退出标志，由主循环安全收尾并释放端口
void handle_signal(int) {
    g_stop_requested = 1;
}

/// 解析后的 HTTP/1.1 请求报文结构
struct HttpRequest {
    std::string method;                         // HTTP 方法（如 "GET"、"POST"）
    std::string path;                           // URL 解码后的请求路径（不含查询串，如 "/api/plan"）
    std::map<std::string, std::string> query;   // URL 查询参数键值对（如 ?file=test_01.txt）
    std::map<std::string, std::string> headers; // 全部键名已归一为小写的 HTTP 请求头
    std::string body;                           // HTTP 请求体原始字节（通常为 JSON 文本）
};

/// 待发送的 HTTP/1.1 响应报文结构
struct HttpResponse {
    int status = 200;                                         // HTTP 状态码（200/400/403/404/500 等）
    std::string status_text = "OK";                           // 状态短语（如 "OK"、"Not Found"）
    std::string content_type = "application/json; charset=utf-8";  // MIME 类型及字符集
    std::string body;                                         // 响应正文内容（文本或二进制图片字节）
    std::string extra_headers;                                // 可选附加响应头（如文件下载 Content-Disposition）

    HttpResponse() = default;
    // 值传递 + std::move 惯用法：调用方传右值时零拷贝接管内存，传左值时仅拷贝一次
    HttpResponse(int st, std::string st_text, std::string ct, std::string b, std::string extra = "")
        : status(st),
          status_text(std::move(st_text)),
          content_type(std::move(ct)),
          body(std::move(b)),
          extra_headers(std::move(extra)) {}
};

/// 将 ASCII 字符串就地转为小写（用于 HTTP 请求头键名大小写无关匹配）
std::string to_lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/// 对 URL 百分号编码（Percent-Encoding）解码：'+' 还原为空格，"%XX" 还原为对应字节（支持 UTF-8 中文参数）
std::string url_decode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '+') {
            // application/x-www-form-urlencoded 规则中 '+' 表示空格
            out.push_back(' ');
        } else if (in[i] == '%' && i + 2 < in.size()) {
            // 局部 lambda：将单个十六进制字符转为 0~15 数值，非法字符返回 -1
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return 10 + c - 'a';
                if (c >= 'A' && c <= 'F') return 10 + c - 'A';
                return -1;
            };
            int hi = hex(in[i + 1]), lo = hex(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                // 高 4 位左移 4 比特与低 4 位按位或，合成原始字节，并跳过已处理的 2 个十六进制字符
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            } else {
                // 非合法 %XX 序列则原样保留 '%'
                out.push_back(in[i]);
            }
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

/// 解析 URL 查询字符串（如 "a=1&file=test_01.txt"）并存入键值对字典 out
void parse_query_string(const std::string& qs, std::map<std::string, std::string>& out) {
    std::size_t start = 0;
    while (start < qs.size()) {
        // 查找下一个 '&' 分隔符；若不存在则说明已到最后一个参数项
        std::size_t amp = qs.find('&', start);
        if (amp == std::string::npos) amp = qs.size();
        std::string pair = qs.substr(start, amp - start);
        // 在当前参数项中查找 '=' 切分键和值，分别执行 URL 解码
        std::size_t eq = pair.find('=');
        if (eq != std::string::npos) {
            out[url_decode(pair.substr(0, eq))] = url_decode(pair.substr(eq + 1));
        } else if (!pair.empty()) {
            // 无 '=' 的裸参数视为键对应空字符串
            out[url_decode(pair)] = "";
        }
        start = amp + 1;  // 移动到下一个参数项起始位置
    }
}

/// 从已建立的客户端 TCP 连接读取并解析一条完整 HTTP/1.1 请求（支持流式分包与大小安全上限）
bool read_http_request(SocketHandle client, HttpRequest& req) {
    std::string raw;
    char buf[4096];  // 每次 recv 读取 4KB 栈上缓冲区
    std::size_t header_end = std::string::npos;

    // 阶段 1：循环接收数据，直到在累计缓冲中找到 HTTP 头部结束标志 "\r\n\r\n"
    while (header_end == std::string::npos) {
        int n = static_cast<int>(recv(client, buf, sizeof(buf), 0));
        if (n <= 0) return false;  // 对端断开连接（0）或接收超时/出错（<0）
        raw.append(buf, static_cast<std::size_t>(n));
        header_end = raw.find("\r\n\r\n");
        // 安全上限保护：若头部及附带数据超过 2MB 仍未见结束符，直接拒绝以防内存耗尽
        if (raw.size() > 2 * 1024 * 1024) return false;
    }

    // 切分出纯请求头区域与本次 recv 中可能已经顺带读入的部分请求体字节
    std::string header_part = raw.substr(0, header_end);
    std::string body_part = raw.substr(header_end + 4);

    // 阶段 2：解析首行请求行，格式为 "METHOD TARGET HTTP/1.1"
    std::istringstream iss(header_part);
    std::string req_line;
    if (!std::getline(iss, req_line)) return false;
    if (!req_line.empty() && req_line.back() == '\r') req_line.pop_back();  // 去除 CRLF 中的 '\r'

    std::istringstream rl(req_line);
    std::string target;
    rl >> req.method >> target;
    if (req.method.empty() || target.empty()) return false;

    // 分离请求路径 path 与可选的 '?' 查询参数串
    std::size_t qpos = target.find('?');
    if (qpos != std::string::npos) {
        req.path = url_decode(target.substr(0, qpos));
        parse_query_string(target.substr(qpos + 1), req.query);
    } else {
        req.path = url_decode(target);
    }

    // 阶段 3：逐行解析 HTTP 请求头（"Key: Value"），键统一转为小写并去除值前导空白
    std::string hline;
    while (std::getline(iss, hline)) {
        if (!hline.empty() && hline.back() == '\r') hline.pop_back();
        std::size_t colon = hline.find(':');
        if (colon == std::string::npos) continue;  // 忽略不含冒号的畸形头行
        std::string k = to_lower_ascii(hline.substr(0, colon));
        std::string v = hline.substr(colon + 1);
        std::size_t vs = 0;
        while (vs < v.size() && (v[vs] == ' ' || v[vs] == '\t')) ++vs;
        req.headers[k] = v.substr(vs);
    }

    // 阶段 4：依据 Content-Length 确定请求体总字节数，并继续 recv 补齐尚未到达的剩余载荷
    std::size_t content_len = 0;
    auto cl_it = req.headers.find("content-length");
    if (cl_it != req.headers.end()) {
        try {
            content_len = static_cast<std::size_t>(std::stoul(cl_it->second));
        } catch (...) {
            content_len = 0;  // 无法解析的 Content-Length 按 0 容错处理
        }
    }
    // 限制单次请求体不超过 4MB，防止恶意或误传超大文件撑爆内存
    if (content_len > 4 * 1024 * 1024) return false;

    while (body_part.size() < content_len) {
        int n = static_cast<int>(recv(client, buf, sizeof(buf), 0));
        if (n <= 0) break;  // 超时或对端提前关闭则结束补读
        body_part.append(buf, static_cast<std::size_t>(n));
    }
    // 若读取字节数略超出声明长度（如流水线后续数据），严格截断到 content_len
    if (body_part.size() > content_len) body_part.resize(content_len);
    req.body = std::move(body_part);  // 零拷贝移交请求体内容
    return true;
}

/// 可靠循环发送函数：处理 TCP send() 可能只发送部分字节（short write）的情况
void send_all(SocketHandle client, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        // 每次最多发送 64KB 分片，兼顾跨平台 send() 的 int 长度参数安全
        int chunk = static_cast<int>(std::min<std::size_t>(data.size() - sent, 65536));
        int n = static_cast<int>(send(client, data.data() + sent, chunk, 0));
        if (n <= 0) break;  // 发送超时或客户端已断开则中止发送
        sent += static_cast<std::size_t>(n);
    }
}

/// 将 HttpResponse 序列化为标准 HTTP/1.1 报文并依次发送响应头与响应体
void write_http_response(SocketHandle client, const HttpResponse& resp) {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << resp.status << " " << resp.status_text << "\r\n"
        << "Content-Type: " << resp.content_type << "\r\n"
        << "Content-Length: " << resp.body.size() << "\r\n"
        << "Cache-Control: no-store\r\n"  // 禁用浏览器缓存，确保修改代码或切换路况后立即可见最新结果
        << resp.extra_headers
        << "Connection: close\r\n\r\n";   // 短连接模式：单次请求处理完毕即关闭连接，与单线程服务匹配
    send_all(client, oss.str());
    send_all(client, resp.body);
}

/// 为客户端连接设置收发超时（SO_RCVTIMEO=3s / SO_SNDTIMEO=5s），防止空闲连接阻塞单线程服务
void configure_client_timeouts(SocketHandle client) {
#ifdef _WIN32
    // Windows 下 SO_RCVTIMEO / SO_SNDTIMEO 的选项值类型为 DWORD（单位：毫秒）
    DWORD rcv_ms = 3000;
    DWORD snd_ms = 5000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcv_ms), sizeof(rcv_ms));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&snd_ms), sizeof(snd_ms));
#else
    // POSIX 下选项值类型为 timeval{秒, 微秒}
    timeval rcv_tv{3, 0};
    timeval snd_tv{5, 0};
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &rcv_tv, sizeof(rcv_tv));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &snd_tv, sizeof(snd_tv));
#endif
}

/// 构造统一格式的 JSON 错误响应：{"ok":false,"error":"..."}
HttpResponse make_json_error(int status, const std::string& status_text, const std::string& msg) {
    return HttpResponse{
        status, status_text, "application/json; charset=utf-8",
        "{\"ok\":false,\"error\":" + json_str(msg) + "}",
    };
}

/// 跨平台调用操作系统默认浏览器异步打开本地服务地址
void open_browser_url(const std::string& url) {
#ifdef _WIN32
    // Windows 使用 ShellExecuteA 的 "open" 动词唤起默认浏览器
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    // macOS 使用系统命令 open 并在后台运行（&）
    (void)std::system(("open \"" + url + "\" &").c_str());
#else
    // Linux 桌面环境使用 xdg-open 后台打开，并静默重定向输出
    (void)std::system(("xdg-open \"" + url + "\" >/dev/null 2>&1 &").c_str());
#endif
}

/// 本地 HTTP 服务的内存会话状态（贯穿整个服务生命周期）
struct ServerState {
    fs::path project_root;                         // 项目根目录（用于定位 web/ 和 data/）
    CampusMap campus_map;                          // 当前校园路网实例（保存实时封路与拥堵动态事件）
    std::optional<SimulationResult> last_result;   // 最近一次 `/api/plan` 的仿真结果（供导出报告复用）
    std::optional<ComparisonMetrics> last_comparison;  // 最近一次三算法对比指标（单算法模式下为空）
    SimConfig last_config;                         // 最近一次仿真使用的配置参数
};

/// HTTP 请求总路由器：按请求方法与路径分发静态资源及全部 REST API
HttpResponse handle_request(const HttpRequest& req, ServerState& state) {
    // 安全校验：禁止路径中出现 ".."，防止路径穿越攻击读取项目目录外的任意文件
    if (req.path.find("..") != std::string::npos) {
        return make_json_error(403, "Forbidden", "非法路径访问");
    }

    // 1. 静态图形界面与高清校园底图托管（仅处理 GET 请求）
    if (req.method == "GET") {
        // 辅助 lambda：检查静态文件是否存在并以指定 MIME 类型返回原始字节
        auto serve_static = [&](const fs::path& file_path, const std::string& mime) -> HttpResponse {
            std::error_code ec;
            if (!fs::is_regular_file(file_path, ec)) {
                return HttpResponse{404, "Not Found", "text/plain; charset=utf-8", "File not found"};
            }
            return HttpResponse{200, "OK", mime, read_file_bytes(file_path)};
        };

        // 托管前端单页应用入口 HTML、样式表与主脚本
        if (req.path == "/" || req.path == "/index.html") {
            return serve_static(state.project_root / "web" / "index.html", "text/html; charset=utf-8");
        }
        if (req.path == "/style.css") {
            return serve_static(state.project_root / "web" / "style.css", "text/css; charset=utf-8");
        }
        // 托管前端模块化 ES 脚本（/js/<name>.js，仅允许安全文件名防路径穿越）
        if (req.path.size() > 7 && req.path.compare(0, 4, "/js/") == 0 &&
            req.path.compare(req.path.size() - 3, 3, ".js") == 0) {
            std::string fname = req.path.substr(4);
            bool safe_name = !fname.empty();
            for (unsigned char ch : fname) {
                if (!(std::isalnum(ch) || ch == '_' || ch == '-' || ch == '.')) {
                    safe_name = false;
                    break;
                }
            }
            if (!safe_name) {
                return make_json_error(403, "Forbidden", "非法脚本路径");
            }
            return serve_static(state.project_root / "web" / "js" / fs::u8path(fname),
                                "application/javascript; charset=utf-8");
        }
        // 托管极简手绘风格校园底图（若 data/assets 下不存在则回退到上层目录的 "师大地图.png"）
        if (req.path == "/assets/campus_minimal.png") {
            fs::path asset = state.project_root / "data" / "assets" / "campus_minimal.png";
            std::error_code ec;
            if (!fs::is_regular_file(asset, ec)) {
                asset = state.project_root.parent_path() / fs::u8path("师大地图.png");
            }
            return serve_static(asset, "image/png");
        }
        // 托管插画风格高清校园底图
        if (req.path == "/assets/campus_illustrated.jpg") {
            fs::path asset = state.project_root / "data" / "assets" / "campus_illustrated.jpg";
            return serve_static(asset, "image/jpeg");
        }
        // 托管时光塔校园实景虚化背景图
        if (req.path == "/assets/campus_backdrop.jpg") {
            fs::path asset = state.project_root / "data" / "assets" / "campus_backdrop.jpg";
            return serve_static(asset, "image/jpeg");
        }

        // 2. GET /api/init — 前端首次打开页面时拉取完整路网、15 组测试集清单与默认仿真配置
        if (req.path == "/api/init") {
            std::string tests_dir = (state.project_root / "data" / "tests").u8string();
            auto entries = list_test_files(tests_dir, state.campus_map);
            std::string json = "{\"ok\":true,\"map\":" + serialize_map_json(state.campus_map) +
                               ",\"tests\":" + serialize_test_files_json(entries) +
                               ",\"default_config\":" + serialize_config_json(SimConfig{}) + "}";
            return HttpResponse{200, "OK", "application/json; charset=utf-8", std::move(json)};
        }

        // 3. GET /api/test_content?file=... — 读取指定测试集文件的原始文本（用于前端数据编辑器预览/修改）
        if (req.path == "/api/test_content") {
            auto it = req.query.find("file");
            // 严格校验文件名：必须非空且不得包含 ".."、'/' 或 '\\'，防止目录逃逸
            if (it == req.query.end() || it->second.empty() ||
                it->second.find("..") != std::string::npos ||
                it->second.find('/') != std::string::npos ||
                it->second.find('\\') != std::string::npos) {
                return make_json_error(400, "Bad Request", "缺少合法测试文件名");
            }
            fs::path fp = state.project_root / "data" / "tests" / fs::u8path(it->second);
            std::error_code ec;
            if (!fs::is_regular_file(fp, ec)) {
                return make_json_error(404, "Not Found", "测试文件不存在");
            }
            std::string content = read_file_bytes(fp);
            return HttpResponse{
                200, "OK", "application/json; charset=utf-8",
                "{\"ok\":true,\"filename\":" + json_str(it->second) +
                    ",\"content\":" + json_str(content) + "}",
            };
        }

        // 3.5 GET /api/download_report — 以附件形式下载最近导出的 Markdown 实验报告
        if (req.path == "/api/download_report") {
            fs::path out_path = state.project_root / "data" / "output" / "report_latest.md";
            std::error_code ec;
            if (!fs::is_regular_file(out_path, ec)) {
                return make_json_error(404, "Not Found", "尚未生成实验报告，请先导出");
            }
            // 通过 Content-Disposition: attachment 触发浏览器弹出文件下载而非直接页内渲染
            return HttpResponse{
                200, "OK", "text/markdown; charset=utf-8", read_file_bytes(out_path),
                "Content-Disposition: attachment; filename=\"campus_courier_report.md\"\r\n",
            };
        }
    }

    // 4. POST /api/road_events — 动态施工封路与拥堵加权（内置割边连通性保护，防止路网断裂）
    if (req.method == "POST" && req.path == "/api/road_events") {
        // 解析请求体 JSON（若请求体为空则回退为空对象 "{}"）
        JsonValue body = parse_json(req.body.empty() ? "{}" : req.body);
        std::string preset_id = body.get_string("preset", "");
        // 将拥堵通行倍率限幅在 [1.0, 5.0] 合理区间内，默认 2.5 倍
        double factor = std::max(1.0, std::min(5.0, body.get_double("congestion_factor", 2.5)));

        if (!preset_id.empty()) {
            // 分支 A：按预置路况场景 ID 应用（"none" 表示清空全部路况恢复正常通行）
            if (preset_id == "none") {
                state.campus_map.apply_road_events({}, {}, factor);
                state.campus_map.set_active_preset_id("none");
            } else {
                auto preset = find_road_event_preset(preset_id);
                if (!preset.has_value()) {
                    return make_json_error(400, "Bad Request", "未知预设: " + preset_id);
                }
                state.campus_map.apply_road_events(preset->blocked, preset->congested, factor);
                state.campus_map.set_active_preset_id(preset->id);
            }
        } else {
            // 分支 B：自定义交互式设障，从 JSON 数组中提取形如 [[u1, v1], [u2, v2]] 的边列表
            auto read_pairs = [&](const std::string& key) {
                std::vector<EdgeKey> pairs;
                const JsonValue* arr = body.find(key);
                if (arr != nullptr && arr->is_array()) {
                    for (const auto& item : arr->arr_val) {
                        if (item.is_array() && item.arr_val.size() >= 2 &&
                            item.arr_val[0].is_number() && item.arr_val[1].is_number()) {
                            pairs.push_back(EdgeKey{
                                static_cast<int>(item.arr_val[0].num_val),
                                static_cast<int>(item.arr_val[1].num_val),
                            });
                        }
                    }
                }
                return pairs;
            };
            auto blocked = read_pairs("blocked");
            auto congested = read_pairs("congested");
            state.campus_map.apply_road_events(blocked, congested, factor);
            // 若两列表皆空则标记为 "none"，否则标记为自定义状态 "custom"
            state.campus_map.set_active_preset_id(
                blocked.empty() && congested.empty() ? "none" : "custom"
            );
        }

        // 返回更新后的完整路网 JSON（包含新最短路基准及因割边保护被拒的边列表 rejected_blocks）
        std::string json = "{\"ok\":true,\"map\":" + serialize_map_json(state.campus_map) + "}";
        return HttpResponse{200, "OK", "application/json; charset=utf-8", std::move(json)};
    }

    // 5. POST /api/plan — 执行单算法路线规划或三算法阶梯对比（Greedy vs CW+2Opt vs ALNS）
    if (req.method == "POST" && req.path == "/api/plan") {
        JsonValue body = parse_json(req.body.empty() ? "{}" : req.body);

        // 从前端 JSON 读取仿真参数并对每一项做安全边界钳制（Clamping），防止异常数值破坏仿真
        SimConfig cfg;
        cfg.max_capacity = std::max(10, std::min(200, body.get_int("max_capacity", 100)));
        cfg.speed_mps = std::max(1.0, std::min(15.0, body.get_double("speed_mps", 4.0)));
        cfg.battery_safety_margin = std::max(0.5, std::min(30.0, body.get_double("battery_safety_margin", 1.0)));
        cfg.initial_battery_xiaoshi = std::max(2.0, std::min(100.0, body.get_double("initial_battery_xiaoshi", 100.0)));
        cfg.initial_battery_xiaofan = std::max(2.0, std::min(100.0, body.get_double("initial_battery_xiaofan", 100.0)));
        // 快递中心仅允许 0(国培) 或 1(启智园)：小食默认 0，小饭默认 1
        cfg.initial_depot_xiaoshi = (body.get_int("initial_depot_xiaoshi", 0) == 1) ? 1 : 0;
        cfg.initial_depot_xiaofan = (body.get_int("initial_depot_xiaofan", 1) == 0) ? 0 : 1;
        cfg.alns_iterations = std::max(12, std::min(80, body.get_int("alns_iterations", 55)));
        cfg.objective_mode = body.get_string("objective_mode", "balanced");

        // 提取调度模式（单班次 slot / 全天 full_day）、班次序号(0~3)、算法名称及数据源选项
        std::string mode = body.get_string("mode", "slot");
        int slot_index = std::max(0, std::min(3, body.get_int("slot_index", 0)));
        std::string algo = body.get_string("algorithm", "compare");
        bool save_carryover = body.get_bool("save_carryover", true);
        std::string custom_text = body.get_string("custom_text", "");
        std::string filename = body.get_string("file", "03_双车均衡.txt");
        std::string output_dir = (state.project_root / "data" / "output").u8string();

        // 数据源加载：若前端提交了自定义/编辑文本则直接解析内存文本，否则读取 data/tests 下指定文件
        ParseResult parsed;
        std::string src_name;
        if (!custom_text.empty()) {
            parsed = parse_parcels_from_text(custom_text, state.campus_map);
            src_name = body.get_string("source_name", "custom_input.txt");
        } else {
            // 校验文件名安全，杜绝目录穿越
            if (filename.find("..") != std::string::npos || filename.find('/') != std::string::npos ||
                filename.find('\\') != std::string::npos) {
                return make_json_error(400, "Bad Request", "非法测试文件名");
            }
            fs::path fp = state.project_root / "data" / "tests" / fs::u8path(filename);
            parsed = load_parcels_from_file(fp.u8string(), state.campus_map);
            src_name = filename;
        }

        if (algo == "compare") {
            // 三算法阶梯对比模式：依次运行 Greedy、CW+2Opt、ALNS 并以最优 ALNS 方案为主结果返回
            ComparisonResult cmp = compare_algorithms(
                state.campus_map, parsed.parcels, cfg, mode, slot_index, src_name,
                save_carryover ? output_dir : "", save_carryover
            );
            std::string json = serialize_plan_response_json(
                cmp.alns, state.campus_map, cfg, cmp.comparison, parsed.warnings
            );
            // 缓存本次仿真结果、对比指标与配置，供后续 `/api/export_md` 一键导出报告
            state.last_result = std::move(cmp.alns);
            state.last_comparison = std::move(cmp.comparison);
            state.last_config = cfg;
            return HttpResponse{200, "OK", "application/json; charset=utf-8", std::move(json)};
        } else {
            // 单算法模式：仅运行指定算法（greedy / optimized / alns）
            SimulationResult res = run_simulation(
                state.campus_map, parsed.parcels, cfg, mode, algo, slot_index, src_name,
                save_carryover ? output_dir : "", save_carryover
            );
            std::string json = serialize_plan_response_json(
                res, state.campus_map, cfg, std::nullopt, parsed.warnings
            );
            state.last_result = std::move(res);
            state.last_comparison = std::nullopt;
            state.last_config = cfg;
            return HttpResponse{200, "OK", "application/json; charset=utf-8", std::move(json)};
        }
    }

    // 6. POST /api/benchmark_all — 15 组内置数据集一键全天批处理对比与独立约束审计
    if (req.method == "POST" && req.path == "/api/benchmark_all") {
        std::string tests_dir = (state.project_root / "data" / "tests").u8string();
        auto entries = list_test_files(tests_dir, state.campus_map);

        std::ostringstream j;
        j << "{\"ok\":true,\"rows\":[";
        double tot_g = 0.0, tot_cw = 0.0, tot_alns = 0.0;  // 跨全部数据集的累计三算法总里程
        int total_violations = 0;                          // 累计约束违约条数（理想值严格为 0）

        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (i > 0) j << ",";
            const auto& item = entries[i];
            auto parsed = load_parcels_from_file(item.filepath, state.campus_map);
            // 构建包裹 ID -> Parcel 查找表，供独立审计器核对每趟行程的装卸包裹合法性
            std::map<int, Parcel> lookup;
            for (const auto& p : parsed.parcels) lookup[p.parcel_id] = p;

            SimConfig cfg;
            cfg.alns_iterations = 35;  // 批处理模式下适当收敛迭代次数，兼顾速度与优化质量
            // 针对低电量压力测试集 10_低电返航，按场景设定将双车初电调为 9%
            if (item.filename.find("10_低电返航") != std::string::npos || item.filename.find("test_10_low_battery") != std::string::npos) {
                cfg.initial_battery_xiaoshi = 9.0;
                cfg.initial_battery_xiaofan = 9.0;
            }
            // 以 full_day 模式运行三算法对比（批处理评估不写结转文件）
            ComparisonResult cmp = compare_algorithms(
                state.campus_map, parsed.parcels, cfg, "full_day", 0, item.filename, "", false
            );
            // 对 ALNS 生成的每一趟行程逐一调用独立审计器检查载重、电量、时空与路网连通约束
            int errs = 0;
            for (const auto& t : cmp.alns.trips) {
                errs += static_cast<int>(audit_trip_plan(t, lookup, state.campus_map, cfg).size());
            }
            total_violations += errs;
            tot_g += cmp.greedy.summary.total_distance_m;
            tot_cw += cmp.optimized.summary.total_distance_m;
            tot_alns += cmp.alns.summary.total_distance_m;

            // 输出当前数据集的单行基准评测结果
            j << "{\"filename\":" << json_str(item.filename)
              << ",\"count\":" << parsed.parcels.size()
              << ",\"greedy_m\":" << json_num(cmp.greedy.summary.total_distance_m, 1)
              << ",\"cw_m\":" << json_num(cmp.optimized.summary.total_distance_m, 1)
              << ",\"alns_m\":" << json_num(cmp.alns.summary.total_distance_m, 1)
              << ",\"saved_pct\":" << json_num(cmp.comparison.distance_saved_pct, 1)
              << ",\"trips\":" << cmp.alns.summary.trip_count
              << ",\"violations\":" << errs << "}";
        }
        // 计算全数据集综合相对贪心节距百分比（分母保护防除零）
        double all_pct = (tot_g > 0.0) ? ((tot_g - tot_alns) / tot_g * 100.0) : 0.0;
        j << "],\"totals\":{\"greedy_m\":" << json_num(tot_g, 1)
          << ",\"cw_m\":" << json_num(tot_cw, 1)
          << ",\"alns_m\":" << json_num(tot_alns, 1)
          << ",\"saved_pct\":" << json_num(all_pct, 2)
          << ",\"alns_vs_cw_m\":" << json_num(tot_cw - tot_alns, 1)
          << ",\"violations\":" << total_violations
          << ",\"active_preset\":" << json_str(state.campus_map.active_preset_id())
          << ",\"blocked_count\":" << state.campus_map.blocked_edges().size()
          << ",\"congested_count\":" << state.campus_map.edge_multipliers().size() << "}}";
        return HttpResponse{200, "OK", "application/json; charset=utf-8", j.str()};
    }

    // 7. POST /api/export_md — 将最近一次规划缓存导出为 Markdown 实验报告文件
    if (req.method == "POST" && req.path == "/api/export_md") {
        if (!state.last_result.has_value()) {
            return make_json_error(400, "Bad Request", "请先运行一次路线规划");
        }
        fs::path out_path = state.project_root / "data" / "output" / "report_latest.md";
        bool ok = export_markdown_report(
            out_path.u8string(), *state.last_result, state.campus_map, state.last_config,
            state.last_comparison
        );
        if (!ok) return make_json_error(500, "Internal Server Error", "写入报告失败");
        return HttpResponse{
            200, "OK", "application/json; charset=utf-8",
            "{\"ok\":true,\"filepath\":" + json_str(out_path.u8string()) + "}",
        };
    }

    // 兜底处理：所有未匹配到的路由统一返回 HTTP 404 JSON 错误
    return make_json_error(404, "Not Found", "接口不存在: " + req.path);
}

}  // namespace

/// 启动本地单线程 HTTP/1.1 服务主入口（端口自动探测 + select 轮询 + 优雅信号退出）
int run_gui_server(
    const std::filesystem::path& project_root,
    int preferred_port,
    bool auto_open_browser
) {
#ifdef _WIN32
    // Windows 使用任何 Socket API 前必须先初始化 WinSock 2.2 动态库
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "WinSock2 初始化失败\n";
        return 1;
    }
#endif

    // 注册终端中断（Ctrl+C -> SIGINT）与进程终止（SIGTERM）信号处理函数
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    SocketHandle server_fd = kInvalidSocket;
    int bound_port = -1;

    // 自动端口顺延探测：从 preferred_port 起连续尝试最多 20 个端口，避开已被其他程序占用的端口
    for (int port = preferred_port; port < preferred_port + 20; ++port) {
        // 创建 IPv4 (AF_INET) + 面向连接 TCP 流式套接字 (SOCK_STREAM)
        SocketHandle s = socket(AF_INET, SOCK_STREAM, 0);
        if (s == kInvalidSocket) continue;

        // 启用 SO_REUSEADDR：允许服务重启后快速复用处于 TIME_WAIT 状态的本地端口
        int opt = 1;
#ifdef _WIN32
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

        // 填充本地回环监听地址 127.0.0.1:<port>（仅允许本机访问，不暴露给外部局域网）
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);         // 主机字节序转网络字节序（大端）
        addr.sin_port = htons(static_cast<unsigned short>(port));  // 端口号转为 16 位网络字节序

        // 绑定端口并进入监听态（全连接队列 backlog=16）；成功后退出探测循环
        if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 && listen(s, 16) == 0) {
            server_fd = s;
            bound_port = port;
            break;
        }
        // 当前端口绑定失败则立即关闭临时套接字，尝试下一个端口
        close_socket(s);
    }

    // 连续 20 个端口全部绑定失败时清理 WinSock 并返回错误码
    if (server_fd == kInvalidSocket) {
        std::cerr << "无法绑定本地端口 (" << preferred_port << "~" << (preferred_port + 19) << ")\n";
#ifdef _WIN32
        WSACleanup();
#endif
        return 1;
    }

    // 初始化服务共享状态（构造默认校园路网，尚无历史规划结果）
    ServerState state{project_root, CampusMap{}, std::nullopt, std::nullopt, SimConfig{}};
    std::string url = "http://127.0.0.1:" + std::to_string(bound_port) + "/";

#ifdef _WIN32
    /**
     * Windows 控制台原位捕获 Ctrl+C 守卫（RAII）：
     * 关闭 ENABLE_PROCESSED_INPUT 后，用户在终端按下 Ctrl+C 会作为普通输入事件 0x03
     * 直接送入本进程，不再向父级 cmd.exe（如 run.bat）广播 CTRL_C_EVENT，
     * 从而彻底消除退出时多余的 "Terminate batch job (Y/N)?" 提示；析构时自动恢复原控制台模式。
     */
    struct WinConsoleCtrlCGuard {
        HANDLE h_in = INVALID_HANDLE_VALUE;
        DWORD orig_mode = 0;
        bool active = false;

        WinConsoleCtrlCGuard() {
            h_in = GetStdHandle(STD_INPUT_HANDLE);
            if (h_in != INVALID_HANDLE_VALUE && h_in != nullptr &&
                GetConsoleMode(h_in, &orig_mode)) {
                if (SetConsoleMode(h_in, orig_mode & ~static_cast<DWORD>(ENABLE_PROCESSED_INPUT))) {
                    active = true;
                }
            }
        }
        ~WinConsoleCtrlCGuard() {
            if (active) {
                SetConsoleMode(h_in, orig_mode);
            }
        }
        bool poll_ctrl_c() const {
            if (!active) return false;
            DWORD avail = 0;
            if (!GetNumberOfConsoleInputEvents(h_in, &avail) || avail == 0) return false;
            INPUT_RECORD recs[16];
            DWORD nread = 0;
            if (!ReadConsoleInputA(h_in, recs, 16, &nread)) return false;
            for (DWORD i = 0; i < nread; ++i) {
                if (recs[i].EventType == KEY_EVENT && recs[i].Event.KeyEvent.bKeyDown) {
                    const KEY_EVENT_RECORD& ke = recs[i].Event.KeyEvent;
                    bool has_ctrl = (ke.dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
                    if (ke.uChar.AsciiChar == 0x03 || (has_ctrl && ke.wVirtualKeyCode == 'C')) {
                        return true;
                    }
                }
            }
            return false;
        }
    };
    WinConsoleCtrlCGuard ctrl_c_guard;
#endif

    // 在控制台打印服务就绪横幅与可点击 URL（std::flush 立即刷新缓冲区避免日志延迟显示）
    std::cout << "================================================================\n"
              << "  河北师范大学 校园无人驾驶快递车路线规划系统 (C++17 核心引擎)\n"
              << "  可视化图形界面已就绪: " << url << "\n"
              << "  按 Ctrl+C 或直接关闭本窗口即可停止服务。\n"
              << "================================================================\n"
              << std::flush;

    // 若启用自动打开浏览器，则唤起系统默认浏览器访问图形界面
    if (auto_open_browser) {
        open_browser_url(url);
    }

    // 主事件循环：持续响应 HTTP 请求，直到收到退出信号或控制台 Ctrl+C 将 g_stop_requested 置 1
    while (!g_stop_requested) {
#ifdef _WIN32
        if (ctrl_c_guard.poll_ctrl_c()) {
            g_stop_requested = 1;
            break;
        }
#endif
        // 使用 select 轮询（100ms 超时），既保持零 CPU 空转，又能响应 Ctrl+C 瞬时优雅退出
        fd_set readfds;           // 可读事件文件描述符集合
        FD_ZERO(&readfds);        // 每次调用 select 前必须清空集合
        FD_SET(server_fd, &readfds);  // 将监听套接字加入可读监视集合（新连接到达即变为可读）
        timeval tv{0, 100000};    // 超时时间：0 秒 + 100,000 微秒（100 毫秒）
        int ready = select(static_cast<int>(server_fd) + 1, &readfds, nullptr, nullptr, &tv);
        if (ready <= 0) {
            // ready == 0 表示超时无新连接，ready < 0 表示被信号打断；回到循环顶部检查退出状态
            continue;
        }

        // 从全连接队列取出一个已完成三次握手的客户端连接
        sockaddr_in client_addr{};
#ifdef _WIN32
        int client_len = sizeof(client_addr);
#else
        socklen_t client_len = sizeof(client_addr);
#endif
        SocketHandle client = accept(server_fd, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
        if (client == kInvalidSocket) {
            if (g_stop_requested) break;
            continue;
        }

        // 防止浏览器 Keep-Alive/Preconnect 空连接长时间占用单线程 recv 造成假死
        configure_client_timeouts(client);

        // 读取请求 -> 分派路由（兜底捕获异常返回 500 JSON）-> 发送响应 -> 关闭短连接
        HttpRequest req;
        if (read_http_request(client, req)) {
            HttpResponse resp;
            try {
                resp = handle_request(req, state);
            } catch (const std::exception& exc) {
                resp = make_json_error(500, "Internal Server Error", exc.what());
            }
            write_http_response(client, resp);
        }
        close_socket(client);
    }

    // 优雅收尾：关闭监听套接字并释放 WinSock2 资源
    std::cout << "[courier] 服务已安全停止。\n" << std::flush;
    close_socket(server_fd);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}

}  // namespace courier
