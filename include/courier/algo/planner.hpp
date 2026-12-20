#pragma once  // 头文件防重复包含指令（保证同一编译单元只展开一次）

/**
 * @file planner.hpp
 * @brief 双车双中心协同调度与三档阶梯路径优化引擎（Greedy / CW+2Opt / ALNS）。
 *
 * 本头文件提供调度与规划层对外入口：
 * 1. plan_single_vehicle_trip：单车单趟路径规划器，支持三档算法：
 *    - "greedy"   ：基于手写 MinHeap 的带载重/电量约束最近邻贪心基准；
 *    - "optimized"：极角扫描分批 + 多起点构造（先卸后装 / Clarke-Wright 节约 / 最近邻 / 极角序）+ 2-Opt/Relocate/Or-Opt-2 局部精磨；
 *    - "alns"     ：在多起点构造基础上运行自适应大邻域搜索，并与局部精磨择优保底。
 * 2. run_simulation：驱动单波次 / 单班次 / 全天四班次（09:00, 12:00, 15:00, 18:00）完整双车仿真、充电管理、遗留件导出与遥测汇总。
 * 3. compare_algorithms：对同一批包裹依次运行三档算法并输出对比指标（节距率、省时率、省电率等）。
 */

#include <optional>  // std::optional（C++17）：表达可能无可行行程的返回类型
#include <string>    // std::string：算法名、仿真模式、班次标签、路径字符串等
#include <vector>    // std::vector：包裹列表与 ALNS 统计收集器

#include "courier/core/campus_map.hpp"  // 校园路网与最短路接口 CampusMap
#include "courier/core/models.hpp"      // 核心数据结构（TripPlan、SimConfig、SimulationResult、ComparisonResult 等）
#include "courier/algo/validator.hpp"   // 站点包裹池类型 StationParcelPool 与物理仿真验证接口

namespace courier {

/**
 * @brief 规划单辆车在给定起止中心和包裹池下的最优单趟行程。
 * @return 若存在可服务的站点（或允许空车跨中心调拨），返回物理可行且裁剪后的 TripPlan；否则返回 std::nullopt。
 */
std::optional<TripPlan> plan_single_vehicle_trip(
    const CampusMap& campus_map,                    // 校园路网地图
    const SimConfig& config,                        // 系统仿真配置
    const VehicleState& vehicle,                    // 当前待调度车辆状态
    int start_depot,                                // 出发中心编号（0/1）
    int end_depot,                                  // 返航中心编号（0/1）
    const StationParcelPool& delivery_pool,         // 出发中心可装车的待派送包裹池
    const StationParcelPool& pickup_pool,           // 返航中心可带回的待揽收包裹池
    double start_time_sec,                          // 发车时刻（秒）
    double start_battery,                           // 发车电量（百分比 0~100）
    const std::string& algorithm = "alns",          // 算法档位："greedy" / "optimized" / "alns"
    int trip_index = 1,                             // 行程序号
    const std::string& slot_label = "09:00",        // 班次标签
    int wave_in_slot = 1,                           // 班次内第几波次
    bool allow_empty_reposition = false,            // 无可服务包裹时是否允许空驶跨中心支援调拨
    std::vector<AlnsRunStats>* alns_collector = nullptr  // 可选输出指针：收集每次 ALNS 运行的收敛统计（nullptr 表示不收集）
);

/**
 * @brief 执行完整仿真调度主循环（支持单波次、单班次、全天四班次三种模式）。
 * @return 包含全部行程、已完成/未完成包裹、滞留接力文件元信息、汇总 KPI、遥测曲线与寻路基准的 SimulationResult。
 */
SimulationResult run_simulation(
    const CampusMap& campus_map,                    // 校园路网地图
    const std::vector<Parcel>& parcels,             // 原始输入包裹全集（内部会拷贝一份作为工作副本，不修改原数组）
    const SimConfig& config,                        // 系统仿真参数
    const std::string& mode = "full_day",           // 运行模式："full_day"（全天4班次）/ "single_slot"（单班次清零）/ "single_wave"（单波次）
    const std::string& algorithm = "alns",          // 优化算法档位："greedy" / "optimized" / "alns"
    int slot_index = 0,                             // 当 mode != "full_day" 时指定的班次索引（0~3 对应 09:00/12:00/15:00/18:00）
    const std::string& source_name = "custom",      // 输入数据来源名称（用于命名导出文件与前端展示）
    const std::string& output_dir_utf8 = "",        // 未完成件滞留接力文件输出目录（UTF-8 编码；为空则仅记录内存元信息不落盘）
    bool save_carryover = true                      // 是否在每波次有未完成件时将残余包裹落盘为接力文件
);

/**
 * @brief 一键对比三档算法（ALNS vs CW+2Opt vs 最小堆贪心）在同一数据集上的表现。
 * @return 包含三套完整仿真结果及对比节省指标表的 ComparisonResult。
 */
ComparisonResult compare_algorithms(
    const CampusMap& campus_map,                    // 校园路网地图
    const std::vector<Parcel>& parcels,             // 原始输入包裹全集
    const SimConfig& config,                        // 系统仿真参数
    const std::string& mode = "full_day",           // 仿真模式（三档算法使用完全一致的模式公平对比）
    int slot_index = 0,                             // 指定班次索引（仅非 full_day 模式生效）
    const std::string& source_name = "custom",      // 输入数据来源名称
    const std::string& output_dir_utf8 = "",        // 仅 ALNS 旗舰结果落盘滞留接力文件时使用的目录
    bool save_carryover = true                      // 是否为 ALNS 旗舰结果落盘滞留接力文件
);

}  // namespace courier
