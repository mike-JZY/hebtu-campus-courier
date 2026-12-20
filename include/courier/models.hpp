#pragma once

/**
 * @file models.hpp
 * @brief 系统核心业务实体、配置参数与仿真结果数据模型。
 */

#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace courier {

/// 固定班次发车时刻（分钟数：09:00, 11:00, 15:00, 17:00）
constexpr int SCHEDULED_SLOTS_MIN[4] = {9 * 60, 11 * 60, 15 * 60, 17 * 60};
constexpr const char* SCHEDULED_SLOT_LABELS[4] = {"09:00", "11:00", "15:00", "17:00"};

/// 将 '0720' / '720' / '07:20' 转换为自 00:00 起的分钟数
inline int hhmm_to_minutes(const std::string& hhmm) {
    std::string cleaned;
    cleaned.reserve(hhmm.size());
    for (char ch : hhmm) {
        if (ch == ':' || std::isspace(static_cast<unsigned char>(ch))) {
            continue;
        }
        cleaned.push_back(ch);
    }
    if (cleaned.size() == 3) {
        cleaned.insert(cleaned.begin(), '0');
    }
    if (cleaned.size() != 4) {
        throw std::invalid_argument("非法时间格式: " + hhmm);
    }
    for (char ch : cleaned) {
        if (!std::isdigit(static_cast<unsigned char>(ch))) {
            throw std::invalid_argument("非法时间格式: " + hhmm);
        }
    }
    int hh = (cleaned[0] - '0') * 10 + (cleaned[1] - '0');
    int mm = (cleaned[2] - '0') * 10 + (cleaned[3] - '0');
    if (hh < 0 || hh > 23 || mm < 0 || mm > 59) {
        throw std::invalid_argument("时间超出范围: " + hhmm);
    }
    return hh * 60 + mm;
}

/// 将自 00:00 起的秒数格式化为 HH:MM:SS
inline std::string seconds_to_clock(double total_seconds) {
    long long sec_int = static_cast<long long>(std::llround(total_seconds));
    if (sec_int < 0) {
        sec_int = 0;
    }
    int hh = static_cast<int>((sec_int / 3600) % 24);
    int mm = static_cast<int>((sec_int % 3600) / 60);
    int ss = static_cast<int>(sec_int % 60);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hh, mm, ss);
    return std::string(buf);
}

inline std::string minutes_to_hhmm(double total_minutes) {
    return seconds_to_clock(total_minutes * 60.0);
}

/// 校园路网节点（含 24 个业务站点与 39 个道路交叉口/路边接驳点）
struct MapNode {
    int node_id = 0;
    std::string name;
    bool is_station = false;
    bool is_depot = false;
    std::string category;
    std::pair<double, double> pos_illustrated{0.0, 0.0};
    std::pair<double, double> pos_minimal{0.0, 0.0};
};

/// 单个包裹请求（严格对应任务书表 1–3 的 6 个字段）
struct Parcel {
    int parcel_id = 0;
    int center_id = 0;      // 0=国培中心, 1=启智园
    int parcel_type = 0;    // 0=派送(到达), 1=揽收(寄出)
    std::string time_str;   // 4 位数字 HHMM，如 "0720"
    int station_id = 2;     // 2..23
    int completed = 0;      // 0=未完成, 1=已完成

    int time_minutes() const { return hhmm_to_minutes(time_str); }
    std::string type_label() const { return (parcel_type == 0) ? "派送" : "揽收"; }

    std::string to_file_line() const {
        return std::to_string(parcel_id) + " " + std::to_string(center_id) + " " +
               std::to_string(parcel_type) + " " + time_str + " " +
               std::to_string(station_id) + " " + std::to_string(completed);
    }
};

/// 系统物理与仿真参数配置（默认值严格遵循任务书规则）
struct SimConfig {
    int max_capacity = 100;                  // 车上最大同时容纳包裹数（派送+揽收）
    double handling_sec_per_parcel = 5.0;    // 装卸单件耗时（秒）
    double stop_overhead_sec = 20.0;         // 每次停靠开关门启停损耗（秒）
    double drive_battery_per_km = 1.0;       // 行驶每公里耗电（%）
    double idle_battery_per_min = 0.2;       // 停靠等待每分钟耗电（%）
    double speed_mps = 4.0;                  // 校内巡航速度（m/s，约 14.4 km/h）
    double charge_rate_per_min = 1.0;        // 快递中心充电速率（%/min）
    double battery_safety_margin = 1.0;      // 返航安全保留电量（%）
    double initial_battery_xiaoshi = 100.0;  // 小食初始电量（%）
    double initial_battery_xiaofan = 100.0;  // 小饭初始电量（%）
    int initial_depot_xiaoshi = 0;           // 小食早晨起始中心（0=国培, 1=启智园）
    int initial_depot_xiaofan = 1;           // 小饭早晨起始中心（0=国培, 1=启智园）
    std::string objective_mode = "balanced"; // balanced / distance / time / battery
    int alns_iterations = 55;                // ALNS 自适应大邻域迭代轮数
};

/// 无人快递车实时状态
struct VehicleState {
    std::string vehicle_id;
    std::string name;
    int current_depot = 0;
    double battery = 100.0;
    double available_time_sec = 0.0;
};

/// 单趟行程中的一个停靠事件
struct TripStop {
    int station_id = 0;
    std::string station_name;
    std::string role;  // "start" / "visit" / "end"
    double arrive_time_sec = 0.0;
    double depart_time_sec = 0.0;
    int delivered_count = 0;
    int picked_count = 0;
    std::vector<int> delivered_ids;
    std::vector<int> picked_ids;
    int onboard_delivery_after = 0;
    int onboard_pickup_after = 0;
    double battery_arrive = 100.0;
    double battery_depart = 100.0;
    double dist_from_prev_m = 0.0;
    double drive_sec_from_prev = 0.0;
    double stop_sec = 0.0;
    std::vector<int> road_path_nodes;

    int total_onboard_after() const noexcept {
        return onboard_delivery_after + onboard_pickup_after;
    }
};

/// 单辆车的一次完整往返行程方案
struct TripPlan {
    int trip_index = 1;
    std::string slot_label;
    int wave_in_slot = 1;
    std::string vehicle_id;
    std::string vehicle_name;
    int start_depot = 0;
    int end_depot = 0;
    double start_time_sec = 0.0;
    double end_time_sec = 0.0;
    double start_battery = 100.0;
    double end_battery = 100.0;
    double total_distance_m = 0.0;
    double total_drive_sec = 0.0;
    double total_stop_sec = 0.0;
    int total_delivered = 0;
    int total_picked = 0;
    int peak_load = 0;
    std::vector<TripStop> stops;
    std::string algorithm;
    std::string note;
};

struct CarryoverFileMeta {
    std::string filename;
    std::string filepath;
    int count = 0;
    std::string tag;
    std::string note;
};

struct AlnsIterPoint {
    int iter = 0;
    double current_dist = 0.0;
    double best_dist = 0.0;
    int served = 0;
    double temp = 0.0;
    std::string op;
};

struct AlnsRunStats {
    int iterations = 0;
    double initial_dist_m = 0.0;
    double final_dist_m = 0.0;
    double improved_m = 0.0;
    std::map<std::string, double> destroy_weights;
    std::map<std::string, double> repair_weights;
    std::map<std::string, int> destroy_wins;
    std::map<std::string, int> repair_wins;
    std::vector<AlnsIterPoint> convergence;
};

struct AlnsSummaryStats {
    int trips_optimized = 0;
    int inter_route_improvements = 0;
    double featured_initial_m = 0.0;
    double featured_final_m = 0.0;
    double featured_improved_m = 0.0;
    std::vector<AlnsIterPoint> convergence;
    std::map<std::string, double> destroy_weights;
    std::map<std::string, double> repair_weights;
    std::map<std::string, int> destroy_wins;
    std::map<std::string, int> repair_wins;
};

struct TelemetryPoint {
    double sec = 0.0;
    std::string clock;
    double battery = 100.0;
    int deliv = 0;
    int pick = 0;
    int load = 0;
    std::string station;
};

struct PathPairBench {
    int from_id = 0;
    int to_id = 0;
    std::string from_name;
    std::string to_name;
    double cost_m = 0.0;
    int dijkstra_expanded = 0;
    int astar_expanded = 0;
    double pruned_pct = 0.0;
};

struct PathfindingBenchmark {
    bool exact_match = true;
    int total_dijkstra_expanded = 0;
    int total_astar_expanded = 0;
    double pruned_pct = 0.0;
    int blocked_count = 0;
    int congested_count = 0;
    std::vector<PathPairBench> pairs;
};

struct SimulationSummary {
    int initial_total = 0;
    int initial_pending = 0;
    int newly_completed = 0;
    int total_delivered = 0;
    int total_picked = 0;
    int uncompleted_count = 0;
    double completion_rate_pct = 100.0;
    int trip_count = 0;
    double total_distance_m = 0.0;
    double total_drive_sec = 0.0;
    double total_stop_sec = 0.0;
    double total_active_sec = 0.0;
    double total_battery_used = 0.0;
    int max_peak_load = 0;
    double min_end_battery = 100.0;
    int cross_center_trips = 0;
    std::string objective_mode = "balanced";
    int inter_route_improvements = 0;
};

struct FinalVehicleInfo {
    std::string vehicle_id;
    std::string name;
    int current_depot = 0;
    std::string current_depot_name;
    double battery = 100.0;
    std::string available_clock;
};

struct SimulationResult {
    std::string mode;
    std::string algorithm;
    std::string source_name;
    std::vector<TripPlan> trips;
    std::vector<Parcel> completed_parcels;
    std::vector<Parcel> uncompleted_parcels;
    std::vector<CarryoverFileMeta> carryover_files;
    std::vector<FinalVehicleInfo> final_vehicles;
    SimulationSummary summary;
    std::optional<AlnsSummaryStats> alns_stats;
    std::map<std::string, std::vector<TelemetryPoint>> telemetry_curves;
    PathfindingBenchmark pathfinding_benchmark;
};

struct TierSummary {
    std::string id;
    std::string name;
    double distance_m = 0.0;
    double active_sec = 0.0;
    double battery_used = 0.0;
    int trips = 0;
    int served = 0;
};

struct ComparisonMetrics {
    double distance_saved_m = 0.0;
    double distance_saved_pct = 0.0;
    double alns_vs_cw_saved_m = 0.0;
    double alns_vs_cw_saved_pct = 0.0;
    double time_saved_sec = 0.0;
    double time_saved_pct = 0.0;
    double battery_saved_pct = 0.0;
    std::vector<TierSummary> tiers;
};

struct ComparisonResult {
    SimulationResult alns;
    SimulationResult optimized;
    SimulationResult greedy;
    ComparisonMetrics comparison;
};

}  // namespace courier
