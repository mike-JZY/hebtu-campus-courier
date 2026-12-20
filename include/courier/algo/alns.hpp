#pragma once  // 头文件防重复包含指令（保证同一编译单元只展开一次）

/**
 * @file alns.hpp
 * @brief 纯手写 ALNS（自适应大邻域搜索）与双车跨路径协同局部搜索模块。
 *
 * 本头文件对外暴露两大核心能力：
 * 1. run_alns_single_trip：针对单辆车的单趟访问序列运行完整 ALNS 元启发式搜索
 *    （包含破坏算子、修复算子、模拟退火准则、自适应权重更新与 2-Opt/Relocate/Or-Opt-2 局部精磨）。
 * 2. inter_route_optimize：针对同波次两辆车共享起点或终点中心时的两条路径做跨路径 Relocate/Swap 协同优化。
 */

#include <map>       // std::map：有序键值映射表（用于按中心编号索引包裹池）
#include <optional>  // std::optional（C++17）：表示“可能存在也可能为空”的返回值，替代空指针/魔数
#include <string>    // std::string：字符串类型（班次标签、算法名等）
#include <vector>    // std::vector：动态连续数组（站点访问序列等）

#include "courier/core/campus_map.hpp"  // 校园路网与最短路查询接口 CampusMap
#include "courier/core/models.hpp"      // 核心数据模型（SimConfig、TripPlan、VehicleState、AlnsRunStats 等）
#include "courier/algo/validator.hpp"   // 物理仿真与可行性裁剪接口（StationParcelPool、simulate_and_trim_trip）

namespace courier {

/**
 * @brief 单趟 ALNS 优化返回结果结构体。
 * 使用 std::optional 表达“若初始序列本身不可行，则不产出行程与统计数据”的语义。
 */
struct AlnsSingleResult {
    std::optional<TripPlan> trip;       // 优化后的最优单趟行程（不可行时为 std::nullopt）
    std::optional<AlnsRunStats> stats;  // 本次 ALNS 迭代过程的收敛曲线、算子权重与获胜统计
};

/**
 * @brief 对单车单趟路径执行完整的自适应大邻域搜索（ALNS）。
 *
 * 算法框架：初始序列验证 -> 首轮 2-Opt/Relocate/Or-Opt-2 局部精磨 -> 迭代循环：
 * 轮盘赌选择破坏算子（Worst-Cost / Shaw / Random）与修复算子（Regret-2 / Greedy） ->
 * 物理仿真评估（可选开启残余积压前瞻惩罚） -> 模拟退火（SA）准则接收 ->
 * 每 10 步自适应调整算子权重 -> 记录收敛遥测。
 */
AlnsSingleResult run_alns_single_trip(
    const CampusMap& campus_map,              // 校园路网图（用于查询站点间距离与加权时间代价）
    const SimConfig& config,                  // 系统参数配置（载重上限、电量安全阈值、ALNS 迭代次数等）
    const VehicleState& vehicle,              // 当前待规划车辆的状态快照
    int start_depot,                          // 本趟出发快递中心编号（0=南门中心，1=北门中心）
    int end_depot,                            // 本趟返航快递中心编号（允许与起点不同实现跨中心调拨）
    const std::vector<int>& initial_seq,      // 启发式构造出的初始站点访问序列
    const std::vector<int>& all_active_stations,  // 本波次所有有包裹待服务的活跃站点列表（用于未服务站点注入）
    const StationParcelPool& delivery_pool,   // 出发中心待派送包裹池（站点ID -> 包裹列表）
    const StationParcelPool& pickup_pool,     // 返航中心待揽收包裹池（站点ID -> 包裹列表）
    double start_time_sec,                    // 本趟出发时刻（单位：秒，从当日 00:00 起算）
    double start_battery,                     // 本趟出发时的初始电量百分比（0~100）
    int trip_index,                           // 全局行程递增序号（用于日志标识与随机数种子扰动）
    const std::string& slot_label,            // 所属班次标签（如 "09:00"）
    int wave_in_slot,                         // 所属班次内的第几波次（从 1 开始）
    int seed = 2026,                          // 伪随机数基准种子（保证同输入下结果完全可复现）
    bool overflow_aware = false               // 是否开启“溢流/残余积压前瞻”评估（避免首趟只挑近点把远点留给下一趟）
);

/**
 * @brief 双车跨路径协同优化结果结构体。
 */
struct InterRouteResult {
    TripPlan t0;           // 优化后第 1 辆车（小食）的行程方案
    TripPlan t1;           // 优化后第 2 辆车（小饭）的行程方案
    int improvements = 0;  // 本轮跨路径 Relocate / Swap 实际产生严格改进的次数
};

/**
 * @brief 双车跨路径协同局部搜索（Inter-Route Relocate + Inter-Route Swap + 事后单路径 2-Opt 精磨）。
 *
 * 仅当两车共享出发中心（s0 == s1）或共享返航中心（e0 == e1）、存在站点包裹归属可互换空间时触发；
 * 每次尝试跨车转移（Relocate）或互换（Swap）站点后，都会通过物理仿真器联动扣除 t0 已认领的包裹再评估 t1，
 * 确保零重复服务且载重/电量约束全程严格成立。
 */
InterRouteResult inter_route_optimize(
    const CampusMap& campus_map,                                // 校园路网图
    const SimConfig& config,                                    // 系统参数配置
    const VehicleState& v0,                                     // 车辆 0（小食）出发前状态
    const VehicleState& v1,                                     // 车辆 1（小饭）出发前状态
    const TripPlan& t0,                                         // 车辆 0 当前行程方案
    const TripPlan& t1,                                         // 车辆 1 当前行程方案
    const std::map<int, StationParcelPool>& full_deliv_pools,   // 两个中心完整的待派送包裹池（0/1 -> 站点包裹池）
    const std::map<int, StationParcelPool>& full_pick_pools,    // 两个中心完整的待揽收包裹池（0/1 -> 站点包裹池）
    const std::string& slot_label,                              // 当前班次标签
    int wave_in_slot,                                           // 当前班次内波次序号
    const std::string& algorithm                                // 算法标签（写入优化后的 TripPlan.algorithm）
);

}  // namespace courier
