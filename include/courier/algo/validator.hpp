#pragma once
// 头文件防重包含指令，保证同一编译单元仅引入一次本头文件

/**
 * @file validator.hpp
 * @brief 物理能耗、动态载重与跨中心揽收约束严格校验与独立审计模块。
 *
 * 本模块承担两项核心职责：
 * 1. 行程前瞻构造与修剪（simulate_and_trim_trip）：在构造 TripPlan 时实时维护 VRPSPD 动态载重不变量与返航安全电量；
 * 2. 独立事后黑盒审计（audit_trip_plan）：脱离调度算法独立复算里程、耗时、载重、电量与包裹归属，确保零违规。
 */

#include <map>       // std::map：有序映射表（用于按站点分组包裹池、按包裹 ID 快速查找包裹详情）
#include <optional>  // C++17 std::optional：表示行程构造成功返回 TripPlan，不可行则返回 std::nullopt
#include <string>    // std::string：错误报告与时段标签等文本信息
#include <vector>    // std::vector：顺序容器

#include "courier/core/campus_map.hpp"  // 校园路网与最短路径查询接口
#include "courier/core/models.hpp"      // 仿真配置 SimConfig、包裹 Parcel、车辆状态 VehicleState、行程 TripPlan 等模型

namespace courier {

/// 类型别名（C++11/17 using 语法）：站点 ID -> 该站点当前待派送/待揽收的包裹列表
using StationParcelPool = std::map<int, std::vector<Parcel>>;

/**
 * @brief 计算车辆行驶指定里程所消耗的电量百分比（%）。
 * @param dist_m 真实物理行驶距离（单位：米）
 * @param config 仿真物理参数配置（含每公里耗电率 drive_battery_per_km）
 * @return 行驶耗电量（百分比，inline 允许头文件定义并建议内联展开，noexcept 承诺不抛异常）
 */
inline double calc_drive_battery(double dist_m, const SimConfig& config) noexcept {
    // 将米换算为公里 (dist_m / 1000.0)，再乘以单位公里耗电百分比
    return (dist_m / 1000.0) * config.drive_battery_per_km;
}

/**
 * @brief 计算车辆在单个业务站点停靠作业的总耗时（秒）。
 * @param delivered_cnt 本站卸下的派送包裹数
 * @param picked_cnt 本站装载的揽收包裹数
 * @param config 仿真物理参数配置（含固定停靠开销 stop_overhead_sec 与单件装卸秒数 handling_sec_per_parcel）
 * @return 停靠总秒数；若装卸总件数为 0 则无需停靠，直接返回 0.0
 */
inline double calc_stop_time(int delivered_cnt, int picked_cnt, const SimConfig& config) noexcept {
    // 统计本站实际装卸的包裹总件数
    int total = delivered_cnt + picked_cnt;
    // 无装卸任务时不产生进出站停靠耗时
    if (total <= 0) return 0.0;
    // 固定停靠时间（停车/开门/确认）+ 按件数线性累加的装卸时间（static_cast<double> 显式转为浮点运算）
    return config.stop_overhead_sec + static_cast<double>(total) * config.handling_sec_per_parcel;
}

/**
 * @brief 计算车辆停靠装卸期间的待机耗电百分比（%）。
 * @param stop_sec 停靠总时长（单位：秒）
 * @param config 仿真物理参数配置（含每分钟待机耗电率 idle_battery_per_min）
 * @return 待机耗电量（百分比）
 */
inline double calc_idle_battery(double stop_sec, const SimConfig& config) noexcept {
    // 将秒换算为分钟 (stop_sec / 60.0)，再乘以每分钟待机耗电百分比
    return (stop_sec / 60.0) * config.idle_battery_per_min;
}

/**
 * @brief 精确 VRPSPD（带同步取送货的车辆路径问题）物理校验、动态修剪与行程构造器。
 *
 * 给定候选站点访问序列与可用包裹池，按顺序逐站检验动态容量不变量和返航安全电量前瞻，
 * 对超出容量或电量预算的包裹/站点自动截断修剪，最终正向回放生成包含完整时刻表与轨迹的 TripPlan。
 *
 * @param campus_map             校园双层路网（提供最短物理距离、含拥堵有效代价与道路节点轨迹）
 * @param config                 物理仿真参数（载重上限、车速、耗电率、安全电量底线等）
 * @param vehicle                执行本趟行程的车辆基本信息
 * @param start_depot            发车快递中心 ID（0=国培中心，1=启智园）
 * @param end_depot              返航充电的终点快递中心 ID（可与 start_depot 相同，也可跨中心调拨）
 * @param visit_sequence         调度算法建议依次访问的候选客户站点 ID 序列
 * @param delivery_pool          按站点分组的待派送包裹池（包裹归属中心须为 start_depot）
 * @param pickup_pool            按站点分组的待揽收包裹池（包裹归属中心须为 end_depot）
 * @param start_time_sec         本趟发车时刻（秒，从当日零点或基准时刻起算）
 * @param start_battery          发车时的初始剩余电量（%）
 * @param trip_index             全局行程编号（默认 1）
 * @param slot_label             所属调度时段标签，如 "09:00"
 * @param wave_in_slot           该时段内的发车波次号（默认 1）
 * @param algorithm              生成该行程的算法名称标识（如 "optimized" / "baseline"）
 * @param allow_empty_reposition 是否允许无包裹时的跨中心空驶调拨支援（默认 false）
 * @return 可行时返回完整 TripPlan；若无可服务站点或电量不足以安全抵达终点则返回 std::nullopt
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
    int trip_index = 1,
    const std::string& slot_label = "09:00",
    int wave_in_slot = 1,
    const std::string& algorithm = "optimized",
    bool allow_empty_reposition = false
);

/**
 * @brief 独立黑盒审计器：对已生成的单个 TripPlan 进行全维度物理与业务约束复核。
 *
 * 逐站独立核对：首末站结构、时刻表时间单调性、路段物理距离匹配、道路轨迹首尾连续性、
 * 封闭路段零穿越、包裹零重复且严格归属对应发车/终点中心、全过程动态载重零超载、
 * 峰值载重一致、返航派送件清零、返航电量不低于安全底线且与记录值一致。
 *
 * @param trip          待审计的完整行程计划
 * @param parcel_lookup 全部包裹的 ID -> Parcel 查找表（用于核验包裹类型与归属中心）
 * @param campus_map    当前生效的校园路网（用于核验距离与封路边）
 * @param config        物理参数配置
 * @return 违规错误描述列表；返回空 vector 表示该行程 100% 通过所有物理与业务约束审计
 */
std::vector<std::string> audit_trip_plan(
    const TripPlan& trip,
    const std::map<int, Parcel>& parcel_lookup,
    const CampusMap& campus_map,
    const SimConfig& config
);

}  // namespace courier
