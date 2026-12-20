#include "courier/validator.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <set>
#include <sstream>

namespace courier {

/**
 * 精确 VRPSPD（带同步取送货的车辆路径问题）物理校验与行程构造器：
 * 1. 动态容量数学不变量：设已确认前缀站点的全程峰值载重为 prefix_peak_load，累计已揽收为 cur_picked_total。
 *    向末尾追加新站点 s 时：
 *    - 为 s 增加的派送件 take_d 会使出发及所有前置站点载重同时 +take_d，故上界为 max_capacity - prefix_peak_load；
 *    - 到达 s 先卸下 take_d 后，车上仅剩先前揽收的 cur_picked_total 件，故最多可揽收 max_capacity - cur_picked_total 件；
 * 2. 返航安全电量前瞻：每尝试接入站点 s 前，提前扣除“去 s 行驶 + 在 s 装卸 + 从 s 返航终点充电桩”三段总耗电，
 *    100% 保证到达终点快递中心时剩余电量 >= battery_safety_margin。
 */
std::optional<TripPlan> simulate_and_trim_trip(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& visit_sequence,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot,
    const std::string& algorithm,
    bool allow_empty_reposition
) {
    if (visit_sequence.empty() && !(allow_empty_reposition && start_depot != end_depot)) {
        return std::nullopt;
    }

    if (start_depot != end_depot) {
        double direct_dist = campus_map.get_distance(start_depot, end_depot);
        if (start_battery - calc_drive_battery(direct_dist, config) <
            config.battery_safety_margin - 1e-9) {
            return std::nullopt;
        }
    }

    struct CommittedStop {
        int sid;
        std::vector<Parcel> deliv;
        std::vector<Parcel> pick;
    };

    std::vector<CommittedStop> committed;
    int prefix_peak_load = 0;
    int cur_picked_total = 0;
    int cur_node = start_depot;
    double used_battery_so_far = 0.0;
    std::set<int> visited_set;

    for (int sid : visit_sequence) {
        if (visited_set.count(sid) != 0 || sid == 0 || sid == 1) continue;
        auto dit = delivery_pool.find(sid);
        auto pit = pickup_pool.find(sid);
        int avail_d_cnt = (dit != delivery_pool.end()) ? static_cast<int>(dit->second.size()) : 0;
        int avail_p_cnt = (pit != pickup_pool.end()) ? static_cast<int>(pit->second.size()) : 0;
        if (avail_d_cnt == 0 && avail_p_cnt == 0) continue;

        int max_d = std::min(avail_d_cnt, config.max_capacity - prefix_peak_load);
        int max_p = std::min(avail_p_cnt, config.max_capacity - cur_picked_total);
        if (max_d <= 0 && max_p <= 0) continue;

        double dist_to_s = campus_map.get_distance(cur_node, sid);
        double dist_s_to_end = campus_map.get_distance(sid, end_depot);
        double drive_bat_to_s = calc_drive_battery(dist_to_s, config);
        double drive_bat_back = calc_drive_battery(dist_s_to_end, config);

        double rem_for_stop =
            start_battery - config.battery_safety_margin - used_battery_so_far - drive_bat_to_s -
            drive_bat_back;
        if (rem_for_stop < 0.0) continue;

        double min_stop_bat =
            calc_idle_battery(config.stop_overhead_sec + config.handling_sec_per_parcel, config);
        if (rem_for_stop < min_stop_bat - 1e-9) continue;

        double max_stop_sec_allowed =
            (rem_for_stop / std::max(1e-9, config.idle_battery_per_min)) * 60.0;
        double avail_handling_sec = max_stop_sec_allowed - config.stop_overhead_sec + 1e-9;
        if (avail_handling_sec < config.handling_sec_per_parcel) continue;
        int max_items_by_bat =
            static_cast<int>(std::floor(avail_handling_sec / config.handling_sec_per_parcel));
        if (max_items_by_bat <= 0) continue;

        int take_d = std::min(max_d, max_items_by_bat);
        int take_p = std::min(max_p, max_items_by_bat - take_d);
        if (take_d <= 0 && take_p <= 0) continue;

        std::vector<Parcel> deliv_taken;
        if (take_d > 0 && dit != delivery_pool.end()) {
            deliv_taken.assign(dit->second.begin(), dit->second.begin() + take_d);
        }
        std::vector<Parcel> pick_taken;
        if (take_p > 0 && pit != pickup_pool.end()) {
            pick_taken.assign(pit->second.begin(), pit->second.begin() + take_p);
        }

        double stop_sec = calc_stop_time(take_d, take_p, config);
        double stop_bat = calc_idle_battery(stop_sec, config);

        if (!committed.empty()) {
            prefix_peak_load += take_d;
        } else {
            prefix_peak_load = take_d;
        }
        cur_picked_total += take_p;
        prefix_peak_load = std::max(prefix_peak_load, cur_picked_total);

        used_battery_so_far += drive_bat_to_s + stop_bat;
        cur_node = sid;
        visited_set.insert(sid);
        committed.push_back(CommittedStop{sid, std::move(deliv_taken), std::move(pick_taken)});
    }

    if (committed.empty() && !(allow_empty_reposition && start_depot != end_depot)) {
        return std::nullopt;
    }

    int total_deliv = 0, total_pick = 0;
    for (const auto& c : committed) {
        total_deliv += static_cast<int>(c.deliv.size());
        total_pick += static_cast<int>(c.pick.size());
    }

    std::vector<TripStop> stops;
    stops.reserve(committed.size() + 2);

    double now_sec = start_time_sec;
    double now_bat = start_battery;
    int onboard_deliv = total_deliv;
    int onboard_pick = 0;
    int peak_load = onboard_deliv;
    double total_dist = 0.0, total_drive_sec = 0.0, total_stop_sec = 0.0;

    TripStop start_stop;
    start_stop.station_id = start_depot;
    start_stop.station_name = campus_map.get_station_name(start_depot);
    start_stop.role = "start";
    start_stop.arrive_time_sec = now_sec;
    start_stop.depart_time_sec = now_sec;
    start_stop.onboard_delivery_after = onboard_deliv;
    start_stop.onboard_pickup_after = onboard_pick;
    start_stop.battery_arrive = now_bat;
    start_stop.battery_depart = now_bat;
    start_stop.road_path_nodes = {start_depot};
    stops.push_back(std::move(start_stop));

    int prev_sid = start_depot;
    for (const auto& c : committed) {
        double dist_m = campus_map.get_distance(prev_sid, c.sid);
        double eff_cost = campus_map.get_effective_cost(prev_sid, c.sid);
        std::vector<int> path_nodes = campus_map.get_path_nodes(prev_sid, c.sid);
        double drive_sec = eff_cost / config.speed_mps;
        double drive_bat = calc_drive_battery(dist_m, config);

        double arrive_sec = now_sec + drive_sec;
        double arrive_bat = now_bat - drive_bat;

        int d_cnt = static_cast<int>(c.deliv.size());
        int p_cnt = static_cast<int>(c.pick.size());
        double stop_sec = calc_stop_time(d_cnt, p_cnt, config);
        double stop_bat = calc_idle_battery(stop_sec, config);

        peak_load = std::max(peak_load, onboard_deliv + onboard_pick);
        onboard_deliv -= d_cnt;
        onboard_pick += p_cnt;
        peak_load = std::max(peak_load, onboard_deliv + onboard_pick);

        double depart_sec = arrive_sec + stop_sec;
        double depart_bat = arrive_bat - stop_bat;

        TripStop vst;
        vst.station_id = c.sid;
        vst.station_name = campus_map.get_station_name(c.sid);
        vst.role = "visit";
        vst.arrive_time_sec = arrive_sec;
        vst.depart_time_sec = depart_sec;
        vst.delivered_count = d_cnt;
        vst.picked_count = p_cnt;
        for (const auto& p : c.deliv) vst.delivered_ids.push_back(p.parcel_id);
        for (const auto& p : c.pick) vst.picked_ids.push_back(p.parcel_id);
        vst.onboard_delivery_after = onboard_deliv;
        vst.onboard_pickup_after = onboard_pick;
        vst.battery_arrive = arrive_bat;
        vst.battery_depart = depart_bat;
        vst.dist_from_prev_m = dist_m;
        vst.drive_sec_from_prev = drive_sec;
        vst.stop_sec = stop_sec;
        vst.road_path_nodes = std::move(path_nodes);
        stops.push_back(std::move(vst));

        total_dist += dist_m;
        total_drive_sec += drive_sec;
        total_stop_sec += stop_sec;
        now_sec = depart_sec;
        now_bat = depart_bat;
        prev_sid = c.sid;
    }

    double ret_dist = campus_map.get_distance(prev_sid, end_depot);
    double ret_eff_cost = campus_map.get_effective_cost(prev_sid, end_depot);
    std::vector<int> ret_path = campus_map.get_path_nodes(prev_sid, end_depot);
    double ret_drive_sec = ret_eff_cost / config.speed_mps;
    double ret_drive_bat = calc_drive_battery(ret_dist, config);

    double end_arrive_sec = now_sec + ret_drive_sec;
    double end_bat = now_bat - ret_drive_bat;
    double end_unload_sec =
        (total_pick > 0) ? static_cast<double>(total_pick) * config.handling_sec_per_parcel : 0.0;
    double end_depart_sec = end_arrive_sec + end_unload_sec;

    TripStop end_stop;
    end_stop.station_id = end_depot;
    end_stop.station_name = campus_map.get_station_name(end_depot);
    end_stop.role = "end";
    end_stop.arrive_time_sec = end_arrive_sec;
    end_stop.depart_time_sec = end_depart_sec;
    end_stop.battery_arrive = end_bat;
    end_stop.battery_depart = end_bat;
    end_stop.dist_from_prev_m = ret_dist;
    end_stop.drive_sec_from_prev = ret_drive_sec;
    end_stop.stop_sec = end_unload_sec;
    end_stop.road_path_nodes = std::move(ret_path);
    stops.push_back(std::move(end_stop));

    total_dist += ret_dist;
    total_drive_sec += ret_drive_sec;
    total_stop_sec += end_unload_sec;

    std::string note;
    if (committed.empty() && start_depot != end_depot) {
        note = "跨中心空驶调拨支援(" + campus_map.get_station_name(start_depot) + "->" +
               campus_map.get_station_name(end_depot) + ")";
    } else if (start_depot != end_depot) {
        note = "跨中心取送(" + campus_map.get_station_name(start_depot) + "发->回" +
               campus_map.get_station_name(end_depot) + "，沿途揽收" +
               campus_map.get_station_name(end_depot) + "寄件)";
    }

    TripPlan plan;
    plan.trip_index = trip_index;
    plan.slot_label = slot_label;
    plan.wave_in_slot = wave_in_slot;
    plan.vehicle_id = vehicle.vehicle_id;
    plan.vehicle_name = vehicle.name;
    plan.start_depot = start_depot;
    plan.end_depot = end_depot;
    plan.start_time_sec = start_time_sec;
    plan.end_time_sec = end_depart_sec;
    plan.start_battery = start_battery;
    plan.end_battery = end_bat;
    plan.total_distance_m = total_dist;
    plan.total_drive_sec = total_drive_sec;
    plan.total_stop_sec = total_stop_sec;
    plan.total_delivered = total_deliv;
    plan.total_picked = total_pick;
    plan.peak_load = peak_load;
    plan.stops = std::move(stops);
    plan.algorithm = algorithm;
    plan.note = std::move(note);
    return plan;
}

std::vector<std::string> audit_trip_plan(
    const TripPlan& trip,
    const std::map<int, Parcel>& parcel_lookup,
    const CampusMap& campus_map,
    const SimConfig& config
) {
    std::vector<std::string> errors;
    if (trip.stops.empty() || trip.stops.front().role != "start" || trip.stops.back().role != "end") {
        errors.push_back("行程缺少起点或终点停靠记录");
        return errors;
    }
    if (trip.stops.front().station_id != trip.start_depot) errors.push_back("起点站不一致");
    if (trip.stops.back().station_id != trip.end_depot) errors.push_back("终点站不一致");

    std::set<int> seen_pids;
    int cur_deliv = trip.total_delivered;
    int cur_pick = 0;
    if (cur_deliv > config.max_capacity) {
        errors.push_back("发车初始派送件超载");
    }

    int observed_peak = cur_deliv;
    double bat = trip.start_battery;
    double prev_depart = trip.start_time_sec;
    int prev_sid = trip.start_depot;

    for (std::size_t idx = 1; idx < trip.stops.size(); ++idx) {
        const TripStop& stop = trip.stops[idx];
        if (stop.arrive_time_sec + 1e-4 < prev_depart || stop.depart_time_sec + 1e-4 < stop.arrive_time_sec) {
            errors.push_back("时刻表时间单调性异常");
        }
        double expected_dist = campus_map.get_distance(prev_sid, stop.station_id);
        if (std::abs(stop.dist_from_prev_m - expected_dist) > 0.1) {
            errors.push_back("路段距离不匹配");
        }
        if (stop.road_path_nodes.empty() || stop.road_path_nodes.front() != prev_sid ||
            stop.road_path_nodes.back() != stop.station_id) {
            errors.push_back("路段轨迹起终点异常");
        }
        for (std::size_t k = 1; k < stop.road_path_nodes.size(); ++k) {
            if (campus_map.blocked_edges().count(
                    make_edge_key(stop.road_path_nodes[k - 1], stop.road_path_nodes[k])) != 0) {
                errors.push_back("轨迹违规穿过封闭路段");
            }
        }

        bat -= calc_drive_battery(expected_dist, config);

        if (stop.role == "visit") {
            for (int pid : stop.delivered_ids) {
                if (seen_pids.count(pid) != 0) errors.push_back("包裹重复派送");
                seen_pids.insert(pid);
                auto pit = parcel_lookup.find(pid);
                if (pit == parcel_lookup.end() || pit->second.parcel_type != 0 ||
                    pit->second.center_id != trip.start_depot ||
                    pit->second.station_id != stop.station_id) {
                    errors.push_back("派送包裹归属不匹配");
                }
            }
            for (int pid : stop.picked_ids) {
                if (seen_pids.count(pid) != 0) errors.push_back("包裹重复揽收");
                seen_pids.insert(pid);
                auto pit = parcel_lookup.find(pid);
                if (pit == parcel_lookup.end() || pit->second.parcel_type != 1 ||
                    pit->second.center_id != trip.end_depot ||
                    pit->second.station_id != stop.station_id) {
                    errors.push_back("揽收包裹未绑定终点中心");
                }
            }

            if (cur_deliv + cur_pick > config.max_capacity) errors.push_back("到站前超载");
            observed_peak = std::max(observed_peak, cur_deliv + cur_pick);
            cur_deliv -= static_cast<int>(stop.delivered_ids.size());
            if (cur_deliv < 0) errors.push_back("卸件数超过车上剩余派送件");
            cur_pick += static_cast<int>(stop.picked_ids.size());
            if (cur_deliv + cur_pick > config.max_capacity) errors.push_back("揽收后超载");
            observed_peak = std::max(observed_peak, cur_deliv + cur_pick);

            double expected_stop_sec = calc_stop_time(
                static_cast<int>(stop.delivered_ids.size()),
                static_cast<int>(stop.picked_ids.size()),
                config
            );
            bat -= calc_idle_battery(expected_stop_sec, config);
        }
        prev_depart = stop.depart_time_sec;
        prev_sid = stop.station_id;
    }

    if (observed_peak != trip.peak_load) errors.push_back("峰值载重记录与实测不一致");

    if (cur_deliv != 0) errors.push_back("返航后仍有未卸派送件");
    if (bat < config.battery_safety_margin - 1e-4) errors.push_back("返航电量低于安全保留阈值");
    if (std::abs(bat - trip.end_battery) > 0.05) errors.push_back("电量核算存在偏差");
    return errors;
}

}  // namespace courier
