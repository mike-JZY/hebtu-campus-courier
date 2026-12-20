#include "courier/http_server.hpp"

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "courier/campus_map.hpp"
#include "courier/io_manager.hpp"
#include "courier/json_codec.hpp"
#include "courier/models.hpp"
#include "courier/planner.hpp"
#include "courier/validator.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
inline void close_socket(SocketHandle s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
inline void close_socket(SocketHandle s) { close(s); }
#endif

namespace courier {

namespace {

namespace fs = std::filesystem;

volatile std::sig_atomic_t g_stop_requested = 0;

void handle_signal(int) {
    g_stop_requested = 1;
}

struct HttpRequest {
    std::string method;
    std::string path;
    std::map<std::string, std::string> query;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct HttpResponse {
    int status = 200;
    std::string status_text = "OK";
    std::string content_type = "application/json; charset=utf-8";
    std::string body;
    std::string extra_headers;

    HttpResponse() = default;
    HttpResponse(int st, std::string st_text, std::string ct, std::string b, std::string extra = "")
        : status(st),
          status_text(std::move(st_text)),
          content_type(std::move(ct)),
          body(std::move(b)),
          extra_headers(std::move(extra)) {}
};

std::string to_lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string url_decode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '+') {
            out.push_back(' ');
        } else if (in[i] == '%' && i + 2 < in.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return 10 + c - 'a';
                if (c >= 'A' && c <= 'F') return 10 + c - 'A';
                return -1;
            };
            int hi = hex(in[i + 1]), lo = hex(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            } else {
                out.push_back(in[i]);
            }
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

void parse_query_string(const std::string& qs, std::map<std::string, std::string>& out) {
    std::size_t start = 0;
    while (start < qs.size()) {
        std::size_t amp = qs.find('&', start);
        if (amp == std::string::npos) amp = qs.size();
        std::string pair = qs.substr(start, amp - start);
        std::size_t eq = pair.find('=');
        if (eq != std::string::npos) {
            out[url_decode(pair.substr(0, eq))] = url_decode(pair.substr(eq + 1));
        } else if (!pair.empty()) {
            out[url_decode(pair)] = "";
        }
        start = amp + 1;
    }
}

bool read_http_request(SocketHandle client, HttpRequest& req) {
    std::string raw;
    char buf[4096];
    std::size_t header_end = std::string::npos;

    while (header_end == std::string::npos) {
        int n = static_cast<int>(recv(client, buf, sizeof(buf), 0));
        if (n <= 0) return false;
        raw.append(buf, static_cast<std::size_t>(n));
        header_end = raw.find("\r\n\r\n");
        if (raw.size() > 2 * 1024 * 1024) return false;
    }

    std::string header_part = raw.substr(0, header_end);
    std::string body_part = raw.substr(header_end + 4);

    std::istringstream iss(header_part);
    std::string req_line;
    if (!std::getline(iss, req_line)) return false;
    if (!req_line.empty() && req_line.back() == '\r') req_line.pop_back();

    std::istringstream rl(req_line);
    std::string target;
    rl >> req.method >> target;
    if (req.method.empty() || target.empty()) return false;

    std::size_t qpos = target.find('?');
    if (qpos != std::string::npos) {
        req.path = url_decode(target.substr(0, qpos));
        parse_query_string(target.substr(qpos + 1), req.query);
    } else {
        req.path = url_decode(target);
    }

    std::string hline;
    while (std::getline(iss, hline)) {
        if (!hline.empty() && hline.back() == '\r') hline.pop_back();
        std::size_t colon = hline.find(':');
        if (colon == std::string::npos) continue;
        std::string k = to_lower_ascii(hline.substr(0, colon));
        std::string v = hline.substr(colon + 1);
        std::size_t vs = 0;
        while (vs < v.size() && (v[vs] == ' ' || v[vs] == '\t')) ++vs;
        req.headers[k] = v.substr(vs);
    }

    std::size_t content_len = 0;
    auto cl_it = req.headers.find("content-length");
    if (cl_it != req.headers.end()) {
        try {
            content_len = static_cast<std::size_t>(std::stoul(cl_it->second));
        } catch (...) {
            content_len = 0;
        }
    }
    if (content_len > 4 * 1024 * 1024) return false;

    while (body_part.size() < content_len) {
        int n = static_cast<int>(recv(client, buf, sizeof(buf), 0));
        if (n <= 0) break;
        body_part.append(buf, static_cast<std::size_t>(n));
    }
    if (body_part.size() > content_len) body_part.resize(content_len);
    req.body = std::move(body_part);
    return true;
}

void send_all(SocketHandle client, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        int chunk = static_cast<int>(std::min<std::size_t>(data.size() - sent, 65536));
        int n = static_cast<int>(send(client, data.data() + sent, chunk, 0));
        if (n <= 0) break;
        sent += static_cast<std::size_t>(n);
    }
}

void write_http_response(SocketHandle client, const HttpResponse& resp) {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << resp.status << " " << resp.status_text << "\r\n"
        << "Content-Type: " << resp.content_type << "\r\n"
        << "Content-Length: " << resp.body.size() << "\r\n"
        << "Cache-Control: no-store\r\n"
        << resp.extra_headers
        << "Connection: close\r\n\r\n";
    send_all(client, oss.str());
    send_all(client, resp.body);
}

void configure_client_timeouts(SocketHandle client) {
#ifdef _WIN32
    DWORD rcv_ms = 3000;
    DWORD snd_ms = 5000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcv_ms), sizeof(rcv_ms));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&snd_ms), sizeof(snd_ms));
#else
    timeval rcv_tv{3, 0};
    timeval snd_tv{5, 0};
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &rcv_tv, sizeof(rcv_tv));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &snd_tv, sizeof(snd_tv));
#endif
}

HttpResponse make_json_error(int status, const std::string& status_text, const std::string& msg) {
    return HttpResponse{
        status, status_text, "application/json; charset=utf-8",
        "{\"ok\":false,\"error\":" + json_str(msg) + "}",
    };
}

void open_browser_url(const std::string& url) {
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    (void)std::system(("open \"" + url + "\" &").c_str());
#else
    (void)std::system(("xdg-open \"" + url + "\" >/dev/null 2>&1 &").c_str());
#endif
}

struct ServerState {
    fs::path project_root;
    CampusMap campus_map;
    std::optional<SimulationResult> last_result;
    std::optional<ComparisonMetrics> last_comparison;
    SimConfig last_config;
};

HttpResponse handle_request(const HttpRequest& req, ServerState& state) {
    // 防止路径穿越攻击
    if (req.path.find("..") != std::string::npos) {
        return make_json_error(403, "Forbidden", "非法路径访问");
    }

    // 1. 静态图形界面与高清校园底图托管
    if (req.method == "GET") {
        auto serve_static = [&](const fs::path& file_path, const std::string& mime) -> HttpResponse {
            std::error_code ec;
            if (!fs::is_regular_file(file_path, ec)) {
                return HttpResponse{404, "Not Found", "text/plain; charset=utf-8", "File not found"};
            }
            return HttpResponse{200, "OK", mime, read_file_bytes(file_path)};
        };

        if (req.path == "/" || req.path == "/index.html") {
            return serve_static(state.project_root / "web" / "index.html", "text/html; charset=utf-8");
        }
        if (req.path == "/style.css") {
            return serve_static(state.project_root / "web" / "style.css", "text/css; charset=utf-8");
        }
        if (req.path == "/app.js") {
            return serve_static(state.project_root / "web" / "app.js", "application/javascript; charset=utf-8");
        }
        if (req.path == "/assets/campus_minimal.png") {
            fs::path asset = state.project_root / "data" / "assets" / "campus_minimal.png";
            std::error_code ec;
            if (!fs::is_regular_file(asset, ec)) {
                asset = state.project_root.parent_path() / fs::u8path("师大地图.png");
            }
            return serve_static(asset, "image/png");
        }
        if (req.path == "/assets/campus_illustrated.jpg") {
            fs::path asset = state.project_root / "data" / "assets" / "campus_illustrated.jpg";
            return serve_static(asset, "image/jpeg");
        }

        // 2. GET /api/init — 返回路网、15 组测试集清单与默认参数
        if (req.path == "/api/init") {
            std::string tests_dir = (state.project_root / "data" / "tests").u8string();
            auto entries = list_test_files(tests_dir, state.campus_map);
            std::string json = "{\"ok\":true,\"map\":" + serialize_map_json(state.campus_map) +
                               ",\"tests\":" + serialize_test_files_json(entries) +
                               ",\"default_config\":" + serialize_config_json(SimConfig{}) + "}";
            return HttpResponse{200, "OK", "application/json; charset=utf-8", std::move(json)};
        }

        // 3. GET /api/test_content?file=... — 读取测试集原始文本
        if (req.path == "/api/test_content") {
            auto it = req.query.find("file");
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

        // 3.5 GET /api/download_report — 下载最近生成的 Markdown 实验报告
        if (req.path == "/api/download_report") {
            fs::path out_path = state.project_root / "data" / "output" / "report_latest.md";
            std::error_code ec;
            if (!fs::is_regular_file(out_path, ec)) {
                return make_json_error(404, "Not Found", "尚未生成实验报告，请先导出");
            }
            return HttpResponse{
                200, "OK", "text/markdown; charset=utf-8", read_file_bytes(out_path),
                "Content-Disposition: attachment; filename=\"campus_courier_report.md\"\r\n",
            };
        }
    }

    // 4. POST /api/road_events — 动态施工封路与拥堵加权（带割边保护）
    if (req.method == "POST" && req.path == "/api/road_events") {
        JsonValue body = parse_json(req.body.empty() ? "{}" : req.body);
        std::string preset_id = body.get_string("preset", "");
        double factor = std::max(1.0, std::min(5.0, body.get_double("congestion_factor", 2.5)));

        if (!preset_id.empty()) {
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
            state.campus_map.set_active_preset_id(
                blocked.empty() && congested.empty() ? "none" : "custom"
            );
        }

        std::string json = "{\"ok\":true,\"map\":" + serialize_map_json(state.campus_map) + "}";
        return HttpResponse{200, "OK", "application/json; charset=utf-8", std::move(json)};
    }

    // 5. POST /api/plan — 执行路线规划或三算法阶梯对比
    if (req.method == "POST" && req.path == "/api/plan") {
        JsonValue body = parse_json(req.body.empty() ? "{}" : req.body);

        SimConfig cfg;
        cfg.max_capacity = std::max(10, std::min(200, body.get_int("max_capacity", 100)));
        cfg.speed_mps = std::max(1.0, std::min(15.0, body.get_double("speed_mps", 4.0)));
        cfg.battery_safety_margin = std::max(0.5, std::min(30.0, body.get_double("battery_safety_margin", 1.0)));
        cfg.initial_battery_xiaoshi = std::max(2.0, std::min(100.0, body.get_double("initial_battery_xiaoshi", 100.0)));
        cfg.initial_battery_xiaofan = std::max(2.0, std::min(100.0, body.get_double("initial_battery_xiaofan", 100.0)));
        cfg.initial_depot_xiaoshi = (body.get_int("initial_depot_xiaoshi", 0) == 1) ? 1 : 0;
        cfg.initial_depot_xiaofan = (body.get_int("initial_depot_xiaofan", 1) == 0) ? 0 : 1;
        cfg.alns_iterations = std::max(12, std::min(80, body.get_int("alns_iterations", 55)));
        cfg.objective_mode = body.get_string("objective_mode", "balanced");

        std::string mode = body.get_string("mode", "slot");
        int slot_index = std::max(0, std::min(3, body.get_int("slot_index", 0)));
        std::string algo = body.get_string("algorithm", "compare");
        bool save_carryover = body.get_bool("save_carryover", true);
        std::string custom_text = body.get_string("custom_text", "");
        std::string filename = body.get_string("file", "test_03_dual_balanced.txt");
        std::string output_dir = (state.project_root / "data" / "output").u8string();

        ParseResult parsed;
        std::string src_name;
        if (!custom_text.empty()) {
            parsed = parse_parcels_from_text(custom_text, state.campus_map);
            src_name = body.get_string("source_name", "custom_input.txt");
        } else {
            if (filename.find("..") != std::string::npos || filename.find('/') != std::string::npos ||
                filename.find('\\') != std::string::npos) {
                return make_json_error(400, "Bad Request", "非法测试文件名");
            }
            fs::path fp = state.project_root / "data" / "tests" / fs::u8path(filename);
            parsed = load_parcels_from_file(fp.u8string(), state.campus_map);
            src_name = filename;
        }

        if (algo == "compare") {
            ComparisonResult cmp = compare_algorithms(
                state.campus_map, parsed.parcels, cfg, mode, slot_index, src_name,
                save_carryover ? output_dir : "", save_carryover
            );
            std::string json = serialize_plan_response_json(
                cmp.alns, state.campus_map, cfg, cmp.comparison, parsed.warnings
            );
            state.last_result = std::move(cmp.alns);
            state.last_comparison = std::move(cmp.comparison);
            state.last_config = cfg;
            return HttpResponse{200, "OK", "application/json; charset=utf-8", std::move(json)};
        } else {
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

    // 6. POST /api/benchmark_all — 15 组数据集一键批处理与独立审计
    if (req.method == "POST" && req.path == "/api/benchmark_all") {
        std::string tests_dir = (state.project_root / "data" / "tests").u8string();
        auto entries = list_test_files(tests_dir, state.campus_map);

        std::ostringstream j;
        j << "{\"ok\":true,\"rows\":[";
        double tot_g = 0.0, tot_cw = 0.0, tot_alns = 0.0;
        int total_violations = 0;

        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (i > 0) j << ",";
            const auto& item = entries[i];
            auto parsed = load_parcels_from_file(item.filepath, state.campus_map);
            std::map<int, Parcel> lookup;
            for (const auto& p : parsed.parcels) lookup[p.parcel_id] = p;

            SimConfig cfg;
            cfg.alns_iterations = 35;
            if (item.filename.find("test_10_low_battery") != std::string::npos) {
                cfg.initial_battery_xiaoshi = 9.0;
                cfg.initial_battery_xiaofan = 9.0;
            }
            ComparisonResult cmp = compare_algorithms(
                state.campus_map, parsed.parcels, cfg, "full_day", 0, item.filename, "", false
            );
            int errs = 0;
            for (const auto& t : cmp.alns.trips) {
                errs += static_cast<int>(audit_trip_plan(t, lookup, state.campus_map, cfg).size());
            }
            total_violations += errs;
            tot_g += cmp.greedy.summary.total_distance_m;
            tot_cw += cmp.optimized.summary.total_distance_m;
            tot_alns += cmp.alns.summary.total_distance_m;

            j << "{\"filename\":" << json_str(item.filename)
              << ",\"count\":" << parsed.parcels.size()
              << ",\"greedy_m\":" << json_num(cmp.greedy.summary.total_distance_m, 1)
              << ",\"cw_m\":" << json_num(cmp.optimized.summary.total_distance_m, 1)
              << ",\"alns_m\":" << json_num(cmp.alns.summary.total_distance_m, 1)
              << ",\"saved_pct\":" << json_num(cmp.comparison.distance_saved_pct, 1)
              << ",\"trips\":" << cmp.alns.summary.trip_count
              << ",\"violations\":" << errs << "}";
        }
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

    // 7. POST /api/export_md — 将当前结果导出为 Markdown 实验报告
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

    return make_json_error(404, "Not Found", "接口不存在: " + req.path);
}

}  // namespace

int run_gui_server(
    const std::filesystem::path& project_root,
    int preferred_port,
    bool auto_open_browser
) {
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "WinSock2 初始化失败\n";
        return 1;
    }
#endif

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    SocketHandle server_fd = kInvalidSocket;
    int bound_port = -1;

    for (int port = preferred_port; port < preferred_port + 20; ++port) {
        SocketHandle s = socket(AF_INET, SOCK_STREAM, 0);
        if (s == kInvalidSocket) continue;

        int opt = 1;
#ifdef _WIN32
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(static_cast<unsigned short>(port));

        if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 && listen(s, 16) == 0) {
            server_fd = s;
            bound_port = port;
            break;
        }
        close_socket(s);
    }

    if (server_fd == kInvalidSocket) {
        std::cerr << "无法绑定本地端口 (" << preferred_port << "~" << (preferred_port + 19) << ")\n";
#ifdef _WIN32
        WSACleanup();
#endif
        return 1;
    }

    ServerState state{project_root, CampusMap{}, std::nullopt, std::nullopt, SimConfig{}};
    std::string url = "http://127.0.0.1:" + std::to_string(bound_port) + "/";

    std::cout << "================================================================\n"
              << "  河北师范大学 校园无人驾驶快递车路线规划系统 (C++17 核心引擎)\n"
              << "  可视化图形界面已就绪: " << url << "\n"
              << "  按 Ctrl+C 或直接关闭本窗口即可停止服务。\n"
              << "================================================================\n"
              << std::flush;

    if (auto_open_browser) {
        open_browser_url(url);
    }

    while (!g_stop_requested) {
        // 使用 select 轮询（250ms 超时），既保持零 CPU 空转，又能响应 Ctrl+C 秒级优雅退出
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(server_fd, &readfds);
        timeval tv{0, 250000};
        int ready = select(static_cast<int>(server_fd) + 1, &readfds, nullptr, nullptr, &tv);
        if (ready <= 0) {
            continue;
        }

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

    close_socket(server_fd);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}

}  // namespace courier
