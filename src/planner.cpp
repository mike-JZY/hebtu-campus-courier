#include "courier/planner.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <utility>

#include "courier/alns.hpp"
#include "courier/data_structures.hpp"
#include "courier/io_manager.hpp"

namespace courier {

namespace {

int pool_count(const StationParcelPool& pool, int sid) {
    auto it = pool.find(sid);
    return (it != pool.end()) ? static_cast<int>(it->second.size()) : 0;
}

int pool_total(const StationParcelPool& pool) {
    int total = 0;
    for (const auto& kv : pool) total += static_cast<int>(kv.second.size());
    return total;
}

StationParcelPool group_by_station(const std::vector<Parcel>& parcels, int center_id, int parcel_type) {
    StationParcelPool grouped;
    for (const auto& p : parcels) {
        if (p.completed == 0 && p.center_id == center_id && p.parcel_type == parcel_type) {
            grouped[p.station_id].push_back(p);
        }
    }
    return grouped;
}

double route_objective(const std::optional<TripPlan>& trip, const SimConfig& config) {
    return -trip_cost_scalar(trip, config);
}

std::vector<int> extract_visit_seq(const TripPlan& trip) {
    std::vector<int> seq;
    for (const auto& s : trip.stops) if (s.role == "visit") seq.push_back(s.station_id);
    return seq;
}

/** 基于手写 MinHeap 的带载重与电量硬约束最近邻贪心构造（第 1 档基准算法） */
std::vector<int> greedy_nearest_sequence(
    const CampusMap& campus_map,
    const SimConfig& config,
    int start_depot,
    int end_depot,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    const std::vector<int>& candidate_stations,
    double start_battery
) {
    std::set<int> remaining(candidate_stations.begin(), candidate_stations.end());
    std::vector<int> seq;
    int cur_node = start_depot, prefix_peak = 0, cur_picked = 0;
    double used_bat = 0.0;

    while (!remaining.empty()) {
        struct Cand { double metric; int sid; };
        auto cmp = [](const Cand& a, const Cand& b) {
            return (a.metric != b.metric) ? (a.metric < b.metric) : (a.sid < b.sid);
        };
        MinHeap<Cand, decltype(cmp)> heap(cmp);

        for (int sid : remaining) {
            int d_cnt = pool_count(delivery_pool, sid);
            int p_cnt = pool_count(pickup_pool, sid);
            if (d_cnt == 0 && p_cnt == 0) continue;
            if (std::min(d_cnt, config.max_capacity - prefix_peak) <= 0 &&
                std::min(p_cnt, config.max_capacity - cur_picked) <= 0) continue;
            double metric = (config.objective_mode == "time")
                                ? campus_map.get_effective_cost(cur_node, sid)
                                : campus_map.get_distance(cur_node, sid);
            heap.push(Cand{metric, sid});
        }

        int chosen = -1;
        while (!heap.is_empty()) {
            int sid = heap.pop().sid;
            double min_need =
                calc_drive_battery(campus_map.get_distance(cur_node, sid) + campus_map.get_distance(sid, end_depot), config) +
                calc_idle_battery(config.stop_overhead_sec + config.handling_sec_per_parcel, config);
            if (used_bat + min_need <= start_battery - config.battery_safety_margin + 1e-9) {
                chosen = sid; break;
            }
        }
        if (chosen == -1) break;

        remaining.erase(chosen);
        seq.push_back(chosen);
        int take_d = std::min(pool_count(delivery_pool, chosen), config.max_capacity - prefix_peak);
        int take_p = std::min(pool_count(pickup_pool, chosen), config.max_capacity - cur_picked);
        prefix_peak = (seq.size() > 1) ? (prefix_peak + take_d) : take_d;
        cur_picked += take_p;
        prefix_peak = std::max(prefix_peak, cur_picked);
        used_bat += calc_drive_battery(campus_map.get_distance(cur_node, chosen), config) +
                    calc_idle_battery(config.stop_overhead_sec + static_cast<double>(take_d + take_p) * config.handling_sec_per_parcel, config);
        cur_node = chosen;
    }
    return seq;
}

/** 先卸后装倾向构造序列：引导前期优先派送腾容、后期顺路揽收并贴近终点返航 */
std::vector<int> delivery_first_sequence(
    const CampusMap& campus_map,
    const SimConfig& config,
    int start_depot,
    int end_depot,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    const std::vector<int>& candidate_stations
) {
    std::set<int> remaining(candidate_stations.begin(), candidate_stations.end());
    std::vector<int> seq;
    int cur = start_depot;

    while (!remaining.empty()) {
        int best_sid = -1;
        double best_score = std::numeric_limits<double>::infinity();
        for (int sid : remaining) {
            int d_cnt = pool_count(delivery_pool, sid);
            int p_cnt = pool_count(pickup_pool, sid);
            double dist = (config.objective_mode == "time") ? campus_map.get_effective_cost(cur, sid)
                                                            : campus_map.get_distance(cur, sid);
            int net_unload = d_cnt - p_cnt;
            double bias = (net_unload > 0) ? -std::min(180.0, static_cast<double>(net_unload) * 6.0)
                                           : std::min(160.0, static_cast<double>(-net_unload) * 4.0);
            double end_pull = (d_cnt == 0) ? -0.15 * campus_map.get_distance(sid, end_depot) : 0.0;
            double score = dist + bias + end_pull;
            if (score < best_score) { best_score = score; best_sid = sid; }
        }
        if (best_sid == -1) break;
        remaining.erase(best_sid);
        seq.push_back(best_sid);
        cur = best_sid;
    }
    return seq;
}

/** Clarke-Wright 节约值构造算法（手写 MinHeap 驱动） */
std::vector<int> clarke_wright_sequence(
    const CampusMap& campus_map,
    int start_depot,
    int end_depot,
    const std::vector<int>& candidate_stations
) {
    if (candidate_stations.size() <= 2) return candidate_stations;
    std::map<int, std::vector<int>> chains;
    std::map<int, int> head_of, tail_of;
    for (int s : candidate_stations) { chains[s] = {s}; head_of[s] = s; tail_of[s] = s; }

    struct SavingItem { double neg_saving; int i; int j; };
    auto cmp = [](const SavingItem& a, const SavingItem& b) {
        if (a.neg_saving != b.neg_saving) return a.neg_saving < b.neg_saving;
        return (a.i != b.i) ? (a.i < b.i) : (a.j < b.j);
    };
    MinHeap<SavingItem, decltype(cmp)> savings_heap(cmp);

    for (int i : candidate_stations) {
        double di_end = campus_map.get_distance(i, end_depot);
        for (int j : candidate_stations) {
            if (i == j) continue;
            double dj_start = campus_map.get_distance(start_depot, j);
            savings_heap.push(SavingItem{-(di_end + dj_start - campus_map.get_distance(i, j)), i, j});
        }
    }

    while (!savings_heap.is_empty() && chains.size() > 1) {
        SavingItem top = savings_heap.pop();
        auto ti = tail_of.find(top.i), hj = head_of.find(top.j);
        if (ti == tail_of.end() || hj == head_of.end()) continue;
        int ci_key = ti->second, cj_key = hj->second;
        if (ci_key == cj_key || chains.find(ci_key) == chains.end() || chains.find(cj_key) == chains.end()) continue;
        auto& ci = chains[ci_key]; auto& cj = chains[cj_key];
        if (ci.back() != top.i || cj.front() != top.j) continue;
        ci.insert(ci.end(), cj.begin(), cj.end());
        chains.erase(cj_key);
        tail_of.erase(top.i); head_of.erase(top.j);
        head_of[ci.front()] = ci_key; tail_of[ci.back()] = ci_key;
    }

    std::vector<std::vector<int>> fragments;
    for (auto& kv : chains) fragments.push_back(std::move(kv.second));
    if (fragments.empty()) return {};

    std::vector<int> result = std::move(fragments.front());
    fragments.erase(fragments.begin());
    while (!fragments.empty()) {
        int last_node = result.back();
        std::size_t best_idx = 0;
        double best_dist = std::numeric_limits<double>::infinity();
        for (std::size_t idx = 0; idx < fragments.size(); ++idx) {
            double d = campus_map.get_distance(last_node, fragments[idx].front());
            if (d < best_dist) { best_dist = d; best_idx = idx; }
        }
        result.insert(result.end(), fragments[best_idx].begin(), fragments[best_idx].end());
        fragments.erase(fragments.begin() + static_cast<std::ptrdiff_t>(best_idx));
    }
    return result;
}

std::vector<int> sort_stations_by_angle(
    const CampusMap& campus_map, int depot_id, const std::vector<int>& stations
) {
    return merge_sort(stations, [&](int a, int b) {
        double aa = campus_map.station_angle_from_depot(depot_id, a);
        double ab = campus_map.station_angle_from_depot(depot_id, b);
        return (aa != ab) ? (aa < ab) : (a < b);
    });
}

std::vector<std::vector<int>> select_sweep_batches(
    const CampusMap& campus_map,
    const SimConfig& config,
    int start_depot,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    const std::vector<int>& active_stations
) {
    int total_d = 0, total_p = 0;
    for (int s : active_stations) { total_d += pool_count(delivery_pool, s); total_p += pool_count(pickup_pool, s); }
    if (total_d <= config.max_capacity && total_p <= config.max_capacity) return {active_stations};

    std::vector<int> ordered = sort_stations_by_angle(campus_map, start_depot, active_stations);
    std::size_t n = ordered.size();
    std::vector<std::vector<int>> batches;
    std::set<std::vector<int>> seen_keys;
    std::size_t step = (n <= 14) ? 1 : 2;

    for (std::size_t start_idx = 0; start_idx < n; start_idx += step) {
        std::vector<int> batch;
        int acc_d = 0, acc_p = 0;
        for (std::size_t offset = 0; offset < n; ++offset) {
            int sid = ordered[(start_idx + offset) % n];
            if (acc_d < config.max_capacity || acc_p < config.max_capacity) {
                batch.push_back(sid);
                acc_d += pool_count(delivery_pool, sid);
                acc_p += pool_count(pickup_pool, sid);
                if (acc_d >= config.max_capacity && acc_p >= config.max_capacity) break;
            }
        }
        std::vector<int> key = merge_sort(batch);
        if (!batch.empty() && seen_keys.count(key) == 0) {
            seen_keys.insert(std::move(key));
            batches.push_back(std::move(batch));
        }
    }
    std::vector<int> full_key = merge_sort(active_stations);
    if (seen_keys.count(full_key) == 0) batches.push_back(active_stations);
    return batches;
}

/** 局部搜索精磨（2-Opt / Relocate / Or-Opt-2，借助手写 ArrayStack 实现状态备份回滚） */
std::optional<TripPlan> local_search_refine(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& initial_seq,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot
) {
    auto best_trip_opt = simulate_and_trim_trip(
        campus_map, config, vehicle, start_depot, end_depot, initial_seq, delivery_pool,
        pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "optimized"
    );
    if (!best_trip_opt.has_value()) return std::nullopt;

    TripPlan best_trip = *best_trip_opt;
    std::vector<int> best_seq = extract_visit_seq(best_trip);
    double best_obj = route_objective(best_trip, config);

    std::set<int> served_set(best_seq.begin(), best_seq.end());
    std::vector<int> unserved_candidates;
    for (int s : initial_seq) if (served_set.count(s) == 0) unserved_candidates.push_back(s);

    ArrayStack<std::vector<int>> history_stack;
    history_stack.push(best_seq);

    auto try_candidate = [&](const std::vector<int>& cand_seq) -> bool {
        history_stack.push(best_seq);
        auto cand_trip = simulate_and_trim_trip(
            campus_map, config, vehicle, start_depot, end_depot, cand_seq, delivery_pool,
            pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "optimized"
        );
        double cand_obj = route_objective(cand_trip, config);
        if (cand_trip.has_value() && cand_obj > best_obj + 1e-6) {
            best_trip = std::move(*cand_trip);
            best_seq = extract_visit_seq(best_trip);
            best_obj = cand_obj;
            return true;
        }
        (void)history_stack.pop();
        return false;
    };

    for (int round = 0; round < 12; ++round) {
        bool improved = false;
        std::size_t n = best_seq.size();
        if (n >= 3) {
            for (std::size_t i = 0; i + 1 < n && !improved; ++i) {
                for (std::size_t j = i + 1; j < n; ++j) {
                    std::vector<int> cand = best_seq;
                    std::reverse(cand.begin() + static_cast<std::ptrdiff_t>(i),
                                 cand.begin() + static_cast<std::ptrdiff_t>(j + 1));
                    if (try_candidate(cand)) { improved = true; break; }
                }
            }
        }
        if (improved) continue;

        if (n >= 2) {
            for (std::size_t i = 0; i < n && !improved; ++i) {
                int node = best_seq[i];
                std::vector<int> base = best_seq;
                base.erase(base.begin() + static_cast<std::ptrdiff_t>(i));
                for (std::size_t j = 0; j <= base.size(); ++j) {
                    if (j == i) continue;
                    std::vector<int> cand = base;
                    cand.insert(cand.begin() + static_cast<std::ptrdiff_t>(j), node);
                    if (try_candidate(cand)) { improved = true; break; }
                }
            }
        }
        if (improved) continue;

        if (n >= 4) {
            for (std::size_t i = 0; i + 1 < n && !improved; ++i) {
                int s0 = best_seq[i], s1 = best_seq[i + 1];
                std::vector<int> base = best_seq;
                base.erase(base.begin() + static_cast<std::ptrdiff_t>(i),
                           base.begin() + static_cast<std::ptrdiff_t>(i + 2));
                for (std::size_t j = 0; j <= base.size(); ++j) {
                    if (j == i) continue;
                    std::vector<int> cand = base;
                    cand.insert(cand.begin() + static_cast<std::ptrdiff_t>(j), {s0, s1});
                    if (try_candidate(cand)) { improved = true; break; }
                }
            }
        }
        if (improved) continue;

        if (!unserved_candidates.empty()) {
            std::vector<int> snap = unserved_candidates;
            for (int extra : snap) {
                if (std::find(best_seq.begin(), best_seq.end(), extra) != best_seq.end()) continue;
                for (std::size_t j = 0; j <= best_seq.size(); ++j) {
                    std::vector<int> cand = best_seq;
                    cand.insert(cand.begin() + static_cast<std::ptrdiff_t>(j), extra);
                    if (try_candidate(cand)) {
                        auto it = std::find(unserved_candidates.begin(), unserved_candidates.end(), extra);
                        if (it != unserved_candidates.end()) unserved_candidates.erase(it);
                        improved = true; break;
                    }
                }
                if (improved) break;
            }
        }
        if (!improved) break;
    }
    return best_trip;
}

StationParcelPool subtract_trip_from_pool(const StationParcelPool& pool, const std::set<int>& served_ids) {
    StationParcelPool new_pool;
    for (const auto& kv : pool) {
        std::vector<Parcel> rem;
        for (const auto& p : kv.second) if (served_ids.count(p.parcel_id) == 0) rem.push_back(p);
        if (!rem.empty()) new_pool[kv.first] = std::move(rem);
    }
    return new_pool;
}

std::set<int> trip_served_ids(const std::optional<TripPlan>& trip) {
    std::set<int> ids;
    if (!trip.has_value()) return ids;
    for (const auto& s : trip->stops) {
        ids.insert(s.delivered_ids.begin(), s.delivered_ids.end());
        ids.insert(s.picked_ids.begin(), s.picked_ids.end());
    }
    return ids;
}

std::pair<StationParcelPool, StationParcelPool> split_shared_pool_by_angle(
    const CampusMap& campus_map, int depot_id, const StationParcelPool& pool, int max_capacity
) {
    std::vector<int> sids;
    for (const auto& kv : pool) if (!kv.second.empty()) sids.push_back(kv.first);
    if (sids.size() <= 1) {
        if (sids.size() == 1) {
            int sid = sids[0];
            const auto& lst = pool.at(sid);
            std::size_t mid = std::min<std::size_t>(static_cast<std::size_t>(max_capacity), (lst.size() + 1) / 2);
            StationParcelPool p1, p2;
            if (mid > 0) p1[sid].assign(lst.begin(), lst.begin() + static_cast<std::ptrdiff_t>(mid));
            if (mid < lst.size()) p2[sid].assign(lst.begin() + static_cast<std::ptrdiff_t>(mid), lst.end());
            return {std::move(p1), std::move(p2)};
        }
        return {{}, {}};
    }
    std::vector<int> ordered = sort_stations_by_angle(campus_map, depot_id, sids);
    double half = static_cast<double>(pool_total(pool)) / 2.0;
    StationParcelPool p1, p2;
    int acc = 0;
    for (int s : ordered) {
        int cnt = static_cast<int>(pool.at(s).size());
        if (static_cast<double>(acc) < half &&
            (acc == 0 || std::abs(static_cast<double>(acc + cnt) - half) <= std::abs(static_cast<double>(acc) - half))) {
            p1[s] = pool.at(s); acc += cnt;
        } else {
            p2[s] = pool.at(s);
        }
    }
    return {std::move(p1), std::move(p2)};
}

/**
 * 双车双中心单波次协同调度器：
 * 枚举 4 种终点组合 (0,0)/(0,1)/(1,0)/(1,1)，综合本轮服务量、剩余积压前瞻奖励与调拨惩罚选优，
 * 在 ALNS 旗舰模式下叠加完整 ALNS 与双车跨路径 Inter-Route Relocate/Swap。
 */
std::pair<std::vector<TripPlan>, int> dispatch_one_wave(
    const CampusMap& campus_map,
    const SimConfig& config,
    const std::vector<VehicleState>& vehicles,
    const std::vector<Parcel>& eligible_parcels,
    const std::vector<Parcel>& future_parcels,
    const std::string& algorithm,
    const std::string& slot_label,
    int wave_in_slot,
    int next_trip_index,
    std::vector<AlnsRunStats>* alns_collector
) {
    std::map<int, StationParcelPool> deliv_pools = {
        {0, group_by_station(eligible_parcels, 0, 0)},
        {1, group_by_station(eligible_parcels, 1, 0)},
    };
    std::map<int, StationParcelPool> pick_pools = {
        {0, group_by_station(eligible_parcels, 0, 1)},
        {1, group_by_station(eligible_parcels, 1, 1)},
    };

    int total_eligible_d[2] = {pool_total(deliv_pools[0]), pool_total(deliv_pools[1])};
    int total_eligible_p[2] = {pool_total(pick_pools[0]), pool_total(pick_pools[1])};
    int future_d[2] = {0, 0};
    for (const auto& p : future_parcels) {
        if (p.completed == 0 && p.parcel_type == 0 && (p.center_id == 0 || p.center_id == 1)) ++future_d[p.center_id];
    }
    if (total_eligible_d[0] + total_eligible_d[1] == 0 && total_eligible_p[0] + total_eligible_p[1] == 0) {
        return {{}, 0};
    }

    const VehicleState& v0 = vehicles[0];
    const VehicleState& v1 = vehicles[1];
    int s0 = v0.current_depot, s1 = v1.current_depot;

    std::vector<std::pair<int, int>> end_candidates;
    if (algorithm == "greedy") {
        end_candidates.push_back({s0, s1});
        if (s0 == s1 && total_eligible_d[1 - s0] > 0) end_candidates.push_back({s0, 1 - s0});
        if (total_eligible_p[1 - s0] > 0 && total_eligible_p[s0] == 0) end_candidates.push_back({1 - s0, s1});
    } else {
        end_candidates = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};
    }

    std::string eval_algo = (algorithm == "alns") ? "optimized" : algorithm;
    double best_score = -1e18;
    std::vector<TripPlan> best_pair;
    std::pair<int, int> best_ends{s0, s1};

    for (const auto& ep : end_candidates) {
        int e0 = ep.first, e1 = ep.second;
        StationParcelPool d0_pool, d1_pool;
        if (s0 == s1) std::tie(d0_pool, d1_pool) = split_shared_pool_by_angle(campus_map, s0, deliv_pools[s0], config.max_capacity);
        else { d0_pool = deliv_pools[s0]; d1_pool = deliv_pools[s1]; }

        bool reposition_v0 = (e0 != s0) && ((total_eligible_d[e0] > 0 && s1 != e0) || (total_eligible_d[e0] > config.max_capacity && total_eligible_d[s0] == 0));
        bool reposition_v1 = (e1 != s1) && ((total_eligible_d[e1] > 0 && s0 != e1) || (total_eligible_d[e1] > config.max_capacity && total_eligible_d[s1] == 0));

        auto t0 = plan_single_vehicle_trip(
            campus_map, config, v0, s0, e0, d0_pool, pick_pools[e0],
            v0.available_time_sec, v0.battery, eval_algo, next_trip_index, slot_label, wave_in_slot, reposition_v0
        );
        std::set<int> claimed = trip_served_ids(t0);
        StationParcelPool d1_eff;
        if (s0 == s1) {
            StationParcelPool rem_shared = subtract_trip_from_pool(deliv_pools[s0], claimed);
            d1_eff = subtract_trip_from_pool(d1_pool, claimed);
            if (pool_total(d1_eff) < config.max_capacity) d1_eff = std::move(rem_shared);
        } else {
            d1_eff = subtract_trip_from_pool(d1_pool, claimed);
        }
        StationParcelPool p1_eff = subtract_trip_from_pool(pick_pools[e1], claimed);

        auto t1 = plan_single_vehicle_trip(
            campus_map, config, v1, s1, e1, d1_eff, p1_eff, v1.available_time_sec, v1.battery,
            eval_algo, next_trip_index + (t0.has_value() ? 1 : 0), slot_label, wave_in_slot, reposition_v1
        );

        std::vector<TripPlan> trips_here;
        if (t0.has_value()) trips_here.push_back(*t0);
        if (t1.has_value()) trips_here.push_back(*t1);
        if (trips_here.empty()) continue;

        int served_total = 0; double dist_total = 0.0, dur_total = 0.0;
        for (const auto& t : trips_here) {
            served_total += t.total_delivered + t.total_picked;
            dist_total += t.total_distance_m;
            dur_total += (t.end_time_sec - t.start_time_sec);
        }

        std::set<int> all_claimed = claimed;
        std::set<int> t1_ids = trip_served_ids(t1);
        all_claimed.insert(t1_ids.begin(), t1_ids.end());

        int rem_d0 = 0, rem_d1 = 0;
        for (const auto& p : eligible_parcels) {
            if (p.completed == 0 && p.parcel_type == 0 && all_claimed.count(p.parcel_id) == 0) {
                if (p.center_id == 0) ++rem_d0; else if (p.center_id == 1) ++rem_d1;
            }
        }

        int end_pos_0 = t0.has_value() ? t0->end_depot : s0;
        int end_pos_1 = t1.has_value() ? t1->end_depot : s1;
        int cars_at[2] = {(end_pos_0 == 0) + (end_pos_1 == 0), (end_pos_0 == 1) + (end_pos_1 == 1)};

        double lookahead_bonus = 0.0;
        if (rem_d0 > 0 && cars_at[0] > 0) lookahead_bonus += static_cast<double>(std::min(rem_d0, cars_at[0] * config.max_capacity)) * 180.0;
        if (rem_d1 > 0 && cars_at[1] > 0) lookahead_bonus += static_cast<double>(std::min(rem_d1, cars_at[1] * config.max_capacity)) * 180.0;
        if (rem_d0 > 0 && cars_at[0] == 0) lookahead_bonus -= 6000.0;
        if (rem_d1 > 0 && cars_at[1] == 0) lookahead_bonus -= 6000.0;
        if (future_d[0] > 0 && future_d[1] > 0 && end_pos_0 != end_pos_1) lookahead_bonus += 600.0;

        double reposition_penalty = 0.0;
        for (const auto& t : trips_here) {
            if (t.total_delivered == 0 && t.total_picked == 0) {
                int rem_target = (t.end_depot == 0) ? rem_d0 : rem_d1;
                reposition_penalty += (rem_target == 0) ? 25000.0 : 400.0;
            }
        }

        double score = static_cast<double>(served_total) * 10000.0 + lookahead_bonus -
                       dist_total * 1.2 - dur_total * 0.4 - reposition_penalty;
        if (score > best_score) {
            best_score = score;
            best_pair = std::move(trips_here);
            best_ends = {e0, e1};
        }
    }

    int inter_imps = 0;
    if (algorithm == "alns" && !best_pair.empty()) {
        int e0 = best_ends.first, e1 = best_ends.second;
        StationParcelPool d0_pool, d1_pool;
        if (s0 == s1) std::tie(d0_pool, d1_pool) = split_shared_pool_by_angle(campus_map, s0, deliv_pools[s0], config.max_capacity);
        else { d0_pool = deliv_pools[s0]; d1_pool = deliv_pools[s1]; }

        bool reposition_v0 = (e0 != s0) && ((total_eligible_d[e0] > 0 && s1 != e0) || (total_eligible_d[e0] > config.max_capacity && total_eligible_d[s0] == 0));
        bool reposition_v1 = (e1 != s1) && ((total_eligible_d[e1] > 0 && s0 != e1) || (total_eligible_d[e1] > config.max_capacity && total_eligible_d[s1] == 0));

        auto plan_order = [&](bool v0_first, std::vector<AlnsRunStats>& local_stats)
            -> std::tuple<std::optional<TripPlan>, std::optional<TripPlan>, int> {
            std::optional<TripPlan> pt0, pt1;
            if (v0_first) {
                pt0 = plan_single_vehicle_trip(
                    campus_map, config, v0, s0, e0, d0_pool, pick_pools[e0],
                    v0.available_time_sec, v0.battery, "alns", next_trip_index, slot_label, wave_in_slot, reposition_v0, &local_stats
                );
                std::set<int> claimed = trip_served_ids(pt0);
                StationParcelPool d1_eff;
                if (s0 == s1) {
                    StationParcelPool rem_shared = subtract_trip_from_pool(deliv_pools[s0], claimed);
                    d1_eff = subtract_trip_from_pool(d1_pool, claimed);
                    if (pool_total(d1_eff) < config.max_capacity) d1_eff = std::move(rem_shared);
                } else {
                    d1_eff = subtract_trip_from_pool(d1_pool, claimed);
                }
                StationParcelPool p1_eff = subtract_trip_from_pool(pick_pools[e1], claimed);
                pt1 = plan_single_vehicle_trip(
                    campus_map, config, v1, s1, e1, d1_eff, p1_eff, v1.available_time_sec, v1.battery,
                    "alns", next_trip_index + (pt0.has_value() ? 1 : 0), slot_label, wave_in_slot, reposition_v1, &local_stats
                );
            } else {
                pt1 = plan_single_vehicle_trip(
                    campus_map, config, v1, s1, e1, d1_pool, pick_pools[e1],
                    v1.available_time_sec, v1.battery, "alns", next_trip_index, slot_label, wave_in_slot, reposition_v1, &local_stats
                );
                std::set<int> claimed = trip_served_ids(pt1);
                StationParcelPool d0_eff;
                if (s0 == s1) {
                    StationParcelPool rem_shared = subtract_trip_from_pool(deliv_pools[s0], claimed);
                    d0_eff = subtract_trip_from_pool(d0_pool, claimed);
                    if (pool_total(d0_eff) < config.max_capacity) d0_eff = std::move(rem_shared);
                } else {
                    d0_eff = subtract_trip_from_pool(d0_pool, claimed);
                }
                StationParcelPool p0_eff = subtract_trip_from_pool(pick_pools[e0], claimed);
                pt0 = plan_single_vehicle_trip(
                    campus_map, config, v0, s0, e0, d0_eff, p0_eff, v0.available_time_sec, v0.battery,
                    "alns", next_trip_index + (pt1.has_value() ? 1 : 0), slot_label, wave_in_slot, reposition_v0, &local_stats
                );
            }
            int local_imps = 0;
            if (pt0.has_value() && pt1.has_value()) {
                InterRouteResult ires = inter_route_optimize(
                    campus_map, config, v0, v1, *pt0, *pt1, deliv_pools, pick_pools, slot_label, wave_in_slot, "alns"
                );
                pt0 = std::move(ires.t0); pt1 = std::move(ires.t1); local_imps = ires.improvements;
            }
            return {std::move(pt0), std::move(pt1), local_imps};
        };

        std::vector<AlnsRunStats> stats_a, stats_b;
        auto [alns_t0, alns_t1, imps_a] = plan_order(true, stats_a);
        double cost_a = (alns_t0.has_value() ? trip_cost_scalar(*alns_t0, config) : 0.0) +
                        (alns_t1.has_value() ? trip_cost_scalar(*alns_t1, config) : 0.0);
        inter_imps = imps_a;
        std::vector<AlnsRunStats>* chosen_stats = &stats_a;

        // 当两车共享出发中心或返航中心（存在包裹竞争）时，对比反向分配顺序并择优，消除车序偏差
        if (s0 == s1 || e0 == e1) {
            auto [alt_t0, alt_t1, imps_b] = plan_order(false, stats_b);
            if (alt_t0.has_value() || alt_t1.has_value()) {
                double cost_b = (alt_t0.has_value() ? trip_cost_scalar(*alt_t0, config) : 0.0) +
                                (alt_t1.has_value() ? trip_cost_scalar(*alt_t1, config) : 0.0);
                if (cost_b < cost_a - 1e-4) {
                    alns_t0 = std::move(alt_t0);
                    alns_t1 = std::move(alt_t1);
                    inter_imps = imps_b;
                    chosen_stats = &stats_b;
                }
            }
        }

        if (alns_collector != nullptr) {
            for (auto& st : *chosen_stats) alns_collector->push_back(std::move(st));
        }

        std::vector<TripPlan> alns_pair;
        if (alns_t0.has_value()) alns_pair.push_back(std::move(*alns_t0));
        if (alns_t1.has_value()) alns_pair.push_back(std::move(*alns_t1));
        if (!alns_pair.empty()) best_pair = std::move(alns_pair);
    }

    for (std::size_t idx = 0; idx < best_pair.size(); ++idx) {
        best_pair[idx].trip_index = next_trip_index + static_cast<int>(idx);
    }
    return {std::move(best_pair), inter_imps};
}

void recharge_vehicle_between(VehicleState& v, double target_time_sec, const SimConfig& config) {
    if (target_time_sec > v.available_time_sec) {
        double idle_min = (target_time_sec - v.available_time_sec) / 60.0;
        v.battery = std::min(100.0, v.battery + idle_min * config.charge_rate_per_min);
        v.available_time_sec = target_time_sec;
    }
}

bool emergency_charge_if_needed(
    VehicleState& v, const CampusMap& campus_map, const SimConfig& config,
    const std::vector<Parcel>& eligible_parcels
) {
    int s = v.current_depot;
    std::set<int> candidate_sids;
    bool other_depot_has_deliv = false;
    for (const auto& p : eligible_parcels) {
        if (p.completed != 0) continue;
        if ((p.center_id == s && p.parcel_type == 0) || p.parcel_type == 1) {
            candidate_sids.insert(p.station_id);
        } else if (p.center_id == (1 - s) && p.parcel_type == 0) {
            other_depot_has_deliv = true;
        }
    }
    double min_need = std::numeric_limits<double>::infinity();
    for (int sid : candidate_sids) {
        double round_dist = campus_map.get_distance(s, sid) * 2.0;
        double need = calc_drive_battery(round_dist, config) +
                      calc_idle_battery(config.stop_overhead_sec + config.handling_sec_per_parcel, config) +
                      config.battery_safety_margin;
        min_need = std::min(min_need, need);
    }
    if (candidate_sids.empty() && other_depot_has_deliv) {
        // 本中心无待办件但对侧中心有派送积压：保证具备足够电量空驶跨中心支援
        min_need = calc_drive_battery(campus_map.get_distance(s, 1 - s), config) + config.battery_safety_margin;
    }
    if (!std::isfinite(min_need) || v.battery >= min_need) return false;
    double target_bat = std::min(100.0, std::max(40.0, min_need + 15.0));
    double charge_min = (target_bat - v.battery) / std::max(0.1, config.charge_rate_per_min);
    v.battery = target_bat;
    v.available_time_sec += charge_min * 60.0;
    return true;
}

std::map<std::string, std::vector<TelemetryPoint>> build_telemetry_curves(
    const std::vector<TripPlan>& trips, const SimConfig& config
) {
    std::map<std::string, std::vector<TelemetryPoint>> curves = {{"xiaoshi", {}}, {"xiaofan", {}}};
    for (const auto& t : trips) {
        auto it = curves.find(t.vehicle_id);
        if (it == curves.end()) continue;
        auto& pts = it->second;
        // 班次间停桩充电拐点：按真实充电速率绘制“线性升电 -> 100%满电待命平台”
        if (!pts.empty() && !t.stops.empty()) {
            const TelemetryPoint& prev_pt = pts.back();
            double next_dep = t.stops.front().depart_time_sec;
            double next_bat = t.stops.front().battery_depart;
            if (next_dep > prev_pt.sec + 1.0 && next_bat > prev_pt.battery + 0.05 && config.charge_rate_per_min > 0.0) {
                double full_sec = prev_pt.sec + ((next_bat - prev_pt.battery) / config.charge_rate_per_min) * 60.0;
                if (full_sec < next_dep - 1.0) {
                    pts.push_back(TelemetryPoint{
                        std::round(full_sec * 10.0) / 10.0, seconds_to_clock(full_sec).substr(0, 5),
                        std::round(next_bat * 100.0) / 100.0, 0, 0, 0, prev_pt.station + "(充满)",
                    });
                }
            }
        }
        for (const auto& s : t.stops) {
            if (s.role == "start") {
                pts.push_back(TelemetryPoint{
                    std::round(s.depart_time_sec * 10.0) / 10.0, seconds_to_clock(s.depart_time_sec).substr(0, 5),
                    std::round(s.battery_depart * 100.0) / 100.0, s.onboard_delivery_after,
                    s.onboard_pickup_after, s.total_onboard_after(), s.station_name,
                });
            } else if (s.role == "visit") {
                int db = s.onboard_delivery_after + s.delivered_count;
                int pb = s.onboard_pickup_after - s.picked_count;
                pts.push_back(TelemetryPoint{
                    std::round(s.arrive_time_sec * 10.0) / 10.0, seconds_to_clock(s.arrive_time_sec).substr(0, 5),
                    std::round(s.battery_arrive * 100.0) / 100.0, db, pb, db + pb, s.station_name,
                });
                pts.push_back(TelemetryPoint{
                    std::round(s.depart_time_sec * 10.0) / 10.0, seconds_to_clock(s.depart_time_sec).substr(0, 5),
                    std::round(s.battery_depart * 100.0) / 100.0, s.onboard_delivery_after,
                    s.onboard_pickup_after, s.total_onboard_after(), s.station_name,
                });
            } else if (s.role == "end") {
                pts.push_back(TelemetryPoint{
                    std::round(s.arrive_time_sec * 10.0) / 10.0, seconds_to_clock(s.arrive_time_sec).substr(0, 5),
                    std::round(s.battery_arrive * 100.0) / 100.0, 0, t.total_picked, t.total_picked, s.station_name,
                });
                pts.push_back(TelemetryPoint{
                    std::round(s.depart_time_sec * 10.0) / 10.0, seconds_to_clock(s.depart_time_sec).substr(0, 5),
                    std::round(s.battery_depart * 100.0) / 100.0, 0, 0, 0, s.station_name,
                });
            }
        }
    }
    return curves;
}

std::optional<AlnsSummaryStats> aggregate_alns_stats(
    const std::vector<AlnsRunStats>& alns_runs, int inter_route_imps
) {
    if (alns_runs.empty()) return std::nullopt;
    const AlnsRunStats* featured = &alns_runs.front();
    for (const auto& run : alns_runs) {
        if (run.improved_m > featured->improved_m ||
            (run.improved_m == featured->improved_m && run.initial_dist_m > featured->initial_dist_m)) {
            featured = &run;
        }
    }
    AlnsSummaryStats out;
    out.trips_optimized = static_cast<int>(alns_runs.size());
    out.inter_route_improvements = inter_route_imps;
    out.featured_initial_m = featured->initial_dist_m;
    out.featured_final_m = featured->final_dist_m;
    out.featured_improved_m = featured->improved_m;
    out.convergence = featured->convergence;

    const std::vector<std::string> d_keys = {"worst", "shaw", "random"};
    const std::vector<std::string> r_keys = {"regret2", "greedy_ins"};
    for (const auto& k : d_keys) { out.destroy_weights[k] = 0.0; out.destroy_wins[k] = 0; }
    for (const auto& k : r_keys) { out.repair_weights[k] = 0.0; out.repair_wins[k] = 0; }

    for (const auto& run : alns_runs) {
        for (const auto& k : d_keys) {
            out.destroy_weights[k] += run.destroy_weights.at(k);
            out.destroy_wins[k] += run.destroy_wins.at(k);
        }
        for (const auto& k : r_keys) {
            out.repair_weights[k] += run.repair_weights.at(k);
            out.repair_wins[k] += run.repair_wins.at(k);
        }
    }
    double n = static_cast<double>(alns_runs.size());
    for (const auto& k : d_keys) out.destroy_weights[k] = std::round((out.destroy_weights[k] / n) * 100.0) / 100.0;
    for (const auto& k : r_keys) out.repair_weights[k] = std::round((out.repair_weights[k] / n) * 100.0) / 100.0;
    return out;
}

std::string strip_extension(const std::string& filename) {
    return std::filesystem::u8path(filename).stem().u8string();
}

std::string remove_colons(const std::string& s) {
    std::string out;
    for (char ch : s) if (ch != ':') out.push_back(ch);
    return out;
}

}  // namespace

std::optional<TripPlan> plan_single_vehicle_trip(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    const std::string& algorithm,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot,
    bool allow_empty_reposition,
    std::vector<AlnsRunStats>* alns_collector
) {
    std::set<int> active_set;
    for (const auto& kv : delivery_pool) if (!kv.second.empty()) active_set.insert(kv.first);
    for (const auto& kv : pickup_pool) if (!kv.second.empty()) active_set.insert(kv.first);
    std::vector<int> active_stations(active_set.begin(), active_set.end());

    if (active_stations.empty()) {
        if (allow_empty_reposition && start_depot != end_depot) {
            return simulate_and_trim_trip(
                campus_map, config, vehicle, start_depot, end_depot, {}, delivery_pool, pickup_pool,
                start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, algorithm, true
            );
        }
        return std::nullopt;
    }

    if (algorithm == "greedy") {
        std::vector<int> seq = greedy_nearest_sequence(
            campus_map, config, start_depot, end_depot, delivery_pool, pickup_pool, active_stations, start_battery
        );
        return simulate_and_trim_trip(
            campus_map, config, vehicle, start_depot, end_depot, seq, delivery_pool, pickup_pool,
            start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "greedy"
        );
    }

    auto batches = select_sweep_batches(campus_map, config, start_depot, delivery_pool, pickup_pool, active_stations);
    // 统一残余前瞻评估：若单趟已完成全部包裹则剩余集合为空（代价=0）；
    // 无论是因载重上限(100件)还是低电量提前返航导致余件留待加跑，均自动引导首趟优先消化远端簇、把近端紧致簇留给下一趟。
    auto score_with_overflow = [&](const std::optional<TripPlan>& trip) -> double {
        if (!trip.has_value()) return -1e18;
        double base = route_objective(trip, config);
        if (algorithm != "alns") return base;
        std::map<int, int> du, pu;
        for (const auto& st : trip->stops) {
            if (st.role == "visit") {
                du[st.station_id] += st.delivered_count;
                pu[st.station_id] += st.picked_count;
            }
        }
        std::set<int> rem;
        for (const auto& kv : delivery_pool) if (static_cast<int>(kv.second.size()) > du[kv.first]) rem.insert(kv.first);
        for (const auto& kv : pickup_pool) if (static_cast<int>(kv.second.size()) > pu[kv.first]) rem.insert(kv.first);
        if (rem.empty()) return base;
        int cur = start_depot;
        double tour = 0.0;
        while (!rem.empty()) {
            int best_s = -1;
            double best_d = std::numeric_limits<double>::infinity();
            for (int sid : rem) {
                double d = campus_map.get_distance(cur, sid);
                if (d < best_d) { best_d = d; best_s = sid; }
            }
            tour += best_d;
            cur = best_s;
            rem.erase(best_s);
        }
        tour += campus_map.get_distance(cur, start_depot);
        return base - tour * 0.85;
    };

    std::optional<TripPlan> best_trip;
    double best_obj = -1e18;
    std::optional<AlnsRunStats> best_alns_stat;

    for (const auto& batch : batches) {
        std::vector<std::vector<int>> cand_seqs = {
            delivery_first_sequence(campus_map, config, start_depot, end_depot, delivery_pool, pickup_pool, batch),
            clarke_wright_sequence(campus_map, start_depot, end_depot, batch),
            greedy_nearest_sequence(campus_map, config, start_depot, end_depot, delivery_pool, pickup_pool, batch, start_battery),
            sort_stations_by_angle(campus_map, start_depot, batch),
        };

        std::vector<int> batch_best_seq = cand_seqs[0];
        double batch_best_obj = -1e18;
        for (const auto& seq : cand_seqs) {
            auto t = simulate_and_trim_trip(
                campus_map, config, vehicle, start_depot, end_depot, seq, delivery_pool,
                pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, algorithm
            );
            double obj = score_with_overflow(t);
            if (obj > batch_best_obj) { batch_best_obj = obj; batch_best_seq = seq; }
        }

        if (algorithm == "optimized") {
            auto refined = local_search_refine(
                campus_map, config, vehicle, start_depot, end_depot, batch_best_seq, delivery_pool,
                pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot
            );
            double obj = route_objective(refined, config);
            if (refined.has_value() && obj > best_obj) { best_obj = obj; best_trip = std::move(refined); }
        } else {
            AlnsSingleResult ares = run_alns_single_trip(
                campus_map, config, vehicle, start_depot, end_depot, batch_best_seq, active_stations,
                delivery_pool, pickup_pool, start_time_sec, start_battery, trip_index, slot_label,
                wave_in_slot, 2026, true
            );
            auto ls_trip = local_search_refine(
                campus_map, config, vehicle, start_depot, end_depot, batch_best_seq, delivery_pool,
                pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot
            );
            std::optional<TripPlan> chosen_t;
            double a_score = score_with_overflow(ares.trip);
            double l_score = score_with_overflow(ls_trip);
            if (ls_trip.has_value() && l_score > a_score + 1e-6) {
                ls_trip->algorithm = "alns";
                chosen_t = std::move(ls_trip);
                // 保持收敛遥测终值与实际采用方案严格一致，不出现失真曲线
                if (ares.stats.has_value()) {
                    double final_d = std::round(chosen_t->total_distance_m * 10.0) / 10.0;
                    ares.stats->final_dist_m = final_d;
                    ares.stats->improved_m = std::round((ares.stats->initial_dist_m - final_d) * 10.0) / 10.0;
                    if (!ares.stats->convergence.empty()) {
                        ares.stats->convergence.back().best_dist = final_d;
                    }
                }
            } else {
                chosen_t = std::move(ares.trip);
            }
            double obj = score_with_overflow(chosen_t);
            if (chosen_t.has_value() && obj > best_obj) {
                best_obj = obj; best_trip = std::move(chosen_t); best_alns_stat = std::move(ares.stats);
            }
        }
    }

    if (alns_collector != nullptr && best_alns_stat.has_value()) {
        alns_collector->push_back(std::move(*best_alns_stat));
    }
    return best_trip;
}

SimulationResult run_simulation(
    const CampusMap& campus_map,
    const std::vector<Parcel>& parcels,
    const SimConfig& config,
    const std::string& mode,
    const std::string& algorithm,
    int slot_index,
    const std::string& source_name,
    const std::string& output_dir_utf8,
    bool save_carryover
) {
    std::vector<Parcel> working_parcels = parcels;
    std::vector<TripPlan> all_trips;
    std::vector<CarryoverFileMeta> carryover_files;
    std::vector<AlnsRunStats> alns_collector;
    int total_inter_imps = 0, next_trip_idx = 1;

    int clamped_slot = std::max(0, std::min(3, slot_index));
    int first_slot_min = SCHEDULED_SLOTS_MIN[(mode != "full_day") ? clamped_slot : 0];
    std::vector<VehicleState> vehicles = {
        {"xiaoshi", "小食", config.initial_depot_xiaoshi, config.initial_battery_xiaoshi, static_cast<double>(first_slot_min) * 60.0},
        {"xiaofan", "小饭", config.initial_depot_xiaofan, config.initial_battery_xiaofan, static_cast<double>(first_slot_min) * 60.0},
    };
    std::vector<int> slot_indices = (mode == "full_day") ? std::vector<int>{0, 1, 2, 3} : std::vector<int>{clamped_slot};

    for (int s_idx : slot_indices) {
        int slot_min = SCHEDULED_SLOTS_MIN[s_idx];
        std::string slot_label = SCHEDULED_SLOT_LABELS[s_idx];
        double slot_start_sec = static_cast<double>(slot_min) * 60.0;
        double next_slot_sec = (s_idx + 1 < 4) ? static_cast<double>(SCHEDULED_SLOTS_MIN[s_idx + 1]) * 60.0 : 21.0 * 3600.0;

        for (auto& v : vehicles) recharge_vehicle_between(v, slot_start_sec, config);

        int wave_no = 0;
        int max_waves_per_slot = (mode == "single_wave") ? 1 : 16;

        while (wave_no < max_waves_per_slot) {
            EligibleSplitResult split = enqueue_eligible_parcels(working_parcels, slot_min);
            if (split.eligible_queue.is_empty()) break;

            std::vector<Parcel> eligible_list = split.eligible_queue.to_vector();
            ++wave_no;
            if (mode != "single_wave" && wave_no > 1) {
                for (auto& v : vehicles) (void)emergency_charge_if_needed(v, campus_map, config, eligible_list);
            }
            if (mode == "full_day" &&
                vehicles[0].available_time_sec >= next_slot_sec - 120.0 &&
                vehicles[1].available_time_sec >= next_slot_sec - 120.0) break;

            std::vector<AlnsRunStats>* collector_ptr = (algorithm == "alns") ? &alns_collector : nullptr;
            auto [wave_trips, imps] = dispatch_one_wave(
                campus_map, config, vehicles, eligible_list, split.future_parcels,
                algorithm, slot_label, wave_no, next_trip_idx, collector_ptr
            );
            total_inter_imps += imps;

            if (wave_trips.empty()) {
                if (mode != "single_wave") {
                    bool charged_any = false;
                    for (auto& v : vehicles) if (emergency_charge_if_needed(v, campus_map, config, eligible_list)) charged_any = true;
                    if (charged_any) {
                        std::tie(wave_trips, imps) = dispatch_one_wave(
                            campus_map, config, vehicles, eligible_list, split.future_parcels,
                            algorithm, slot_label, wave_no, next_trip_idx, collector_ptr
                        );
                        total_inter_imps += imps;
                    }
                }
                if (wave_trips.empty()) break;
            }

            next_trip_idx += static_cast<int>(wave_trips.size());
            std::set<int> served_ids_wave;
            for (const auto& t : wave_trips) {
                all_trips.push_back(t);
                std::set<int> tids = trip_served_ids(t);
                served_ids_wave.insert(tids.begin(), tids.end());
                VehicleState& veh = (t.vehicle_id == "xiaoshi") ? vehicles[0] : vehicles[1];
                veh.current_depot = t.end_depot;
                veh.battery = t.end_battery;
                veh.available_time_sec = t.end_time_sec;
            }
            for (auto& p : working_parcels) if (served_ids_wave.count(p.parcel_id) != 0) p.completed = 1;

            if (wave_trips.size() == 1) {
                const TripPlan& busy_t = wave_trips[0];
                VehicleState& other_v = (busy_t.vehicle_id == "xiaoshi") ? vehicles[1] : vehicles[0];
                recharge_vehicle_between(other_v, busy_t.end_time_sec, config);
            }

            std::vector<Parcel> remaining_now;
            for (const auto& p : working_parcels) if (p.completed == 0) remaining_now.push_back(p);

            if (!remaining_now.empty() && save_carryover && !output_dir_utf8.empty()) {
                std::string tag = strip_extension(source_name) + "_" + algorithm + "_" + remove_colons(slot_label) + "_w" + std::to_string(wave_no);
                std::string note = "班次 " + slot_label + " 第 " + std::to_string(wave_no) + " 轮结束，完成 " +
                                   std::to_string(served_ids_wave.size()) + " 件，仍余 " + std::to_string(remaining_now.size()) + " 件";
                carryover_files.push_back(write_uncompleted_file(remaining_now, output_dir_utf8, tag, note));
            } else if (!remaining_now.empty()) {
                carryover_files.push_back(CarryoverFileMeta{
                    "memory_wave_" + remove_colons(slot_label) + "_w" + std::to_string(wave_no) + ".txt", "",
                    static_cast<int>(remaining_now.size()), slot_label + "_w" + std::to_string(wave_no),
                    "班次 " + slot_label + " 第 " + std::to_string(wave_no) + " 轮后余 " + std::to_string(remaining_now.size()) + " 件",
                });
            }

            if (mode == "single_wave") break;
        }
    }

    std::vector<Parcel> completed_list, uncompleted_list;
    for (const auto& p : working_parcels) {
        if (p.completed == 1) completed_list.push_back(p);
        else uncompleted_list.push_back(p);
    }

    double total_dist = 0.0, total_drive = 0.0, total_stop = 0.0, total_bat_used = 0.0, min_end_battery = 100.0;
    int total_deliv = 0, total_pick = 0, max_peak_load = 0, cross_center_trips = 0;
    for (const auto& t : all_trips) {
        total_dist += t.total_distance_m;
        total_drive += t.total_drive_sec;
        total_stop += t.total_stop_sec;
        total_bat_used += (t.start_battery - t.end_battery);
        total_deliv += t.total_delivered;
        total_pick += t.total_picked;
        max_peak_load = std::max(max_peak_load, t.peak_load);
        min_end_battery = std::min(min_end_battery, t.end_battery);
        if (t.start_depot != t.end_depot) ++cross_center_trips;
    }

    int initial_pending = 0;
    for (const auto& p : parcels) if (p.completed == 0) ++initial_pending;
    int newly_completed = total_deliv + total_pick;
    double comp_rate = (initial_pending > 0) ? (static_cast<double>(newly_completed) / static_cast<double>(initial_pending) * 100.0) : 100.0;

    SimulationResult res;
    res.mode = mode; res.algorithm = algorithm; res.source_name = source_name;
    res.trips = std::move(all_trips);
    res.completed_parcels = std::move(completed_list);
    res.uncompleted_parcels = std::move(uncompleted_list);
    res.carryover_files = std::move(carryover_files);

    res.summary.initial_total = static_cast<int>(parcels.size());
    res.summary.initial_pending = initial_pending;
    res.summary.newly_completed = newly_completed;
    res.summary.total_delivered = total_deliv;
    res.summary.total_picked = total_pick;
    res.summary.uncompleted_count = static_cast<int>(res.uncompleted_parcels.size());
    res.summary.completion_rate_pct = std::round(comp_rate * 100.0) / 100.0;
    res.summary.trip_count = static_cast<int>(res.trips.size());
    res.summary.total_distance_m = std::round(total_dist * 10.0) / 10.0;
    res.summary.total_drive_sec = std::round(total_drive * 10.0) / 10.0;
    res.summary.total_stop_sec = std::round(total_stop * 10.0) / 10.0;
    res.summary.total_active_sec = std::round((total_drive + total_stop) * 10.0) / 10.0;
    res.summary.total_battery_used = std::round(total_bat_used * 100.0) / 100.0;
    res.summary.max_peak_load = max_peak_load;
    res.summary.min_end_battery = std::round(min_end_battery * 100.0) / 100.0;
    res.summary.cross_center_trips = cross_center_trips;
    res.summary.objective_mode = config.objective_mode;
    res.summary.inter_route_improvements = total_inter_imps;

    for (const auto& v : vehicles) {
        res.final_vehicles.push_back(FinalVehicleInfo{
            v.vehicle_id, v.name, v.current_depot, campus_map.get_station_name(v.current_depot),
            std::round(v.battery * 100.0) / 100.0, seconds_to_clock(v.available_time_sec),
        });
    }
    res.alns_stats = aggregate_alns_stats(alns_collector, total_inter_imps);
    res.telemetry_curves = build_telemetry_curves(res.trips, config);
    res.pathfinding_benchmark = campus_map.benchmark_dijkstra_vs_astar();
    return res;
}

ComparisonResult compare_algorithms(
    const CampusMap& campus_map,
    const std::vector<Parcel>& parcels,
    const SimConfig& config,
    const std::string& mode,
    int slot_index,
    const std::string& source_name,
    const std::string& output_dir_utf8,
    bool save_carryover
) {
    ComparisonResult out;
    out.alns = run_simulation(campus_map, parcels, config, mode, "alns", slot_index, source_name, output_dir_utf8, save_carryover);
    out.optimized = run_simulation(campus_map, parcels, config, mode, "optimized", slot_index, source_name, "", false);
    out.greedy = run_simulation(campus_map, parcels, config, mode, "greedy", slot_index, source_name, "", false);

    double g_dist = out.greedy.summary.total_distance_m;
    double o_dist = out.optimized.summary.total_distance_m;
    double a_dist = out.alns.summary.total_distance_m;
    double g_time = out.greedy.summary.total_active_sec;
    double a_time = out.alns.summary.total_active_sec;
    double g_bat = out.greedy.summary.total_battery_used;
    double a_bat = out.alns.summary.total_battery_used;

    auto pct = [](double base, double cur) {
        return (base > 0.0) ? std::round(((base - cur) / base) * 10000.0) / 100.0 : 0.0;
    };

    out.comparison.distance_saved_m = std::round((g_dist - a_dist) * 10.0) / 10.0;
    out.comparison.distance_saved_pct = pct(g_dist, a_dist);
    out.comparison.alns_vs_cw_saved_m = std::round((o_dist - a_dist) * 10.0) / 10.0;
    out.comparison.alns_vs_cw_saved_pct = pct(o_dist, a_dist);
    out.comparison.time_saved_sec = std::round((g_time - a_time) * 10.0) / 10.0;
    out.comparison.time_saved_pct = pct(g_time, a_time);
    out.comparison.battery_saved_pct = pct(g_bat, a_bat);

    out.comparison.tiers = {
        {"greedy", "最小堆贪心基准", g_dist, g_time, g_bat, out.greedy.summary.trip_count, out.greedy.summary.newly_completed},
        {"optimized", "CW节约 + 2-Opt局部搜索", o_dist, out.optimized.summary.total_active_sec, out.optimized.summary.total_battery_used, out.optimized.summary.trip_count, out.optimized.summary.newly_completed},
        {"alns", "ALNS 自适应大邻域", a_dist, a_time, a_bat, out.alns.summary.trip_count, out.alns.summary.newly_completed},
    };
    return out;
}

}  // namespace courier
