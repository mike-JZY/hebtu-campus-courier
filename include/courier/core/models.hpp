#pragma once                     // 头文件防重复包含指令，确保同一编译单元只展开一次

/**
 * @file models.hpp
 * @brief 系统核心业务实体、配置参数与仿真结果数据模型。
 *
 * 本文件集中定义了全系统共用的数据结构（类似 Java/Python 中的实体类 DTO），
 * 不包含复杂算法，只描述“世界长什么样”：站点、包裹、配置、车辆、行程与统计结果。
 */

#include <cctype>                // 字符分类函数 std::isdigit / std::isspace
#include <cmath>                 // 数学取整函数 std::llround
#include <cstdio>                // C 风格安全格式化函数 std::snprintf
#include <map>                   // 有序键值对容器 std::map（红黑树实现）
#include <optional>              // C++17 可空值包装 std::optional（可能存在也可能为空）
#include <stdexcept>             // 标准异常类 std::invalid_argument
#include <string>                // 标准字符串 std::string
#include <utility>               // 二元组 std::pair
#include <vector>                // 动态数组 std::vector

namespace courier {              // 全项目统一命名空间，避免与外部符号冲突

/// 固定班次发车时刻（以自 00:00 起的分钟数表示：09:00=540, 11:00=660, 15:00=900, 17:00=1020）
constexpr int SCHEDULED_SLOTS_MIN[4] = {9 * 60, 11 * 60, 15 * 60, 17 * 60};
/// 与上方 4 个固定发车时刻一一对应的可读文本标签
constexpr const char* SCHEDULED_SLOT_LABELS[4] = {"09:00", "11:00", "15:00", "17:00"};

/// 将 '0720' / '720' / '07:20' 等时间文本统一解析为“自 00:00 起的分钟数”
inline int hhmm_to_minutes(const std::string& hhmm) {
    std::string cleaned;         // 保存去掉冒号和空白字符后的纯数字串
    cleaned.reserve(hhmm.size()); // 预分配足够内存，避免 push_back 时反复扩容
    for (char ch : hhmm) {       // 逐字符扫描输入时间串
        // 遇到冒号 ':' 或空格/制表符等空白字符直接跳过（兼容 "07:20" 与 "0720"）
        if (ch == ':' || std::isspace(static_cast<unsigned char>(ch))) {
            continue;
        }
        cleaned.push_back(ch);   // 保留其余字符
    }
    if (cleaned.size() == 3) {   // 兼容 "720" 这种省略前导 0 的 3 位写法
        cleaned.insert(cleaned.begin(), '0'); // 在最前面补 '0' 变成 "0720"
    }
    if (cleaned.size() != 4) {   // 合法时间清洗后必须恰好为 4 位数字 HHMM
        throw std::invalid_argument("非法时间格式: " + hhmm);
    }
    for (char ch : cleaned) {    // 校验这 4 个字符是否全为十进制数字 '0'~'9'
        if (!std::isdigit(static_cast<unsigned char>(ch))) {
            throw std::invalid_argument("非法时间格式: " + hhmm);
        }
    }
    // 分别提取小时 hh（前两位）和分钟 mm（后两位）
    int hh = (cleaned[0] - '0') * 10 + (cleaned[1] - '0');
    int mm = (cleaned[2] - '0') * 10 + (cleaned[3] - '0');
    if (hh < 0 || hh > 23 || mm < 0 || mm > 59) { // 校验时钟合法范围 00:00 ~ 23:59
        throw std::invalid_argument("时间超出范围: " + hhmm);
    }
    return hh * 60 + mm;         // 折算成自午夜 00:00 起的总分钟数返回
}

/// 将自 00:00 起的秒数（浮点数）四舍五入格式化为标准时钟文本 "HH:MM:SS"
inline std::string seconds_to_clock(double total_seconds) {
    long long sec_int = static_cast<long long>(std::llround(total_seconds)); // 四舍五入为整数秒
    if (sec_int < 0) {           // 兜底保护：若出现负秒数则钳制为 00:00:00
        sec_int = 0;
    }
    int hh = static_cast<int>((sec_int / 3600) % 24); // 小时部分（对 24 取模防止跨午夜溢出）
    int mm = static_cast<int>((sec_int % 3600) / 60); // 分钟部分（0~59）
    int ss = static_cast<int>(sec_int % 60);          // 秒部分（0~59）
    char buf[16];                // 栈上临时字符缓冲区，足够容纳 "HH:MM:SS\0"
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hh, mm, ss); // 补零格式化为两位宽度
    return std::string(buf);     // 构造并返回 std::string
}

/// 将自 00:00 起的分钟数（浮点数）转换为 "HH:MM:SS" 文本（复用 seconds_to_clock）
inline std::string minutes_to_hhmm(double total_minutes) {
    return seconds_to_clock(total_minutes * 60.0);    // 乘 60 转为秒后再格式化
}

/// 校园路网节点（共 63 个：含 24 个业务站点 [0..23] 与 39 个道路交叉口 [100..138]）
struct MapNode {
    int node_id = 0;                                  // 节点唯一编号（0/1=快递中心, 2~23=站点, 100~138=路口）
    std::string name;                                 // 节点中文名称（如 "国培中心"、"津卫路-秋实道口"）
    bool is_station = false;                          // true=业务站点（可停靠装卸）, false=纯道路交叉口
    bool is_depot = false;                            // true=快递中心兼充电桩（仅 0 国培中心、1 启智园）
    std::string category;                             // 分类标签（depot / teaching / living / sports / landmark / junction）
    std::pair<double, double> pos_illustrated{0.0, 0.0}; // 在手绘立体底图上的归一化坐标 (x, y) ∈ [0, 1]
    std::pair<double, double> pos_minimal{0.0, 0.0};     // 在正交极简底图上的归一化坐标 (x, y) ∈ [0, 1]（兼作物理测距基准）
};

/// 单个包裹请求（严格对应任务书表 1–3 的 6 列字段）
struct Parcel {
    int parcel_id = 0;           // 字段1：包裹唯一编号（全局不可重复）
    int center_id = 0;           // 字段2：所属快递中心（0=国培中心, 1=启智园）
    int parcel_type = 0;         // 字段3：业务类型（0=派送/到达，从中心送去站点；1=揽收/寄出，从站点带回中心）
    std::string time_str;        // 字段4：请求到达/下单时刻，规范为 4 位数字 HHMM（如 "0720"）
    int station_id = 2;          // 字段5：目的/揽收业务站点编号（2..23）
    int completed = 0;           // 字段6：完成状态（0=未完成, 1=已完成）

    /// 将本包裹的请求时刻转为分钟数，便于与发车班次比较大小
    int time_minutes() const { return hhmm_to_minutes(time_str); }
    /// 返回中文业务类型名称（用于界面与报告展示）
    std::string type_label() const { return (parcel_type == 0) ? "派送" : "揽收"; }

    /// 序列化为任务书标准数字化文本行（用于输出未完成包裹结转文件 .txt）
    std::string to_file_line() const {
        return std::to_string(parcel_id) + " " + std::to_string(center_id) + " " +
               std::to_string(parcel_type) + " " + time_str + " " +
               std::to_string(station_id) + " " + std::to_string(completed);
    }
};

/// 系统物理与仿真参数配置（默认值严格遵循任务书规则）
struct SimConfig {
    int max_capacity = 100;                  // 车上任意时刻最多同时容纳包裹数（派送 + 揽收 ≤ 100）
    double handling_sec_per_parcel = 5.0;    // 装卸每件包裹耗时（任务书规定：5 秒/件）
    double stop_overhead_sec = 20.0;         // 每站停靠开关门与启停固定损耗（任务书规定：20 秒/次）
    double drive_battery_per_km = 1.0;       // 行驶耗电率（任务书规定：每公里 1%）
    double idle_battery_per_min = 0.2;       // 停车等待/装卸耗电率（任务书规定：每分钟 0.2%）
    double speed_mps = 4.0;                  // 校内巡航速度（米/秒，默认 4.0 m/s ≈ 14.4 km/h）
    double charge_rate_per_min = 1.0;        // 快递中心充电桩补电速率（%/分钟）
    double battery_safety_margin = 1.0;      // 回到快递中心充电桩时至少保留的安全电量底线（%）
    double initial_battery_xiaoshi = 100.0;  // “小食”早晨首次出发电量（任务书默认满电 100%）
    double initial_battery_xiaofan = 100.0;  // “小饭”早晨首次出发电量（任务书默认满电 100%）
    int initial_depot_xiaoshi = 0;           // “小食”早晨充电并出发的中心（0=国培中心, 1=启智园）
    int initial_depot_xiaofan = 1;           // “小饭”早晨充电并出发的中心（0=国培中心, 1=启智园）
    std::string objective_mode = "balanced"; // 多目标优化偏好：balanced(均衡) / distance(最短) / time(最快) / battery(最省电)
    int alns_iterations = 55;                // ALNS 自适应大邻域搜索的单趟迭代轮数
};

/// 无人快递车实时状态（在波次与班次之间持续演进）
struct VehicleState {
    std::string vehicle_id;      // 车辆内部标识（"xiaoshi" 或 "xiaofan"）
    std::string name;            // 车辆中文名（"小食" 或 "小饭"）
    int current_depot = 0;       // 当前停靠并充电的快递中心编号（0 或 1）
    double battery = 100.0;      // 当前剩余电量百分比（0.0 ~ 100.0）
    double available_time_sec = 0.0; // 当前最早可再次发车的时刻（自 00:00 起的秒数）
};

/// 单趟行程中的一个停靠事件（起点发车、途经站装卸、终点返航入库均用此结构表达）
struct TripStop {
    int station_id = 0;          // 停靠站点编号（0~23）
    std::string station_name;    // 停靠站点中文名
    std::string role;            // 节点角色："start"(发车中心) / "visit"(业务停靠站) / "end"(返航中心)
    double arrive_time_sec = 0.0; // 到达该站时刻（秒）
    double depart_time_sec = 0.0; // 装卸完成离开该站时刻（秒）
    int delivered_count = 0;     // 本站卸下的派送包裹件数
    int picked_count = 0;        // 本站装上的揽收包裹件数
    std::vector<int> delivered_ids; // 本站完成派送的具体包裹编号列表（供独立审计核对）
    std::vector<int> picked_ids;    // 本站完成揽收的具体包裹编号列表（供独立审计核对）
    int onboard_delivery_after = 0; // 离开本站后车上剩余未卸的派送件数
    int onboard_pickup_after = 0;   // 离开本站后车上累计已装的揽收件数
    double battery_arrive = 100.0;  // 刚抵达本站时的电量（%）
    double battery_depart = 100.0;  // 完成停靠装卸离开本站时的电量（%）
    double dist_from_prev_m = 0.0;  // 从上一停靠站驶来本站的物理行驶距离（米）
    double drive_sec_from_prev = 0.0; // 从上一站驶来本站的行驶耗时（秒，含拥堵加权）
    double stop_sec = 0.0;          // 本站停靠装卸总耗时（秒）
    std::vector<int> road_path_nodes; // 从上一站到本站的完整道路节点轨迹（含中间交叉口 100~138）

    /// 离开本站时车上实时总载重（派送件 + 揽收件），任意时刻必须 <= max_capacity
    int total_onboard_after() const noexcept {
        return onboard_delivery_after + onboard_pickup_after;
    }
};

/// 单辆车的一次完整往返行程方案（从 start_depot 出发，经若干 visit 站点，回到 end_depot）
struct TripPlan {
    int trip_index = 1;          // 全局行程编号（从 1 递增）
    std::string slot_label;      // 所属班次标签（"09:00" / "11:00" / "15:00" / "17:00"）
    int wave_in_slot = 1;        // 该班次内的第几波发车（1=首趟，2+=超载加跑趟次）
    std::string vehicle_id;      // 执行车辆 ID（"xiaoshi" / "xiaofan"）
    std::string vehicle_name;    // 执行车辆中文名（"小食" / "小饭"）
    int start_depot = 0;         // 出发快递中心编号（0 或 1）
    int end_depot = 0;           // 返航快递中心编号（0 或 1，决定沿途揽收归属）
    double start_time_sec = 0.0; // 发车时刻（秒）
    double end_time_sec = 0.0;   // 返航入库并卸完揽收件的结束时刻（秒）
    double start_battery = 100.0;// 发车时电量（%）
    double end_battery = 100.0;  // 返抵终点充电桩时的剩余电量（%）
    double total_distance_m = 0.0; // 本趟累计真实行驶里程（米）
    double total_drive_sec = 0.0;  // 本趟累计纯行驶时长（秒）
    double total_stop_sec = 0.0;   // 本趟累计停靠与入库装卸时长（秒）
    int total_delivered = 0;     // 本趟累计派送件数
    int total_picked = 0;        // 本趟累计揽收件数
    int peak_load = 0;           // 本趟全过程最大瞬时车上载重（必 <= max_capacity）
    std::vector<TripStop> stops; // 停靠事件序列：首元素为 start，中间为 visit，末元素为 end
    std::string algorithm;       // 生成本趟所用的算法名（"greedy" / "optimized" / "alns"）
    std::string note;            // 行程附加说明（如跨中心取送或空驶调拨支援备注）
};

/// 每次写出的未完成包裹结转文件元信息
struct CarryoverFileMeta {
    std::string filename;        // 生成的结转文件名（如 uncompleted_test_04_...txt）
    std::string filepath;        // 完整 UTF-8 磁盘路径（空串表示仅内存模拟未落盘）
    int count = 0;               // 文件中记录的未完成包裹总件数
    std::string tag;             // 来源标签（数据集 + 班次 + 波次）
    std::string note;            // 人类可读结转说明
};

/// ALNS 单次迭代收敛采样点（用于前端绘制收敛曲线）
struct AlnsIterPoint {
    int iter = 0;                // 迭代轮号（0 表示初始解）
    double current_dist = 0.0;   // 当前解里程（米，模拟退火下允许短时波动）
    double best_dist = 0.0;      // 截至本轮的全局最优解里程（米，单调不增）
    int served = 0;              // 全局最优解服务包裹总数
    double temp = 0.0;           // 模拟退火当前温度 T
    std::string op;              // 本轮选中的算子组合（如 "worst+regret2"）
};

/// 单趟行程执行一次 ALNS 搜索后的详细遥测统计
struct AlnsRunStats {
    int iterations = 0;          // 实际迭代总轮数
    double initial_dist_m = 0.0; // 初始路线总里程（米）
    double final_dist_m = 0.0;   // 优化后最终路线总里程（米）
    double improved_m = 0.0;     // 本趟净节约里程（initial - final，米）
    std::map<std::string, double> destroy_weights; // 3 种破坏算子的最终自适应权重
    std::map<std::string, double> repair_weights;  // 2 种修复算子的最终自适应权重
    std::map<std::string, int> destroy_wins;       // 各破坏算子刷新全局最优解的次数
    std::map<std::string, int> repair_wins;        // 各修复算子刷新全局最优解的次数
    std::vector<AlnsIterPoint> convergence;        // 逐轮收敛轨迹点列表
};

/// 全场所有 ALNS 优化趟次汇总后的看板统计
struct AlnsSummaryStats {
    int trips_optimized = 0;          // 经 ALNS 优化的总趟次数
    int inter_route_improvements = 0; // 双车跨路径 Relocate/Swap 产生改进的总次数
    double featured_initial_m = 0.0;  // 展示用典型趟次的初始里程（米）
    double featured_final_m = 0.0;    // 展示用典型趟次的最终里程（米）
    double featured_improved_m = 0.0; // 典型趟次净节距（米）
    std::vector<AlnsIterPoint> convergence; // 典型趟次的迭代收敛曲线
    std::map<std::string, double> destroy_weights; // 所有趟次破坏算子平均权重
    std::map<std::string, double> repair_weights;  // 所有趟次修复算子平均权重
    std::map<std::string, int> destroy_wins;       // 所有趟次破坏算子累计立功次数
    std::map<std::string, int> repair_wins;        // 所有趟次修复算子累计立功次数
};

/// 车辆时序遥测曲线上的单个采样点（用于前端绘制动态载重锯齿波与电量曲线）
struct TelemetryPoint {
    double sec = 0.0;            // 采样时刻（自 00:00 起的秒数）
    std::string clock;           // 采样时钟简写（"HH:MM"）
    double battery = 100.0;      // 该时刻剩余电量（%）
    int deliv = 0;               // 车上在途派送件数
    int pick = 0;                // 车上已揽收件数
    int load = 0;                // 车上总载重（deliv + pick）
    std::string station;         // 对应站点名称
};

/// 单组起讫站点上的 Dijkstra vs A* 寻路基准对比项
struct PathPairBench {
    int from_id = 0;             // 起点站编号
    int to_id = 0;               // 终点站编号
    std::string from_name;       // 起点站名称
    std::string to_name;         // 终点站名称
    double cost_m = 0.0;         // 最短有效路径代价（米）
    int dijkstra_expanded = 0;   // Dijkstra 弹堆扩展节点数
    int astar_expanded = 0;      // A* 弹堆扩展节点数
    double pruned_pct = 0.0;     // A* 相比 Dijkstra 减少的节点扩展比例（%）
};

/// 6 组跨校区探测对汇总后的 Dijkstra vs A* 基准报表
struct PathfindingBenchmark {
    bool exact_match = true;     // A* 与 Dijkstra 在所有探测对上的最短距离是否 100% 精确一致
    int total_dijkstra_expanded = 0; // 6 组探测对 Dijkstra 累计扩展节点数
    int total_astar_expanded = 0;    // 6 组探测对 A* 累计扩展节点数
    double pruned_pct = 0.0;     // 总体平均搜索剪枝率（%）
    int blocked_count = 0;       // 当前生效封路边数
    int congested_count = 0;     // 当前生效拥堵边数
    std::vector<PathPairBench> pairs; // 逐对明细列表
};

/// 整次仿真的核心 KPI 汇总指标
struct SimulationSummary {
    int initial_total = 0;       // 输入文件总记录条数（含原本已完成记录）
    int initial_pending = 0;     // 初始待办未完成包裹总数
    int newly_completed = 0;     // 本次仿真新完成的包裹数（total_delivered + total_picked）
    int total_delivered = 0;     // 本次仿真累计派送件数
    int total_picked = 0;        // 本次仿真累计揽收件数
    int uncompleted_count = 0;   // 仿真结束后仍未完成的包裹数
    double completion_rate_pct = 100.0; // 完成率百分比（newly_completed / initial_pending * 100）
    int trip_count = 0;          // 累计发车总趟数
    double total_distance_m = 0.0; // 两车累计行驶总里程（米）
    double total_drive_sec = 0.0;  // 累计纯行驶时长（秒）
    double total_stop_sec = 0.0;   // 累计停靠与入库装卸时长（秒）
    double total_active_sec = 0.0; // 累计活跃总时长（drive + stop，秒）
    double total_battery_used = 0.0; // 累计总耗电量（%）
    int max_peak_load = 0;       // 全场所有趟次出现过的最大瞬时载重
    double min_end_battery = 100.0; // 全场所有趟次返抵充电桩时的最低剩余电量（%）
    int cross_center_trips = 0;  // 跨中心取送/调拨趟次数（start_depot != end_depot）
    std::string objective_mode = "balanced"; // 本次使用的多目标策略名
    int inter_route_improvements = 0; // 跨车优化改进总次数
};

/// 仿真结束时单辆车的最终位置与电量快照
struct FinalVehicleInfo {
    std::string vehicle_id;      // 车辆 ID
    std::string name;            // 车辆名称
    int current_depot = 0;       // 最终停靠快递中心编号
    std::string current_depot_name; // 最终停靠快递中心名称
    double battery = 100.0;      // 最终剩余电量（%）
    std::string available_clock; // 最终返站可用时刻（"HH:MM:SS"）
};

/// 一次完整仿真（单算法）的全部输出结果集合
struct SimulationResult {
    std::string mode;            // 调度模式（"single_wave" / "slot" / "full_day"）
    std::string algorithm;       // 算法名（"greedy" / "optimized" / "alns"）
    std::string source_name;     // 数据源文件名或自定义名
    std::vector<TripPlan> trips; // 全部已规划行程列表
    std::vector<Parcel> completed_parcels;   // 仿真结束后所有已完成包裹
    std::vector<Parcel> uncompleted_parcels; // 仿真结束后所有未完成包裹（用于结转续跑）
    std::vector<CarryoverFileMeta> carryover_files; // 生成的未完成结转文件清单
    std::vector<FinalVehicleInfo> final_vehicles;   // 两辆车的最终停靠状态
    SimulationSummary summary;                      // 全局 KPI 汇总
    std::optional<AlnsSummaryStats> alns_stats;     // ALNS 遥测统计（仅 ALNS 模式有值）
    std::map<std::string, std::vector<TelemetryPoint>> telemetry_curves; // 两车时序载重/电量曲线
    PathfindingBenchmark pathfinding_benchmark;     // 当前路网下的 A* vs Dijkstra 基准
};

/// 三算法对比表中的单个档位摘要行
struct TierSummary {
    std::string id;              // 档位 ID（"greedy" / "optimized" / "alns"）
    std::string name;            // 档位中文名称
    double distance_m = 0.0;     // 总行驶里程（米）
    double active_sec = 0.0;     // 总活跃时长（秒）
    double battery_used = 0.0;   // 总耗电量（%）
    int trips = 0;               // 总发车趟数
    int served = 0;              // 总完成件数
};

/// 三算法阶梯对比（Greedy vs CW+2Opt vs ALNS）的量化收益指标
struct ComparisonMetrics {
    double distance_saved_m = 0.0;      // ALNS 相对贪心基准节约的绝对里程（米）
    double distance_saved_pct = 0.0;    // ALNS 相对贪心基准节约的里程百分比（%）
    double alns_vs_cw_saved_m = 0.0;    // ALNS 相对 CW+2Opt 进一步节约的里程（米）
    double alns_vs_cw_saved_pct = 0.0;  // ALNS 相对 CW+2Opt 进一步节约的百分比（%）
    double time_saved_sec = 0.0;        // ALNS 相对贪心基准节约的活跃时长（秒）
    double time_saved_pct = 0.0;        // ALNS 相对贪心基准节约的时长百分比（%）
    double battery_saved_pct = 0.0;     // ALNS 相对贪心基准节约的能耗百分比（%）
    std::vector<TierSummary> tiers;     // 三档算法的横向对比表
};

/// 调用 compare_algorithms 后返回的完整三档仿真及对比打包结果
struct ComparisonResult {
    SimulationResult alns;       // 第 3 档旗舰结果（ALNS + 跨车协同）
    SimulationResult optimized;  // 第 2 档结果（极角扫描 + CW 节约 + 局部搜索）
    SimulationResult greedy;     // 第 1 档基准结果（最小堆贪心最近邻）
    ComparisonMetrics comparison;// 三档之间的量化节距/省时/省电对比指标
};

}  // namespace courier
