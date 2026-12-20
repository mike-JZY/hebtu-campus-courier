#pragma once                     // 防止头文件在同一编译单元中被重复包含

/**
 * @file routing_heuristics.hpp
 * @brief 单车路径构造启发式、极角扫描分批、变邻域局部搜索与共享路径度量模块。
 *
 * 模块边界（高内聚、低耦合设计）：
 * - 集中封装所有单车路径构造与经典启发式（第 1 档贪心基准 + 第 2 档 CW/极角扫描/局部搜索），
 *   以及被 alns.cpp 与 planner.cpp 共同依赖的包裹池查询、站点序列提取与残余前瞻估算，
 *   彻底消除跨文件重复代码，让 planner.cpp 专注于双车协同与全天多班次调度编排。
 */

#include <optional>              // std::optional：表示局部搜索可能返回空行程
#include <string>                // std::string：班次标签
#include <vector>                // std::vector：站点访问序列与极角分批集合

#include "courier/core/campus_map.hpp" // 双层路网与全源最短路查询
#include "courier/core/models.hpp"     // 核心领域实体（SimConfig / VehicleState / TripPlan）
#include "courier/algo/validator.hpp"  // 站点包裹池类型 StationParcelPool 与物理校验器

namespace courier {

// ==================== 共享包裹池与路径评估工具（消除 alns/planner 重复定义） ====================

/// 安全查询包裹池中站点 sid 的待处理件数（若站点不存在返回 0，避免触发 map 默认插入）
int pool_count(const StationParcelPool& pool, int sid);

/// 统计整个站点包裹池中的包裹总件数
int pool_total(const StationParcelPool& pool);

/// 从完整行程 TripPlan 中提取所有实际途经停靠站点编号序列（跳过起点 start 与终点 end 中心）
std::vector<int> extract_visit_seq(const TripPlan& trip);

/// 根据目标策略获取节点 u 到 v 的单边代价（"time" 模式使用拥堵加权等效代价，其余模式用物理距离）
double routing_edge_cost(const CampusMap& campus_map, int u, int v, const SimConfig& config);

/**
 * @brief 计算已确定存在的单趟行程标量代价（越小越优）。
 * 采用分层词典序加权：每多服务 1 件包裹直接减 100000（最高优先级），同等服务量下按 objective_mode 加权距离/耗时/耗电。
 */
double trip_cost_scalar(const TripPlan& trip, const SimConfig& config);

/**
 * @brief 计算可空行程方案的标量代价（重载版本）；若为 std::nullopt（不可行/无行程），返回极大惩罚值 1e12。
 */
double trip_cost_scalar(const std::optional<TripPlan>& trip, const SimConfig& config);

/**
 * @brief 快速估算单趟结束后“未服务剩余站点”的下一趟加跑闭合巡游下界（最近邻近似）。
 * 若本趟已清空全部包裹则返回 0.0；若因超载（>100件）或低电量提前返航留有残余站点，
 * 则返回从 depot_id 出发巡游残余站点再返回 depot_id 的近似代价，用于引导首趟优先消化远端簇。
 */
double estimate_leftover_tour_cost(
    const CampusMap& campus_map,
    const SimConfig& config,
    int depot_id,
    const TripPlan& trip,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool
);

// ==================== 单车路径构造启发式与变邻域局部搜索 ====================

/// 第 1 档基准：基于手写 MinHeap 的带动态载重与返航电量约束最近邻贪心构造
std::vector<int> greedy_nearest_sequence(
    const CampusMap& campus_map,
    const SimConfig& config,
    int start_depot,
    int end_depot,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    const std::vector<int>& candidate_stations,
    double start_battery
);

/// 先卸后装倾向构造：优先服务净派送大站腾空车厢，再顺路向返航中心方向完成揽收
std::vector<int> delivery_first_sequence(
    const CampusMap& campus_map,
    const SimConfig& config,
    int start_depot,
    int end_depot,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    const std::vector<int>& candidate_stations
);

/// Clarke-Wright 节约值构造（手写 MinHeap 驱动）：按 S(i,j)=d(i,end)+d(start,j)-d(i,j) 降序合并链段
std::vector<int> clarke_wright_sequence(
    const CampusMap& campus_map,
    int start_depot,
    int end_depot,
    const std::vector<int>& candidate_stations
);

/// 按相对于中心 depot_id 的平面极角稳定排序站点（调用手写稳定归并排序 merge_sort）
std::vector<int> sort_stations_by_angle(
    const CampusMap& campus_map,
    int depot_id,
    const std::vector<int>& stations
);

/// 极角扫描分批器：超载时按多起始极角切分紧凑扇区，未超载时直接返回全量活跃站点
std::vector<std::vector<int>> select_sweep_batches(
    const CampusMap& campus_map,
    const SimConfig& config,
    int start_depot,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    const std::vector<int>& active_stations
);

/// 变邻域局部搜索精磨（2-Opt / Relocate / Or-Opt-2 / 残余补插，借助手写 ArrayStack 实现状态回滚）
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
);

}  // namespace courier
