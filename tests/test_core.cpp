/**
 * @file test_core.cpp
 * @brief 核心数据结构、A* 寻路、动态封路/拥堵、三算法对比、15 组数据集独立审计与 JSON 编解码单测。
 */

#include <cmath>       // std::abs 等浮点数绝对值与数学函数
#include <filesystem>  // C++17 标准文件系统路径与临时文件清理
#include <iomanip>     // std::setw / std::setprecision / std::showpos 等表格格式化输出控制符
#include <iostream>    // std::cout / std::cerr 控制台标准输出与错误流
#include <map>         // std::map 有序键值对，用于按包裹 ID 快速查表审计
#include <set>         // std::set 有序集合，用于检测包裹是否被重复派送或重复揽收
#include <stdexcept>   // std::runtime_error / std::exception 异常类型
#include <string>      // std::string 字符串类
#include <utility>     // std::pair / std::move 工具函数
#include <vector>      // std::vector 动态数组

#include "courier/core/campus_map.hpp"               // 校园双层路网、A*/Dijkstra 寻路与动态封路/拥堵事件
#include "courier/ds/adjacency_list_graph.hpp"  // 纯手写指针链表邻接表图、Dijkstra 与 A*
#include "courier/ds/array_stack.hpp"           // 纯手写动态扩容顺序栈 ArrayStack
#include "courier/ds/circular_queue.hpp"        // 纯手写动态扩容循环队列 CircularQueue
#include "courier/ds/merge_sort.hpp"            // 纯手写稳定归并排序 merge_sort
#include "courier/ds/min_heap.hpp"              // 纯手写二叉最小堆 MinHeap
#include "courier/core/io_manager.hpp"               // 测试集扫描、包裹文件/文本解析与工程根目录定位
#include "courier/server/json_codec.hpp"       // 手写递归下降 JSON 解析器与响应 JSON 序列化器
#include "courier/core/models.hpp"           // 包裹、配置、行程与汇总结果等领域数据模型
#include "courier/algo/planner.hpp"          // 单算法调度与三算法阶梯对比（Greedy / CW+2Opt / ALNS）
#include "courier/algo/validator.hpp"        // 独立行程约束审计器（核查载重、电量、时间与拓扑红线）

#ifdef _WIN32          // 仅在 Windows 平台编译控制台编码相关头文件
#ifndef NOMINMAX       // 防止 Windows.h 定义的 min/max 宏与 std::min/std::max 冲突
#define NOMINMAX
#endif
#include <windows.h>   // 提供 SetConsoleOutputCP(CP_UTF8) 以正常显示中文日志
#endif

// 匿名命名空间：其中的辅助函数与测试函数仅在本编译单元（test_core.cpp）内可见，避免符号污染
namespace {

// 为 std::filesystem 起简短别名 fs，简化路径拼接与文件操作写法
namespace fs = std::filesystem;

// 轻量级测试断言函数：当条件 cond 为假时抛出带中文错误说明的 runtime_error，立即中止测试
void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("断言失败: " + msg);
}

/**
 * @brief [测试套件 1/6] 验证纯手写数据结构（顺序栈、循环队列、最小堆、稳定归并排序、邻接表图与 A*）及递归下降 JSON 解析器。
 */
void test_handcrafted_data_structures_and_json() {
    std::cout << "[1/6] 验证纯手写数据结构（顺序栈、循环队列、最小堆、稳定归并排序、邻接表图、A*）与 JSON 解析器...\n";

    // ---------- 1.1 ArrayStack：后进先出(LIFO) + 自动扩容 + 深拷贝构造 + std::move 移动语义 ----------
    courier::ArrayStack<int> st;
    // 连续压入 9 个整数，触发底层动态数组扩容
    for (int x : {10, 20, 30, 40, 50, 60, 70, 80, 90}) st.push(x);
    // 调用拷贝构造函数深拷贝一份栈对象
    courier::ArrayStack<int> st_copy = st;
    // 通过 std::move 将 st_copy 转为右值引用，触发移动构造函数接管内部资源
    courier::ArrayStack<int> st_moved = std::move(st_copy);
    // 断言移动后的栈元素个数为 9 且栈顶元素为最后压入的 90
    require(st_moved.size() == 9 && st_moved.peek() == 90, "ArrayStack 扩容或移动语义异常");
    // 依次出栈并记录顺序，验证是否严格满足后进先出（LIFO）
    std::vector<int> popped;
    while (!st_moved.is_empty()) popped.push_back(st_moved.pop());
    require(popped == std::vector<int>({90, 80, 70, 60, 50, 40, 30, 20, 10}), "ArrayStack LIFO 异常");

    // ---------- 1.2 CircularQueue：环形缓冲区指针回绕与动态扩容 ----------
    // 初始容量设为 4，便于在少量入队/出队操作中快速触发队尾回绕与自动扩容
    courier::CircularQueue<int> q(4);
    for (int x = 1; x <= 24; ++x) {
        q.enqueue(x);
        // 每入队 3 次就出队 1 次（共出队 8 次：弹出 1..8），(void) 显式忽略返回值避免编译器告警
        if (x % 3 == 0) (void)q.dequeue();
    }
    // 构造理论残留队列 [9, 10, ..., 24] 并与实际导出结果比对
    std::vector<int> expected_q;
    for (int x = 9; x <= 24; ++x) expected_q.push_back(x);
    require(q.to_vector() == expected_q, "CircularQueue 环绕扩容异常");

    // ---------- 1.3 MinHeap：小顶堆弹出升序性与重复元素处理 ----------
    courier::MinHeap<int> h;
    // 故意插入乱序且包含重复值 7 和 0 的测试序列
    for (int v : {42, 7, 19, 3, 99, 7, 1, 25, 0, 13}) h.push(v);
    std::vector<int> heap_out;
    // 不断弹出堆顶最小值，结果应严格非递减有序且保留重复的 7
    while (!h.is_empty()) heap_out.push_back(h.pop());
    require(heap_out == std::vector<int>({0, 1, 3, 7, 7, 13, 19, 25, 42, 99}), "MinHeap 异常");

    // ---------- 1.4 merge_sort：验证归并排序的稳定性（相等键值的相对先后次序不变） ----------
    // Pair::first 为排序键，Pair::second 为标记原始次序的字母
    using Pair = std::pair<int, std::string>;
    std::vector<Pair> pairs = {{2, "a"}, {1, "b"}, {2, "c"}, {1, "d"}, {0, "e"}};
    // 传入仅比较 first 的 lambda 比较器执行手写归并排序
    auto sorted_pairs = courier::merge_sort(pairs, [](const Pair& a, const Pair& b) { return a.first < b.first; });
    // 断言键为 1 时 "b" 仍在 "d" 之前、键为 2 时 "a" 仍在 "c" 之前，证明排序稳定
    require(sorted_pairs == std::vector<Pair>({{0, "e"}, {1, "b"}, {1, "d"}, {2, "a"}, {2, "c"}}), "merge_sort 不稳定");

    // ---------- 1.5 AdjacencyListGraph：邻接表无向带权图上的 Dijkstra 与 A* 最短路验证 ----------
    courier::AdjacencyListGraph g;
    // 构造 4 节点小图：直达边 0-1 权值为 4，而经由 2 绕行 0-2-1 权值仅为 1+2=3
    g.add_undirected_edge(0, 1, 4.0);
    g.add_undirected_edge(0, 2, 1.0);
    g.add_undirected_edge(2, 1, 2.0);
    g.add_undirected_edge(1, 3, 1.0);
    // 从源点 0 运行 Dijkstra 算法求单源最短路
    auto dres = g.dijkstra(0);
    // 0 -> 2 -> 1 -> 3 总权值应为 1+2+1 = 4.0（浮点比较采用 1e-9 容差）
    require(std::abs(dres.dist.at(3) - 4.0) < 1e-9, "Dijkstra 最短距异常");
    // 通过前驱表回溯完整路径，断言与预期节点序列一致
    require(courier::AdjacencyListGraph::reconstruct_path(dres.prev, 0, 3) == std::vector<int>({0, 2, 1, 3}), "路径回溯异常");
    // 以零启发函数 h(u, goal)=0 运行 A*（此时退化为与 Dijkstra 等价的可采纳搜索），核对代价与路径
    auto ares = g.a_star(0, 3, [](int, int) { return 0.0; });
    require(std::abs(ares.cost - 4.0) < 1e-9 && ares.path == std::vector<int>({0, 2, 1, 3}), "A* 路径异常");

    // ---------- 1.6 手写递归下降 JSON 解析器单测（含中文 Unicode 转义、嵌套数组、布尔与浮点数） ----------
    // R"(...)" 为 C++11 原始字符串字面量，避免内部引号和反斜杠需要双重转义
    auto jv = courier::parse_json(
        R"({"preset":"jinwei_closed","speed":4.5,"ok":true,"blocked":[[104,105],[106,107]],"cn":"\u56fd\u57f9"})"
    );
    // 依次校验字符串、浮点数、布尔值字段的解析结果
    require(jv.get_string("preset") == "jinwei_closed", "JSON 字符串解析异常");
    require(std::abs(jv.get_double("speed") - 4.5) < 1e-9, "JSON 浮点数解析异常");
    require(jv.get_bool("ok") == true, "JSON 布尔解析异常");
    // 校验 \u56fd\u57f9 是否被正确解码为 UTF-8 中文字符串 "国培"
    require(jv.get_string("cn") == "国培", "JSON \\uXXXX 中文转义解码异常");
    // 校验二维嵌套数组 "blocked" 存在、类型为数组且包含 2 个子元素
    const auto* blk = jv.find("blocked");
    require(blk != nullptr && blk->is_array() && blk->arr_val.size() == 2, "JSON 嵌套数组解析异常");

    std::cout << "  -> 基础数据结构、A* 与递归下降 JSON 解析器全部通过！\n";
}

/**
 * @brief [测试套件 2/6] 验证校园双层路网拓扑规模、零穿楼合法性、A* 剪枝效果以及动态封路/割边保护/拥堵加权。
 * @param cm 只读常引用（const&）传入默认校园路网对象，避免拷贝整张图与距离矩阵
 */
void test_campus_map_astar_and_dynamic_roads(const courier::CampusMap& cm) {
    std::cout << "[2/6] 验证 24 站点双层路网、零穿楼拓扑、A* 剪枝率及动态封路/拥堵绕行...\n";
    // 校验路网基础规模：24 个业务站点、39 个道路交叉口（总节点 63 - 24 = 39）、75 条无向道路边
    require(cm.station_ids().size() == 24, "站点数不为 24");
    require(cm.nodes().size() - cm.station_ids().size() == 39, "交叉口数不为 39");
    require(cm.edges().size() == 75, "无向边数不为 75");
    // 遍历每条边，确保不存在长度为 0 或极短（<=1m）的退化边
    for (const auto& e : cm.edges()) {
        require(e.weight > 1.0, "发现零长或异常短的退化道路边");
    }

    // 穷举全部 24×24 站点对，验证全连通性与“零穿楼”双层路网拓扑约束
    for (int u : cm.station_ids()) {
        for (int v : cm.station_ids()) {
            // 任意两站点间最短距必须非负且处于合理校园尺度（<5000m）内
            require(cm.get_distance(u, v) >= 0.0 && cm.get_distance(u, v) < 5000.0, "距离异常");
            // 取出 u 到 v 的完整底层节点路径，检查所有中间经过的节点（剔除起终点 u、v）
            auto path = cm.get_path_nodes(u, v);
            for (std::size_t k = 1; k + 1 < path.size(); ++k) {
                // 中间节点绝不能是业务站点（楼宇），只能是道路交叉口，杜绝“穿楼走捷径”
                require(!cm.nodes().at(path[k]).is_station, "发现穿楼捷径");
            }
        }
    }

    // 在典型长距站点对上对比 A*（欧氏距离启发）与 Dijkstra：要求最短距 100% 一致且剪枝率超过 30%
    auto bm = cm.benchmark_dijkstra_vs_astar();
    require(bm.exact_match && bm.pruned_pct > 30.0, "A* 一致性或剪枝率未达标");
    std::cout << "  -> A* vs Dijkstra 100% 精确一致！扩展节点 " << bm.total_astar_expanded
              << " vs " << bm.total_dijkstra_expanded << "（平均剪枝 " << std::fixed
              << std::setprecision(1) << bm.pruned_pct << "%）\n";

    // 验证预设“津卫路施工封闭”：应成功生效 2 条封路边，且没有被割边保护驳回的边
    auto jinwei = courier::find_road_event_preset("jinwei_closed");
    courier::CampusMap cm_closed(jinwei->blocked);
    require(cm_closed.blocked_edges().size() == 2 && cm_closed.rejected_blocks().empty(), "jinwei_closed 异常");
    // 验证割边（桥边）保护：支线边 (0, 104) 是国培中心唯一出口，封闭它会导致站点孤立，因此必须被拦截拒绝
    courier::CampusMap cm_guard({{0, 104}});
    require(cm_guard.rejected_blocks().size() == 1 && cm_guard.blocked_edges().empty(), "割边保护未生效");
    // 验证预设“下课高峰图书馆小路拥堵”：传入 2.5 倍拥堵惩罚系数，核对 3 条拥堵边均已记录加权倍率
    auto lib_cong = courier::find_road_event_preset("library_congested");
    require(lib_cong.has_value(), "library_congested 预设缺失");
    courier::CampusMap cm_cong({}, lib_cong->congested, 2.5);
    require(cm_cong.edge_multipliers().size() == 3, "拥堵加权异常");
    std::cout << "  -> 双层路网、动态封路绕行、割边保护与拥堵加权全部通过！\n";
}

/**
 * @brief [测试套件 3/6] 批量运行全部 15 份测试集，执行三算法阶梯对比（Greedy vs CW+2Opt vs ALNS）并做独立硬约束审计。
 * @param project_root 工程根目录路径
 * @param cm 校园路网常引用
 */
void test_all_15_datasets_three_tiers(const fs::path& project_root, const courier::CampusMap& cm) {
    std::cout << "[3/6] 审计全部 15 份测试集（Greedy vs CW+2Opt vs ALNS+跨车协同）...\n";
    // 扫描 data/tests 目录下所有测试集文件，断言数量不少于 15 份
    auto entries = courier::list_test_files((project_root / "data" / "tests").u8string(), cm);
    require(entries.size() >= 15, "测试集不足 15 份");

    // 分别累计三档算法在全部测试集上的总行驶里程（米）
    double tot_g = 0.0, tot_cw = 0.0, tot_alns = 0.0;
    for (const auto& item : entries) {
        // 读取并解析当前测试集的包裹列表，要求零格式警告
        auto parsed = courier::load_parcels_from_file(item.filepath, cm);
        require(parsed.warnings.empty(), item.filename + " 存在解析警告");
        // 建立 parcel_id -> Parcel 映射表，供独立审计器按 ID 核对每个包裹的归属、站点与类型
        std::map<int, courier::Parcel> lookup;
        for (const auto& p : parsed.parcels) lookup[p.parcel_id] = p;

        // 构造仿真配置：单测中采用 35 次 ALNS 迭代以兼顾优化质量与测试耗时
        courier::SimConfig cfg;
        cfg.alns_iterations = 35;
        // 针对低电量返航专项测试集，将双车初始电量调低至 9% 以触发低电安全回站逻辑
        if (item.filename.find("test_10_low_battery") != std::string::npos) {
            cfg.initial_battery_xiaoshi = 9.0;
            cfg.initial_battery_xiaofan = 9.0;
        }
        // 在全天四班次模式下一次性运行三档算法对比（不落盘结转文件）
        auto cmp = courier::compare_algorithms(cm, parsed.parcels, cfg, "full_day", 0, item.filename, "", false);

        // 对 ALNS 方案逐趟运行独立审计器，并用 std::set 检查每个包裹至多被服务一次
        std::set<int> seen;
        for (const auto& trip : cmp.alns.trips) {
            // 审计动态载重 <=100、电量 >=安全底线、路径连通性、时间推演一致性等所有硬约束
            auto errs = courier::audit_trip_plan(trip, lookup, cm, cfg);
            require(errs.empty(), item.filename + " 审计失败");
            for (const auto& s : trip.stops) {
                // seen.insert(pid).second 为 false 表示该包裹 ID 已出现过，即发生重复派送或重复揽收
                for (int pid : s.delivered_ids) { require(seen.insert(pid).second, "重复派送"); }
                for (int pid : s.picked_ids) { require(seen.insert(pid).second, "重复揽收"); }
            }
        }
        // 核验包裹数量守恒：已完成数 + 未完成数 == 原始输入包裹总数（不丢单也不多单）
        require(cmp.alns.completed_parcels.size() + cmp.alns.uncompleted_parcels.size() == parsed.parcels.size(), "包裹不守恒");

        // 累加三档算法的总里程并按对齐列宽打印当前数据集的对比结果
        tot_g += cmp.greedy.summary.total_distance_m;
        tot_cw += cmp.optimized.summary.total_distance_m;
        tot_alns += cmp.alns.summary.total_distance_m;
        std::cout << "  - " << std::left << std::setw(35) << item.filename << std::right
                  << " | 贪心 " << std::setw(7) << std::fixed << std::setprecision(1) << cmp.greedy.summary.total_distance_m
                  << "m | CW+2Opt " << std::setw(7) << cmp.optimized.summary.total_distance_m
                  << "m | ALNS " << std::setw(7) << cmp.alns.summary.total_distance_m
                  << "m (节距 " << std::showpos << std::setw(5) << cmp.comparison.distance_saved_pct
                  << std::noshowpos << "%)\n";
    }
    // 计算 ALNS 相对贪心基准在全量 15 份测试集上的综合节距百分比，断言节距超过 5%
    double all_pct = (tot_g - tot_alns) / tot_g * 100.0;
    require(all_pct > 5.0, "ALNS 整体节距未超 5%");
    std::cout << "  -> 全部 15 份测试集 0 违规！总节距（ALNS vs 贪心）: " << std::showpos
              << std::setprecision(2) << all_pct << "%（较 CW+2Opt 进一步节省 "
              << std::setprecision(1) << (tot_cw - tot_alns) << std::noshowpos << "m）\n";
}

/**
 * @brief [测试套件 4/6] 验证 5 大核心业务红线：超载拆趟与结转续跑、动态边卸边装载重、跨中心取送、低电返航、双车同起点发车。
 * @param project_root 工程根目录路径
 * @param cm 校园路网常引用
 */
void test_key_business_scenarios(const fs::path& project_root, const courier::CampusMap& cm) {
    std::cout << "[4/6] 验证核心业务红线（120件拆趟结转续跑、动态载重<=100、跨中心、5%低电返航）...\n";
    // 拼接测试输入目录与临时结转文件输出目录路径
    fs::path tests_dir = project_root / "data" / "tests";
    std::string out_dir = (project_root / "data" / "output").u8string();

    // ---------- 4.1 120 件单中心超载：单波次单车满载发 100 件，剩余 20 件落盘结转并支持二次重载续跑 ----------
    auto p4 = courier::load_parcels_from_file((tests_dir / "test_04_overload_120.txt").u8string(), cm);
    // 以 single_wave 单波次模式运行并开启 save_carryover=true 落盘未完成包裹文件
    auto r4 = courier::run_simulation(cm, p4.parcels, courier::SimConfig{}, "single_wave", "alns", 0, "test_04_overload_120.txt", out_dir, true);
    require(r4.summary.newly_completed == 100 && r4.summary.uncompleted_count == 20, "test_04 拆趟异常");
    // 读取刚落盘的结转文件，重新送入调度引擎跑第二波次，断言剩余 20 件全部清空
    std::string carry_path = r4.carryover_files[0].filepath;
    auto p4_rem = courier::load_parcels_from_file(carry_path, cm);
    auto r4_w2 = courier::run_simulation(cm, p4_rem.parcels, courier::SimConfig{}, "single_wave", "alns", 0, "carry.txt", "", false);
    require(r4_w2.summary.newly_completed == 20 && r4_w2.summary.uncompleted_count == 0, "结转续跑异常");
    // 测试完成后删除临时结转文件（传入 std::error_code 避免清理失败时抛出异常）
    std::error_code ec;
    fs::remove(fs::u8path(carry_path), ec);

    // ---------- 4.2 动态载重约束（边卸边装）：单趟总服务件数可超过 100，但任意时刻车厢实时载重严格 <= 100 ----------
    auto p5 = courier::load_parcels_from_file((tests_dir / "test_05_dynamic_capacity.txt").u8string(), cm);
    auto r5 = courier::run_simulation(cm, p5.parcels, courier::SimConfig{}, "single_wave", "alns", 0, "test_05", "", false);
    int max_served = 0;
    // 统计单趟派送与揽收件数之和的最大值
    for (const auto& t : r5.trips) max_served = std::max(max_served, t.total_delivered + t.total_picked);
    // 证明引擎充分利用“先卸后装”释放的车厢空间（总服务 > 100 件），同时严守峰值载重 <= 100 红线
    require(max_served > 100 && r5.summary.max_peak_load <= 100, "动态载重校验失败");

    // ---------- 4.3 跨中心取送：允许车辆从 A 中心出发并直接返航至 B 中心卸货充电 ----------
    auto p6 = courier::load_parcels_from_file((tests_dir / "test_06_cross_center.txt").u8string(), cm);
    auto r6 = courier::run_simulation(cm, p6.parcels, courier::SimConfig{}, "slot", "alns", 0, "test_06", "", false);
    require(r6.summary.cross_center_trips >= 1 && r6.summary.uncompleted_count == 0, "跨中心校验失败");

    // ---------- 4.4 低电量返航红线：双车起始电量仅 5% 时必须提前收车返站，保证返站电量 >= 1% 安全底线 ----------
    auto p10 = courier::load_parcels_from_file((tests_dir / "test_10_low_battery_return.txt").u8string(), cm);
    courier::SimConfig low_cfg;
    low_cfg.initial_battery_xiaoshi = 5.0;
    low_cfg.initial_battery_xiaofan = 5.0;
    auto r10 = courier::run_simulation(cm, p10.parcels, low_cfg, "single_wave", "alns", 0, "test_10", "", false);
    // 1.0 - 1e-4 为浮点舍入容差，确保最低返航电量不跌破 1% 红线
    require(!r10.trips.empty() && r10.summary.min_end_battery >= 1.0 - 1e-4, "低电返航红线失败");

    // ---------- 4.5 验证两车同从国培中心出发的早晨起始中心配置 + 单趟活跃时长守恒 ----------
    courier::SimConfig same_depot_cfg;
    same_depot_cfg.initial_depot_xiaoshi = 0;  // 小食始发中心：0 = 国培中心
    same_depot_cfg.initial_depot_xiaofan = 0;  // 小饭始发中心：0 = 国培中心
    // 双车合计单波次容量 200 件，面对国培 120 件派送应 1 波次全部清空
    auto r4_dual = courier::run_simulation(cm, p4.parcels, same_depot_cfg, "single_wave", "alns", 0, "test_04_same_depot", "", false);
    require(r4_dual.summary.newly_completed == 120 && r4_dual.summary.uncompleted_count == 0, "双车同从国培出发应1波次清空120件");
    // 核验每趟行程的墙钟耗时（返站时刻 - 发车时刻）精确等于 行驶耗时 + 停靠装卸耗时
    for (const auto& t : r4_dual.trips) {
        double wall = t.end_time_sec - t.start_time_sec;
        require(std::abs(wall - (t.total_drive_sec + t.total_stop_sec)) < 1e-3, "单趟时长核算不一致");
    }
    std::cout << "  -> 全部关键业务红线（含结转重载续跑与双车同起点）通过！\n";
}

/**
 * @brief [测试套件 5/6] 验证 4 种多目标优化策略（balanced / distance / time / battery）均能产出 0 违规方案。
 * @param project_root 工程根目录路径
 * @param cm 校园路网常引用
 */
void test_multi_objective_modes(const fs::path& project_root, const courier::CampusMap& cm) {
    std::cout << "[5/6] 验证 4 种多目标策略（balanced / distance / time / battery）...\n";
    // 选用双车均衡测试集 test_03 作为基准输入并建立包裹查表字典
    auto p3 = courier::load_parcels_from_file((project_root / "data" / "tests" / "test_03_dual_balanced.txt").u8string(), cm);
    std::map<int, courier::Parcel> lookup;
    for (const auto& p : p3.parcels) lookup[p.parcel_id] = p;
    // 遍历全部 4 种目标权重模式，分别执行 ALNS 规划并用独立审计器验证零违规
    for (const char* obj_cstr : {"balanced", "distance", "time", "battery"}) {
        courier::SimConfig cfg;
        cfg.objective_mode = obj_cstr;
        cfg.alns_iterations = 25;
        auto res = courier::run_simulation(cm, p3.parcels, cfg, "slot", "alns", 0, "test_03", "", false);
        for (const auto& t : res.trips) require(courier::audit_trip_plan(t, lookup, cm, cfg).empty(), "多目标违规");
    }
    std::cout << "  -> 4 种多目标优化策略全部 0 违规通过！\n";
}

/**
 * @brief [测试套件 6/6] 验证津卫路封路绕行、课程表 1 中文原格式混合解析以及 API 响应 JSON 往返序列化一致性。
 * @param project_root 工程根目录路径
 */
void test_closure_rerouting_and_cn_table1(const fs::path& project_root) {
    std::cout << "[6/6] 验证津卫路封路绕行、表 1 中文原格式解析与 API JSON 往返序列化...\n";
    // ---------- 6.1 封路动态绕行测试：在津卫路封闭的路网上重跑 test_03 ----------
    auto jinwei = courier::find_road_event_preset("jinwei_closed");
    courier::CampusMap cm_closed(jinwei->blocked);
    auto p3 = courier::load_parcels_from_file((project_root / "data" / "tests" / "test_03_dual_balanced.txt").u8string(), cm_closed);
    std::map<int, courier::Parcel> lookup;
    for (const auto& p : p3.parcels) lookup[p.parcel_id] = p;
    courier::SimConfig cfg;
    cfg.alns_iterations = 25;
    auto res = courier::run_simulation(cm_closed, p3.parcels, cfg, "slot", "alns", 0, "test_03_closed", "", false);
    // 即使主干道封闭，绕行后仍应完成全部 78 件包裹
    require(res.summary.newly_completed == 78, "封路未能送达 78 件");
    // 逐趟逐段检查底层交叉口路径，确保每条经过的道路边都不在封闭边集合中
    for (const auto& t : res.trips) {
        require(courier::audit_trip_plan(t, lookup, cm_closed, cfg).empty(), "封路行程审计失败");
        for (std::size_t i = 1; i < t.stops.size(); ++i) {
            const auto& nodes = t.stops[i].road_path_nodes;
            for (std::size_t k = 1; k < nodes.size(); ++k) {
                // make_edge_key 将无向边端点规范化为 (min, max)，以 O(log E) 查表确认未穿越封路边
                require(cm_closed.blocked_edges().count(courier::make_edge_key(nodes[k - 1], nodes[k])) == 0, "穿过封路");
            }
        }
    }

    // ---------- 6.2 表 1 中文原格式 + 数字化编码混合解析 ----------
    // 同时包含中文站点名/中文时间/中文布尔与纯数字编码行，验证双协议兼容解析器
    const std::string mixed_text =
        "0 国培中心 派送 07:20 行政楼 否\n"
        "1 启智园 揽收 13:50 公教楼 否\n"
        "2 0 0 0815 7 0\n";
    auto parsed_cn = courier::parse_parcels_from_text(mixed_text, cm_closed);
    // 3 行记录均应零警告成功解析
    require(parsed_cn.warnings.empty() && parsed_cn.parcels.size() == 3, "表 1 中文格式解析失败");
    // 核验站点映射：行政楼 -> 内部 ID 2，数字站点编号 7 -> 内部站点 ID 6
    require(parsed_cn.parcels[0].station_id == 2 && parsed_cn.parcels[2].station_id == 6, "表 1 站点映射异常");

    // ---------- 6.3 校验 JSON 序列化结果可被手写 JSON 解析器完整解析回 DOM（往返一致） ----------
    std::string plan_json = courier::serialize_plan_response_json(res, cm_closed, cfg);
    auto dom = courier::parse_json(plan_json);
    require(dom.get_bool("ok") == true, "Plan JSON 序列化往返校验失败");
    require(dom.find("summary")->get_int("newly_completed") == 78, "Plan JSON 汇总字段异常");

    std::cout << "  -> 封路绕行 (78/78)、表 1 中文解析与 JSON 往返验证全部通过！\n";
}

}  // namespace

/**
 * @brief 单元测试主入口：依次执行全部 6 大自动化测试套件并返回退出码（0=全部通过，1=存在失败）。
 */
int main(int argc, char* argv[]) {
#ifdef _WIN32
    // 将 Windows 控制台输出代码页设为 UTF-8，确保中文测试日志不乱码
    SetConsoleOutputCP(CP_UTF8);
#endif
    try {
        // 根据可执行文件路径 argv[0] 自动向上推导工程根目录，以定位 data/tests 等资源
        fs::path project_root = courier::resolve_project_root(argc > 0 ? argv[0] : "");
        // 套件 1：基础数据结构与手写 JSON 解析器单测
        test_handcrafted_data_structures_and_json();
        // 构建默认全畅通校园双层路网对象，复用于套件 2~5 避免重复计算 24×24 最短路矩阵
        courier::CampusMap campus;
        // 套件 2：路网拓扑、A* 剪枝率与动态封路/割边/拥堵测试
        test_campus_map_astar_and_dynamic_roads(campus);
        // 套件 3：15 份测试集全量三算法对比与独立审计
        test_all_15_datasets_three_tiers(project_root, campus);
        // 套件 4：关键业务红线（拆趟结转、动态载重、跨中心、低电返航、双车同起点）
        test_key_business_scenarios(project_root, campus);
        // 套件 5：4 种多目标优化策略审计
        test_multi_objective_modes(project_root, campus);
        // 套件 6：封路绕行、表 1 中文解析与 JSON 往返验证
        test_closure_rerouting_and_cn_table1(project_root);
        std::cout << "\n================ 全部 6 大自动化测试与全量 15 组审计 100% 通过！ ================\n";
        return 0;
    } catch (const std::exception& exc) {
        // 捕获任一断言或运行时异常，输出清晰失败原因并返回非零退出码供 CI/脚本判定
        std::cerr << "\n[TEST FAILED] " << exc.what() << "\n";
        return 1;
    }
}
