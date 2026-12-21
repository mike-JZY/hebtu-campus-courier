#pragma once
// 头文件防重包含指令，保证同一编译单元仅引入一次本头文件

/**
 * @file campus_map.hpp
 * @brief 河北师范大学裕华校区双层路网建模与全源最短路径管理模块。
 *
 * 双层路网设计说明：
 * 1. 业务站点层（24 个节点：0~1 为快递中心，2~23 为校园业务站点），均位于建筑门口紧贴真实马路的路边停靠点，以度数为 1 的极短垂直支路接入道路层；
 * 2. 道路骨架层（48 个交叉口/路边停靠口节点，共 59 条骨架道路边 + 24 条停靠支路 = 83 条无向边），严格贴合真实主干道网格。
 */

#include <map>       // std::map：基于红黑树的有序键值对容器（用于节点表、邻接距离矩阵等）
#include <optional>  // C++17 std::optional：表示“可能存在也可能为空”的返回值（替代裸指针或哨兵值）
#include <set>       // std::set：有序去重集合（用于记录当前封闭路段集合）
#include <string>    // std::string：动态字符串
#include <utility>   // std::pair / std::move 等工具
#include <vector>    // std::vector：连续内存动态数组

#include "courier/ds/adjacency_list_graph.hpp"  // 手写指针链表邻接表图（内置最小堆与顺序栈路径回溯）
#include "courier/core/models.hpp"                   // 地图节点 MapNode、边键 EdgeKey、算法基准 PathfindingBenchmark 等数据模型

namespace courier {

// 校园底图归一化坐标 (0~1) 到真实物理距离（米）的横向/纵向比例尺；
// constexpr 表示编译期常量，零运行时开销（校园有效路网约占底图宽 76%、高 72%，对应 1400m x 1000m）
constexpr double SCALE_X_METERS = 1400.0 / 0.76;
constexpr double SCALE_Y_METERS = 1000.0 / 0.72;

/// 路网无向边静态描述信息（用于向前端渲染道路骨架及展示路名与长度）
struct RoadEdgeInfo {
    int u = 0;               // 边的一个端点节点 ID
    int v = 0;               // 边的另一个端点节点 ID
    double weight = 0.0;     // 路段真实物理长度（米，由两点欧氏距离算出）
    std::string road_name;   // 所属校园道路名称（如“津卫路”“顺天大道”）
};

/// 预置的动态交通事件场景（一键模拟施工封路或高峰拥堵）
struct RoadEventPreset {
    std::string id;                 // 预设唯一标识符（如 "jinwei_closed"）
    std::string name;               // 面向用户展示的中文场景名称
    std::string desc;               // 场景影响范围与绕行效果的详细说明
    std::vector<EdgeKey> blocked;   // 该场景下封闭不可通行的路段列表
    std::vector<EdgeKey> congested; // 该场景下发生高峰拥堵的路段列表
};

/// 获取所有内置动态交通事件预设列表（返回 const& 避免拷贝静态只读数据）
const std::vector<RoadEventPreset>& get_road_event_presets();

/// 按预设 ID 查找对应交通事件；若未找到则返回 std::nullopt
std::optional<RoadEventPreset> find_road_event_preset(const std::string& preset_id);

/// 校园双层路网核心管理类：负责建图、动态封路/拥堵维护、全源最短路缓存及寻路性能对比
class CampusMap {
public:
    /// 构造函数：初始化 72 个节点并建图，同时应用初始封路/拥堵事件；
    /// explicit 防止单参数或带默认参数时的隐式类型转换
    explicit CampusMap(
        const std::vector<EdgeKey>& blocked_edges = {},      // 初始封闭路段列表（默认无封路）
        const std::vector<EdgeKey>& congested_edges = {},    // 初始拥堵路段列表（默认无拥堵）
        double congestion_factor = 2.5                       // 拥堵路段的有效通行代价倍率（默认 2.5 倍）
    );

    /// 应用动态封路与拥堵路段；自动拒绝导致站点孤立的割边封锁，并重算 24x24 全源最短路
    /// @return 被割边守卫机制拒绝封锁的路段列表（空列表表示所有封路请求均合法通过）
    std::vector<EdgeKey> apply_road_events(
        const std::vector<EdgeKey>& blocked_edges,           // 请求封闭的路段集合
        const std::vector<EdgeKey>& congested_edges,         // 请求设为拥堵的路段集合
        double congestion_factor = 2.5                       // 拥堵代价倍率（内部会下限钳位到 >= 1.0）
    );

    /// O(1)（基于 24 站点小表查表）查询任意两业务站点间最优路径的真实物理里程（米，用于电量核算）
    double get_distance(int u_station, int v_station) const;

    /// O(1) 查询含拥堵加权的有效通行代价（等效米数，用于计算受拥堵影响的行驶耗时与绕行决策）
    double get_effective_cost(int u_station, int v_station) const;

    /// 使用手写顺序栈回溯还原两站点间完整道路轨迹（含沿途交叉口节点序列，用于地图轨迹绘制与合规审计）
    std::vector<int> get_path_nodes(int u_station, int v_station) const;

    /// 返回当前路网下堆优化 Dijkstra 与欧氏启发 A* 的实测基准（路网变化时自动刷新缓存，const 成员函数不修改状态）
    const PathfindingBenchmark& benchmark_dijkstra_vs_astar() const { return cached_benchmark_; }

    /// 根据业务站点 ID 查询中文名称；若不存在则返回兜底字符串 "站点<id>"
    std::string get_station_name(int sid) const;

    /// 判断给定 ID 是否为合法的 24 个业务站点之一
    bool is_valid_station(int sid) const;

    /// 计算站点相对于指定快递中心的极角（弧度，范围 (-π, π]），供扫描聚类等空间启发算法使用
    double station_angle_from_depot(int depot_id, int station_id) const;

    /// 计算路网中任意两节点之间的真实欧氏直线距离（米），同时作为 A* 算法的可采纳/一致启发函数 h(u, v)
    double euclidean_meters(int u, int v) const;

    // ---- 以下为只读访问器（const& 返回避免深拷贝，noexcept 承诺不抛出异常）与预设 ID 设置器 ----
    const std::map<int, MapNode>& nodes() const noexcept { return nodes_; }                     // 全部 72 个路网节点映射表
    const std::vector<int>& station_ids() const noexcept { return station_ids_; }               // 全部 24 个业务站点 ID 列表
    const std::vector<int>& customer_station_ids() const noexcept { return customer_station_ids_; } // 22 个普通客户站点 ID 列表
    const std::vector<RoadEdgeInfo>& edges() const noexcept { return edges_; }                  // 全部无向道路边列表
    const AdjacencyListGraph& graph() const noexcept { return graph_; }                         // 底层手写邻接表图对象
    const std::set<EdgeKey>& blocked_edges() const noexcept { return blocked_edges_; }          // 当前生效的封路边集合
    const std::map<EdgeKey, double>& edge_multipliers() const noexcept { return edge_multipliers_; } // 当前生效的拥堵边倍率表
    const std::vector<EdgeKey>& rejected_blocks() const noexcept { return rejected_blocks_; }   // 最近一次被割边守卫拒绝的封路边
    double congestion_factor() const noexcept { return congestion_factor_; }                    // 当前生效的拥堵倍率
    const std::string& active_preset_id() const noexcept { return active_preset_id_; }          // 当前激活的交通事件预设 ID
    void set_active_preset_id(const std::string& pid) { active_preset_id_ = pid; }              // 更新当前激活的预设 ID 标记

private:
    void init_nodes();                                               // 加载 24 个业务站点 + 48 个道路交叉口的静态坐标与属性
    void build_graph();                                              // 根据道路边定义表构建无向加权邻接表
    bool is_fully_connected(const std::set<EdgeKey>& blocked) const; // 割边守卫：校验在给定封路下 24 个业务站点是否仍全部连通
    void precompute_shortest_paths();                                // 以 24 个站点为源点跑 Dijkstra，预计算距离/代价/前驱三大矩阵
    PathfindingBenchmark compute_dijkstra_vs_astar() const;          // 对 6 组代表性跨区点对实测 Dijkstra 与 A* 的扩展节点剪枝率

    std::map<int, MapNode> nodes_;             // 节点 ID -> 节点完整信息（有序存储，便于按 ID 遍历）
    std::vector<int> station_ids_;             // 全部 24 个业务站点 ID（含快递中心 0、1）
    std::vector<int> customer_station_ids_;    // 22 个非中心客户站点 ID（2~23）
    AdjacencyListGraph graph_;                 // 底层无向加权邻接表图（手写数据结构）
    std::vector<RoadEdgeInfo> edges_;          // 无向边有序列表（保留静态边信息供前端导出）
    std::map<EdgeKey, double> edge_weights_;   // 规范化无向边键 (min, max) -> 原始物理长度（米）

    std::set<EdgeKey> blocked_edges_;          // 当前生效的封闭路段集合（路径规划时完全禁止经过）
    std::map<EdgeKey, double> edge_multipliers_; // 当前生效的拥堵边 -> 通行代价倍率映射
    std::vector<EdgeKey> rejected_blocks_;     // 最近一次 apply_road_events 被拒绝的割边/支路列表
    double congestion_factor_ = 2.5;           // 默认拥堵代价放大倍率
    std::string active_preset_id_ = "none";    // 当前激活的预设标识（"none" 表示无预设）

    std::map<int, std::map<int, double>> dist_matrix_;  // 24x24 真实物理里程矩阵（米，沿拥堵绕行后的路径累加真实边长）
    std::map<int, std::map<int, double>> cost_matrix_;  // 24x24 含拥堵加权的有效通行代价矩阵（等效米数）
    std::map<int, std::map<int, int>> prev_matrix_;     // 24 源点全图前驱节点表（用于 O(L) 顺序栈回溯还原轨迹）
    PathfindingBenchmark cached_benchmark_;             // 缓存的 Dijkstra vs A* 寻路基准测试结果
};

}  // namespace courier
