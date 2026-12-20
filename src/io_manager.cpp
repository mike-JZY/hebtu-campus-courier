#include "courier/io_manager.hpp"

#include <atomic>
#include <cctype>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <stdexcept>

namespace courier {

namespace {

namespace fs = std::filesystem;

std::string trim(const std::string& s) {
    std::size_t start = 0;
    while (start < s.size() &&
           (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        ++start;
    }
    std::size_t end = s.size();
    while (end > start &&
           (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    return s.substr(start, end - start);
}

bool starts_with(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool starts_with_ci(const std::string& s, const std::string& prefix) {
    if (s.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

std::vector<std::string> split_fields(const std::string& line) {
    std::string normalized = line;
    for (char& ch : normalized) {
        if (ch == ',' || ch == '\t' || ch == '|') {
            ch = ' ';
        }
    }
    std::istringstream iss(normalized);
    std::vector<std::string> parts;
    std::string token;
    while (iss >> token) {
        parts.push_back(token);
    }
    return parts;
}

int parse_strict_int(const std::string& tok) {
    if (tok.empty()) throw std::invalid_argument("empty integer token");
    std::size_t idx = 0;
    int val = std::stoi(tok, &idx);
    if (idx != tok.size()) throw std::invalid_argument("invalid integer: " + tok);
    return val;
}

/// 兼容任务书表 1 中文原格式与表 2 数字化编码：快递中心
int parse_center_token(const std::string& tok) {
    if (tok == "国培中心" || tok == "国培大厦" || tok == "国培") return 0;
    if (tok == "启智园" || tok == "启智圆") return 1;
    return parse_strict_int(tok);
}

/// 兼容任务书表 1 中文原格式与数字化编码：包裹类型（0=派送/到达, 1=揽收/寄出）
int parse_type_token(const std::string& tok) {
    if (tok == "派送" || tok == "到达" || tok == "送达") return 0;
    if (tok == "揽收" || tok == "寄出" || tok == "寄件") return 1;
    return parse_strict_int(tok);
}

/// 兼容任务书表 1 中文原格式与数字化编码：完成状态（0=否/未完成, 1=是/已完成）
int parse_completed_token(const std::string& tok) {
    if (tok == "否" || tok == "未完成" || tok == "false" || tok == "False") return 0;
    if (tok == "是" || tok == "已完成" || tok == "完成" || tok == "true" || tok == "True") return 1;
    return parse_strict_int(tok);
}

/// 兼容任务书表 1 中文站点名与表 3 数字化编号（2~23）
int parse_station_token(const std::string& tok, const CampusMap& campus_map) {
    for (int sid : campus_map.customer_station_ids()) {
        if (tok == campus_map.nodes().at(sid).name) return sid;
    }
    if (tok == "时光塔" || tok == "四方广场") return 7;
    if (tok == "第一、二、三餐厅" || tok == "第一·二·三餐厅" || tok == "一二三餐厅") return 4;
    if (tok == "第四、五餐厅" || tok == "第四·五餐厅" || tok == "四五餐厅") return 13;
    if (tok == "公共教学楼") return 6;
    if (tok == "师生活动中心" || tok == "学生活动中心") return 9;
    return parse_strict_int(tok);
}

bool parcel_time_less(const Parcel& a, const Parcel& b) {
    int ta = a.time_minutes();
    int tb = b.time_minutes();
    if (ta != tb) return ta < tb;
    return a.parcel_id < b.parcel_id;
}

std::string current_hhmmss() {
    std::time_t now = std::time(nullptr);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &now);
#else
    localtime_r(&now, &tm_buf);
#endif
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d%02d%02d", tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    return std::string(buf);
}

std::string sanitize_tag(const std::string& tag) {
    std::string out;
    out.reserve(tag.size());
    for (unsigned char ch : tag) {
        if (std::isalnum(ch) || ch == '_' || ch == '-') {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('_');
        }
    }
    return out.empty() ? "run" : out;
}

bool has_tests_dir(const fs::path& dir) {
    std::error_code ec;
    return fs::is_directory(dir / "data" / "tests", ec);
}

}  // namespace

std::filesystem::path resolve_project_root(const char* argv0) {
    std::error_code ec;
    fs::path cwd = fs::current_path(ec);
    if (!ec) {
        if (has_tests_dir(cwd)) return cwd;
        if (has_tests_dir(cwd / "campus_courier")) return cwd / "campus_courier";
        if (cwd.has_parent_path() && has_tests_dir(cwd.parent_path())) return cwd.parent_path();
    }
    if (argv0 != nullptr && argv0[0] != '\0') {
        fs::path exe_path = fs::u8path(std::string(argv0));
        if (!exe_path.is_absolute() && !ec) exe_path = cwd / exe_path;
        fs::path dir = exe_path.parent_path();
        for (int depth = 0; depth < 3 && !dir.empty(); ++depth) {
            if (has_tests_dir(dir)) return dir;
            if (!dir.has_parent_path() || dir == dir.parent_path()) break;
            dir = dir.parent_path();
        }
    }
    return cwd;
}

std::string read_file_bytes(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs.is_open()) {
        throw std::runtime_error("无法打开文件: " + p.u8string());
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

ParseResult parse_parcels_from_text(const std::string& raw_text, const CampusMap& campus_map) {
    ParseResult result;
    std::string text = raw_text;
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    std::istringstream iss(text);
    std::string raw_line;
    std::set<int> seen_ids;
    std::vector<std::string> desc_lines;
    bool reading_header = true;
    int line_no = 0;

    while (std::getline(iss, raw_line)) {
        ++line_no;
        std::string line = trim(raw_line);
        if (line.empty()) continue;
        if (starts_with(line, "#")) {
            if (reading_header && desc_lines.size() < 2) {
                std::size_t pos = 0;
                while (pos < line.size() && line[pos] == '#') ++pos;
                desc_lines.push_back(trim(line.substr(pos)));
            }
            continue;
        }
        reading_header = false;
        if (starts_with(line, "//") || starts_with(line, "编号") || starts_with_ci(line, "id")) {
            continue;
        }

        std::vector<std::string> parts = split_fields(line);
        if (parts.size() < 6) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行字段不足 6 列，已跳过: " + line);
            continue;
        }

        int pid = 0, center_id = 0, ptype = 0, station_id = 0, completed = 0;
        std::string time_raw;
        try {
            pid = parse_strict_int(parts[0]);
            center_id = parse_center_token(parts[1]);
            ptype = parse_type_token(parts[2]);
            for (char ch : parts[3]) {
                if (ch != ':') time_raw.push_back(ch);
            }
            if (time_raw.size() == 3) time_raw.insert(time_raw.begin(), '0');
            (void)hhmm_to_minutes(time_raw);
            station_id = parse_station_token(parts[4], campus_map);
            completed = parse_completed_token(parts[5]);
        } catch (const std::exception& exc) {
            result.warnings.push_back(
                "第 " + std::to_string(line_no) + " 行格式错误(" + exc.what() + ")，已跳过: " + line
            );
            continue;
        }

        if (center_id != 0 && center_id != 1) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行快递中心编号非法(" + std::to_string(center_id) + ")");
            continue;
        }
        if (ptype != 0 && ptype != 1) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行类型非法(" + std::to_string(ptype) + ")");
            continue;
        }
        if (completed != 0 && completed != 1) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行完成状态非法(" + std::to_string(completed) + ")");
            continue;
        }
        if (!campus_map.is_valid_station(station_id) || station_id == 0 || station_id == 1) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行目的/揽收站点编号非法(" + std::to_string(station_id) + ")");
            continue;
        }
        if (seen_ids.count(pid) != 0) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行包裹编号重复(" + std::to_string(pid) + ")，已跳过");
            continue;
        }

        seen_ids.insert(pid);
        result.parcels.push_back(Parcel{pid, center_id, ptype, time_raw, station_id, completed});
    }

    if (!desc_lines.empty()) {
        result.description = desc_lines[0];
        if (desc_lines.size() > 1 && !desc_lines[1].empty()) {
            result.description += " | " + desc_lines[1];
        }
    }

    // 纯手写稳定归并排序按 (时间, 编号) 排序归档
    result.parcels = merge_sort(result.parcels, parcel_time_less);
    return result;
}

ParseResult load_parcels_from_file(const std::string& filepath_utf8, const CampusMap& campus_map) {
    fs::path p = fs::u8path(filepath_utf8);
    std::string text = read_file_bytes(p);
    ParseResult res = parse_parcels_from_text(text, campus_map);
    if (res.description.empty()) {
        res.description = p.filename().u8string();
    }
    return res;
}

EligibleSplitResult enqueue_eligible_parcels(const std::vector<Parcel>& parcels, int depart_time_min) {
    std::size_t cap = std::max<std::size_t>(16, parcels.size());
    EligibleSplitResult out{CircularQueue<Parcel>(cap), {}, {}};

    std::vector<Parcel> ordered = merge_sort(parcels, parcel_time_less);
    for (const auto& p : ordered) {
        if (p.completed == 1) {
            out.already_done.push_back(p);
        } else if (p.time_minutes() <= depart_time_min) {
            out.eligible_queue.enqueue(p);
        } else {
            out.future_parcels.push_back(p);
        }
    }
    return out;
}

CarryoverFileMeta write_uncompleted_file(
    const std::vector<Parcel>& uncompleted,
    const std::string& output_dir_utf8,
    const std::string& tag,
    const std::string& header_note
) {
    static std::atomic<int> file_seq{0};
    fs::path dir = fs::u8path(output_dir_utf8);
    std::error_code ec;
    fs::create_directories(dir, ec);

    std::string safe = sanitize_tag(tag);
    int seq = ++file_seq;
    std::string filename = "uncompleted_" + safe + "_" + current_hhmmss() + "_" + std::to_string(seq) + ".txt";
    fs::path full_path = dir / fs::u8path(filename);

    std::vector<Parcel> ordered = merge_sort(uncompleted, parcel_time_less);
    std::ofstream ofs(full_path, std::ios::binary);
    if (!ofs.is_open()) {
        throw std::runtime_error("无法写入未完成结转文件: " + full_path.u8string());
    }

    ofs << "# 未完成包裹结转文件 | 来源: " << tag << " | 剩余件数: " << ordered.size() << "\n";
    if (!header_note.empty()) {
        ofs << "# 说明: " << header_note << "\n";
    }
    ofs << "# 格式: 编号 快递中心(0国培/1启智园) 类型(0派送/1揽收) 时间(HHMM) 站点编号 是否完成(0)\n";
    for (const auto& p : ordered) {
        ofs << p.to_file_line() << "\n";
    }
    ofs.close();

    return CarryoverFileMeta{
        filename,
        full_path.u8string(),
        static_cast<int>(ordered.size()),
        tag,
        header_note,
    };
}

std::vector<TestFileEntry> list_test_files(
    const std::string& tests_dir_utf8,
    const CampusMap& campus_map
) {
    fs::path dir = fs::u8path(tests_dir_utf8);
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return {};

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension().u8string() == ".txt") {
            files.push_back(entry.path());
        }
    }

    files = merge_sort(files, [](const fs::path& a, const fs::path& b) {
        return a.filename().u8string() < b.filename().u8string();
    });

    std::vector<TestFileEntry> entries;
    entries.reserve(files.size());
    for (const auto& fp : files) {
        std::string full_utf8 = fp.u8string();
        ParseResult parsed = load_parcels_from_file(full_utf8, campus_map);
        TestFileEntry item;
        item.filename = fp.filename().u8string();
        item.filepath = full_utf8;
        item.description = parsed.description;
        item.total_count = static_cast<int>(parsed.parcels.size());
        item.warnings = parsed.warnings;

        std::set<int> stations;
        for (const auto& p : parsed.parcels) {
            if (p.completed == 0) {
                ++item.pending_count;
                stations.insert(p.station_id);
                if (p.center_id == 0 && p.parcel_type == 0) ++item.guopei_delivery;
                else if (p.center_id == 0 && p.parcel_type == 1) ++item.guopei_pickup;
                else if (p.center_id == 1 && p.parcel_type == 0) ++item.qizhi_delivery;
                else if (p.center_id == 1 && p.parcel_type == 1) ++item.qizhi_pickup;
            }
        }
        item.active_stations = static_cast<int>(stations.size());
        entries.push_back(std::move(item));
    }
    return entries;
}

bool export_markdown_report(
    const std::string& filepath_utf8,
    const SimulationResult& result,
    const CampusMap& campus_map,
    const SimConfig& config,
    const std::optional<ComparisonMetrics>& comparison
) {
    fs::path p = fs::u8path(filepath_utf8);
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::binary);
    if (!ofs.is_open()) return false;

    const auto& s = result.summary;
    ofs << std::fixed << std::setprecision(1);
    ofs << "# 校园无人驾驶快递车路线规划实验报告\n\n";
    ofs << "## 1. 实验配置与总览\n\n";
    ofs << "- 数据源：`" << result.source_name << "` | 调度模式：`" << result.mode
        << "` | 算法：`" << result.algorithm << "` | 多目标策略：`" << config.objective_mode << "`\n";
    ofs << "- 早晨出发中心：小食=`" << campus_map.get_station_name(config.initial_depot_xiaoshi)
        << "`（初电 `" << config.initial_battery_xiaoshi << "%`），小饭=`"
        << campus_map.get_station_name(config.initial_depot_xiaofan) << "`（初电 `"
        << config.initial_battery_xiaofan << "%`）\n";
    ofs << "- 路网状态：`" << campus_map.station_ids().size() << "` 站点 / `"
        << (campus_map.nodes().size() - campus_map.station_ids().size()) << "` 交叉口 / `"
        << campus_map.edges().size() << "` 边 | 封路 `" << campus_map.blocked_edges().size()
        << "` 段 | 拥堵 `" << campus_map.edge_multipliers().size() << "` 段\n";
    ofs << "- 完成件数：`" << s.newly_completed << "/" << s.initial_pending << "`（`"
        << std::setprecision(2) << s.completion_rate_pct << "%`） | 总里程：`"
        << std::setprecision(1) << s.total_distance_m << " m` | 总活跃时长：`"
        << s.total_active_sec << " s` | 峰值载重：`" << s.max_peak_load << "/" << config.max_capacity
        << "` | 最低返航电量：`" << std::setprecision(2) << s.min_end_battery << "%`\n\n";

    if (comparison.has_value()) {
        ofs << "## 2. 三算法阶梯对比\n\n| 算法 | 总里程 (m) | 活跃时长 (s) | 总耗电 (%) | 趟次 | 完成件数 |\n"
            << "| :--- | ---: | ---: | ---: | ---: | ---: |\n";
        for (const auto& t : comparison->tiers) {
            ofs << "| " << t.name << " | " << std::setprecision(1) << t.distance_m << " | "
                << t.active_sec << " | " << std::setprecision(2) << t.battery_used << " | "
                << t.trips << " | " << t.served << " |\n";
        }
        ofs << "\n- ALNS 相对贪心基准节距：`" << std::setprecision(1) << comparison->distance_saved_m
            << " m`（`" << std::setprecision(2) << comparison->distance_saved_pct
            << "%`），较 CW+2Opt 进一步节距：`" << std::setprecision(1) << comparison->alns_vs_cw_saved_m
            << " m`\n\n";
    }

    const auto& bm = result.pathfinding_benchmark;
    ofs << "## 3. 寻路算法基准（堆优化 Dijkstra vs 欧氏启发 A*）\n\n";
    ofs << "- 最优性一致性：`" << (bm.exact_match ? "100% 一致" : "存在偏差")
        << "` | 扩展节点：`A* " << bm.total_astar_expanded << " vs Dijkstra "
        << bm.total_dijkstra_expanded << "`（平均剪枝 `" << std::setprecision(1) << bm.pruned_pct << "%`）\n\n";

    ofs << "## 4. 逐趟行程汇总与站点序列\n\n";
    for (const auto& t : result.trips) {
        ofs << "### 行程 #" << t.trip_index << "（" << t.vehicle_name << " · " << t.slot_label
            << " 第" << t.wave_in_slot << "趟）\n\n";
        ofs << "- 区间：`" << campus_map.get_station_name(t.start_depot) << " -> "
            << campus_map.get_station_name(t.end_depot) << "` | 时段：`"
            << seconds_to_clock(t.start_time_sec) << " -> " << seconds_to_clock(t.end_time_sec)
            << "` | 里程：`" << std::setprecision(1) << t.total_distance_m << " m` | 派送 `"
            << t.total_delivered << "` / 揽收 `" << t.total_picked << "` | 峰值载重 `"
            << t.peak_load << "` | 电量 `" << std::setprecision(2) << t.start_battery
            << "% -> " << t.end_battery << "%`";
        if (!t.note.empty()) ofs << " | 备注：" << t.note;
        ofs << "\n- 停靠序列：`";
        for (std::size_t i = 0; i < t.stops.size(); ++i) {
            if (i > 0) ofs << " -> ";
            ofs << "[" << t.stops[i].station_id << "]" << t.stops[i].station_name;
            if (t.stops[i].role == "visit") {
                ofs << "(-" << t.stops[i].delivered_count << "/+" << t.stops[i].picked_count << ")";
            }
        }
        ofs << "`\n\n";
    }

    if (!result.carryover_files.empty()) {
        ofs << "## 5. 未完成包裹结转记录\n\n";
        for (const auto& cf : result.carryover_files) {
            ofs << "- `" << cf.filename << "`（余 `" << cf.count << "` 件）：" << cf.note << "\n";
        }
        ofs << "\n";
    }
    return ofs.good();
}

}  // namespace courier
