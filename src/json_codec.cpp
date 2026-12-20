#include "courier/json_codec.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace courier {

namespace {

void append_utf8(std::string& out, unsigned int cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

/// 递归下降 JSON 语法分析器
class JsonParser {
public:
    explicit JsonParser(const std::string& src) : src_(src), pos_(0) {}

    JsonValue parse() {
        skip_ws();
        JsonValue val = parse_value();
        skip_ws();
        if (pos_ != src_.size()) {
            throw std::runtime_error("JSON 末尾存在多余字符");
        }
        return val;
    }

private:
    void skip_ws() {
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) {
            ++pos_;
        }
    }

    char peek() const {
        if (pos_ >= src_.size()) throw std::runtime_error("JSON 意外提前结束");
        return src_[pos_];
    }

    char get() {
        char c = peek();
        ++pos_;
        return c;
    }

    JsonValue parse_value() {
        skip_ws();
        char c = peek();
        if (c == '{') return parse_object();
        if (c == '[') return parse_array();
        if (c == '"') return parse_string_val();
        if (c == 't') return parse_literal("true", true);
        if (c == 'f') return parse_literal("false", false);
        if (c == 'n') return parse_null();
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return parse_number();
        throw std::runtime_error(std::string("JSON 非法起始字符: ") + c);
    }

    JsonValue parse_literal(const char* lit, bool val) {
        for (const char* p = lit; *p != '\0'; ++p) {
            if (get() != *p) throw std::runtime_error("JSON 布尔字面量错误");
        }
        JsonValue out;
        out.type = JsonValue::Type::Bool;
        out.bool_val = val;
        return out;
    }

    JsonValue parse_null() {
        for (const char* p = "null"; *p != '\0'; ++p) {
            if (get() != *p) throw std::runtime_error("JSON null 字面量错误");
        }
        return JsonValue{};
    }

    unsigned int parse_hex4() {
        unsigned int val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = get();
            val <<= 4;
            if (c >= '0' && c <= '9') val |= static_cast<unsigned int>(c - '0');
            else if (c >= 'a' && c <= 'f') val |= static_cast<unsigned int>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') val |= static_cast<unsigned int>(10 + c - 'A');
            else throw std::runtime_error("JSON \\u 转义非法");
        }
        return val;
    }

    std::string parse_string_raw() {
        if (get() != '"') throw std::runtime_error("JSON 字符串缺少起始引号");
        std::string out;
        while (pos_ < src_.size()) {
            char c = get();
            if (c == '"') return out;
            if (c == '\\') {
                char esc = get();
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        unsigned int cp = parse_hex4();
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 2 <= src_.size() &&
                            src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            unsigned int low = parse_hex4();
                            if (low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            }
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default: throw std::runtime_error("JSON 未知转义字符");
                }
            } else {
                out.push_back(c);
            }
        }
        throw std::runtime_error("JSON 字符串未闭合");
    }

    JsonValue parse_string_val() {
        JsonValue v;
        v.type = JsonValue::Type::String;
        v.str_val = parse_string_raw();
        return v;
    }

    JsonValue parse_number() {
        std::size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        JsonValue v;
        v.type = JsonValue::Type::Number;
        v.num_val = std::stod(src_.substr(start, pos_ - start));
        return v;
    }

    JsonValue parse_array() {
        (void)get();  // '['
        JsonValue v;
        v.type = JsonValue::Type::Array;
        skip_ws();
        if (peek() == ']') { (void)get(); return v; }
        while (true) {
            v.arr_val.push_back(parse_value());
            skip_ws();
            char c = get();
            if (c == ']') break;
            if (c != ',') throw std::runtime_error("JSON 数组缺少逗号");
        }
        return v;
    }

    JsonValue parse_object() {
        (void)get();  // '{'
        JsonValue v;
        v.type = JsonValue::Type::Object;
        skip_ws();
        if (peek() == '}') { (void)get(); return v; }
        while (true) {
            skip_ws();
            std::string key = parse_string_raw();
            skip_ws();
            if (get() != ':') throw std::runtime_error("JSON 对象缺少冒号");
            v.obj_val[std::move(key)] = parse_value();
            skip_ws();
            char c = get();
            if (c == '}') break;
            if (c != ',') throw std::runtime_error("JSON 对象缺少逗号");
        }
        return v;
    }

    const std::string& src_;
    std::size_t pos_;
};

}  // namespace

JsonValue parse_json(const std::string& text) {
    JsonParser parser(text);
    return parser.parse();
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::string json_str(const std::string& s) {
    return "\"" + json_escape(s) + "\"";
}

std::string json_num(double v, int prec) {
    if (!std::isfinite(v)) return "0";
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(prec) << v;
    return oss.str();
}

std::string serialize_pathfinding_benchmark(const PathfindingBenchmark& bm) {
    std::ostringstream j;
    j << "{"
      << "\"exact_match\":" << (bm.exact_match ? "true" : "false") << ","
      << "\"total_dijkstra_expanded\":" << bm.total_dijkstra_expanded << ","
      << "\"total_astar_expanded\":" << bm.total_astar_expanded << ","
      << "\"pruned_pct\":" << json_num(bm.pruned_pct, 1) << ","
      << "\"blocked_count\":" << bm.blocked_count << ","
      << "\"congested_count\":" << bm.congested_count << ","
      << "\"pairs\":[";
    for (std::size_t i = 0; i < bm.pairs.size(); ++i) {
        if (i > 0) j << ",";
        const auto& pr = bm.pairs[i];
        j << "{\"from_id\":" << pr.from_id << ",\"to_id\":" << pr.to_id
          << ",\"from\":" << json_str(pr.from_name)
          << ",\"to\":" << json_str(pr.to_name)
          << ",\"cost_m\":" << json_num(pr.cost_m, 1)
          << ",\"dijkstra_expanded\":" << pr.dijkstra_expanded
          << ",\"astar_expanded\":" << pr.astar_expanded
          << ",\"pruned_pct\":" << json_num(pr.pruned_pct, 1) << "}";
    }
    j << "]}";
    return j.str();
}

std::string serialize_map_json(const CampusMap& campus_map) {
    std::ostringstream j;
    j << "{"
      << "\"station_count\":" << campus_map.station_ids().size() << ","
      << "\"junction_count\":" << (campus_map.nodes().size() - campus_map.station_ids().size()) << ","
      << "\"edge_count\":" << campus_map.edges().size() << ","
      << "\"active_preset\":" << json_str(campus_map.active_preset_id()) << ","
      << "\"congestion_factor\":" << json_num(campus_map.congestion_factor(), 1) << ","
      << "\"nodes\":{";
    bool first = true;
    for (const auto& kv : campus_map.nodes()) {
        if (!first) j << ",";
        first = false;
        const auto& n = kv.second;
        j << "\"" << n.node_id << "\":{"
          << "\"id\":" << n.node_id
          << ",\"name\":" << json_str(n.name)
          << ",\"is_station\":" << (n.is_station ? "true" : "false")
          << ",\"is_depot\":" << (n.is_depot ? "true" : "false")
          << ",\"category\":" << json_str(n.category)
          << ",\"x\":" << json_num(n.pos_minimal.first, 4)
          << ",\"y\":" << json_num(n.pos_minimal.second, 4)
          << ",\"ix\":" << json_num(n.pos_illustrated.first, 4)
          << ",\"iy\":" << json_num(n.pos_illustrated.second, 4) << "}";
    }
    j << "},\"edges\":[";
    for (std::size_t i = 0; i < campus_map.edges().size(); ++i) {
        if (i > 0) j << ",";
        const auto& e = campus_map.edges()[i];
        EdgeKey ek = make_edge_key(e.u, e.v);
        bool blocked = campus_map.blocked_edges().count(ek) != 0;
        bool congested = campus_map.edge_multipliers().count(ek) != 0;
        bool spur = campus_map.nodes().at(e.u).is_station || campus_map.nodes().at(e.v).is_station;
        j << "{\"u\":" << e.u << ",\"v\":" << e.v
          << ",\"weight\":" << json_num(e.weight, 1)
          << ",\"road_name\":" << json_str(e.road_name)
          << ",\"blocked\":" << (blocked ? "true" : "false")
          << ",\"congested\":" << (congested ? "true" : "false")
          << ",\"is_spur\":" << (spur ? "true" : "false") << "}";
    }
    j << "],\"road_presets\":[";
    const auto& presets = get_road_event_presets();
    for (std::size_t i = 0; i < presets.size(); ++i) {
        if (i > 0) j << ",";
        const auto& pr = presets[i];
        j << "{\"id\":" << json_str(pr.id)
          << ",\"name\":" << json_str(pr.name)
          << ",\"desc\":" << json_str(pr.desc) << "}";
    }
    j << "],\"rejected_blocks\":[";
    for (std::size_t i = 0; i < campus_map.rejected_blocks().size(); ++i) {
        if (i > 0) j << ",";
        const auto& ek = campus_map.rejected_blocks()[i];
        j << "[" << ek.first << "," << ek.second << "]";
    }
    j << "],\"pathfinding_benchmark\":"
      << serialize_pathfinding_benchmark(campus_map.benchmark_dijkstra_vs_astar()) << "}";
    return j.str();
}

std::string serialize_test_files_json(const std::vector<TestFileEntry>& entries) {
    std::ostringstream j;
    j << "[";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) j << ",";
        const auto& e = entries[i];
        j << "{\"filename\":" << json_str(e.filename)
          << ",\"description\":" << json_str(e.description)
          << ",\"total_count\":" << e.total_count
          << ",\"pending_count\":" << e.pending_count
          << ",\"active_stations\":" << e.active_stations
          << ",\"guopei_delivery\":" << e.guopei_delivery
          << ",\"guopei_pickup\":" << e.guopei_pickup
          << ",\"qizhi_delivery\":" << e.qizhi_delivery
          << ",\"qizhi_pickup\":" << e.qizhi_pickup << "}";
    }
    j << "]";
    return j.str();
}

std::string serialize_config_json(const SimConfig& config) {
    std::ostringstream j;
    j << "{"
      << "\"max_capacity\":" << config.max_capacity << ","
      << "\"speed_mps\":" << json_num(config.speed_mps, 1) << ","
      << "\"charge_rate_per_min\":" << json_num(config.charge_rate_per_min, 2) << ","
      << "\"battery_safety_margin\":" << json_num(config.battery_safety_margin, 1) << ","
      << "\"initial_battery_xiaoshi\":" << json_num(config.initial_battery_xiaoshi, 1) << ","
      << "\"initial_battery_xiaofan\":" << json_num(config.initial_battery_xiaofan, 1) << ","
      << "\"initial_depot_xiaoshi\":" << config.initial_depot_xiaoshi << ","
      << "\"initial_depot_xiaofan\":" << config.initial_depot_xiaofan << ","
      << "\"objective_mode\":" << json_str(config.objective_mode) << ","
      << "\"alns_iterations\":" << config.alns_iterations
      << "}";
    return j.str();
}

std::string serialize_plan_response_json(
    const SimulationResult& result,
    const CampusMap& campus_map,
    const SimConfig& config,
    const std::optional<ComparisonMetrics>& comparison,
    const std::vector<std::string>& warnings
) {
    std::ostringstream j;
    const auto& s = result.summary;

    j << "{"
      << "\"ok\":true,"
      << "\"source_name\":" << json_str(result.source_name) << ","
      << "\"mode\":" << json_str(result.mode) << ","
      << "\"algorithm\":" << json_str(result.algorithm) << ","
      << "\"config\":" << serialize_config_json(config) << ","
      << "\"warnings\":[";
    for (std::size_t i = 0; i < warnings.size(); ++i) {
        if (i > 0) j << ",";
        j << json_str(warnings[i]);
    }
    j << "],\"summary\":{"
      << "\"initial_total\":" << s.initial_total << ","
      << "\"initial_pending\":" << s.initial_pending << ","
      << "\"newly_completed\":" << s.newly_completed << ","
      << "\"total_delivered\":" << s.total_delivered << ","
      << "\"total_picked\":" << s.total_picked << ","
      << "\"uncompleted_count\":" << s.uncompleted_count << ","
      << "\"completion_rate_pct\":" << json_num(s.completion_rate_pct, 2) << ","
      << "\"trip_count\":" << s.trip_count << ","
      << "\"cross_center_trips\":" << s.cross_center_trips << ","
      << "\"total_distance_m\":" << json_num(s.total_distance_m, 1) << ","
      << "\"total_drive_sec\":" << json_num(s.total_drive_sec, 1) << ","
      << "\"total_stop_sec\":" << json_num(s.total_stop_sec, 1) << ","
      << "\"total_active_sec\":" << json_num(s.total_active_sec, 1) << ","
      << "\"total_battery_used\":" << json_num(s.total_battery_used, 2) << ","
      << "\"max_peak_load\":" << s.max_peak_load << ","
      << "\"min_end_battery\":" << json_num(s.min_end_battery, 2) << ","
      << "\"inter_route_improvements\":" << s.inter_route_improvements
      << "},\"trips\":[";

    for (std::size_t ti = 0; ti < result.trips.size(); ++ti) {
        if (ti > 0) j << ",";
        const auto& t = result.trips[ti];
        j << "{"
          << "\"trip_index\":" << t.trip_index << ","
          << "\"slot_label\":" << json_str(t.slot_label) << ","
          << "\"wave_in_slot\":" << t.wave_in_slot << ","
          << "\"vehicle_id\":" << json_str(t.vehicle_id) << ","
          << "\"vehicle_name\":" << json_str(t.vehicle_name) << ","
          << "\"start_depot\":" << t.start_depot << ","
          << "\"end_depot\":" << t.end_depot << ","
          << "\"start_depot_name\":" << json_str(campus_map.get_station_name(t.start_depot)) << ","
          << "\"end_depot_name\":" << json_str(campus_map.get_station_name(t.end_depot)) << ","
          << "\"start_time_sec\":" << json_num(t.start_time_sec, 1) << ","
          << "\"end_time_sec\":" << json_num(t.end_time_sec, 1) << ","
          << "\"start_clock\":" << json_str(seconds_to_clock(t.start_time_sec)) << ","
          << "\"end_clock\":" << json_str(seconds_to_clock(t.end_time_sec)) << ","
          << "\"start_battery\":" << json_num(t.start_battery, 2) << ","
          << "\"end_battery\":" << json_num(t.end_battery, 2) << ","
          << "\"total_distance_m\":" << json_num(t.total_distance_m, 1) << ","
          << "\"total_delivered\":" << t.total_delivered << ","
          << "\"total_picked\":" << t.total_picked << ","
          << "\"peak_load\":" << t.peak_load << ","
          << "\"note\":" << json_str(t.note) << ","
          << "\"stops\":[";
        for (std::size_t si = 0; si < t.stops.size(); ++si) {
            if (si > 0) j << ",";
            const auto& st = t.stops[si];
            j << "{"
              << "\"station_id\":" << st.station_id << ","
              << "\"station_name\":" << json_str(st.station_name) << ","
              << "\"role\":" << json_str(st.role) << ","
              << "\"arrive_sec\":" << json_num(st.arrive_time_sec, 1) << ","
              << "\"depart_sec\":" << json_num(st.depart_time_sec, 1) << ","
              << "\"arrive_clock\":" << json_str(seconds_to_clock(st.arrive_time_sec)) << ","
              << "\"depart_clock\":" << json_str(seconds_to_clock(st.depart_time_sec)) << ","
              << "\"deliv\":" << st.delivered_count << ","
              << "\"pick\":" << st.picked_count << ","
              << "\"on_deliv\":" << st.onboard_delivery_after << ","
              << "\"on_pick\":" << st.onboard_pickup_after << ","
              << "\"bat_arr\":" << json_num(st.battery_arrive, 2) << ","
              << "\"bat_dep\":" << json_num(st.battery_depart, 2) << ","
              << "\"dist_m\":" << json_num(st.dist_from_prev_m, 1) << ","
              << "\"path\":[";
            for (std::size_t pi = 0; pi < st.road_path_nodes.size(); ++pi) {
                if (pi > 0) j << ",";
                j << st.road_path_nodes[pi];
            }
            j << "]}";
        }
        j << "]}";
    }

    // 未完成结转文本与文件列表
    std::ostringstream uncomp_text;
    for (std::size_t i = 0; i < result.uncompleted_parcels.size(); ++i) {
        if (i > 0) uncomp_text << "\n";
        uncomp_text << result.uncompleted_parcels[i].to_file_line();
    }
    j << "],\"uncompleted_text\":" << json_str(uncomp_text.str()) << ",\"carryover_files\":[";
    for (std::size_t i = 0; i < result.carryover_files.size(); ++i) {
        if (i > 0) j << ",";
        const auto& cf = result.carryover_files[i];
        j << "{\"filename\":" << json_str(cf.filename)
          << ",\"filepath\":" << json_str(cf.filepath)
          << ",\"count\":" << cf.count
          << ",\"note\":" << json_str(cf.note) << "}";
    }

    // 车辆终态
    j << "],\"final_vehicles\":[";
    for (std::size_t i = 0; i < result.final_vehicles.size(); ++i) {
        if (i > 0) j << ",";
        const auto& fv = result.final_vehicles[i];
        j << "{\"vehicle_id\":" << json_str(fv.vehicle_id)
          << ",\"name\":" << json_str(fv.name)
          << ",\"depot\":" << fv.current_depot
          << ",\"depot_name\":" << json_str(fv.current_depot_name)
          << ",\"battery\":" << json_num(fv.battery, 2)
          << ",\"available_clock\":" << json_str(fv.available_clock) << "}";
    }

    // 时序遥测曲线
    j << "],\"telemetry\":{";
    bool first_veh = true;
    for (const auto& kv : result.telemetry_curves) {
        if (!first_veh) j << ",";
        first_veh = false;
        j << json_str(kv.first) << ":[";
        for (std::size_t i = 0; i < kv.second.size(); ++i) {
            if (i > 0) j << ",";
            const auto& pt = kv.second[i];
            j << "{\"sec\":" << json_num(pt.sec, 1)
              << ",\"clock\":" << json_str(pt.clock)
              << ",\"bat\":" << json_num(pt.battery, 2)
              << ",\"deliv\":" << pt.deliv
              << ",\"pick\":" << pt.pick
              << ",\"load\":" << pt.load
              << ",\"station\":" << json_str(pt.station) << "}";
        }
        j << "]";
    }

    // ALNS 收敛与算子权重
    j << "},\"alns\":";
    if (result.alns_stats.has_value()) {
        const auto& a = *result.alns_stats;
        j << "{"
          << "\"trips_optimized\":" << a.trips_optimized << ","
          << "\"inter_route_improvements\":" << a.inter_route_improvements << ","
          << "\"initial_m\":" << json_num(a.featured_initial_m, 1) << ","
          << "\"final_m\":" << json_num(a.featured_final_m, 1) << ","
          << "\"improved_m\":" << json_num(a.featured_improved_m, 1) << ","
          << "\"destroy_weights\":{";
        bool fk = true;
        for (const auto& kv : a.destroy_weights) {
            if (!fk) j << ",";
            fk = false;
            j << json_str(kv.first) << ":" << json_num(kv.second, 2);
        }
        j << "},\"repair_weights\":{";
        fk = true;
        for (const auto& kv : a.repair_weights) {
            if (!fk) j << ",";
            fk = false;
            j << json_str(kv.first) << ":" << json_num(kv.second, 2);
        }
        j << "},\"convergence\":[";
        for (std::size_t i = 0; i < a.convergence.size(); ++i) {
            if (i > 0) j << ",";
            const auto& pt = a.convergence[i];
            j << "{\"iter\":" << pt.iter
              << ",\"cur\":" << json_num(pt.current_dist, 1)
              << ",\"best\":" << json_num(pt.best_dist, 1)
              << ",\"op\":" << json_str(pt.op) << "}";
        }
        j << "]}";
    } else {
        j << "null";
    }

    // 三算法对比
    j << ",\"comparison\":";
    if (comparison.has_value()) {
        const auto& c = *comparison;
        j << "{"
          << "\"dist_saved_m\":" << json_num(c.distance_saved_m, 1) << ","
          << "\"dist_saved_pct\":" << json_num(c.distance_saved_pct, 2) << ","
          << "\"alns_vs_cw_m\":" << json_num(c.alns_vs_cw_saved_m, 1) << ","
          << "\"time_saved_pct\":" << json_num(c.time_saved_pct, 2) << ","
          << "\"bat_saved_pct\":" << json_num(c.battery_saved_pct, 2) << ","
          << "\"tiers\":[";
        for (std::size_t i = 0; i < c.tiers.size(); ++i) {
            if (i > 0) j << ",";
            const auto& t = c.tiers[i];
            j << "{\"id\":" << json_str(t.id)
              << ",\"name\":" << json_str(t.name)
              << ",\"dist\":" << json_num(t.distance_m, 1)
              << ",\"sec\":" << json_num(t.active_sec, 1)
              << ",\"bat\":" << json_num(t.battery_used, 2)
              << ",\"trips\":" << t.trips
              << ",\"served\":" << t.served << "}";
        }
        j << "]}";
    } else {
        j << "null";
    }

    j << ",\"pathfinding_benchmark\":"
      << serialize_pathfinding_benchmark(result.pathfinding_benchmark) << "}";
    return j.str();
}

}  // namespace courier
