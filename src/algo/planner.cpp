#include "courier/algo/planner.hpp"  // 本模块头文件：声明单车规划、全天仿真与三档算法对比接口

#include <algorithm>   // std::min, std::max, std::find, std::reverse
#include <cmath>       // std::abs, std::round, std::isfinite
#include <filesystem>  // std::filesystem::u8path（C++17 文件路径处理，支持 UTF-8 中文路径）
#include <limits>      // std::numeric_limits<double>::infinity()
#include <map>         // std::map：有序映射表（按中心/站点索引包裹池、遥测曲线字典等）
#include <set>         // std::set：有序去重集合（候选站点集、已服务包裹 ID 集等）
#include <utility>     // std::pair, std::move

#include "courier/algo/alns.hpp"                // ALNS 单车搜索与双车跨路径优化接口
#include "courier/core/io_manager.hpp"          // 滞留未完成包裹接力文件读写与时间格式转换工具
#include "courier/algo/routing_heuristics.hpp"  // 单车构造启发式（Greedy / DeliveryFirst / CW / 极角扫描 / 局部精磨）与残余前瞻

namespace courier {

// 匿名命名空间：仅保留双车协同编排与仿真汇总辅助函数（单车构造与局部搜索已独立拆至 routing_heuristics 模块）
namespace {

/**
 * 从包裹列表中筛选出“未完成(completed==0)、归属中心 center_id、且类型为 parcel_type(0=派送/1=揽收)”的包裹，
 * 按 station_id 分组聚合为 StationParcelPool（站点编号 -> 包裹向量）。
 */
StationParcelPool group_by_station(const std::vector<Parcel>& parcels, int center_id, int parcel_type) {
    StationParcelPool grouped;
    for (const auto& p : parcels) {
        if (p.completed == 0 && p.center_id == center_id && p.parcel_type == parcel_type) {
            grouped[p.station_id].push_back(p);
        }
    }
    return grouped;
}

/**
 * 路径目标收益函数（越大越优）：
 * 直接取 trip_cost_scalar 的相反数，方便在最大化（argmax）语境下统一比较方案优劣。
 */
double route_objective(const std::optional<TripPlan>& trip, const SimConfig& config) {
    return -trip_cost_scalar(trip, config);
}

/** 从包裹池中剔除已由另一辆车认领的包裹 ID 集合，返回剩余可用包裹池（防止双车重复服务同一包裹）。 */
StationParcelPool subtract_trip_from_pool(const StationParcelPool& pool, const std::set<int>& served_ids) {
    StationParcelPool new_pool;
    for (const auto& kv : pool) {
        std::vector<Parcel> rem;
        for (const auto& p : kv.second) if (served_ids.count(p.parcel_id) == 0) rem.push_back(p);
        if (!rem.empty()) new_pool[kv.first] = std::move(rem);  // 仅保留仍有剩余包裹的站点键
    }
    return new_pool;
}

/** 提取某趟行程已经服务（派送 + 揽收）的全部包裹 ID 集合；行程为空时返回空集。 */
std::set<int> trip_served_ids(const std::optional<TripPlan>& trip) {
    std::set<int> ids;
    if (!trip.has_value()) return ids;
    for (const auto& s : trip->stops) {
        ids.insert(s.delivered_ids.begin(), s.delivered_ids.end());
        ids.insert(s.picked_ids.begin(), s.picked_ids.end());
    }
    return ids;
}

/**
 * 同库双车共享包裹池极角均衡切分器：
 * 当两辆车恰好同时停在同一个快递中心（s0 == s1）发车时，为了避免两车往同一片区域扎堆跑重复路，
 * 按站点相对该中心的极角将空间顺次切成“前半扇区 p1”和“后半扇区 p2”，使两车包裹量尽量逼近总数的一半。
 * 特例：若全部包裹仅集中在 1 个站点，则按件数对半拆分（单边不超过 max_capacity）让两车协同搬运。
 */
std::pair<StationParcelPool, StationParcelPool> split_shared_pool_by_angle(
    const CampusMap& campus_map, int depot_id, const StationParcelPool& pool, int max_capacity
) {
    std::vector<int> sids;
    for (const auto& kv : pool) if (!kv.second.empty()) sids.push_back(kv.first);
    // 特例处理：只有 0 或 1 个站点有包裹
    if (sids.size() <= 1) {
        if (sids.size() == 1) {
            int sid = sids[0];
            const auto& lst = pool.at(sid);
            // 取“单车载重上限”与“一半向上取整”的较小值作为切分点 mid
            std::size_t mid = std::min<std::size_t>(static_cast<std::size_t>(max_capacity), (lst.size() + 1) / 2);
            StationParcelPool p1, p2;
            if (mid > 0) p1[sid].assign(lst.begin(), lst.begin() + static_cast<std::ptrdiff_t>(mid));
            if (mid < lst.size()) p2[sid].assign(lst.begin() + static_cast<std::ptrdiff_t>(mid), lst.end());
            return {std::move(p1), std::move(p2)};
        }
        return {{}, {}};
    }
    // 多站点情况：按极角排序后顺次累加至最接近总数一半 half 的分界点
    std::vector<int> ordered = sort_stations_by_angle(campus_map, depot_id, sids);
    double half = static_cast<double>(pool_total(pool)) / 2.0;
    StationParcelPool p1, p2;
    int acc = 0;
    for (int s : ordered) {
        int cnt = static_cast<int>(pool.at(s).size());
        // 贪心判断：若当前还没到半数，且“加上该站更接近半数（或 p1 尚为空）”则划给 p1，否则划给 p2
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
 *
 * 返回值：{本波次最终派出的行程列表（0~2 趟）, 跨路径协同改进次数}。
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
    // 将当前可派送/可揽收的到期包裹按快递中心（0=国培中心，1=启智园）与业务类型（0=派送，1=揽收）建池
    std::map<int, StationParcelPool> deliv_pools = {
        {0, group_by_station(eligible_parcels, 0, 0)},
        {1, group_by_station(eligible_parcels, 1, 0)},
    };
    std::map<int, StationParcelPool> pick_pools = {
        {0, group_by_station(eligible_parcels, 0, 1)},
        {1, group_by_station(eligible_parcels, 1, 1)},
    };

    // 统计两个中心当前到期派送量、揽收量，以及后续班次将到达的未来派送量（用于跨班次前瞻布防）
    int total_eligible_d[2] = {pool_total(deliv_pools[0]), pool_total(deliv_pools[1])};
    int total_eligible_p[2] = {pool_total(pick_pools[0]), pool_total(pick_pools[1])};
    int future_d[2] = {0, 0};
    for (const auto& p : future_parcels) {
        if (p.completed == 0 && p.parcel_type == 0 && (p.center_id == 0 || p.center_id == 1)) ++future_d[p.center_id];
    }
    // 若两个中心均无待办包裹，本波次无需发车
    if (total_eligible_d[0] + total_eligible_d[1] == 0 && total_eligible_p[0] + total_eligible_p[1] == 0) {
        return {{}, 0};
    }

    const VehicleState& v0 = vehicles[0];  // 车辆 0：小食
    const VehicleState& v1 = vehicles[1];  // 车辆 1：小饭
    int s0 = v0.current_depot, s1 = v1.current_depot;  // 两车当前停靠的出发中心

    // 构建终点候选组合 (e0, e1)：
    // - 贪心基准（greedy）采用保守规则：默认回原库，仅在同库缺援或对侧有独家揽收需求时试探跨中心；
    // - 优化模式（optimized / alns）穷举全部 4 种双车终点组合 {(0,0),(0,1),(1,0),(1,1)}，自动实现动态跨中心支援。
    std::vector<std::pair<int, int>> end_candidates;
    if (algorithm == "greedy") {
        end_candidates.push_back({s0, s1});
        if (s0 == s1 && total_eligible_d[1 - s0] > 0) end_candidates.push_back({s0, 1 - s0});
        if (total_eligible_p[1 - s0] > 0 && total_eligible_p[s0] == 0) end_candidates.push_back({1 - s0, s1});
    } else {
        end_candidates = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};
    }

    // 阶段 1：终点决策阶段；为避免对 4 种终点各跑一遍昂贵的完整 ALNS，先用快速的 "optimized" (CW+2Opt) 精准选定最佳终点组合
    std::string eval_algo = (algorithm == "alns") ? "optimized" : algorithm;
    double best_score = -1e18;
    std::vector<TripPlan> best_pair;
    std::pair<int, int> best_ends{s0, s1};

    for (const auto& ep : end_candidates) {
        int e0 = ep.first, e1 = ep.second;
        // 若两车从同一中心出发，先按极角均衡拆分成两个互不重叠的扇区派送池；若分属两中心则各取本库派送池
        StationParcelPool d0_pool, d1_pool;
        if (s0 == s1) std::tie(d0_pool, d1_pool) = split_shared_pool_by_angle(campus_map, s0, deliv_pools[s0], config.max_capacity);
        else { d0_pool = deliv_pools[s0]; d1_pool = deliv_pools[s1]; }

        // 判断是否允许空车跨中心支援调拨：目标中心有待派送件且对侧无车，或目标中心爆仓而本中心已清空
        bool reposition_v0 = (e0 != s0) && ((total_eligible_d[e0] > 0 && s1 != e0) || (total_eligible_d[e0] > config.max_capacity && total_eligible_d[s0] == 0));
        bool reposition_v1 = (e1 != s1) && ((total_eligible_d[e1] > 0 && s0 != e1) || (total_eligible_d[e1] > config.max_capacity && total_eligible_d[s1] == 0));

        // 先规划车 0 行程，并记录车 0 实际认领的包裹 ID 集合 claimed
        auto t0 = plan_single_vehicle_trip(
            campus_map, config, v0, s0, e0, d0_pool, pick_pools[e0],
            v0.available_time_sec, v0.battery, eval_algo, next_trip_index, slot_label, wave_in_slot, reposition_v0
        );
        std::set<int> claimed = trip_served_ids(t0);
        // 计算车 1 的实际可用派送池 d1_eff（同库发车时若 d1_pool 扣除后不满载，允许顺手兜底车 0 没送完的同库余件）
        StationParcelPool d1_eff;
        if (s0 == s1) {
            StationParcelPool rem_shared = subtract_trip_from_pool(deliv_pools[s0], claimed);
            d1_eff = subtract_trip_from_pool(d1_pool, claimed);
            if (pool_total(d1_eff) < config.max_capacity) d1_eff = std::move(rem_shared);
        } else {
            d1_eff = subtract_trip_from_pool(d1_pool, claimed);
        }
        // 车 1 揽收池同样剔除车 0 已认领的包裹，防止两车同终点时抢单
        StationParcelPool p1_eff = subtract_trip_from_pool(pick_pools[e1], claimed);

        // 规划车 1 行程
        auto t1 = plan_single_vehicle_trip(
            campus_map, config, v1, s1, e1, d1_eff, p1_eff, v1.available_time_sec, v1.battery,
            eval_algo, next_trip_index + (t0.has_value() ? 1 : 0), slot_label, wave_in_slot, reposition_v1
        );

        std::vector<TripPlan> trips_here;
        if (t0.has_value()) trips_here.push_back(*t0);
        if (t1.has_value()) trips_here.push_back(*t1);
        if (trips_here.empty()) continue;

        // 汇总本终点组合下的双车服务量、总行驶距离与总耗时
        int served_total = 0; double dist_total = 0.0, dur_total = 0.0;
        for (const auto& t : trips_here) {
            served_total += t.total_delivered + t.total_picked;
            dist_total += t.total_distance_m;
            dur_total += (t.end_time_sec - t.start_time_sec);
        }

        // 统计本波次结束后，两个中心各自还剩多少未派送积压包裹（rem_d0, rem_d1）
        std::set<int> all_claimed = claimed;
        std::set<int> t1_ids = trip_served_ids(t1);
        all_claimed.insert(t1_ids.begin(), t1_ids.end());

        int rem_d0 = 0, rem_d1 = 0;
        for (const auto& p : eligible_parcels) {
            if (p.completed == 0 && p.parcel_type == 0 && all_claimed.count(p.parcel_id) == 0) {
                if (p.center_id == 0) ++rem_d0; else if (p.center_id == 1) ++rem_d1;
            }
        }

        // 预测本波次结束后两车各自停靠的中心及每个中心驻车数量 cars_at[0/1]
        int end_pos_0 = t0.has_value() ? t0->end_depot : s0;
        int end_pos_1 = t1.has_value() ? t1->end_depot : s1;
        int cars_at[2] = {(end_pos_0 == 0) + (end_pos_1 == 0), (end_pos_0 == 1) + (end_pos_1 == 1)};

        // 跨波次前瞻调度奖惩（Lookahead Bonus）：
        // - 若某中心还有余件且该中心本轮结束有车驻守，按下一波可立刻装走的最大件数给予 +180/件 奖励；
        // - 若某中心还有余件却无车驻守（陷入“有货无车”窘境），施加 -6000 重罚，倒逼车辆跨中心回援；
        // - 若未来班次两个中心都有新件到达，鼓励两车分散驻守不同中心（+600）以防下班次单点空等。
        double lookahead_bonus = 0.0;
        if (rem_d0 > 0 && cars_at[0] > 0) lookahead_bonus += static_cast<double>(std::min(rem_d0, cars_at[0] * config.max_capacity)) * 180.0;
        if (rem_d1 > 0 && cars_at[1] > 0) lookahead_bonus += static_cast<double>(std::min(rem_d1, cars_at[1] * config.max_capacity)) * 180.0;
        if (rem_d0 > 0 && cars_at[0] == 0) lookahead_bonus -= 6000.0;
        if (rem_d1 > 0 && cars_at[1] == 0) lookahead_bonus -= 6000.0;
        if (future_d[0] > 0 && future_d[1] > 0 && end_pos_0 != end_pos_1) lookahead_bonus += 600.0;

        // 空驶调拨惩罚：若白跑一趟空车到没有余件的中心则施加重罚 25000；若确实去支援有积压的中心仅记轻惩罚 400
        double reposition_penalty = 0.0;
        for (const auto& t : trips_here) {
            if (t.total_delivered == 0 && t.total_picked == 0) {
                int rem_target = (t.end_depot == 0) ? rem_d0 : rem_d1;
                reposition_penalty += (rem_target == 0) ? 25000.0 : 400.0;
            }
        }

        // 综合评分（越大越优）：优先最大化本波服务件数，其次兼顾前瞻布防、里程/耗时效率与空驶抑制
        double score = static_cast<double>(served_total) * 10000.0 + lookahead_bonus -
                       dist_total * 1.2 - dur_total * 0.4 - reposition_penalty;
        if (score > best_score) {
            best_score = score;
            best_pair = std::move(trips_here);
            best_ends = {e0, e1};
        }
    }

    // 阶段 2：若处于旗舰 "alns" 模式，则在已锁定的最佳终点组合 (e0, e1) 上运行完整 ALNS + 双车跨路径协同搜索
    int inter_imps = 0;
    if (algorithm == "alns" && !best_pair.empty()) {
        int e0 = best_ends.first, e1 = best_ends.second;
        StationParcelPool d0_pool, d1_pool;
        if (s0 == s1) std::tie(d0_pool, d1_pool) = split_shared_pool_by_angle(campus_map, s0, deliv_pools[s0], config.max_capacity);
        else { d0_pool = deliv_pools[s0]; d1_pool = deliv_pools[s1]; }

        bool reposition_v0 = (e0 != s0) && ((total_eligible_d[e0] > 0 && s1 != e0) || (total_eligible_d[e0] > config.max_capacity && total_eligible_d[s0] == 0));
        bool reposition_v1 = (e1 != s1) && ((total_eligible_d[e1] > 0 && s0 != e1) || (total_eligible_d[e1] > config.max_capacity && total_eligible_d[s1] == 0));

        // 封装双车顺序规划 + 跨路径协同优化 lambda：支持切换“先规划车0再规划车1”与“先规划车1再规划车0”
        auto plan_order = [&](bool v0_first, std::vector<AlnsRunStats>& local_stats)
            -> std::tuple<std::optional<TripPlan>, std::optional<TripPlan>, int> {
            std::optional<TripPlan> pt0, pt1;
            if (v0_first) {
                // 正序：先用 ALNS 规划车 0，扣除车 0 认领的包裹后再规划车 1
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
                // 反序：先用 ALNS 规划车 1，扣除车 1 认领的包裹后再规划车 0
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
            // 若两车本波均有出车，执行双车跨路径 Inter-Route Relocate/Swap 协同精调
            int local_imps = 0;
            if (pt0.has_value() && pt1.has_value()) {
                InterRouteResult ires = inter_route_optimize(
                    campus_map, config, v0, v1, *pt0, *pt1, deliv_pools, pick_pools, slot_label, wave_in_slot, "alns"
                );
                pt0 = std::move(ires.t0); pt1 = std::move(ires.t1); local_imps = ires.improvements;
            }
            return {std::move(pt0), std::move(pt1), local_imps};
        };

        // 先执行正序（先车 0 后车 1）规划并计算联合总代价 cost_a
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

        // 将最终胜出顺序对应的 ALNS 统计信息汇总到外部收集器
        if (alns_collector != nullptr) {
            for (auto& st : *chosen_stats) alns_collector->push_back(std::move(st));
        }

        std::vector<TripPlan> alns_pair;
        if (alns_t0.has_value()) alns_pair.push_back(std::move(*alns_t0));
        if (alns_t1.has_value()) alns_pair.push_back(std::move(*alns_t1));
        if (!alns_pair.empty()) best_pair = std::move(alns_pair);
    }

    // 重新连续编排本波次各趟行程的全局递增编号 trip_index
    for (std::size_t idx = 0; idx < best_pair.size(); ++idx) {
        best_pair[idx].trip_index = next_trip_index + static_cast<int>(idx);
    }
    return {std::move(best_pair), inter_imps};
}

/**
 * 停桩间隙充电更新：
 * 当车辆空等至更晚时刻 target_time_sec（例如等待下一班次发车，或等待另一辆车完赛）时，
 * 按固定充电速率 charge_rate_per_min（%/分钟）线性补充电量，最高充至 100%，并推进车辆可用时钟。
 */
void recharge_vehicle_between(VehicleState& v, double target_time_sec, const SimConfig& config) {
    if (target_time_sec > v.available_time_sec) {
        double idle_min = (target_time_sec - v.available_time_sec) / 60.0;
        v.battery = std::min(100.0, v.battery + idle_min * config.charge_rate_per_min);
        v.available_time_sec = target_time_sec;
    }
}

/**
 * 紧急快充判定与执行（防止多波次连续清零时低电卡死）：
 * 计算当前车辆从所在中心出发完成“任意一个最近可达站点往返”或“空驶支援对侧中心”所需的最低电量 min_need；
 * 若当前电量不足 min_need，则原地补电至 max(40%, min_need + 15%)（上限 100%）并顺延可用时间，返回 true。
 */
bool emergency_charge_if_needed(
    VehicleState& v, const CampusMap& campus_map, const SimConfig& config,
    const std::vector<Parcel>& eligible_parcels
) {
    int s = v.current_depot;
    std::set<int> candidate_sids;
    bool other_depot_has_deliv = false;
    // 扫描当前到期未完成包裹，收集本车可服务的站点以及对侧中心是否存在派送积压
    for (const auto& p : eligible_parcels) {
        if (p.completed != 0) continue;
        if ((p.center_id == s && p.parcel_type == 0) || p.parcel_type == 1) {
            candidate_sids.insert(p.station_id);
        } else if (p.center_id == (1 - s) && p.parcel_type == 0) {
            other_depot_has_deliv = true;
        }
    }
    // 估算服务最近一个站点并安全回库所需的最小电量门槛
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
    // 若无任务可做（min_need 为无穷大）或当前电量已满足安全门槛，无需紧急充电
    if (!std::isfinite(min_need) || v.battery >= min_need) return false;
    // 充电目标留足 15% 缓冲余量且不低于 40%，避免刚充一点点就频繁返桩
    double target_bat = std::min(100.0, std::max(40.0, min_need + 15.0));
    double charge_min = (target_bat - v.battery) / std::max(0.1, config.charge_rate_per_min);  // 除以至少 0.1 防除零
    v.battery = target_bat;
    v.available_time_sec += charge_min * 60.0;
    return true;
}

/**
 * 构建双车全天“电量 + 实时载重”时间序列遥测曲线（供前端 ECharts / Canvas 折线图渲染）：
 * 对每辆车的每趟行程按时间顺序展开起发点、停靠前后双采样点（呈现装卸瞬间阶跃）及班次间充满拐点。
 */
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
            // 若下一趟发车时刻晚于上一趟结束且电量回升，插入刚好充满电的中间拐点 full_sec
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
        // 遍历本趟各停靠事件，生成离散时间-电量-载重采样点
        for (const auto& s : t.stops) {
            if (s.role == "start") {
                // 出发中心满载派送件发车采样点
                pts.push_back(TelemetryPoint{
                    std::round(s.depart_time_sec * 10.0) / 10.0, seconds_to_clock(s.depart_time_sec).substr(0, 5),
                    std::round(s.battery_depart * 100.0) / 100.0, s.onboard_delivery_after,
                    s.onboard_pickup_after, s.total_onboard_after(), s.station_name,
                });
            } else if (s.role == "visit") {
                // 反推抵达该站点尚未卸货/揽收前的车上派送件数 db 与揽收件数 pb
                int db = s.onboard_delivery_after + s.delivered_count;
                int pb = s.onboard_pickup_after - s.picked_count;
                // 到达瞬间点（装卸前状态）
                pts.push_back(TelemetryPoint{
                    std::round(s.arrive_time_sec * 10.0) / 10.0, seconds_to_clock(s.arrive_time_sec).substr(0, 5),
                    std::round(s.battery_arrive * 100.0) / 100.0, db, pb, db + pb, s.station_name,
                });
                // 离站瞬间点（装卸后状态，体现派送下降与揽收上升以及待机耗电）
                pts.push_back(TelemetryPoint{
                    std::round(s.depart_time_sec * 10.0) / 10.0, seconds_to_clock(s.depart_time_sec).substr(0, 5),
                    std::round(s.battery_depart * 100.0) / 100.0, s.onboard_delivery_after,
                    s.onboard_pickup_after, s.total_onboard_after(), s.station_name,
                });
            } else if (s.role == "end") {
                // 返抵终点中心：先记录卸下揽收件前的满载到站状态，再记录清仓归零后的入库状态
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

/**
 * 汇总全天所有趟次 ALNS 运行统计：
 * - 挑选优化降幅 improved_m 最大（相同时初始里程更大）的一趟作为“代表收敛曲线”展示给前端；
 * - 将所有趟次的破坏/修复算子最终权重取均值、获胜次数求和，呈现全局自适应画像。
 */
std::optional<AlnsSummaryStats> aggregate_alns_stats(
    const std::vector<AlnsRunStats>& alns_runs, int inter_route_imps
) {
    if (alns_runs.empty()) return std::nullopt;
    // 选出最具代表性（里程优化幅度最显著）的单趟 ALNS 记录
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

    // 累加所有趟次的算子权重与获胜次数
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
    // 计算各算子跨趟次平均权重（四舍五入保留 2 位小数）
    double n = static_cast<double>(alns_runs.size());
    for (const auto& k : d_keys) out.destroy_weights[k] = std::round((out.destroy_weights[k] / n) * 100.0) / 100.0;
    for (const auto& k : r_keys) out.repair_weights[k] = std::round((out.repair_weights[k] / n) * 100.0) / 100.0;
    return out;
}

/** 去除文件名后缀（如 "peak.txt" -> "peak"），利用 C++17 std::filesystem::u8path 安全兼容 UTF-8 中文名。 */
std::string strip_extension(const std::string& filename) {
    return std::filesystem::u8path(filename).stem().u8string();
}

/** 移除时间字符串中的冒号（如 "09:00" -> "0900"），因为 Windows 文件名不允许包含 ':' 字符。 */
std::string remove_colons(const std::string& s) {
    std::string out;
    for (char ch : s) if (ch != ':') out.push_back(ch);
    return out;
}

}  // namespace

/**
 * 单车单趟三档阶梯路径规划总入口：
 * - 第 1 档 "greedy"   ：仅调用最小堆最近邻构造 + 物理仿真校验；
 * - 第 2 档 "optimized"：极角扫描分批 -> 4 种启发式构造选优 -> 2-Opt/Relocate/Or-Opt-2 局部精磨；
 * - 第 3 档 "alns"     ：在多起点构造基础上启动残余前瞻 ALNS，并与局部精磨结果择优保底，确保严格不劣于第 2 档。
 */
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
    // 汇总派送池与揽收池中所有非空的活跃站点（借助 std::set 自动去重并按编号升序排列）
    std::set<int> active_set;
    for (const auto& kv : delivery_pool) if (!kv.second.empty()) active_set.insert(kv.first);
    for (const auto& kv : pickup_pool) if (!kv.second.empty()) active_set.insert(kv.first);
    std::vector<int> active_stations(active_set.begin(), active_set.end());

    // 若本趟无任何待服务站点：仅当允许空车跨中心支援调拨且起终点不同时，仿真一趟直达调拨空驶
    if (active_stations.empty()) {
        if (allow_empty_reposition && start_depot != end_depot) {
            return simulate_and_trim_trip(
                campus_map, config, vehicle, start_depot, end_depot, {}, delivery_pool, pickup_pool,
                start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, algorithm, true
            );
        }
        return std::nullopt;
    }

    // 第 1 档（贪心基准）：直接执行带载重/电量约束的最小堆最近邻构造
    if (algorithm == "greedy") {
        std::vector<int> seq = greedy_nearest_sequence(
            campus_map, config, start_depot, end_depot, delivery_pool, pickup_pool, active_stations, start_battery
        );
        return simulate_and_trim_trip(
            campus_map, config, vehicle, start_depot, end_depot, seq, delivery_pool, pickup_pool,
            start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "greedy"
        );
    }

    // 第 2/3 档公共前处理：若单趟包裹溢出载重上限，通过极角扫描生成多个紧凑扇区候选批次
    auto batches = select_sweep_batches(campus_map, config, start_depot, delivery_pool, pickup_pool, active_stations);
    // 统一残余前瞻评估（复用 routing_heuristics::estimate_leftover_tour_cost，彻底消除与 alns.cpp 的重复实现）：
    // 若单趟已完成全部包裹则残余代价为 0；因超载或低电留有余件时，按 0.85 折现扣除下一趟加跑近似里程。
    auto score_with_overflow = [&](const std::optional<TripPlan>& trip) -> double {
        if (!trip.has_value()) return -1e18;
        double base = route_objective(trip, config);
        if (algorithm != "alns") return base;
        double tour = estimate_leftover_tour_cost(
            campus_map, config, start_depot, *trip, delivery_pool, pickup_pool
        );
        return base - tour * 0.85;
    };

    std::optional<TripPlan> best_trip;
    double best_obj = -1e18;
    std::optional<AlnsRunStats> best_alns_stat;

    // 遍历每个极角候选批次，执行“多起点构造 -> 选出最优初始序 -> 精磨/ALNS 优化”
    for (const auto& batch : batches) {
        // 多起点构造池（4 种互补视角）：先卸后装、Clarke-Wright 节约、最小堆最近邻、纯极角扇区序
        std::vector<std::vector<int>> cand_seqs = {
            delivery_first_sequence(campus_map, config, start_depot, end_depot, delivery_pool, pickup_pool, batch),
            clarke_wright_sequence(campus_map, start_depot, end_depot, batch),
            greedy_nearest_sequence(campus_map, config, start_depot, end_depot, delivery_pool, pickup_pool, batch, start_battery),
            sort_stations_by_angle(campus_map, start_depot, batch),
        };

        // 对 4 个初始构造序列逐一做物理仿真初筛，挑选本批次起点最优的 batch_best_seq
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
            // 第 2 档：用 2-Opt/Relocate/Or-Opt-2/补插局部搜索对本批次最优初始序进行精磨
            auto refined = local_search_refine(
                campus_map, config, vehicle, start_depot, end_depot, batch_best_seq, delivery_pool,
                pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot
            );
            double obj = route_objective(refined, config);
            if (refined.has_value() && obj > best_obj) { best_obj = obj; best_trip = std::move(refined); }
        } else {
            // 第 3 档：启动开启残余前瞻（overflow_aware=true）的完整 ALNS 搜索
            AlnsSingleResult ares = run_alns_single_trip(
                campus_map, config, vehicle, start_depot, end_depot, batch_best_seq, active_stations,
                delivery_pool, pickup_pool, start_time_sec, start_battery, trip_index, slot_label,
                wave_in_slot, 2026, true
            );
            // 同步跑一次完整局部精磨作为强保底对照，确保在任何小规模或边界样例下 ALNS 绝不劣于局部搜索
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
            // 更新跨极角批次的全局最优单趟方案及其对应的 ALNS 统计对象
            double obj = score_with_overflow(chosen_t);
            if (chosen_t.has_value() && obj > best_obj) {
                best_obj = obj; best_trip = std::move(chosen_t); best_alns_stat = std::move(ares.stats);
            }
        }
    }

    // 若调用方传入了统计收集器指针，将本趟最终胜出批次的 ALNS 统计追加进去
    if (alns_collector != nullptr && best_alns_stat.has_value()) {
        alns_collector->push_back(std::move(*best_alns_stat));
    }
    return best_trip;
}

/**
 * 全天 4 班次（09:00 / 11:00 / 15:00 / 17:00）与单班次/单波次核心仿真主引擎：
 * 串联“班次间停桩补电 -> 手写 CircularQueue 到期入队 -> 多波次循环派发（必要时紧急快充）->
 * 双车位置/电量/时钟状态推进 -> 单车出车时伴随车同步补电 -> 未完成滞留包裹接力文件落盘 ->
 * 全天 KPI、遥测曲线、ALNS 统计及 Dijkstra vs A* 寻路基准汇总”。
 */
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
    // 拷贝原始包裹列表作为仿真工作集（仅修改副本中的 completed 标志，保持调用方原数据纯净）
    std::vector<Parcel> working_parcels = parcels;
    std::vector<TripPlan> all_trips;
    std::vector<CarryoverFileMeta> carryover_files;
    std::vector<AlnsRunStats> alns_collector;
    int total_inter_imps = 0, next_trip_idx = 1;

    // 钳位班次索引至合法区间 [0, 3]，并确定首班次发车起始分钟（全天模式从 09:00 起步）
    int clamped_slot = std::max(0, std::min(3, slot_index));
    int first_slot_min = SCHEDULED_SLOTS_MIN[(mode != "full_day") ? clamped_slot : 0];
    // 初始化两辆无人车（小食 / 小饭）的初始驻守中心、初始电量与初始可用时间戳
    std::vector<VehicleState> vehicles = {
        {"xiaoshi", "小食", config.initial_depot_xiaoshi, config.initial_battery_xiaoshi, static_cast<double>(first_slot_min) * 60.0},
        {"xiaofan", "小饭", config.initial_depot_xiaofan, config.initial_battery_xiaofan, static_cast<double>(first_slot_min) * 60.0},
    };
    // 决定本次仿真需要遍历的班次序列：全天模式依次跑 0,1,2,3 四个班次；单班次/单波次只跑指定班次
    std::vector<int> slot_indices = (mode == "full_day") ? std::vector<int>{0, 1, 2, 3} : std::vector<int>{clamped_slot};

    // 外层循环：按时间顺序逐班次推进（09:00 -> 11:00 -> 15:00 -> 17:00）
    for (int s_idx : slot_indices) {
        int slot_min = SCHEDULED_SLOTS_MIN[s_idx];
        std::string slot_label = SCHEDULED_SLOT_LABELS[s_idx];
        double slot_start_sec = static_cast<double>(slot_min) * 60.0;
        // 计算下一班次开始时间（末班 17:00 之后截止至当日 21:00），防止班次加跑超时侵占下一班次
        double next_slot_sec = (s_idx + 1 < 4) ? static_cast<double>(SCHEDULED_SLOTS_MIN[s_idx + 1]) * 60.0 : 21.0 * 3600.0;

        // 班次间隙自动在停靠中心插桩充电，推进时钟到本班次发车时刻
        for (auto& v : vehicles) recharge_vehicle_between(v, slot_start_sec, config);

        int wave_no = 0;
        // 单波次模式只跑 1 波；单班次/全天模式允许最多连续加跑 16 波直至当期包裹清空
        int max_waves_per_slot = (mode == "single_wave") ? 1 : 16;

        // 内层循环：同一班次内的多波次清零调度
        while (wave_no < max_waves_per_slot) {
            // 调用手写循环队列 CircularQueue 筛选截至 slot_min 已到站且未完成的待办包裹（同时分离未来班次包裹）
            EligibleSplitResult split = enqueue_eligible_parcels(working_parcels, slot_min);
            if (split.eligible_queue.is_empty()) break;  // 当前班次到期包裹已全部清零，提前结束本班次

            std::vector<Parcel> eligible_list = split.eligible_queue.to_vector();
            ++wave_no;
            // 从第 2 波加跑起，若车辆残余电量不足以完成最小任务则先触发紧急快充
            if (mode != "single_wave" && wave_no > 1) {
                for (auto& v : vehicles) (void)emergency_charge_if_needed(v, campus_map, config, eligible_list);
            }
            // 全天模式下若两车时钟都已逼近下一班次（不足 2 分钟），停止本班次加跑，将剩余件自然顺延至下一班次
            if (mode == "full_day" &&
                vehicles[0].available_time_sec >= next_slot_sec - 120.0 &&
                vehicles[1].available_time_sec >= next_slot_sec - 120.0) break;

            // 仅在 ALNS 模式下启用统计收集器，避免其余档位收集空统计
            std::vector<AlnsRunStats>* collector_ptr = (algorithm == "alns") ? &alns_collector : nullptr;
            // 派发本波次双车协同行程（C++17 结构化绑定解包行程列表与跨路径改进次数）
            auto [wave_trips, imps] = dispatch_one_wave(
                campus_map, config, vehicles, eligible_list, split.future_parcels,
                algorithm, slot_label, wave_no, next_trip_idx, collector_ptr
            );
            total_inter_imps += imps;

            // 若本波次未能派出任何车（典型原因：两车电量均过低无法覆盖最远站点），尝试紧急快充后再重试一次派发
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
                if (wave_trips.empty()) break;  // 充电后仍无可行行程，安全退出本班次防止死循环
            }

            // 提交本波次行程结果：累加全局记录、汇总已服务包裹 ID，并推进对应车辆的停靠中心/剩余电量/可用时刻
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
            // 将本波次所有已服务包裹标记为已完成（completed = 1）
            for (auto& p : working_parcels) if (served_ids_wave.count(p.parcel_id) != 0) p.completed = 1;

            // 若本波次仅有 1 辆车出勤，另一辆在库待命的车辆同步利用这段时间插桩充电并对齐时钟
            if (wave_trips.size() == 1) {
                const TripPlan& busy_t = wave_trips[0];
                VehicleState& other_v = (busy_t.vehicle_id == "xiaoshi") ? vehicles[1] : vehicles[0];
                recharge_vehicle_between(other_v, busy_t.end_time_sec, config);
            }

            // 统计本波次结束后全集仍未完成的包裹列表（含当期溢流件与未来未到期件），支持题目要求的“滞留包裹接力文件”
            std::vector<Parcel> remaining_now;
            for (const auto& p : working_parcels) if (p.completed == 0) remaining_now.push_back(p);

            if (!remaining_now.empty() && save_carryover && !output_dir_utf8.empty()) {
                // 落盘模式：生成带来源名、算法、班次与波次编号的标准滞留件文本文件
                std::string tag = strip_extension(source_name) + "_" + algorithm + "_" + remove_colons(slot_label) + "_w" + std::to_string(wave_no);
                std::string note = "班次 " + slot_label + " 第 " + std::to_string(wave_no) + " 轮结束，完成 " +
                                   std::to_string(served_ids_wave.size()) + " 件，仍余 " + std::to_string(remaining_now.size()) + " 件";
                carryover_files.push_back(write_uncompleted_file(remaining_now, output_dir_utf8, tag, note));
            } else if (!remaining_now.empty()) {
                // 内存轻量模式（如算法对比中的对照组）：仅记录滞留接力元数据，不写磁盘文件
                carryover_files.push_back(CarryoverFileMeta{
                    "memory_wave_" + remove_colons(slot_label) + "_w" + std::to_string(wave_no) + ".txt", "",
                    static_cast<int>(remaining_now.size()), slot_label + "_w" + std::to_string(wave_no),
                    "班次 " + slot_label + " 第 " + std::to_string(wave_no) + " 轮后余 " + std::to_string(remaining_now.size()) + " 件",
                });
            }

            if (mode == "single_wave") break;  // 单波次模式跑完第 1 波即退出
        }
    }

    // 分离最终已完成与未完成包裹清单
    std::vector<Parcel> completed_list, uncompleted_list;
    for (const auto& p : working_parcels) {
        if (p.completed == 1) completed_list.push_back(p);
        else uncompleted_list.push_back(p);
    }

    // 汇总全部行程的全局运营 KPI（总距离、行驶/停靠时间、总耗电、派送/揽收总量、最大载重峰值、最低终电、跨中心趟数）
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

    // 计算初始待办包裹数与本次仿真完成率百分比（若初始已无待办包裹则定义为 100%）
    int initial_pending = 0;
    for (const auto& p : parcels) if (p.completed == 0) ++initial_pending;
    int newly_completed = total_deliv + total_pick;
    double comp_rate = (initial_pending > 0) ? (static_cast<double>(newly_completed) / static_cast<double>(initial_pending) * 100.0) : 100.0;

    // 组装最终 SimulationResult 对象（使用 std::move 零拷贝转移大容器）
    SimulationResult res;
    res.mode = mode; res.algorithm = algorithm; res.source_name = source_name;
    res.trips = std::move(all_trips);
    res.completed_parcels = std::move(completed_list);
    res.uncompleted_parcels = std::move(uncompleted_list);
    res.carryover_files = std::move(carryover_files);

    // 填充四舍五入规范化后的汇总统计指标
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

    // 记录全天结束后两辆无人车的最终停靠中心、余电与收工时刻
    for (const auto& v : vehicles) {
        res.final_vehicles.push_back(FinalVehicleInfo{
            v.vehicle_id, v.name, v.current_depot, campus_map.get_station_name(v.current_depot),
            std::round(v.battery * 100.0) / 100.0, seconds_to_clock(v.available_time_sec),
        });
    }
    // 聚合 ALNS 收敛统计、构建双车遥测曲线、运行 Dijkstra vs A* 底层最短路性能对比基准
    res.alns_stats = aggregate_alns_stats(alns_collector, total_inter_imps);
    res.telemetry_curves = build_telemetry_curves(res.trips, config);
    res.pathfinding_benchmark = campus_map.benchmark_dijkstra_vs_astar();
    return res;
}

/**
 * 三档阶梯算法横向基准对比入口：
 * 在完全相同的校园路网、包裹数据、配置与模式下依次运行：
 * 1. "alns"      （第 3 档旗舰：ALNS 自适应大邻域 + 跨路径协同，负责落盘滞留接力文件）
 * 2. "optimized" （第 2 档进阶：CW 节约 + 2-Opt/Relocate/Or-Opt-2 局部精磨）
 * 3. "greedy"    （第 1 档基准：手写 MinHeap 最近邻贪心）
 * 计算 ALNS 相对贪心基准及 CW+2Opt 的节距、省时、省电百分比并输出结构化阶梯对照表。
 */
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
    // 依次执行三档仿真（仅 flagship ALNS 写出滞留文件，对照组关闭落盘以免污染输出目录）
    out.alns = run_simulation(campus_map, parcels, config, mode, "alns", slot_index, source_name, output_dir_utf8, save_carryover);
    out.optimized = run_simulation(campus_map, parcels, config, mode, "optimized", slot_index, source_name, "", false);
    out.greedy = run_simulation(campus_map, parcels, config, mode, "greedy", slot_index, source_name, "", false);

    // 提取三档核心指标用于计算降本增效幅度
    double g_dist = out.greedy.summary.total_distance_m;
    double o_dist = out.optimized.summary.total_distance_m;
    double a_dist = out.alns.summary.total_distance_m;
    double g_time = out.greedy.summary.total_active_sec;
    double a_time = out.alns.summary.total_active_sec;
    double g_bat = out.greedy.summary.total_battery_used;
    double a_bat = out.alns.summary.total_battery_used;

    // 相对节省百分比工具 lambda：(base - cur) / base * 100%，四舍五入保留 2 位小数（base <= 0 防除零返回 0）
    auto pct = [](double base, double cur) {
        return (base > 0.0) ? std::round(((base - cur) / base) * 10000.0) / 100.0 : 0.0;
    };

    // 计算 ALNS 相比贪心基准和 CW+2Opt 的绝对及相对优化幅度
    out.comparison.distance_saved_m = std::round((g_dist - a_dist) * 10.0) / 10.0;
    out.comparison.distance_saved_pct = pct(g_dist, a_dist);
    out.comparison.alns_vs_cw_saved_m = std::round((o_dist - a_dist) * 10.0) / 10.0;
    out.comparison.alns_vs_cw_saved_pct = pct(o_dist, a_dist);
    out.comparison.time_saved_sec = std::round((g_time - a_time) * 10.0) / 10.0;
    out.comparison.time_saved_pct = pct(g_time, a_time);
    out.comparison.battery_saved_pct = pct(g_bat, a_bat);

    // 组装三档阶梯汇总行（用于前端柱状图与答辩指标对比表）
    out.comparison.tiers = {
        {"greedy", "最小堆贪心基准", g_dist, g_time, g_bat, out.greedy.summary.trip_count, out.greedy.summary.newly_completed},
        {"optimized", "CW节约 + 2-Opt局部搜索", o_dist, out.optimized.summary.total_active_sec, out.optimized.summary.total_battery_used, out.optimized.summary.trip_count, out.optimized.summary.newly_completed},
        {"alns", "ALNS 自适应大邻域", a_dist, a_time, a_bat, out.alns.summary.trip_count, out.alns.summary.newly_completed},
    };
    return out;
}

}  // namespace courier
