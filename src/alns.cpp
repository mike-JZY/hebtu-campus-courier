#include "courier/alns.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <set>
#include <tuple>

#include "courier/data_structures.hpp"

namespace courier {

namespace {

double rand_unit(std::mt19937& rng) {
    return std::uniform_real_distribution<double>(0.0, 1.0)(rng);
}

int rand_int(std::mt19937& rng, int lo, int hi) {
    if (hi <= lo) return lo;
    return std::uniform_int_distribution<int>(lo, hi)(rng);
}

int pool_count(const StationParcelPool& pool, int sid) {
    auto it = pool.find(sid);
    return (it != pool.end()) ? static_cast<int>(it->second.size()) : 0;
}

double edge_cost(const CampusMap& campus_map, int u, int v, const SimConfig& config) {
    return (config.objective_mode == "time") ? campus_map.get_effective_cost(u, v)
                                             : campus_map.get_distance(u, v);
}

double insertion_delta(
    const CampusMap& campus_map,
    int start_depot,
    int end_depot,
    const std::vector<int>& seq,
    std::size_t pos,
    int sid,
    const SimConfig& config
) {
    int prev_n = (pos == 0) ? start_depot : seq[pos - 1];
    int next_n = (pos == seq.size()) ? end_depot : seq[pos];
    return edge_cost(campus_map, prev_n, sid, config) +
           edge_cost(campus_map, sid, next_n, config) -
           edge_cost(campus_map, prev_n, next_n, config);
}

std::vector<int> extract_visit_seq(const TripPlan& trip) {
    std::vector<int> seq;
    for (const auto& s : trip.stops) {
        if (s.role == "visit") seq.push_back(s.station_id);
    }
    return seq;
}

/**
 * Worst-Cost Removal（最差绕路破坏算子）：
 * 利用手写 MinHeap 按“移除该站可节约的绕路代价”降序排列，并采用 Ropke 幂次随机选择 (p=3)
 * 优先剔除高绕路代价站点，同时保留一定多样性以跳出局部极小。
 */
std::pair<std::vector<int>, std::vector<int>> destroy_worst_cost(
    const CampusMap& campus_map,
    int start_depot,
    int end_depot,
    const std::vector<int>& seq,
    int q,
    const SimConfig& config,
    std::mt19937& rng
) {
    std::vector<int> cur = seq;
    std::vector<int> removed;
    int limit = std::min(q, static_cast<int>(cur.size()));

    for (int step = 0; step < limit && !cur.empty(); ++step) {
        struct Item { double neg_saving; std::size_t idx; };
        auto cmp = [](const Item& a, const Item& b) { return a.neg_saving < b.neg_saving; };
        MinHeap<Item, decltype(cmp)> heap(cmp);

        for (std::size_t idx = 0; idx < cur.size(); ++idx) {
            int sid = cur[idx];
            int prev_n = (idx == 0) ? start_depot : cur[idx - 1];
            int next_n = (idx + 1 == cur.size()) ? end_depot : cur[idx + 1];
            double saving = edge_cost(campus_map, prev_n, sid, config) +
                            edge_cost(campus_map, sid, next_n, config) -
                            edge_cost(campus_map, prev_n, next_n, config);
            heap.push(Item{-saving, idx});
        }

        std::vector<std::size_t> ranked;
        ranked.reserve(cur.size());
        while (!heap.is_empty()) ranked.push_back(heap.pop().idx);

        double u = rand_unit(rng);
        std::size_t pick_rank = static_cast<std::size_t>((u * u * u) * static_cast<double>(ranked.size()));
        if (pick_rank >= ranked.size()) pick_rank = ranked.size() - 1;
        std::size_t rem_idx = ranked[pick_rank];
        removed.push_back(cur[rem_idx]);
        cur.erase(cur.begin() + static_cast<std::ptrdiff_t>(rem_idx));
    }
    return {std::move(cur), std::move(removed)};
}

/**
 * Shaw Relatedness Removal（相关性簇破坏算子，Shaw 1998）：
 * 按“地理距离 + 取送净需求差异”度量站点相关性，用稳定 merge_sort 选出相关局部簇整体移除。
 */
std::pair<std::vector<int>, std::vector<int>> destroy_shaw(
    const CampusMap& campus_map,
    const std::vector<int>& seq,
    int q,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    std::mt19937& rng
) {
    if (seq.empty()) return {{}, {}};
    std::vector<int> cur = seq;
    int seed_idx = rand_int(rng, 0, static_cast<int>(cur.size()) - 1);
    int seed = cur[static_cast<std::size_t>(seed_idx)];
    cur.erase(cur.begin() + seed_idx);
    std::vector<int> removed = {seed};

    while (static_cast<int>(removed.size()) < q && !cur.empty()) {
        int ref = removed[static_cast<std::size_t>(rand_int(rng, 0, static_cast<int>(removed.size()) - 1))];
        int ref_net = pool_count(delivery_pool, ref) - pool_count(pickup_pool, ref);

        struct RelItem { double rel; int sid; };
        std::vector<RelItem> scored;
        scored.reserve(cur.size());
        for (int sid : cur) {
            double d = campus_map.get_distance(ref, sid) / 1600.0;
            int cur_net = pool_count(delivery_pool, sid) - pool_count(pickup_pool, sid);
            double net_diff = std::abs(cur_net - ref_net) / 100.0;
            scored.push_back(RelItem{d + 0.35 * net_diff, sid});
        }
        auto ordered = merge_sort(scored, [](const RelItem& a, const RelItem& b) {
            return (a.rel != b.rel) ? (a.rel < b.rel) : (a.sid < b.sid);
        });

        double u = rand_unit(rng);
        double u4 = u * u * u * u;
        std::size_t pick_rank = static_cast<std::size_t>(u4 * static_cast<double>(ordered.size()));
        if (pick_rank >= ordered.size()) pick_rank = ordered.size() - 1;
        int chosen_sid = ordered[pick_rank].sid;
        auto it = std::find(cur.begin(), cur.end(), chosen_sid);
        if (it != cur.end()) cur.erase(it);
        removed.push_back(chosen_sid);
    }
    return {std::move(cur), std::move(removed)};
}

std::pair<std::vector<int>, std::vector<int>> destroy_random(
    const std::vector<int>& seq,
    int q,
    std::mt19937& rng
) {
    std::vector<int> cur = seq;
    std::vector<int> removed;
    int limit = std::min(q, static_cast<int>(cur.size()));
    for (int i = 0; i < limit && !cur.empty(); ++i) {
        int idx = rand_int(rng, 0, static_cast<int>(cur.size()) - 1);
        removed.push_back(cur[static_cast<std::size_t>(idx)]);
        cur.erase(cur.begin() + idx);
    }
    return {std::move(cur), std::move(removed)};
}

/**
 * Greedy Best-Insertion（最小增量贪心修复算子）：
 * 用手写 MinHeap 预筛前 6 个边际距离最优位置，再经物理仿真器精确评估择优插入。
 */
std::pair<std::vector<int>, std::optional<TripPlan>> repair_greedy_insertion(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& partial_seq,
    const std::vector<int>& to_insert,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot,
    std::mt19937& rng
) {
    std::vector<int> seq = partial_seq;
    std::vector<int> pool = to_insert;
    std::shuffle(pool.begin(), pool.end(), rng);

    for (int sid : pool) {
        if (std::find(seq.begin(), seq.end(), sid) != seq.end()) continue;

        struct PosDelta { double delta; std::size_t pos; };
        auto cmp = [](const PosDelta& a, const PosDelta& b) { return a.delta < b.delta; };
        MinHeap<PosDelta, decltype(cmp)> pos_heap(cmp);
        for (std::size_t pos = 0; pos <= seq.size(); ++pos) {
            pos_heap.push(PosDelta{insertion_delta(campus_map, start_depot, end_depot, seq, pos, sid, config), pos});
        }

        std::vector<std::size_t> top_positions;
        std::size_t take_k = std::min<std::size_t>(6, seq.size() + 1);
        for (std::size_t k = 0; k < take_k && !pos_heap.is_empty(); ++k) {
            top_positions.push_back(pos_heap.pop().pos);
        }
        if (pool_count(delivery_pool, sid) > 0 &&
            std::find(top_positions.begin(), top_positions.end(), 0) == top_positions.end()) {
            top_positions.push_back(0);
        }
        if (pool_count(pickup_pool, sid) > 0 &&
            std::find(top_positions.begin(), top_positions.end(), seq.size()) == top_positions.end()) {
            top_positions.push_back(seq.size());
        }

        std::size_t best_pos = top_positions.front();
        double best_cost = std::numeric_limits<double>::infinity();
        for (std::size_t pos : top_positions) {
            std::vector<int> cand = seq;
            cand.insert(cand.begin() + static_cast<std::ptrdiff_t>(pos), sid);
            auto t = simulate_and_trim_trip(
                campus_map, config, vehicle, start_depot, end_depot, cand, delivery_pool,
                pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "alns"
            );
            double c = trip_cost_scalar(t, config);
            if (c < best_cost) { best_cost = c; best_pos = pos; }
        }
        seq.insert(seq.begin() + static_cast<std::ptrdiff_t>(best_pos), sid);
    }

    auto trip = simulate_and_trim_trip(
        campus_map, config, vehicle, start_depot, end_depot, seq, delivery_pool, pickup_pool,
        start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "alns"
    );
    if (!trip.has_value()) return {std::move(seq), std::nullopt};
    return {extract_visit_seq(*trip), std::move(trip)};
}

/**
 * Regret-2（后悔值-2 前瞻修复算子）：
 * 优先插入“次佳位置代价 - 最佳位置代价”最大的瓶颈站点，避免短视贪心挤占关键位置。
 */
std::pair<std::vector<int>, std::optional<TripPlan>> repair_regret_2(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& partial_seq,
    const std::vector<int>& to_insert,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot
) {
    std::vector<int> seq = partial_seq;
    std::vector<int> remaining;
    for (int s : to_insert) {
        if (std::find(seq.begin(), seq.end(), s) == seq.end() &&
            std::find(remaining.begin(), remaining.end(), s) == remaining.end()) {
            remaining.push_back(s);
        }
    }

    while (!remaining.empty()) {
        int best_sid = remaining.front();
        std::size_t best_pos = 0;
        double best_regret = -1e18;

        for (int sid : remaining) {
            double c1 = std::numeric_limits<double>::infinity();
            double c2 = std::numeric_limits<double>::infinity();
            std::size_t p1 = 0;
            int d_cnt = pool_count(delivery_pool, sid);
            int p_cnt = pool_count(pickup_pool, sid);
            std::size_t n = seq.size();

            for (std::size_t pos = 0; pos <= n; ++pos) {
                double delta = insertion_delta(campus_map, start_depot, end_depot, seq, pos, sid, config);
                if (n > 0) {
                    double ratio = static_cast<double>(pos) / static_cast<double>(n);
                    if (d_cnt > p_cnt) delta += ratio * std::min(80.0, static_cast<double>(d_cnt - p_cnt) * 2.2);
                    else if (p_cnt > d_cnt) delta += (1.0 - ratio) * std::min(80.0, static_cast<double>(p_cnt - d_cnt) * 2.2);
                }
                if (delta < c1) { c2 = c1; c1 = delta; p1 = pos; }
                else if (delta < c2) { c2 = delta; }
            }

            double regret = (c2 < 1e11) ? (c2 - c1) : (1e6 - c1);
            if (regret > best_regret) {
                best_regret = regret;
                best_sid = sid;
                best_pos = p1;
            }
        }

        auto rit = std::find(remaining.begin(), remaining.end(), best_sid);
        if (rit != remaining.end()) remaining.erase(rit);
        seq.insert(seq.begin() + static_cast<std::ptrdiff_t>(best_pos), best_sid);
    }

    auto trip = simulate_and_trim_trip(
        campus_map, config, vehicle, start_depot, end_depot, seq, delivery_pool, pickup_pool,
        start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "alns"
    );
    if (!trip.has_value()) return {std::move(seq), std::nullopt};
    return {extract_visit_seq(*trip), std::move(trip)};
}

/**
 * 快速估算单趟完成后“未服务剩余站点”的下一趟加跑里程下界（最近邻近似）。
 * 当单中心积压超过 max_capacity 需要拆趟加跑时，将其作为前瞻惩罚加入单趟目标函数，
 * 避免第一趟只挑近处站点、把零散远端站点留给第二趟导致两趟总里程反弹。
 */
double estimate_leftover_tour_cost(
    const CampusMap& campus_map,
    const SimConfig& config,
    int depot_id,
    const TripPlan& trip,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool
) {
    std::map<int, int> deliv_used, pick_used;
    for (const auto& s : trip.stops) {
        if (s.role == "visit") {
            deliv_used[s.station_id] += s.delivered_count;
            pick_used[s.station_id] += s.picked_count;
        }
    }
    std::set<int> rem_set;
    for (const auto& kv : delivery_pool) {
        int left = static_cast<int>(kv.second.size()) - deliv_used[kv.first];
        if (left > 0) rem_set.insert(kv.first);
    }
    for (const auto& kv : pickup_pool) {
        int left = static_cast<int>(kv.second.size()) - pick_used[kv.first];
        if (left > 0) rem_set.insert(kv.first);
    }
    if (rem_set.empty()) return 0.0;

    int cur = depot_id;
    double tour = 0.0;
    while (!rem_set.empty()) {
        int best_s = -1;
        double best_d = std::numeric_limits<double>::infinity();
        for (int sid : rem_set) {
            double d = edge_cost(campus_map, cur, sid, config);
            if (d < best_d) { best_d = d; best_s = sid; }
        }
        tour += best_d;
        cur = best_s;
        rem_set.erase(best_s);
    }
    tour += edge_cost(campus_map, cur, depot_id, config);
    return tour;
}

double eval_trip_cost(
    const std::optional<TripPlan>& trip,
    const CampusMap& campus_map,
    const SimConfig& config,
    int start_depot,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    bool overflow_aware
) {
    if (!trip.has_value()) return 1e12;
    double base = trip_cost_scalar(*trip, config);
    if (!overflow_aware) return base;
    double leftover = estimate_leftover_tour_cost(
        campus_map, config, start_depot, *trip, delivery_pool, pickup_pool
    );
    return base + leftover * 0.85;
}

/** 复合局部搜索精磨算子：2-Opt 区间反转 + Relocate 单点重插 + Or-Opt-2 双点平移。 */
std::pair<std::vector<int>, TripPlan> quick_2opt_polish(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& seq,
    const TripPlan& trip,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot,
    bool overflow_aware = false
) {
    std::vector<int> best_seq = seq;
    TripPlan best_trip = trip;
    double best_cost = eval_trip_cost(
        best_trip, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
    );

    auto try_cand = [&](const std::vector<int>& cand) -> bool {
        auto t = simulate_and_trim_trip(
            campus_map, config, vehicle, start_depot, end_depot, cand, delivery_pool,
            pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "alns"
        );
        double c = eval_trip_cost(
            t, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
        );
        if (t.has_value() && c < best_cost - 1e-6) {
            best_cost = c;
            best_trip = std::move(*t);
            best_seq = extract_visit_seq(best_trip);
            return true;
        }
        return false;
    };

    for (int pass = 0; pass < 6; ++pass) {
        bool improved = false;
        std::size_t n = best_seq.size();
        // 1) 2-Opt 区间反转
        for (std::size_t i = 0; i + 1 < n && !improved; ++i) {
            for (std::size_t j = i + 1; j < n; ++j) {
                std::vector<int> cand = best_seq;
                std::reverse(cand.begin() + static_cast<std::ptrdiff_t>(i),
                             cand.begin() + static_cast<std::ptrdiff_t>(j + 1));
                if (try_cand(cand)) { improved = true; break; }
            }
        }
        if (improved) continue;

        // 2) Relocate 单点重插
        for (std::size_t i = 0; i < n && !improved; ++i) {
            int node = best_seq[i];
            std::vector<int> base = best_seq;
            base.erase(base.begin() + static_cast<std::ptrdiff_t>(i));
            for (std::size_t j = 0; j <= base.size(); ++j) {
                if (j == i) continue;
                std::vector<int> cand = base;
                cand.insert(cand.begin() + static_cast<std::ptrdiff_t>(j), node);
                if (try_cand(cand)) { improved = true; break; }
            }
        }
        if (improved) continue;

        // 3) Or-Opt-2 相邻双点平移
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
                    if (try_cand(cand)) { improved = true; break; }
                }
            }
        }
        if (!improved) break;
    }
    return {std::move(best_seq), std::move(best_trip)};
}

std::string roulette_select(
    const std::vector<std::string>& keys,
    const std::map<std::string, double>& weights,
    std::mt19937& rng
) {
    double total = 0.0;
    for (const auto& k : keys) total += weights.at(k);
    double r = rand_unit(rng) * total;
    double acc = 0.0;
    for (const auto& k : keys) {
        acc += weights.at(k);
        if (acc >= r) return k;
    }
    return keys.front();
}

}  // namespace

double trip_cost_scalar(const TripPlan& trip, const SimConfig& config) {
    int served = trip.total_delivered + trip.total_picked;
    double dist = trip.total_distance_m;
    double dur = trip.total_drive_sec + trip.total_stop_sec;
    double bat = trip.start_battery - trip.end_battery;

    double eff = 0.0;
    if (config.objective_mode == "distance") eff = dist * 1.6 + dur * 0.05;
    else if (config.objective_mode == "time") eff = dur * 2.4 + dist * 0.2;
    else if (config.objective_mode == "battery") eff = bat * 1400.0 + dist * 0.25;
    else eff = dist * 1.0 + dur * 0.35 + bat * 140.0;

    return -static_cast<double>(served) * 100000.0 + eff;
}

double trip_cost_scalar(const std::optional<TripPlan>& trip, const SimConfig& config) {
    return trip.has_value() ? trip_cost_scalar(*trip, config) : 1e12;
}

AlnsSingleResult run_alns_single_trip(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& initial_seq,
    const std::vector<int>& all_active_stations,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot,
    int seed,
    bool overflow_aware
) {
    auto init_trip_opt = simulate_and_trim_trip(
        campus_map, config, vehicle, start_depot, end_depot, initial_seq, delivery_pool,
        pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "alns"
    );
    if (!init_trip_opt.has_value()) return {std::nullopt, std::nullopt};

    TripPlan init_trip = *init_trip_opt;
    std::vector<int> cur_seq = extract_visit_seq(init_trip);
    TripPlan cur_trip = init_trip;
    double cur_cost = eval_trip_cost(
        cur_trip, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
    );

    std::vector<int> best_seq = cur_seq;
    TripPlan best_trip = cur_trip;
    double best_cost = cur_cost;

    // 首轮做一次复合精磨作为基线参照，确保 ALNS 不会劣于局部搜索结果
    {
        auto [p_seq, p_trip] = quick_2opt_polish(
            campus_map, config, vehicle, start_depot, end_depot, cur_seq, cur_trip,
            delivery_pool, pickup_pool, start_time_sec, start_battery, trip_index,
            slot_label, wave_in_slot, overflow_aware
        );
        double p_cost = eval_trip_cost(
            p_trip, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
        );
        if (p_cost < best_cost - 1e-6) {
            best_seq = p_seq; best_trip = p_trip; best_cost = p_cost;
            cur_seq = p_seq; cur_trip = p_trip; cur_cost = p_cost;
        }
    }

    int iterations = (cur_seq.size() >= 4) ? std::max(12, std::min(80, config.alns_iterations)) : 6;
    std::mt19937 rng(static_cast<std::uint32_t>(seed + trip_index * 131 + start_depot * 17 + end_depot * 31));

    const std::vector<std::string> d_keys = {"worst", "shaw", "random"};
    const std::vector<std::string> r_keys = {"regret2", "greedy_ins"};
    std::map<std::string, double> d_weights = {{"worst", 1.0}, {"shaw", 1.0}, {"random", 1.0}};
    std::map<std::string, double> r_weights = {{"regret2", 1.2}, {"greedy_ins", 1.0}};
    std::map<std::string, double> d_scores = {{"worst", 0.0}, {"shaw", 0.0}, {"random", 0.0}};
    std::map<std::string, double> r_scores = {{"regret2", 0.0}, {"greedy_ins", 0.0}};
    std::map<std::string, int> d_uses = {{"worst", 0}, {"shaw", 0}, {"random", 0}};
    std::map<std::string, int> r_uses = {{"regret2", 0}, {"greedy_ins", 0}};
    std::map<std::string, int> d_wins = {{"worst", 0}, {"shaw", 0}, {"random", 0}};
    std::map<std::string, int> r_wins = {{"regret2", 0}, {"greedy_ins", 0}};

    double temp = std::max(80.0, init_trip.total_distance_m * 0.045);
    const double cooling = 0.955;
    const double rho = 0.25;
    const int segment_len = 10;

    std::vector<AlnsIterPoint> history;
    history.reserve(static_cast<std::size_t>(iterations) + 1);
    history.push_back(AlnsIterPoint{
        0, std::round(cur_trip.total_distance_m * 10.0) / 10.0,
        std::round(best_trip.total_distance_m * 10.0) / 10.0,
        best_trip.total_delivered + best_trip.total_picked,
        std::round(temp * 10.0) / 10.0, "init",
    });

    std::set<int> all_set(all_active_stations.begin(), all_active_stations.end());

    for (int it = 1; it <= iterations; ++it) {
        int n = static_cast<int>(cur_seq.size());
        if (n <= 2) break;
        int hi_q = std::max(2, static_cast<int>(static_cast<double>(n) * 0.42));
        int q = std::max(2, std::min(std::max(2, n / 2), rand_int(rng, 2, hi_q)));

        std::string d_op = roulette_select(d_keys, d_weights, rng);
        std::string r_op = roulette_select(r_keys, r_weights, rng);
        ++d_uses[d_op];
        ++r_uses[r_op];

        std::vector<int> partial, removed;
        if (d_op == "worst") {
            std::tie(partial, removed) = destroy_worst_cost(campus_map, start_depot, end_depot, cur_seq, q, config, rng);
        } else if (d_op == "shaw") {
            std::tie(partial, removed) = destroy_shaw(campus_map, cur_seq, q, delivery_pool, pickup_pool, rng);
        } else {
            std::tie(partial, removed) = destroy_random(cur_seq, q, rng);
        }

        std::set<int> cur_set(cur_seq.begin(), cur_seq.end());
        std::vector<int> unserved;
        for (int sid : all_set) {
            if (cur_set.count(sid) == 0) unserved.push_back(sid);
        }
        if (!unserved.empty()) {
            // 使用手写稳定归并排序优先将距出发中心更远的未服务站点注入重插，
            // 引导首趟优先消化远端集群、把近端紧致站点留给后续加跑趟次
            unserved = merge_sort(unserved, [&](int a, int b) {
                double da = campus_map.get_distance(start_depot, a);
                double db = campus_map.get_distance(start_depot, b);
                return (da != db) ? (da > db) : (a < b);
            });
            int extra_cnt = std::min(3, static_cast<int>(unserved.size()));
            for (int k = 0; k < extra_cnt; ++k) removed.push_back(unserved[static_cast<std::size_t>(k)]);
        }

        std::vector<int> cand_seq;
        std::optional<TripPlan> cand_trip_opt;
        if (r_op == "regret2") {
            std::tie(cand_seq, cand_trip_opt) = repair_regret_2(
                campus_map, config, vehicle, start_depot, end_depot, partial, removed,
                delivery_pool, pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot
            );
        } else {
            std::tie(cand_seq, cand_trip_opt) = repair_greedy_insertion(
                campus_map, config, vehicle, start_depot, end_depot, partial, removed,
                delivery_pool, pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, rng
            );
        }

        if (!cand_trip_opt.has_value()) { temp *= cooling; continue; }

        TripPlan cand_trip = *cand_trip_opt;
        double cand_cost = eval_trip_cost(
            cand_trip, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
        );
        double reward = 0.0;

        if (cand_cost < best_cost - 1e-6) {
            std::tie(cand_seq, cand_trip) = quick_2opt_polish(
                campus_map, config, vehicle, start_depot, end_depot, cand_seq, cand_trip,
                delivery_pool, pickup_pool, start_time_sec, start_battery, trip_index,
                slot_label, wave_in_slot, overflow_aware
            );
            cand_cost = eval_trip_cost(
                cand_trip, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
            );
            best_seq = cand_seq; best_trip = cand_trip; best_cost = cand_cost;
            cur_seq = cand_seq; cur_trip = cand_trip; cur_cost = cand_cost;
            reward = 33.0;
            ++d_wins[d_op]; ++r_wins[r_op];
        } else if (cand_cost < cur_cost - 1e-6) {
            cur_seq = cand_seq; cur_trip = cand_trip; cur_cost = cand_cost;
            reward = 13.0;
        } else {
            bool same_served = (cand_trip.total_delivered + cand_trip.total_picked) >=
                               (cur_trip.total_delivered + cur_trip.total_picked);
            double delta = cand_cost - cur_cost;
            if (same_served && temp > 1e-3 &&
                rand_unit(rng) < std::exp(-std::min(50.0, delta / temp))) {
                cur_seq = cand_seq; cur_trip = cand_trip; cur_cost = cand_cost;
                reward = 5.0;
            }
        }

        d_scores[d_op] += reward;
        r_scores[r_op] += reward;

        if (it % segment_len == 0) {
            for (const auto& k : d_keys) {
                if (d_uses[k] > 0) {
                    d_weights[k] = std::max(0.2, (1.0 - rho) * d_weights[k] + rho * (d_scores[k] / static_cast<double>(d_uses[k])));
                    d_scores[k] = 0.0; d_uses[k] = 0;
                }
            }
            for (const auto& k : r_keys) {
                if (r_uses[k] > 0) {
                    r_weights[k] = std::max(0.2, (1.0 - rho) * r_weights[k] + rho * (r_scores[k] / static_cast<double>(r_uses[k])));
                    r_scores[k] = 0.0; r_uses[k] = 0;
                }
            }
        }

        temp *= cooling;
        history.push_back(AlnsIterPoint{
            it, std::round(cur_trip.total_distance_m * 10.0) / 10.0,
            std::round(best_trip.total_distance_m * 10.0) / 10.0,
            best_trip.total_delivered + best_trip.total_picked,
            std::round(temp * 10.0) / 10.0, d_op + "+" + r_op,
        });
    }

    AlnsRunStats stats;
    stats.iterations = static_cast<int>(history.size()) - 1;
    stats.initial_dist_m = std::round(init_trip.total_distance_m * 10.0) / 10.0;
    stats.final_dist_m = std::round(best_trip.total_distance_m * 10.0) / 10.0;
    stats.improved_m = std::round((init_trip.total_distance_m - best_trip.total_distance_m) * 10.0) / 10.0;
    for (const auto& k : d_keys) stats.destroy_weights[k] = std::round(d_weights[k] * 1000.0) / 1000.0;
    for (const auto& k : r_keys) stats.repair_weights[k] = std::round(r_weights[k] * 1000.0) / 1000.0;
    stats.destroy_wins = std::move(d_wins);
    stats.repair_wins = std::move(r_wins);
    stats.convergence = std::move(history);
    return {std::move(best_trip), std::move(stats)};
}

InterRouteResult inter_route_optimize(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& v0,
    const VehicleState& v1,
    const TripPlan& t0,
    const TripPlan& t1,
    const std::map<int, StationParcelPool>& full_deliv_pools,
    const std::map<int, StationParcelPool>& full_pick_pools,
    const std::string& slot_label,
    int wave_in_slot,
    const std::string& algorithm
) {
    int s0 = t0.start_depot, e0 = t0.end_depot;
    int s1 = t1.start_depot, e1 = t1.end_depot;
    if (s0 != s1 && e0 != e1) return {t0, t1, 0};

    TripPlan best_t0 = t0, best_t1 = t1;
    std::vector<int> best_seq0 = extract_visit_seq(t0);
    std::vector<int> best_seq1 = extract_visit_seq(t1);
    double best_cost = trip_cost_scalar(t0, config) + trip_cost_scalar(t1, config);
    int improvements = 0;

    auto eval_pair = [&](const std::vector<int>& cand0,
                         const std::vector<int>& cand1) -> std::optional<std::tuple<TripPlan, TripPlan, double>> {
        auto nt0 = simulate_and_trim_trip(
            campus_map, config, v0, s0, e0, cand0, full_deliv_pools.at(s0), full_pick_pools.at(e0),
            v0.available_time_sec, v0.battery, t0.trip_index, slot_label, wave_in_slot, algorithm
        );
        if (!nt0.has_value()) return std::nullopt;
        std::set<int> claimed;
        for (const auto& st : nt0->stops) {
            claimed.insert(st.delivered_ids.begin(), st.delivered_ids.end());
            claimed.insert(st.picked_ids.begin(), st.picked_ids.end());
        }
        StationParcelPool d1_rem, p1_rem;
        for (const auto& kv : full_deliv_pools.at(s1)) {
            std::vector<Parcel> rem;
            for (const auto& p : kv.second) if (claimed.count(p.parcel_id) == 0) rem.push_back(p);
            if (!rem.empty()) d1_rem[kv.first] = std::move(rem);
        }
        for (const auto& kv : full_pick_pools.at(e1)) {
            std::vector<Parcel> rem;
            for (const auto& p : kv.second) if (claimed.count(p.parcel_id) == 0) rem.push_back(p);
            if (!rem.empty()) p1_rem[kv.first] = std::move(rem);
        }
        auto nt1 = simulate_and_trim_trip(
            campus_map, config, v1, s1, e1, cand1, d1_rem, p1_rem, v1.available_time_sec,
            v1.battery, t1.trip_index, slot_label, wave_in_slot, algorithm
        );
        if (!nt1.has_value()) return std::nullopt;
        return std::make_tuple(std::move(*nt0), std::move(*nt1),
                               trip_cost_scalar(*nt0, config) + trip_cost_scalar(*nt1, config));
    };

    for (int round = 0; round < 5; ++round) {
        bool found = false;
        for (int direction = 0; direction < 2; ++direction) {
            const auto& src = (direction == 0) ? best_seq0 : best_seq1;
            const auto& dst = (direction == 0) ? best_seq1 : best_seq0;
            int dst_s = (direction == 0) ? s1 : s0;
            int dst_e = (direction == 0) ? e1 : e0;
            if (src.size() <= 1) continue;
            for (std::size_t idx = 0; idx < src.size(); ++idx) {
                int sid = src[idx];
                if (std::find(dst.begin(), dst.end(), sid) != dst.end()) continue;
                if (pool_count(full_deliv_pools.at(dst_s), sid) == 0 &&
                    pool_count(full_pick_pools.at(dst_e), sid) == 0) continue;
                std::vector<int> new_src = src;
                new_src.erase(new_src.begin() + static_cast<std::ptrdiff_t>(idx));
                std::size_t best_ins = 0;
                double best_delta = std::numeric_limits<double>::infinity();
                for (std::size_t pos = 0; pos <= dst.size(); ++pos) {
                    double d = insertion_delta(campus_map, dst_s, dst_e, dst, pos, sid, config);
                    if (d < best_delta) { best_delta = d; best_ins = pos; }
                }
                std::vector<int> new_dst = dst;
                new_dst.insert(new_dst.begin() + static_cast<std::ptrdiff_t>(best_ins), sid);
                auto res = (direction == 0) ? eval_pair(new_src, new_dst) : eval_pair(new_dst, new_src);
                if (res.has_value() && std::get<2>(*res) < best_cost - 1e-4) {
                    best_t0 = std::move(std::get<0>(*res));
                    best_t1 = std::move(std::get<1>(*res));
                    best_cost = std::get<2>(*res);
                    best_seq0 = extract_visit_seq(best_t0);
                    best_seq1 = extract_visit_seq(best_t1);
                    ++improvements; found = true; break;
                }
            }
            if (found) break;
        }
        if (found) continue;

        for (std::size_t i = 0; i < best_seq0.size(); ++i) {
            int a = best_seq0[i];
            for (std::size_t j = 0; j < best_seq1.size(); ++j) {
                int b = best_seq1[j];
                if (a == b || std::find(best_seq1.begin(), best_seq1.end(), a) != best_seq1.end() ||
                    std::find(best_seq0.begin(), best_seq0.end(), b) != best_seq0.end()) continue;
                bool a_ok = pool_count(full_deliv_pools.at(s1), a) > 0 || pool_count(full_pick_pools.at(e1), a) > 0;
                bool b_ok = pool_count(full_deliv_pools.at(s0), b) > 0 || pool_count(full_pick_pools.at(e0), b) > 0;
                if (!a_ok || !b_ok) continue;
                std::vector<int> c0 = best_seq0, c1 = best_seq1;
                c0[i] = b; c1[j] = a;
                auto res = eval_pair(c0, c1);
                if (res.has_value() && std::get<2>(*res) < best_cost - 1e-4) {
                    best_t0 = std::move(std::get<0>(*res));
                    best_t1 = std::move(std::get<1>(*res));
                    best_cost = std::get<2>(*res);
                    best_seq0 = extract_visit_seq(best_t0);
                    best_seq1 = extract_visit_seq(best_t1);
                    ++improvements; found = true; break;
                }
            }
            if (found) break;
        }
        if (!found) break;
    }

    // 跨车交换/转移产生改进后，对两条子路径补做一次单路径局部精磨，进一步消除交叉边
    if (improvements > 0) {
        auto [p_seq0, p_t0] = quick_2opt_polish(
            campus_map, config, v0, s0, e0, best_seq0, best_t0,
            full_deliv_pools.at(s0), full_pick_pools.at(e0),
            v0.available_time_sec, v0.battery, best_t0.trip_index, slot_label, wave_in_slot
        );
        auto polished = eval_pair(p_seq0, best_seq1);
        if (polished.has_value() && std::get<2>(*polished) < best_cost - 1e-4) {
            best_t0 = std::move(std::get<0>(*polished));
            best_t1 = std::move(std::get<1>(*polished));
            best_cost = std::get<2>(*polished);
            best_seq0 = extract_visit_seq(best_t0);
            best_seq1 = extract_visit_seq(best_t1);
        }
        // 同时用 t0 扣除后的余池对 t1 做 2-Opt 精磨
        std::set<int> claimed0;
        for (const auto& st : best_t0.stops) {
            claimed0.insert(st.delivered_ids.begin(), st.delivered_ids.end());
            claimed0.insert(st.picked_ids.begin(), st.picked_ids.end());
        }
        StationParcelPool d1_rem, p1_rem;
        for (const auto& kv : full_deliv_pools.at(s1)) {
            std::vector<Parcel> rem;
            for (const auto& p : kv.second) if (claimed0.count(p.parcel_id) == 0) rem.push_back(p);
            if (!rem.empty()) d1_rem[kv.first] = std::move(rem);
        }
        for (const auto& kv : full_pick_pools.at(e1)) {
            std::vector<Parcel> rem;
            for (const auto& p : kv.second) if (claimed0.count(p.parcel_id) == 0) rem.push_back(p);
            if (!rem.empty()) p1_rem[kv.first] = std::move(rem);
        }
        auto [p_seq1, p_t1] = quick_2opt_polish(
            campus_map, config, v1, s1, e1, best_seq1, best_t1,
            d1_rem, p1_rem, v1.available_time_sec, v1.battery, best_t1.trip_index, slot_label, wave_in_slot
        );
        if (trip_cost_scalar(best_t0, config) + trip_cost_scalar(p_t1, config) < best_cost - 1e-4) {
            best_t1 = std::move(p_t1);
            best_t1.algorithm = algorithm;
        }
    }
    return {std::move(best_t0), std::move(best_t1), improvements};
}

}  // namespace courier
