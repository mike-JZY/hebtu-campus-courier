/**
 * @file test_core.cpp
 * @brief 核心数据结构、A* 寻路、动态封路/拥堵、三算法对比、15 组数据集独立审计与 JSON 编解码单测。
 */

#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "courier/campus_map.hpp"
#include "courier/data_structures.hpp"
#include "courier/io_manager.hpp"
#include "courier/json_codec.hpp"
#include "courier/models.hpp"
#include "courier/planner.hpp"
#include "courier/validator.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

namespace fs = std::filesystem;

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("断言失败: " + msg);
}

void test_handcrafted_data_structures_and_json() {
    std::cout << "[1/6] 验证纯手写数据结构（顺序栈、循环队列、最小堆、稳定归并排序、邻接表图、A*）与 JSON 解析器...\n";

    // ArrayStack LIFO + 深拷贝 + 移动语义
    courier::ArrayStack<int> st;
    for (int x : {10, 20, 30, 40, 50, 60, 70, 80, 90}) st.push(x);
    courier::ArrayStack<int> st_copy = st;
    courier::ArrayStack<int> st_moved = std::move(st_copy);
    require(st_moved.size() == 9 && st_moved.peek() == 90, "ArrayStack 扩容或移动语义异常");
    std::vector<int> popped;
    while (!st_moved.is_empty()) popped.push_back(st_moved.pop());
    require(popped == std::vector<int>({90, 80, 70, 60, 50, 40, 30, 20, 10}), "ArrayStack LIFO 异常");

    // CircularQueue 环绕与扩容
    courier::CircularQueue<int> q(4);
    for (int x = 1; x <= 24; ++x) {
        q.enqueue(x);
        if (x % 3 == 0) (void)q.dequeue();
    }
    std::vector<int> expected_q;
    for (int x = 9; x <= 24; ++x) expected_q.push_back(x);
    require(q.to_vector() == expected_q, "CircularQueue 环绕扩容异常");

    // MinHeap 排序与重复值
    courier::MinHeap<int> h;
    for (int v : {42, 7, 19, 3, 99, 7, 1, 25, 0, 13}) h.push(v);
    std::vector<int> heap_out;
    while (!h.is_empty()) heap_out.push_back(h.pop());
    require(heap_out == std::vector<int>({0, 1, 3, 7, 7, 13, 19, 25, 42, 99}), "MinHeap 异常");

    // merge_sort 稳定性
    using Pair = std::pair<int, std::string>;
    std::vector<Pair> pairs = {{2, "a"}, {1, "b"}, {2, "c"}, {1, "d"}, {0, "e"}};
    auto sorted_pairs = courier::merge_sort(pairs, [](const Pair& a, const Pair& b) { return a.first < b.first; });
    require(sorted_pairs == std::vector<Pair>({{0, "e"}, {1, "b"}, {1, "d"}, {2, "a"}, {2, "c"}}), "merge_sort 不稳定");

    // AdjacencyListGraph Dijkstra + A*
    courier::AdjacencyListGraph g;
    g.add_undirected_edge(0, 1, 4.0);
    g.add_undirected_edge(0, 2, 1.0);
    g.add_undirected_edge(2, 1, 2.0);
    g.add_undirected_edge(1, 3, 1.0);
    auto dres = g.dijkstra(0);
    require(std::abs(dres.dist.at(3) - 4.0) < 1e-9, "Dijkstra 最短距异常");
    require(courier::AdjacencyListGraph::reconstruct_path(dres.prev, 0, 3) == std::vector<int>({0, 2, 1, 3}), "路径回溯异常");
    auto ares = g.a_star(0, 3, [](int, int) { return 0.0; });
    require(std::abs(ares.cost - 4.0) < 1e-9 && ares.path == std::vector<int>({0, 2, 1, 3}), "A* 路径异常");

    // 手写递归下降 JSON 解析器单测（含中文 Unicode 转义、嵌套数组、布尔与浮点数）
    auto jv = courier::parse_json(
        R"({"preset":"jinwei_closed","speed":4.5,"ok":true,"blocked":[[104,105],[106,107]],"cn":"\u56fd\u57f9"})"
    );
    require(jv.get_string("preset") == "jinwei_closed", "JSON 字符串解析异常");
    require(std::abs(jv.get_double("speed") - 4.5) < 1e-9, "JSON 浮点数解析异常");
    require(jv.get_bool("ok") == true, "JSON 布尔解析异常");
    require(jv.get_string("cn") == "国培", "JSON \\uXXXX 中文转义解码异常");
    const auto* blk = jv.find("blocked");
    require(blk != nullptr && blk->is_array() && blk->arr_val.size() == 2, "JSON 嵌套数组解析异常");

    std::cout << "  -> 基础数据结构、A* 与递归下降 JSON 解析器全部通过！\n";
}

void test_campus_map_astar_and_dynamic_roads(const courier::CampusMap& cm) {
    std::cout << "[2/6] 验证 24 站点双层路网、零穿楼拓扑、A* 剪枝率及动态封路/拥堵绕行...\n";
    require(cm.station_ids().size() == 24, "站点数不为 24");
    require(cm.nodes().size() - cm.station_ids().size() == 39, "交叉口数不为 39");
    require(cm.edges().size() == 75, "无向边数不为 75");
    for (const auto& e : cm.edges()) {
        require(e.weight > 1.0, "发现零长或异常短的退化道路边");
    }

    for (int u : cm.station_ids()) {
        for (int v : cm.station_ids()) {
            require(cm.get_distance(u, v) >= 0.0 && cm.get_distance(u, v) < 5000.0, "距离异常");
            auto path = cm.get_path_nodes(u, v);
            for (std::size_t k = 1; k + 1 < path.size(); ++k) {
                require(!cm.nodes().at(path[k]).is_station, "发现穿楼捷径");
            }
        }
    }

    auto bm = cm.benchmark_dijkstra_vs_astar();
    require(bm.exact_match && bm.pruned_pct > 30.0, "A* 一致性或剪枝率未达标");
    std::cout << "  -> A* vs Dijkstra 100% 精确一致！扩展节点 " << bm.total_astar_expanded
              << " vs " << bm.total_dijkstra_expanded << "（平均剪枝 " << std::fixed
              << std::setprecision(1) << bm.pruned_pct << "%）\n";

    auto jinwei = courier::find_road_event_preset("jinwei_closed");
    courier::CampusMap cm_closed(jinwei->blocked);
    require(cm_closed.blocked_edges().size() == 2 && cm_closed.rejected_blocks().empty(), "jinwei_closed 异常");
    courier::CampusMap cm_guard({{0, 104}});
    require(cm_guard.rejected_blocks().size() == 1 && cm_guard.blocked_edges().empty(), "割边保护未生效");
    auto shuntian = courier::find_road_event_preset("shuntian_congested");
    courier::CampusMap cm_cong({}, shuntian->congested, 2.5);
    require(cm_cong.edge_multipliers().size() == 3, "拥堵加权异常");
    std::cout << "  -> 双层路网、动态封路绕行、割边保护与拥堵加权全部通过！\n";
}

void test_all_15_datasets_three_tiers(const fs::path& project_root, const courier::CampusMap& cm) {
    std::cout << "[3/6] 审计全部 15 份测试集（Greedy vs CW+2Opt vs ALNS+跨车协同）...\n";
    auto entries = courier::list_test_files((project_root / "data" / "tests").u8string(), cm);
    require(entries.size() >= 15, "测试集不足 15 份");

    double tot_g = 0.0, tot_cw = 0.0, tot_alns = 0.0;
    for (const auto& item : entries) {
        auto parsed = courier::load_parcels_from_file(item.filepath, cm);
        require(parsed.warnings.empty(), item.filename + " 存在解析警告");
        std::map<int, courier::Parcel> lookup;
        for (const auto& p : parsed.parcels) lookup[p.parcel_id] = p;

        courier::SimConfig cfg;
        cfg.alns_iterations = 35;
        if (item.filename.find("test_10_low_battery") != std::string::npos) {
            cfg.initial_battery_xiaoshi = 9.0;
            cfg.initial_battery_xiaofan = 9.0;
        }
        auto cmp = courier::compare_algorithms(cm, parsed.parcels, cfg, "full_day", 0, item.filename, "", false);

        std::set<int> seen;
        for (const auto& trip : cmp.alns.trips) {
            auto errs = courier::audit_trip_plan(trip, lookup, cm, cfg);
            require(errs.empty(), item.filename + " 审计失败");
            for (const auto& s : trip.stops) {
                for (int pid : s.delivered_ids) { require(seen.insert(pid).second, "重复派送"); }
                for (int pid : s.picked_ids) { require(seen.insert(pid).second, "重复揽收"); }
            }
        }
        require(cmp.alns.completed_parcels.size() + cmp.alns.uncompleted_parcels.size() == parsed.parcels.size(), "包裹不守恒");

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
    double all_pct = (tot_g - tot_alns) / tot_g * 100.0;
    require(all_pct > 5.0, "ALNS 整体节距未超 5%");
    std::cout << "  -> 全部 15 份测试集 0 违规！总节距（ALNS vs 贪心）: " << std::showpos
              << std::setprecision(2) << all_pct << "%（较 CW+2Opt 进一步节省 "
              << std::setprecision(1) << (tot_cw - tot_alns) << std::noshowpos << "m）\n";
}

void test_key_business_scenarios(const fs::path& project_root, const courier::CampusMap& cm) {
    std::cout << "[4/6] 验证核心业务红线（120件拆趟结转续跑、动态载重<=100、跨中心、5%低电返航）...\n";
    fs::path tests_dir = project_root / "data" / "tests";
    std::string out_dir = (project_root / "data" / "output").u8string();

    auto p4 = courier::load_parcels_from_file((tests_dir / "test_04_overload_120.txt").u8string(), cm);
    auto r4 = courier::run_simulation(cm, p4.parcels, courier::SimConfig{}, "single_wave", "alns", 0, "test_04_overload_120.txt", out_dir, true);
    require(r4.summary.newly_completed == 100 && r4.summary.uncompleted_count == 20, "test_04 拆趟异常");
    std::string carry_path = r4.carryover_files[0].filepath;
    auto p4_rem = courier::load_parcels_from_file(carry_path, cm);
    auto r4_w2 = courier::run_simulation(cm, p4_rem.parcels, courier::SimConfig{}, "single_wave", "alns", 0, "carry.txt", "", false);
    require(r4_w2.summary.newly_completed == 20 && r4_w2.summary.uncompleted_count == 0, "结转续跑异常");
    std::error_code ec;
    fs::remove(fs::u8path(carry_path), ec);

    auto p5 = courier::load_parcels_from_file((tests_dir / "test_05_dynamic_capacity.txt").u8string(), cm);
    auto r5 = courier::run_simulation(cm, p5.parcels, courier::SimConfig{}, "single_wave", "alns", 0, "test_05", "", false);
    int max_served = 0;
    for (const auto& t : r5.trips) max_served = std::max(max_served, t.total_delivered + t.total_picked);
    require(max_served > 100 && r5.summary.max_peak_load <= 100, "动态载重校验失败");

    auto p6 = courier::load_parcels_from_file((tests_dir / "test_06_cross_center.txt").u8string(), cm);
    auto r6 = courier::run_simulation(cm, p6.parcels, courier::SimConfig{}, "slot", "alns", 0, "test_06", "", false);
    require(r6.summary.cross_center_trips >= 1 && r6.summary.uncompleted_count == 0, "跨中心校验失败");

    auto p10 = courier::load_parcels_from_file((tests_dir / "test_10_low_battery_return.txt").u8string(), cm);
    courier::SimConfig low_cfg;
    low_cfg.initial_battery_xiaoshi = 5.0;
    low_cfg.initial_battery_xiaofan = 5.0;
    auto r10 = courier::run_simulation(cm, p10.parcels, low_cfg, "single_wave", "alns", 0, "test_10", "", false);
    require(!r10.trips.empty() && r10.summary.min_end_battery >= 1.0 - 1e-4, "低电返航红线失败");

    // 验证两车同从国培中心出发的早晨起始中心配置 + 活跃时长守恒
    courier::SimConfig same_depot_cfg;
    same_depot_cfg.initial_depot_xiaoshi = 0;
    same_depot_cfg.initial_depot_xiaofan = 0;
    auto r4_dual = courier::run_simulation(cm, p4.parcels, same_depot_cfg, "single_wave", "alns", 0, "test_04_same_depot", "", false);
    require(r4_dual.summary.newly_completed == 120 && r4_dual.summary.uncompleted_count == 0, "双车同从国培出发应1波次清空120件");
    for (const auto& t : r4_dual.trips) {
        double wall = t.end_time_sec - t.start_time_sec;
        require(std::abs(wall - (t.total_drive_sec + t.total_stop_sec)) < 1e-3, "单趟时长核算不一致");
    }
    std::cout << "  -> 全部关键业务红线（含结转重载续跑与双车同起点）通过！\n";
}

void test_multi_objective_modes(const fs::path& project_root, const courier::CampusMap& cm) {
    std::cout << "[5/6] 验证 4 种多目标策略（balanced / distance / time / battery）...\n";
    auto p3 = courier::load_parcels_from_file((project_root / "data" / "tests" / "test_03_dual_balanced.txt").u8string(), cm);
    std::map<int, courier::Parcel> lookup;
    for (const auto& p : p3.parcels) lookup[p.parcel_id] = p;
    for (const char* obj_cstr : {"balanced", "distance", "time", "battery"}) {
        courier::SimConfig cfg;
        cfg.objective_mode = obj_cstr;
        cfg.alns_iterations = 25;
        auto res = courier::run_simulation(cm, p3.parcels, cfg, "slot", "alns", 0, "test_03", "", false);
        for (const auto& t : res.trips) require(courier::audit_trip_plan(t, lookup, cm, cfg).empty(), "多目标违规");
    }
    std::cout << "  -> 4 种多目标优化策略全部 0 违规通过！\n";
}

void test_closure_rerouting_and_cn_table1(const fs::path& project_root) {
    std::cout << "[6/6] 验证津卫路封路绕行、表 1 中文原格式解析与 API JSON 往返序列化...\n";
    auto jinwei = courier::find_road_event_preset("jinwei_closed");
    courier::CampusMap cm_closed(jinwei->blocked);
    auto p3 = courier::load_parcels_from_file((project_root / "data" / "tests" / "test_03_dual_balanced.txt").u8string(), cm_closed);
    std::map<int, courier::Parcel> lookup;
    for (const auto& p : p3.parcels) lookup[p.parcel_id] = p;
    courier::SimConfig cfg;
    cfg.alns_iterations = 25;
    auto res = courier::run_simulation(cm_closed, p3.parcels, cfg, "slot", "alns", 0, "test_03_closed", "", false);
    require(res.summary.newly_completed == 78, "封路未能送达 78 件");
    for (const auto& t : res.trips) {
        require(courier::audit_trip_plan(t, lookup, cm_closed, cfg).empty(), "封路行程审计失败");
        for (std::size_t i = 1; i < t.stops.size(); ++i) {
            const auto& nodes = t.stops[i].road_path_nodes;
            for (std::size_t k = 1; k < nodes.size(); ++k) {
                require(cm_closed.blocked_edges().count(courier::make_edge_key(nodes[k - 1], nodes[k])) == 0, "穿过封路");
            }
        }
    }

    // 表 1 中文原格式 + 数字化编码混合解析
    const std::string mixed_text =
        "0 国培中心 派送 07:20 行政楼 否\n"
        "1 启智园 揽收 13:50 公教楼 否\n"
        "2 0 0 0815 7 0\n";
    auto parsed_cn = courier::parse_parcels_from_text(mixed_text, cm_closed);
    require(parsed_cn.warnings.empty() && parsed_cn.parcels.size() == 3, "表 1 中文格式解析失败");
    require(parsed_cn.parcels[0].station_id == 2 && parsed_cn.parcels[2].station_id == 6, "表 1 站点映射异常");

    // 校验 JSON 序列化结果可被手写 JSON 解析器完整解析回 DOM
    std::string plan_json = courier::serialize_plan_response_json(res, cm_closed, cfg);
    auto dom = courier::parse_json(plan_json);
    require(dom.get_bool("ok") == true, "Plan JSON 序列化往返校验失败");
    require(dom.find("summary")->get_int("newly_completed") == 78, "Plan JSON 汇总字段异常");

    std::cout << "  -> 封路绕行 (78/78)、表 1 中文解析与 JSON 往返验证全部通过！\n";
}

}  // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    try {
        fs::path project_root = courier::resolve_project_root(argc > 0 ? argv[0] : "");
        test_handcrafted_data_structures_and_json();
        courier::CampusMap campus;
        test_campus_map_astar_and_dynamic_roads(campus);
        test_all_15_datasets_three_tiers(project_root, campus);
        test_key_business_scenarios(project_root, campus);
        test_multi_objective_modes(project_root, campus);
        test_closure_rerouting_and_cn_table1(project_root);
        std::cout << "\n================ 全部 6 大自动化测试与全量 15 组审计 100% 通过！ ================\n";
        return 0;
    } catch (const std::exception& exc) {
        std::cerr << "\n[TEST FAILED] " << exc.what() << "\n";
        return 1;
    }
}
