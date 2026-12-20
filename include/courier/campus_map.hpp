#pragma once

/**
 * @file campus_map.hpp
 * @brief 河北师范大学裕华校区双层路网建模与全源最短路径管理模块。
 */

#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "courier/data_structures.hpp"
#include "courier/models.hpp"

namespace courier {

constexpr double SCALE_X_METERS = 1400.0 / 0.76;
constexpr double SCALE_Y_METERS = 1000.0 / 0.72;

struct RoadEdgeInfo {
    int u = 0;
    int v = 0;
    double weight = 0.0;
    std::string road_name;
};

struct RoadEventPreset {
    std::string id;
    std::string name;
    std::string desc;
    std::vector<EdgeKey> blocked;
    std::vector<EdgeKey> congested;
};

const std::vector<RoadEventPreset>& get_road_event_presets();
std::optional<RoadEventPreset> find_road_event_preset(const std::string& preset_id);

class CampusMap {
public:
    explicit CampusMap(
        const std::vector<EdgeKey>& blocked_edges = {},
        const std::vector<EdgeKey>& congested_edges = {},
        double congestion_factor = 2.5
    );

    /// 应用动态封路与拥堵路段；自动拒绝导致站点孤立的割边封锁，并重算 24x24 全源最短路
    std::vector<EdgeKey> apply_road_events(
        const std::vector<EdgeKey>& blocked_edges,
        const std::vector<EdgeKey>& congested_edges,
        double congestion_factor = 2.5
    );

    /// O(1) 查询任意两业务站点间最优路径的真实物理里程（米）
    double get_distance(int u_station, int v_station) const;

    /// O(1) 查询含拥堵加权的有效通行代价（等效米数）
    double get_effective_cost(int u_station, int v_station) const;

    /// 使用手写顺序栈回溯还原两站点间完整道路轨迹（含交叉口节点序列）
    std::vector<int> get_path_nodes(int u_station, int v_station) const;

    /// 返回当前路网下堆优化 Dijkstra 与欧氏启发 A* 的实测基准（路网变化时自动刷新缓存）
    const PathfindingBenchmark& benchmark_dijkstra_vs_astar() const { return cached_benchmark_; }

    std::string get_station_name(int sid) const;
    std::string get_node_name(int nid) const;
    bool is_valid_station(int sid) const;
    double station_angle_from_depot(int depot_id, int station_id) const;
    double euclidean_meters(int u, int v) const;

    const std::map<int, MapNode>& nodes() const noexcept { return nodes_; }
    const std::vector<int>& station_ids() const noexcept { return station_ids_; }
    const std::vector<int>& depot_ids() const noexcept { return depot_ids_; }
    const std::vector<int>& customer_station_ids() const noexcept { return customer_station_ids_; }
    const std::vector<RoadEdgeInfo>& edges() const noexcept { return edges_; }
    const AdjacencyListGraph& graph() const noexcept { return graph_; }
    const std::set<EdgeKey>& blocked_edges() const noexcept { return blocked_edges_; }
    const std::map<EdgeKey, double>& edge_multipliers() const noexcept { return edge_multipliers_; }
    const std::vector<EdgeKey>& rejected_blocks() const noexcept { return rejected_blocks_; }
    double congestion_factor() const noexcept { return congestion_factor_; }
    const std::string& active_preset_id() const noexcept { return active_preset_id_; }
    void set_active_preset_id(const std::string& pid) { active_preset_id_ = pid; }

private:
    void init_nodes();
    void build_graph();
    bool is_fully_connected(const std::set<EdgeKey>& blocked) const;
    void precompute_shortest_paths();
    PathfindingBenchmark compute_dijkstra_vs_astar() const;

    std::map<int, MapNode> nodes_;
    std::vector<int> station_ids_;
    std::vector<int> depot_ids_{0, 1};
    std::vector<int> customer_station_ids_;
    AdjacencyListGraph graph_;
    std::vector<RoadEdgeInfo> edges_;
    std::map<EdgeKey, double> edge_weights_;

    std::set<EdgeKey> blocked_edges_;
    std::map<EdgeKey, double> edge_multipliers_;
    std::vector<EdgeKey> rejected_blocks_;
    double congestion_factor_ = 2.5;
    std::string active_preset_id_ = "none";

    std::map<int, std::map<int, double>> dist_matrix_;
    std::map<int, std::map<int, double>> cost_matrix_;
    std::map<int, std::map<int, int>> prev_matrix_;
    PathfindingBenchmark cached_benchmark_;
};

}  // namespace courier
