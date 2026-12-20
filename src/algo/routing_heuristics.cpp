#include "courier/algo/routing_heuristics.hpp" // 本模块头文件

#include <algorithm>                      // std::min, std::max, std::find, std::reverse
#include <limits>                         // std::numeric_limits<double>::infinity()
#include <map>                            // std::map：链段头尾映射与站内消耗统计
#include <set>                            // std::set：待访问/残余站点有序集合
#include <utility>                        // std::move

#include "courier/ds/array_stack.hpp"     // 手写动态扩容顺序栈（局部搜索轨迹回滚）
#include "courier/ds/merge_sort.hpp"      // 手写稳定归并排序（极角扫描排序）
#include "courier/ds/min_heap.hpp"        // 手写二叉最小堆（贪心选站与 CW 节约值排序）

namespace courier {

// ==================== 共享包裹池与路径评估工具 ====================

int pool_count(const StationParcelPool& pool, int sid) {
    auto it = pool.find(sid);                                             // 在 std::map 中 O(log N) 查找站点
    return (it != pool.end()) ? static_cast<int>(it->second.size()) : 0;  // 找不到时安全返回 0，避免默认插入
}

int pool_total(const StationParcelPool& pool) {
    int total = 0;
    for (const auto& kv : pool) total += static_cast<int>(kv.second.size()); // 累加全部站点的包裹件数
    return total;
}

std::vector<int> extract_visit_seq(const TripPlan& trip) {
    std::vector<int> seq;
    for (const auto& s : trip.stops) {
        if (s.role == "visit") seq.push_back(s.station_id);               // 仅提取途经业务站，跳过起终点中心
    }
    return seq;
}

double routing_edge_cost(const CampusMap& campus_map, int u, int v, const SimConfig& config) {
    // 时间优先模式按拥堵加权等效代价衡量，其余模式按物理里程（米）衡量
    return (config.objective_mode == "time") ? campus_map.get_effective_cost(u, v)
                                             : campus_map.get_distance(u, v);
}

/**
 * 单趟行程综合标量代价函数（越小越优）：
 * 分层词典序思想（Lexicographic-like weighting）：
 * - 第一优先级：服务包裹总数 served，每多服务 1 件直接减 100000，确保绝不会为了省几十米里程而故意漏送包裹；
 * - 第二优先级：在同等服务量下，按用户选择的 objective_mode 对距离、耗时、耗电加权求和。
 */
double trip_cost_scalar(const TripPlan& trip, const SimConfig& config) {
    int served = trip.total_delivered + trip.total_picked;       // 本趟总服务包裹件数（派送 + 揽收）
    double dist = trip.total_distance_m;                         // 本趟总行驶里程（米）
    double dur = trip.total_drive_sec + trip.total_stop_sec;     // 本趟总活跃耗时（行驶秒数 + 停靠装卸秒数）
    double bat = trip.start_battery - trip.end_battery;          // 本趟总消耗电量百分比（%）

    double eff = 0.0;  // 综合效率惩罚项（越小越高效）
    if (config.objective_mode == "distance") eff = dist * 1.6 + dur * 0.05;           // 里程优先模式
    else if (config.objective_mode == "time") eff = dur * 2.4 + dist * 0.2;           // 时效优先模式
    else if (config.objective_mode == "battery") eff = bat * 1400.0 + dist * 0.25;    // 节能省电模式
    else eff = dist * 1.0 + dur * 0.35 + bat * 140.0;                                 // 默认综合均衡模式

    return -static_cast<double>(served) * 100000.0 + eff;
}

/** 可空 TripPlan 的代价重载：若行程不存在（std::nullopt），返回极大惩罚值 1e12。 */
double trip_cost_scalar(const std::optional<TripPlan>& trip, const SimConfig& config) {
    return trip.has_value() ? trip_cost_scalar(*trip, config) : 1e12;
}

double estimate_leftover_tour_cost(
    const CampusMap& campus_map,
    const SimConfig& config,
    int depot_id,
    const TripPlan& trip,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool
) {
    // 1. 统计本趟行程在每个站点实际消耗的派送件与揽收件数量
    std::map<int, int> deliv_used, pick_used;
    for (const auto& s : trip.stops) {
        if (s.role == "visit") {
            deliv_used[s.station_id] += s.delivered_count;
            pick_used[s.station_id] += s.picked_count;
        }
    }

    // 2. 筛出本趟结束后仍留有未清零包裹的“残余站点集合” rem_set
    std::set<int> rem_set;
    for (const auto& kv : delivery_pool) {
        int left = static_cast<int>(kv.second.size()) - deliv_used[kv.first];
        if (left > 0) rem_set.insert(kv.first);                           // 仍有未派送完的包裹
    }
    for (const auto& kv : pickup_pool) {
        int left = static_cast<int>(kv.second.size()) - pick_used[kv.first];
        if (left > 0) rem_set.insert(kv.first);                           // 仍有未揽收完的包裹
    }
    if (rem_set.empty()) return 0.0;                                      // 单趟已全清，无需加跑，代价为 0

    // 3. 从 depot_id 出发用最近邻回路快速估算下一趟加跑闭合巡游代价
    int cur = depot_id;
    double tour = 0.0;
    while (!rem_set.empty()) {
        int best_s = -1;
        double best_d = std::numeric_limits<double>::infinity();
        for (int sid : rem_set) {
            double d = routing_edge_cost(campus_map, cur, sid, config);
            if (d < best_d) { best_d = d; best_s = sid; }
        }
        tour += best_d;                                                   // 累加前往最近残余站的边代价
        cur = best_s;
        rem_set.erase(best_s);
    }
    tour += routing_edge_cost(campus_map, cur, depot_id, config);         // 加上返回出发中心的回程边代价
    return tour;
}

// ==================== 单车路径构造启发式与变邻域局部搜索 ====================

/**
 * 基于手写 MinHeap 的带载重与电量硬约束最近邻贪心构造（第 1 档基准算法）：
 * 每一步用最小堆由近及远筛选下一个仍有可装载件且满足“已耗电 + 去该站与返航耗电 + 最低装卸待机电量 <= 安全可用电量”的站点。
 */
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
    std::set<int> remaining(candidate_stations.begin(), candidate_stations.end()); // 尚未访问的候选站点集合
    std::vector<int> seq;                                                          // 构造出的访问序列
    int cur_node = start_depot, prefix_peak = 0, cur_picked = 0;                   // 当前节点、历史峰值载重、累计揽收
    double used_bat = 0.0;                                                         // 截至当前节点的估算已耗电量（%）

    while (!remaining.empty()) {
        struct Cand { double metric; int sid; };                                   // 堆元素：距离/耗时越小越优先
        auto cmp = [](const Cand& a, const Cand& b) {
            return (a.metric != b.metric) ? (a.metric < b.metric) : (a.sid < b.sid);
        };
        MinHeap<Cand, decltype(cmp)> heap(cmp);                                    // 使用纯手写最小堆

        for (int sid : remaining) {
            int d_cnt = pool_count(delivery_pool, sid);
            int p_cnt = pool_count(pickup_pool, sid);
            if (d_cnt == 0 && p_cnt == 0) continue;                                // 无件可做跳过
            // 若派送剩余配额与揽收剩余配额均无法再容纳哪怕 1 件，则跳过
            if (std::min(d_cnt, config.max_capacity - prefix_peak) <= 0 &&
                std::min(p_cnt, config.max_capacity - cur_picked) <= 0) continue;
            double metric = routing_edge_cost(campus_map, cur_node, sid, config);
            heap.push(Cand{metric, sid});
        }

        // 从堆顶由近及远逐个校验“去了该站仍能安全返回 end_depot”的电量硬约束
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
        if (chosen == -1) break;                                                   // 无可行下一站，结束本趟

        // 确认接入 chosen，并同步推进载重峰值、已揽收量与已耗电量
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

/**
 * 先卸后装倾向构造序列：
 * 对净派送大站（d_cnt > p_cnt）施加优先减分奖励，诱导车厢前半程尽快卸空腾容；
 * 对纯揽收站叠加返航中心引力项，使后半程顺路向终点方向收拢。
 */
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
            double dist = routing_edge_cost(campus_map, cur, sid, config);
            int net_unload = d_cnt - p_cnt;                                        // 净卸货量（正=减轻车厢）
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

/**
 * Clarke-Wright 节约值构造算法（手写 MinHeap 驱动）：
 * 将所有有序对 (i, j) 按节约值 S(i, j) = dist(i, end) + dist(start, j) - dist(i, j) 从大到小入堆，
 * 依次将“链尾为 i 的链”与“链头为 j 的另一条链”首尾合并，最后把残余碎片链按最近端点拼接。
 */
std::vector<int> clarke_wright_sequence(
    const CampusMap& campus_map,
    int start_depot,
    int end_depot,
    const std::vector<int>& candidate_stations
) {
    if (candidate_stations.size() <= 2) return candidate_stations;                 // 站点 <= 2 无需合并
    std::map<int, std::vector<int>> chains;                                        // 链主键 -> 站点序列
    std::map<int, int> head_of, tail_of;                                           // 端点站点 -> 所属链主键
    for (int s : candidate_stations) { chains[s] = {s}; head_of[s] = s; tail_of[s] = s; }

    // 存 -S(i, j) 实现“最大节约值优先弹出”，相等时按 (i, j) 字典序保证跨平台确定性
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

    // 贪心按节约值降序合并链条，直到合并为单链或堆空
    while (!savings_heap.is_empty() && chains.size() > 1) {
        SavingItem top = savings_heap.pop();
        auto ti = tail_of.find(top.i), hj = head_of.find(top.j);
        if (ti == tail_of.end() || hj == head_of.end()) continue;                  // 仅允许链尾接链头
        int ci_key = ti->second, cj_key = hj->second;
        if (ci_key == cj_key || chains.find(ci_key) == chains.end() || chains.find(cj_key) == chains.end()) continue;
        auto& ci = chains[ci_key]; auto& cj = chains[cj_key];
        if (ci.back() != top.i || cj.front() != top.j) continue;
        ci.insert(ci.end(), cj.begin(), cj.end());                                 // 将链 cj 拼接到 ci 尾部
        chains.erase(cj_key);
        tail_of.erase(top.i); head_of.erase(top.j);                                // 原接头节点退化为内部点
        head_of[ci.front()] = ci_key; tail_of[ci.back()] = ci_key;                 // 更新合并后的新首尾
    }

    // 将残余链段按相邻端点最近距离依次串接成完整序列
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
    // 使用纯手写稳定归并排序按相对于 depot_id 的平面极角（atan2）从小到大排列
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
    // 未超载时单车一次就能覆盖全集，无需分批
    int total_d = 0, total_p = 0;
    for (int s : active_stations) { total_d += pool_count(delivery_pool, s); total_p += pool_count(pickup_pool, s); }
    if (total_d <= config.max_capacity && total_p <= config.max_capacity) return {active_stations};

    // 超载时按极角环绕扫描，从多个不同起始角度切出紧致扇区候选批次
    std::vector<int> ordered = sort_stations_by_angle(campus_map, start_depot, active_stations);
    std::size_t n = ordered.size();
    std::vector<std::vector<int>> batches;
    std::set<std::vector<int>> seen_keys;                                          // 规范化集合去重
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
    // 兜底保留全量集合作为候选批次之一
    std::vector<int> full_key = merge_sort(active_stations);
    if (seen_keys.count(full_key) == 0) batches.push_back(active_stations);
    return batches;
}

/**
 * 变邻域局部搜索精磨（第 2 档 CW+2Opt 核心优化器）：
 * 依次扫描 2-Opt（去交叉）、Relocate（单点重插）、Or-Opt-2（双点平移）与残余站点补插四类邻域，
 * 并利用纯手写顺序栈 ArrayStack 完成每次试探前的状态备份与失败回滚。
 */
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
    double best_obj = -trip_cost_scalar(best_trip, config);                        // 目标收益（越大越优）

    // 收集初始序列中被物理约束裁掉的站点，后续若省出电量/载重则尝试补插
    std::set<int> served_set(best_seq.begin(), best_seq.end());
    std::vector<int> unserved_candidates;
    for (int s : initial_seq) if (served_set.count(s) == 0) unserved_candidates.push_back(s);

    // 手写顺序栈 ArrayStack：试探前入栈备份，未改进则弹栈回滚
    ArrayStack<std::vector<int>> history_stack;
    history_stack.push(best_seq);

    auto try_candidate = [&](const std::vector<int>& cand_seq) -> bool {
        history_stack.push(best_seq);
        auto cand_trip = simulate_and_trim_trip(
            campus_map, config, vehicle, start_depot, end_depot, cand_seq, delivery_pool,
            pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "optimized"
        );
        double cand_obj = -trip_cost_scalar(cand_trip, config);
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
        // 邻域 1：2-Opt 区间反转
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

        // 邻域 2：Relocate 单点重插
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

        // 邻域 3：Or-Opt-2 相邻双点平移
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

        // 邻域 4：未服务站点补插（若省出电量或腾出动态载重空间则提高吞吐）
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
        if (!improved) break;                                                      // 四邻域均收敛
    }
    return best_trip;
}

}  // namespace courier
