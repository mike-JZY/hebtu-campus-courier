#include "courier/algo/validator.hpp"

#include <algorithm>  // std::min、std::max 等算法函数
#include <cmath>      // std::floor、std::abs 等数学函数
#include <iomanip>    // 格式化输出工具（预留）
#include <set>        // std::set：用于站点去重与包裹 ID 重复审计
#include <sstream>    // 字符串流工具（预留）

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
    // 若候选访问序列为空，且不是合法的“跨中心空驶调拨支援”，则无行程可建，直接返回 std::nullopt
    if (visit_sequence.empty() && !(allow_empty_reposition && start_depot != end_depot)) {
        return std::nullopt;
    }

    // 跨中心发车前瞻底线检查：即使中途一站都不停，也必须确保有足够电量从起点直抵终点充电桩
    if (start_depot != end_depot) {
        // 查询两快递中心间的最短真实物理距离
        double direct_dist = campus_map.get_distance(start_depot, end_depot);
        // 减去 1e-9 作为浮点运算容差，若抵达终点后电量低于安全保留阈值则放弃该行程
        if (start_battery - calc_drive_battery(direct_dist, config) <
            config.battery_safety_margin - 1e-9) {
            return std::nullopt;
        }
    }

    /// 局部结构体：记录已通过容量与电量双重检验的单个中途停靠站点及其装卸包裹清单
    struct CommittedStop {
        int sid;                    // 已确认停靠的客户站点 ID
        std::vector<Parcel> deliv;  // 本站确定卸下的派送包裹列表
        std::vector<Parcel> pick;   // 本站确定装载的揽收包裹列表
    };

    // ---- 第一阶段：前瞻扫描与动态修剪（逐站决定“去不去”以及“装卸多少件”） ----
    std::vector<CommittedStop> committed;  // 已确认接入本趟行程的停靠站点序列
    int prefix_peak_load = 0;              // VRPSPD 不变量 1：已确认前缀（发车至当前末站）的全程车载峰值件数
    int cur_picked_total = 0;              // VRPSPD 不变量 2：截至当前末站已累计装车的揽收包裹总数
    int cur_node = start_depot;            // 车辆当前所处站点（初始在发车快递中心）
    double used_battery_so_far = 0.0;      // 从发车起到离开 cur_node 累计消耗的电量百分比
    std::set<int> visited_set;             // 已接入站点集合，防止候选序列中出现重复站点

    // 按调度器给出的访问顺序逐站检验能否接入
    for (int sid : visit_sequence) {
        // 跳过重复站点以及快递中心节点（0=国培中心、1=启智园不作为中途客户停靠点）
        if (visited_set.count(sid) != 0 || sid == 0 || sid == 1) continue;
        // 在待派送包裹池与待揽收包裹池中查找站点 sid 的包裹列表
        auto dit = delivery_pool.find(sid);
        auto pit = pickup_pool.find(sid);
        // 提取当前站点可用的待派送件数和待揽收件数（未找到时记为 0）
        int avail_d_cnt = (dit != delivery_pool.end()) ? static_cast<int>(dit->second.size()) : 0;
        int avail_p_cnt = (pit != pickup_pool.end()) ? static_cast<int>(pit->second.size()) : 0;
        // 该站点既无派送件也无揽收件，无需停靠
        if (avail_d_cnt == 0 && avail_p_cnt == 0) continue;

        // [VRPSPD 动态容量核心公式 1] 本站最多可追加的派送件：受“车厢上限 - 前缀峰值载重”约束
        int max_d = std::min(avail_d_cnt, config.max_capacity - prefix_peak_load);
        // [VRPSPD 动态容量核心公式 2] 本站最多可装载的揽收件：卸完派送件后车上只剩 cur_picked_total，故受“车厢上限 - 累计已揽收数”约束
        int max_p = std::min(avail_p_cnt, config.max_capacity - cur_picked_total);
        // 若受车厢容量限制既不能送也不能取，则跳过该站
        if (max_d <= 0 && max_p <= 0) continue;

        // [返航安全电量前瞻] 查询两段关键物理距离：当前站 -> sid，以及 sid -> 终点充电中心
        double dist_to_s = campus_map.get_distance(cur_node, sid);
        double dist_s_to_end = campus_map.get_distance(sid, end_depot);
        // 换算对应的去程行驶耗电与返航行驶耗电
        double drive_bat_to_s = calc_drive_battery(dist_to_s, config);
        double drive_bat_back = calc_drive_battery(dist_s_to_end, config);

        // 计算扣除“安全电量底线 + 之前已耗电 + 去 sid 耗电 + 从 sid 返航耗电”后，留给本站停靠装卸的剩余电量预算
        double rem_for_stop =
            start_battery - config.battery_safety_margin - used_battery_so_far - drive_bat_to_s -
            drive_bat_back;
        // 连往返行驶电量都不够，不能访问该站（继续尝试后续可能更顺路/更近的站点）
        if (rem_for_stop < 0.0) continue;

        // 计算在该站至少装卸 1 件包裹所需的最低停靠待机电量（固定停车耗时 + 1 件装卸耗时）
        double min_stop_bat =
            calc_idle_battery(config.stop_overhead_sec + config.handling_sec_per_parcel, config);
        // 剩余电量预算不足以支撑哪怕 1 件包裹的停靠装卸，跳过该站
        if (rem_for_stop < min_stop_bat - 1e-9) continue;

        // 由可用待机电量预算反推本站允许的最长停靠秒数（分母用 std::max(1e-9, ...) 防止除零）
        double max_stop_sec_allowed =
            (rem_for_stop / std::max(1e-9, config.idle_battery_per_min)) * 60.0;
        // 扣除固定停靠时间开销，得到可用于实际搬运包裹的净作业秒数（+1e-9 补偿浮点舍入误差）
        double avail_handling_sec = max_stop_sec_allowed - config.stop_overhead_sec + 1e-9;
        // 净作业时间不足搬运 1 件包裹则跳过
        if (avail_handling_sec < config.handling_sec_per_parcel) continue;
        // 向下取整（std::floor）得到电量预算允许本站装卸的最大总件数
        int max_items_by_bat =
            static_cast<int>(std::floor(avail_handling_sec / config.handling_sec_per_parcel));
        // 防御性判断：件数上限 <= 0 则跳过
        if (max_items_by_bat <= 0) continue;

        // 在电量与容量双重约束下分配实际装卸件数：优先完成派送，剩余电量名额再用于揽收
        int take_d = std::min(max_d, max_items_by_bat);
        int take_p = std::min(max_p, max_items_by_bat - take_d);
        // 若最终实际可作业件数为 0，跳过该站
        if (take_d <= 0 && take_p <= 0) continue;

        // 按池中原有顺序截取前 take_d 件待派送包裹
        std::vector<Parcel> deliv_taken;
        if (take_d > 0 && dit != delivery_pool.end()) {
            deliv_taken.assign(dit->second.begin(), dit->second.begin() + take_d);
        }
        // 按池中原有顺序截取前 take_p 件待揽收包裹
        std::vector<Parcel> pick_taken;
        if (take_p > 0 && pit != pickup_pool.end()) {
            pick_taken.assign(pit->second.begin(), pit->second.begin() + take_p);
        }

        // 计算本次确认装卸件数对应的精确停靠耗时与待机耗电
        double stop_sec = calc_stop_time(take_d, take_p, config);
        double stop_bat = calc_idle_battery(stop_sec, config);

        // [更新 VRPSPD 动态容量不变量]
        if (!committed.empty()) {
            // 新加入的 take_d 件派送包裹从发车起就在车上，使先前所有停靠前后的载重整体上移 take_d，故前缀峰值同步 +take_d
            prefix_peak_load += take_d;
        } else {
            // 若是第一个停靠站，发车瞬间车上恰好只装载了这 take_d 件派送包裹
            prefix_peak_load = take_d;
        }
        // 到达本站先卸完 take_d 再装上 take_p，此时车上所有派送件均已卸清，车内载重等于新的累计揽收量 cur_picked_total
        cur_picked_total += take_p;
        // 将“卸后揽收完成时的载重”纳入全程峰值载重不变量
        prefix_peak_load = std::max(prefix_peak_load, cur_picked_total);

        // 累加截至离开本站时的实际耗电量（注意：不包含刚才前瞻预留的返航耗电，因车辆还可能继续访问下一站）
        used_battery_so_far += drive_bat_to_s + stop_bat;
        // 推进车辆逻辑位置到当前站点 sid
        cur_node = sid;
        // 标记该站点已访问，防止后续重复处理
        visited_set.insert(sid);
        // 使用 std::move 将包裹列表零拷贝移入已确认停靠序列
        committed.push_back(CommittedStop{sid, std::move(deliv_taken), std::move(pick_taken)});
    }

    // 若修剪后没有任何有效停靠站，且不属于允许的跨中心空驶调拨，则返回 std::nullopt 表示行程无效
    if (committed.empty() && !(allow_empty_reposition && start_depot != end_depot)) {
        return std::nullopt;
    }

    // 汇总全趟实际确认的派送总件数与揽收总件数
    int total_deliv = 0, total_pick = 0;
    for (const auto& c : committed) {
        total_deliv += static_cast<int>(c.deliv.size());
        total_pick += static_cast<int>(c.pick.size());
    }

    // ---- 第二阶段：基于已确认站点序列正向精确仿真，生成完整时刻表、电量曲线与道路轨迹 ----
    std::vector<TripStop> stops;
    // 预分配容量：1 个起点 + committed.size() 个中途站 + 1 个终点
    stops.reserve(committed.size() + 2);

    // 初始化正向回放的实时仿真状态变量
    double now_sec = start_time_sec;   // 当前仿真时钟（秒）
    double now_bat = start_battery;    // 当前实时剩余电量（%）
    int onboard_deliv = total_deliv;   // 车上剩余待派送件数（发车时全趟派送件一次性装车）
    int onboard_pick = 0;              // 车上已揽收件数（发车时为 0）
    int peak_load = onboard_deliv;     // 实测全程峰值载重（初值为发车时的派送件总数）
    double total_dist = 0.0, total_drive_sec = 0.0, total_stop_sec = 0.0;  // 里程、行驶时长、停靠时长累计器

    // 构造起点（发车快递中心）停靠记录
    TripStop start_stop;
    start_stop.station_id = start_depot;                               // 起点站 ID
    start_stop.station_name = campus_map.get_station_name(start_depot);// 起点站中文名
    start_stop.role = "start";                                         // 节点角色标记为发车起点
    start_stop.arrive_time_sec = now_sec;                              // 起点到达与发车时刻一致
    start_stop.depart_time_sec = now_sec;
    start_stop.onboard_delivery_after = onboard_deliv;                 // 发车离站时车上携带的派送件总数
    start_stop.onboard_pickup_after = onboard_pick;                    // 发车离站时车上揽收件为 0
    start_stop.battery_arrive = now_bat;                               // 起点初始电量
    start_stop.battery_depart = now_bat;
    start_stop.road_path_nodes = {start_depot};                        // 起点轨迹仅含自身节点
    stops.push_back(std::move(start_stop));                            // 移动压入停靠表

    // 逐站模拟车辆驶往每个已确认客户站点的行驶与装卸过程
    int prev_sid = start_depot;
    for (const auto& c : committed) {
        // 查询本段真实物理里程（用于耗电核算）、含拥堵有效代价（用于行驶耗时）以及完整道路节点序列
        double dist_m = campus_map.get_distance(prev_sid, c.sid);
        double eff_cost = campus_map.get_effective_cost(prev_sid, c.sid);
        std::vector<int> path_nodes = campus_map.get_path_nodes(prev_sid, c.sid);
        // 拥堵会通过放大 eff_cost 体现为行驶耗时变长（等效降速）
        double drive_sec = eff_cost / config.speed_mps;
        // 行驶耗电严格按真实物理里程 dist_m 核算
        double drive_bat = calc_drive_battery(dist_m, config);

        // 推进时钟与电量至抵达当前站点的瞬间
        double arrive_sec = now_sec + drive_sec;
        double arrive_bat = now_bat - drive_bat;

        // 计算本站装卸停靠时长与停靠待机耗电
        int d_cnt = static_cast<int>(c.deliv.size());
        int p_cnt = static_cast<int>(c.pick.size());
        double stop_sec = calc_stop_time(d_cnt, p_cnt, config);
        double stop_bat = calc_idle_battery(stop_sec, config);

        // 先以“到站卸件前”的车载总数更新实测峰值载重
        peak_load = std::max(peak_load, onboard_deliv + onboard_pick);
        // 执行本站作业：先卸派送件，再装揽收件
        onboard_deliv -= d_cnt;
        onboard_pick += p_cnt;
        // 再以“离站装件后”的车载总数更新实测峰值载重
        peak_load = std::max(peak_load, onboard_deliv + onboard_pick);

        // 推进时钟与电量至离开当前站点的瞬间
        double depart_sec = arrive_sec + stop_sec;
        double depart_bat = arrive_bat - stop_bat;

        // 组装当前客户站点的详细停靠记录 TripStop
        TripStop vst;
        vst.station_id = c.sid;
        vst.station_name = campus_map.get_station_name(c.sid);
        vst.role = "visit";                                   // 标记为中途业务停靠站
        vst.arrive_time_sec = arrive_sec;
        vst.depart_time_sec = depart_sec;
        vst.delivered_count = d_cnt;
        vst.picked_count = p_cnt;
        // 记录具体派送与揽收的包裹 ID 列表，供前端详情展示及 audit_trip_plan 核验
        for (const auto& p : c.deliv) vst.delivered_ids.push_back(p.parcel_id);
        for (const auto& p : c.pick) vst.picked_ids.push_back(p.parcel_id);
        vst.onboard_delivery_after = onboard_deliv;
        vst.onboard_pickup_after = onboard_pick;
        vst.battery_arrive = arrive_bat;
        vst.battery_depart = depart_bat;
        vst.dist_from_prev_m = dist_m;
        vst.drive_sec_from_prev = drive_sec;
        vst.stop_sec = stop_sec;
        vst.road_path_nodes = std::move(path_nodes);          // 移动道路节点轨迹，避免 vector 深拷贝
        stops.push_back(std::move(vst));

        // 累加全趟统计指标，并更新下一步迭代的前驱状态
        total_dist += dist_m;
        total_drive_sec += drive_sec;
        total_stop_sec += stop_sec;
        now_sec = depart_sec;
        now_bat = depart_bat;
        prev_sid = c.sid;
    }

    // ---- 第三阶段：模拟从末站（或空驶起点）返航至终点快递中心 end_depot ----
    double ret_dist = campus_map.get_distance(prev_sid, end_depot);
    double ret_eff_cost = campus_map.get_effective_cost(prev_sid, end_depot);
    std::vector<int> ret_path = campus_map.get_path_nodes(prev_sid, end_depot);
    // 计算返航段行驶时长（含拥堵影响）与返航行驶耗电（按物理距离）
    double ret_drive_sec = ret_eff_cost / config.speed_mps;
    double ret_drive_bat = calc_drive_battery(ret_dist, config);

    // 计算抵达终点快递中心时刻及最终剩余电量
    double end_arrive_sec = now_sec + ret_drive_sec;
    double end_bat = now_bat - ret_drive_bat;
    // 若沿途揽收了寄件，回到快递中心后需将揽收包裹卸下入库（因已到充电桩位置，卸货不扣待机电量）
    double end_unload_sec =
        (total_pick > 0) ? static_cast<double>(total_pick) * config.handling_sec_per_parcel : 0.0;
    // 车辆完成卸货并可正式进入充电/下一趟待命的时刻
    double end_depart_sec = end_arrive_sec + end_unload_sec;

    // 构造终点快递中心停靠记录
    TripStop end_stop;
    end_stop.station_id = end_depot;
    end_stop.station_name = campus_map.get_station_name(end_depot);
    end_stop.role = "end";                                    // 节点角色标记为返航终点
    end_stop.arrive_time_sec = end_arrive_sec;
    end_stop.depart_time_sec = end_depart_sec;
    end_stop.battery_arrive = end_bat;
    end_stop.battery_depart = end_bat;                        // 抵达中心即接入电源，不额外扣减电量
    end_stop.dist_from_prev_m = ret_dist;
    end_stop.drive_sec_from_prev = ret_drive_sec;
    end_stop.stop_sec = end_unload_sec;
    end_stop.road_path_nodes = std::move(ret_path);
    stops.push_back(std::move(end_stop));

    // 将返航段里程、行驶耗时与终点卸货耗时计入全趟总计
    total_dist += ret_dist;
    total_drive_sec += ret_drive_sec;
    total_stop_sec += end_unload_sec;

    // 生成面向用户展示的跨中心调度说明备注（同中心往返时为空字符串）
    std::string note;
    if (committed.empty() && start_depot != end_depot) {
        // 无包裹的纯跨中心运力调拨
        note = "跨中心空驶调拨支援(" + campus_map.get_station_name(start_depot) + "->" +
               campus_map.get_station_name(end_depot) + ")";
    } else if (start_depot != end_depot) {
        // 跨中心顺路取送：从 A 中心出发派送 A 中心包裹，同时顺路揽收寄往 B 中心的寄件并回 B 中心充电
        note = "跨中心取送(" + campus_map.get_station_name(start_depot) + "发->回" +
               campus_map.get_station_name(end_depot) + "，沿途揽收" +
               campus_map.get_station_name(end_depot) + "寄件)";
    }

    // 封装最终的 TripPlan 结构体并返回（隐式包装为 std::optional<TripPlan>）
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
    plan.stops = std::move(stops);                            // 移动停靠记录数组，避免拷贝
    plan.algorithm = algorithm;
    plan.note = std::move(note);                              // 移动备注字符串
    return plan;
}

/**
 * 独立黑盒审计器：不依赖调度器内部状态，直接按物理定律与任务书硬约束对 TripPlan 做全量交叉验证。
 * 只要有任何一项违规即向 errors 追加中文诊断信息；返回空列表代表该行程 100% 合规。
 */
std::vector<std::string> audit_trip_plan(
    const TripPlan& trip,
    const std::map<int, Parcel>& parcel_lookup,
    const CampusMap& campus_map,
    const SimConfig& config
) {
    std::vector<std::string> errors;
    // [审计项 1] 行程停靠序列结构检查：必须非空，且首站为 "start"、末站为 "end"
    if (trip.stops.empty() || trip.stops.front().role != "start" || trip.stops.back().role != "end") {
        errors.push_back("行程缺少起点或终点停靠记录");
        // 首尾结构已损坏，后续逐站审计无法继续，直接提前返回
        return errors;
    }
    // [审计项 2] 首末站 ID 与行程头声明的发车中心/返航中心一致性检查
    if (trip.stops.front().station_id != trip.start_depot) errors.push_back("起点站不一致");
    if (trip.stops.back().station_id != trip.end_depot) errors.push_back("终点站不一致");

    // 初始化独立复算所需的追踪状态
    std::set<int> seen_pids;           // 本趟已出现过的包裹 ID 集合，用于查重
    int cur_deliv = trip.total_delivered; // 独立模拟车上剩余待派送件数（发车时应等于全趟总派送数）
    int cur_pick = 0;                     // 独立模拟车上当前已揽收件数（发车时为 0）
    // [审计项 3] 发车初始装载量不得超过车辆最大载重上限
    if (cur_deliv > config.max_capacity) {
        errors.push_back("发车初始派送件超载");
    }

    int observed_peak = cur_deliv;        // 独立观测到的全过程真实峰值载重
    double bat = trip.start_battery;      // 独立递推复算的实时剩余电量（%）
    double prev_depart = trip.start_time_sec; // 前一站离开时刻（用于检查时间单调递增）
    int prev_sid = trip.start_depot;          // 前一站站点 ID

    // 从第 2 条记录（idx = 1）开始逐站向后复核每一段行驶与停靠
    for (std::size_t idx = 1; idx < trip.stops.size(); ++idx) {
        const TripStop& stop = trip.stops[idx];
        // [审计项 4] 时刻表单调性检查：到达时刻 >= 上站离站时刻，且本站离站时刻 >= 到达时刻（允许 1e-4 秒浮点误差）
        if (stop.arrive_time_sec + 1e-4 < prev_depart || stop.depart_time_sec + 1e-4 < stop.arrive_time_sec) {
            errors.push_back("时刻表时间单调性异常");
        }
        // [审计项 5] 路段物理里程核算：与当前路网最短路真实距离比对，误差不得超过 0.1 米
        double expected_dist = campus_map.get_distance(prev_sid, stop.station_id);
        if (std::abs(stop.dist_from_prev_m - expected_dist) > 0.1) {
            errors.push_back("路段距离不匹配");
        }
        // [审计项 6] 道路节点轨迹起终点连续性检查：轨迹必须非空且首尾严格衔接 prev_sid 与当前站
        if (stop.road_path_nodes.empty() || stop.road_path_nodes.front() != prev_sid ||
            stop.road_path_nodes.back() != stop.station_id) {
            errors.push_back("路段轨迹起终点异常");
        }
        // [审计项 7] 动态封路零违规检查：逐条检查轨迹经过的相邻边是否踩入 blocked_edges()
        for (std::size_t k = 1; k < stop.road_path_nodes.size(); ++k) {
            if (campus_map.blocked_edges().count(
                    make_edge_key(stop.road_path_nodes[k - 1], stop.road_path_nodes[k])) != 0) {
                errors.push_back("轨迹违规穿过封闭路段");
            }
        }

        // 独立扣除本段真实物理行驶耗电
        bat -= calc_drive_battery(expected_dist, config);

        // 仅对中途业务站点（role == "visit"）核验包裹业务归属、动态载重变化与停靠待机耗电
        if (stop.role == "visit") {
            // [审计项 8] 逐件核验本站派送包裹
            for (int pid : stop.delivered_ids) {
                // 检查同一包裹是否在本趟被重复派送
                if (seen_pids.count(pid) != 0) errors.push_back("包裹重复派送");
                seen_pids.insert(pid);
                // 在全局包裹档案表查验：包裹存在 + 类型为派送件(0) + 归属中心 == 发车中心 + 目标站 == 当前站
                auto pit = parcel_lookup.find(pid);
                if (pit == parcel_lookup.end() || pit->second.parcel_type != 0 ||
                    pit->second.center_id != trip.start_depot ||
                    pit->second.station_id != stop.station_id) {
                    errors.push_back("派送包裹归属不匹配");
                }
            }
            // [审计项 9] 逐件核验本站揽收包裹（含跨中心揽收硬约束）
            for (int pid : stop.picked_ids) {
                // 检查同一包裹是否重复揽收
                if (seen_pids.count(pid) != 0) errors.push_back("包裹重复揽收");
                seen_pids.insert(pid);
                // 核心跨中心规则：包裹类型为揽收件(1)、所在站 == 当前站，且其寄往中心必须严格等于本次返航终点 end_depot
                auto pit = parcel_lookup.find(pid);
                if (pit == parcel_lookup.end() || pit->second.parcel_type != 1 ||
                    pit->second.center_id != trip.end_depot ||
                    pit->second.station_id != stop.station_id) {
                    errors.push_back("揽收包裹未绑定终点中心");
                }
            }

            // [审计项 10] 动态载重全过程检查（VRPSPD 不变量独立复核）
            // 1) 到站卸件前的车内总件数不得超载
            if (cur_deliv + cur_pick > config.max_capacity) errors.push_back("到站前超载");
            observed_peak = std::max(observed_peak, cur_deliv + cur_pick);
            // 2) 卸下本站派送件，校验剩余派送件不会变为负数
            cur_deliv -= static_cast<int>(stop.delivered_ids.size());
            if (cur_deliv < 0) errors.push_back("卸件数超过车上剩余派送件");
            // 3) 装上本站揽收件，校验装件后车内总件数不得超载
            cur_pick += static_cast<int>(stop.picked_ids.size());
            if (cur_deliv + cur_pick > config.max_capacity) errors.push_back("揽收后超载");
            observed_peak = std::max(observed_peak, cur_deliv + cur_pick);

            // 独立复算本站装卸停靠耗时，并扣除相应停靠待机电量
            double expected_stop_sec = calc_stop_time(
                static_cast<int>(stop.delivered_ids.size()),
                static_cast<int>(stop.picked_ids.size()),
                config
            );
            bat -= calc_idle_battery(expected_stop_sec, config);
        }
        // 推进前一站离站时刻与站点 ID，进入下一段审计
        prev_depart = stop.depart_time_sec;
        prev_sid = stop.station_id;
    }

    // [审计项 11] 核对独立观测到的峰值载重与行程报告的 peak_load 是否严格一致
    if (observed_peak != trip.peak_load) errors.push_back("峰值载重记录与实测不一致");

    // [审计项 12] 核对返航终点后所有发车派送件是否已 100% 卸清
    if (cur_deliv != 0) errors.push_back("返航后仍有未卸派送件");
    // [审计项 13] 核对返航抵达终点充电桩时的独立复算电量是否守住安全保留阈值（允许 1e-4 容差）
    if (bat < config.battery_safety_margin - 1e-4) errors.push_back("返航电量低于安全保留阈值");
    // [审计项 14] 核对独立复算电量与行程记录的 end_battery 偏差是否在 0.05% 以内
    if (std::abs(bat - trip.end_battery) > 0.05) errors.push_back("电量核算存在偏差");
    // 返回所有发现的违规项（空 vector 即代表全部 14 项审计 100% 通过）
    return errors;
}

}  // namespace courier
