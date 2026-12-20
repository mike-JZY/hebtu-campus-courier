#include "courier/campus_map.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace courier {

namespace {

struct RawEdgeDef {
    int u;
    int v;
    const char* road_name;
};

const std::vector<RawEdgeDef> kRoadEdges = {
    // ---- Row 1: 风华路 ----
    {100, 101, "风华路"}, {101, 102, "风华路"}, {102, 103, "风华路"},

    // ---- Row 2: 津卫路 ----
    {104, 105, "津卫路"}, {105, 133, "津卫路"}, {133, 106, "津卫路"},
    {106, 107, "津卫路"}, {107, 108, "津卫路"}, {108, 137, "津卫路"}, {137, 109, "津卫路"},

    // ---- Row 3: 北洋路 — 四方广场 — 城固路 ----
    {110, 111, "北洋路"}, {111, 112, "北洋路"}, {112, 113, "北洋路"},
    {113, 114, "四方广场环道"}, {114, 115, "四方广场环道"},
    {115, 116, "城固路"}, {116, 117, "城固路"}, {117, 138, "城固路"},
    {138, 118, "城固路"}, {118, 119, "城固路"}, {119, 135, "城固路"},

    // ---- Row 4: 之江路与中北区横连路 ----
    {120, 121, "之江路"}, {122, 123, "文美中路"}, {123, 124, "博慧中路"},
    {124, 125, "启智北路"}, {125, 134, "启智北路"},

    // ---- Row 5: 京兆路 ----
    {126, 127, "京兆路"}, {127, 128, "京兆路"}, {128, 129, "京兆路"}, {129, 130, "京兆路"},

    // ---- 纵向干道 ----
    {100, 104, "国培东路"}, {104, 132, "国培东路"}, {132, 111, "国培东路"},
    {112, 131, "石门道"},   {131, 121, "石门道"},   {121, 136, "石门道"}, {136, 126, "石门道"},
    {101, 133, "崇实东道"}, {105, 113, "春华道"},
    {114, 122, "顺天大道"}, {122, 127, "顺天大道"},
    {107, 116, "秋实道"},   {116, 123, "秋实道"},   {123, 128, "秋实道"},
    {102, 108, "宣化道"},   {108, 117, "宣化道"},   {117, 124, "宣化道"}, {124, 129, "宣化道"},
    {103, 109, "西环路"},   {109, 119, "西环路"},   {135, 134, "启智西环路"},

    // ---- 24 个业务站点唯一短接驳支路（单边接入，从拓扑上彻底杜绝穿楼捷径） ----
    {0, 104, "国培中心出口"},     {1, 125, "启智园快递出口"},
    {2, 132, "行政楼路口"},       {3, 101, "崇实园出口"},
    {4, 133, "餐厅123南口"},      {5, 107, "诚朴园出口"},
    {6, 106, "公教楼出口"},       {7, 114, "时光塔广场入口"},
    {8, 116, "图书馆南口"},       {9, 107, "师生活动中心出口"},
    {10, 137, "凌云运动场入口"},  {11, 109, "科技楼出口"},
    {12, 118, "校医院出口"},      {13, 138, "餐厅45出口"},
    {14, 130, "后勤集团南口"},    {15, 129, "职技楼出口"},
    {16, 128, "文科楼群出口"},    {17, 114, "美术楼出口"},
    {18, 122, "理科楼群东口"},    {19, 136, "人工智能大厦出口"},
    {20, 120, "御风运动场入口"},  {21, 120, "真知讲堂入口"},
    {22, 131, "体育楼出口"},      {23, 110, "综合楼出口"},
};

}  // namespace

const std::vector<RoadEventPreset>& get_road_event_presets() {
    static const std::vector<RoadEventPreset> presets = {
        RoadEventPreset{
            "jinwei_closed",
            "津卫路中段施工封路",
            "截断津卫路东西贯通段（保留公教楼与餐厅支口可达），车辆自动改走风华路或北洋路-城固路绕行",
            {{104, 105}, {106, 107}},
            {},
        },
        RoadEventPreset{
            "shuntian_congested",
            "下课高峰顺天大道拥堵",
            "顺天大道人流高峰限速（通行代价 ×2.5），车辆优先避开中轴线改走石门道/秋实道",
            {},
            {{114, 122}, {122, 127}, {113, 114}},
        },
        RoadEventPreset{
            "chenggu_closed",
            "城固路西段管网维修",
            "截断城固路贯通段（保留餐厅45与校医院单侧可达），启智园车辆自动绕行启智北路或西环路",
            {{116, 117}, {138, 118}},
            {},
        },
    };
    return presets;
}

std::optional<RoadEventPreset> find_road_event_preset(const std::string& preset_id) {
    for (const auto& p : get_road_event_presets()) {
        if (p.id == preset_id) {
            return p;
        }
    }
    return std::nullopt;
}

CampusMap::CampusMap(
    const std::vector<EdgeKey>& blocked_edges,
    const std::vector<EdgeKey>& congested_edges,
    double congestion_factor
)
    : congestion_factor_(congestion_factor) {
    init_nodes();
    build_graph();
    apply_road_events(blocked_edges, congested_edges, congestion_factor);
}

void CampusMap::init_nodes() {
    const std::vector<MapNode> raw = {
        // 2 个快递中心（充电桩所在地）
        {0, "国培中心", true, true, "depot", {0.315, 0.275}, {0.288, 0.268}},
        {1, "启智园", true, true, "depot", {0.852, 0.535}, {0.862, 0.542}},

        // 22 个校园业务站点（严格对齐任务书表 3）
        {2, "行政楼", true, false, "teaching", {0.415, 0.370}, {0.402, 0.375}},
        {3, "崇实园", true, false, "living", {0.435, 0.195}, {0.434, 0.165}},
        {4, "餐厅123", true, false, "living", {0.515, 0.190}, {0.514, 0.198}},
        {5, "诚朴园", true, false, "living", {0.600, 0.180}, {0.600, 0.155}},
        {6, "公教楼", true, false, "teaching", {0.525, 0.315}, {0.506, 0.298}},
        {7, "时光塔(四方广场)", true, false, "landmark", {0.545, 0.438}, {0.520, 0.455}},
        {8, "图书馆", true, false, "teaching", {0.648, 0.430}, {0.651, 0.438}},
        {9, "师生活动中心", true, false, "sports", {0.640, 0.335}, {0.623, 0.352}},
        {10, "凌云运动场", true, false, "sports", {0.735, 0.180}, {0.745, 0.162}},
        {11, "科技楼", true, false, "teaching", {0.885, 0.260}, {0.906, 0.232}},
        {12, "校医院", true, false, "living", {0.805, 0.365}, {0.809, 0.375}},
        {13, "餐厅45", true, false, "living", {0.765, 0.455}, {0.776, 0.458}},
        {14, "后勤集团", true, false, "living", {0.810, 0.655}, {0.818, 0.652}},
        {15, "职技楼", true, false, "teaching", {0.725, 0.640}, {0.750, 0.640}},
        {16, "文科楼群", true, false, "teaching", {0.635, 0.650}, {0.645, 0.638}},
        {17, "美术楼", true, false, "teaching", {0.605, 0.525}, {0.593, 0.492}},
        {18, "理科楼群", true, false, "teaching", {0.505, 0.640}, {0.534, 0.650}},
        {19, "人工智能大厦", true, false, "teaching", {0.400, 0.690}, {0.468, 0.688}},
        {20, "御风运动场", true, false, "sports", {0.295, 0.680}, {0.300, 0.682}},
        {21, "真知讲堂", true, false, "teaching", {0.295, 0.550}, {0.300, 0.568}},
        {22, "体育楼", true, false, "teaching", {0.375, 0.505}, {0.393, 0.492}},
        {23, "综合楼", true, false, "teaching", {0.235, 0.350}, {0.231, 0.382}},

        // 39 个道路交叉口与路边接驳节点（100~138）
        {100, "风华路东拐角", false, false, "junction", {0.366, 0.138}, {0.348, 0.115}},
        {101, "风华路-崇实餐厅口", false, false, "junction", {0.474, 0.128}, {0.475, 0.115}},
        {102, "风华路-宣化道北口", false, false, "junction", {0.644, 0.116}, {0.725, 0.115}},
        {103, "风华路西拐角", false, false, "junction", {0.768, 0.108}, {0.874, 0.115}},

        {104, "津卫路东口(国培东)", false, false, "junction", {0.378, 0.278}, {0.348, 0.278}},
        {105, "津卫路-春华道口", false, false, "junction", {0.453, 0.270}, {0.468, 0.278}},
        {133, "津卫路-崇实餐厅支口", false, false, "junction", {0.486, 0.267}, {0.475, 0.278}},
        {106, "津卫路中段(公教楼南)", false, false, "junction", {0.525, 0.263}, {0.514, 0.278}},
        {107, "津卫路-秋实道口", false, false, "junction", {0.588, 0.258}, {0.618, 0.278}},
        {108, "津卫路-宣化道口", false, false, "junction", {0.674, 0.252}, {0.725, 0.278}},
        {137, "津卫路-凌云运动场口", false, false, "junction", {0.738, 0.248}, {0.760, 0.278}},
        {109, "津卫路西口(科技楼东)", false, false, "junction", {0.810, 0.244}, {0.884, 0.278}},

        {110, "北洋路东段(综合楼南)", false, false, "junction", {0.232, 0.466}, {0.232, 0.452}},
        {111, "北洋路中段(国培南口)", false, false, "junction", {0.396, 0.452}, {0.348, 0.452}},
        {112, "北洋路-石门道口", false, false, "junction", {0.402, 0.451}, {0.410, 0.452}},
        {113, "北洋路-春华道口(广场东)", false, false, "junction", {0.478, 0.440}, {0.468, 0.452}},
        {114, "四方广场北缘(顺天北口)", false, false, "junction", {0.545, 0.490}, {0.568, 0.485}},
        {115, "顺天大道-城固西拐角", false, false, "junction", {0.582, 0.416}, {0.568, 0.410}},
        {116, "城固路-秋实道口(图书馆南)", false, false, "junction", {0.618, 0.412}, {0.618, 0.410}},
        {117, "城固路-宣化道口", false, false, "junction", {0.700, 0.402}, {0.725, 0.410}},
        {138, "城固路-餐厅45北口", false, false, "junction", {0.758, 0.397}, {0.776, 0.410}},
        {118, "城固路-校医院口", false, false, "junction", {0.805, 0.392}, {0.845, 0.410}},
        {119, "城固路西门路口", false, false, "junction", {0.854, 0.388}, {0.884, 0.410}},

        {120, "之江路中段(真知御风间)", false, false, "junction", {0.295, 0.616}, {0.300, 0.625}},
        {121, "之江路-石门道口", false, false, "junction", {0.424, 0.604}, {0.410, 0.625}},
        {122, "顺天大道中段(理文楼间)", false, false, "junction", {0.562, 0.600}, {0.568, 0.592}},
        {123, "秋实道中段(美文博间)", false, false, "junction", {0.648, 0.588}, {0.618, 0.585}},
        {124, "宣化道中段(职技四五间)", false, false, "junction", {0.742, 0.578}, {0.725, 0.578}},
        {125, "启智园北路(快递站口)", false, false, "junction", {0.852, 0.568}, {0.845, 0.555}},
        {134, "启智园西外拐角", false, false, "junction", {0.918, 0.560}, {0.892, 0.555}},
        {135, "西门外环南拐角", false, false, "junction", {0.895, 0.386}, {0.892, 0.410}},

        {126, "京兆路-石门道口", false, false, "junction", {0.440, 0.748}, {0.412, 0.755}},
        {127, "京兆路-顺天大道口(北门)", false, false, "junction", {0.580, 0.735}, {0.568, 0.755}},
        {128, "京兆路-秋实道口", false, false, "junction", {0.675, 0.725}, {0.618, 0.755}},
        {129, "京兆路-宣化道口", false, false, "junction", {0.775, 0.715}, {0.725, 0.755}},
        {130, "京兆路西端(后勤南)", false, false, "junction", {0.812, 0.712}, {0.845, 0.755}},

        {131, "石门道中段(体育楼东)", false, false, "junction", {0.412, 0.505}, {0.410, 0.500}},
        {132, "行政楼东路中段", false, false, "junction", {0.390, 0.368}, {0.348, 0.368}},
        {136, "石门道北段(人工智能旁)", false, false, "junction", {0.434, 0.688}, {0.410, 0.688}},
    };

    for (const auto& n : raw) {
        nodes_[n.node_id] = n;
    }
    for (const auto& kv : nodes_) {
        if (kv.second.is_station) {
            station_ids_.push_back(kv.first);
            if (!kv.second.is_depot) {
                customer_station_ids_.push_back(kv.first);
            }
        }
    }
}

double CampusMap::euclidean_meters(int u, int v) const {
    // 统一使用与当前校园底图（师大地图.png）像素对齐的 pos_minimal 坐标，
    // 且不做中途四舍五入，保证欧氏启发函数严格满足三角不等式与 A* 一致性。
    const auto& nu = nodes_.at(u);
    const auto& nv = nodes_.at(v);
    double dx = (nv.pos_minimal.first - nu.pos_minimal.first) * SCALE_X_METERS;
    double dy = (nv.pos_minimal.second - nu.pos_minimal.second) * SCALE_Y_METERS;
    return std::hypot(dx, dy);
}

void CampusMap::build_graph() {
    for (const auto& kv : nodes_) {
        graph_.add_vertex(kv.first);
    }
    edges_.reserve(kRoadEdges.size());
    for (const auto& e : kRoadEdges) {
        double w = euclidean_meters(e.u, e.v);
        graph_.add_undirected_edge(e.u, e.v, w, e.road_name);
        edges_.push_back(RoadEdgeInfo{e.u, e.v, w, e.road_name});
        edge_weights_[make_edge_key(e.u, e.v)] = w;
    }
}

bool CampusMap::is_fully_connected(const std::set<EdgeKey>& blocked) const {
    DijkstraResult res = graph_.dijkstra(0, blocked);
    for (int sid : station_ids_) {
        auto it = res.dist.find(sid);
        if (it == res.dist.end() || it->second >= 1e9) {
            return false;
        }
    }
    return true;
}

std::vector<EdgeKey> CampusMap::apply_road_events(
    const std::vector<EdgeKey>& blocked_edges,
    const std::vector<EdgeKey>& congested_edges,
    double congestion_factor
) {
    congestion_factor_ = std::max(1.0, congestion_factor);
    std::set<EdgeKey> accepted_blocked;
    std::vector<EdgeKey> rejected;

    for (const auto& pair : blocked_edges) {
        EdgeKey ek = make_edge_key(pair.first, pair.second);
        if (edge_weights_.find(ek) == edge_weights_.end()) {
            continue;
        }
        // 站点唯一接驳支路禁止封闭，且不允许破坏 24 站点全连通性（割边守卫）
        if (nodes_.at(ek.first).is_station || nodes_.at(ek.second).is_station) {
            rejected.push_back(ek);
            continue;
        }
        std::set<EdgeKey> trial = accepted_blocked;
        trial.insert(ek);
        if (is_fully_connected(trial)) {
            accepted_blocked.insert(ek);
        } else {
            rejected.push_back(ek);
        }
    }

    std::map<EdgeKey, double> mults;
    for (const auto& pair : congested_edges) {
        EdgeKey ek = make_edge_key(pair.first, pair.second);
        if (edge_weights_.find(ek) != edge_weights_.end() && accepted_blocked.count(ek) == 0) {
            mults[ek] = congestion_factor_;
        }
    }

    blocked_edges_ = std::move(accepted_blocked);
    edge_multipliers_ = std::move(mults);
    rejected_blocks_ = rejected;
    precompute_shortest_paths();
    return rejected;
}

void CampusMap::precompute_shortest_paths() {
    dist_matrix_.clear();
    cost_matrix_.clear();
    prev_matrix_.clear();

    for (int sid : station_ids_) {
        DijkstraResult dres = graph_.dijkstra(sid, blocked_edges_, edge_multipliers_);
        cost_matrix_[sid] = dres.dist;
        prev_matrix_[sid] = dres.prev;

        std::map<int, double> phys_map;
        for (int tid : station_ids_) {
            if (sid == tid) {
                phys_map[tid] = 0.0;
            } else {
                std::vector<int> path = AdjacencyListGraph::reconstruct_path(dres.prev, sid, tid);
                double phys = 0.0;
                for (std::size_t k = 1; k < path.size(); ++k) {
                    auto it = edge_weights_.find(make_edge_key(path[k - 1], path[k]));
                    if (it != edge_weights_.end()) {
                        phys += it->second;
                    }
                }
                phys_map[tid] = std::round(phys * 100.0) / 100.0;
            }
        }
        dist_matrix_[sid] = std::move(phys_map);
    }
    cached_benchmark_ = compute_dijkstra_vs_astar();
}

double CampusMap::get_distance(int u_station, int v_station) const {
    return dist_matrix_.at(u_station).at(v_station);
}

double CampusMap::get_effective_cost(int u_station, int v_station) const {
    return cost_matrix_.at(u_station).at(v_station);
}

std::vector<int> CampusMap::get_path_nodes(int u_station, int v_station) const {
    return AdjacencyListGraph::reconstruct_path(prev_matrix_.at(u_station), u_station, v_station);
}

PathfindingBenchmark CampusMap::compute_dijkstra_vs_astar() const {
    const std::vector<std::pair<int, int>> probe_pairs = {
        {0, 1}, {3, 20}, {11, 23}, {10, 19}, {4, 14}, {2, 15},
    };

    PathfindingBenchmark bm;
    bm.exact_match = true;
    bm.blocked_count = static_cast<int>(blocked_edges_.size());
    bm.congested_count = static_cast<int>(edge_multipliers_.size());

    auto heuristic = [this](int a, int b) { return this->euclidean_meters(a, b); };

    for (const auto& pr : probe_pairs) {
        int u = pr.first;
        int v = pr.second;
        DijkstraResult dres = graph_.dijkstra_with_stats(u, blocked_edges_, edge_multipliers_);
        AStarResult ares = graph_.a_star(u, v, heuristic, blocked_edges_, edge_multipliers_);

        bool exact = std::abs(dres.dist.at(v) - ares.cost) < 1e-3;
        if (!exact) {
            bm.exact_match = false;
        }
        bm.total_dijkstra_expanded += dres.expanded_nodes;
        bm.total_astar_expanded += ares.expanded_nodes;

        double pruned =
            static_cast<double>(dres.expanded_nodes - ares.expanded_nodes) /
            static_cast<double>(std::max(1, dres.expanded_nodes)) * 100.0;

        bm.pairs.push_back(PathPairBench{
            u, v, get_station_name(u), get_station_name(v),
            std::round(ares.cost * 10.0) / 10.0,
            dres.expanded_nodes, ares.expanded_nodes,
            std::round(pruned * 10.0) / 10.0,
        });
    }

    double avg_pruned =
        static_cast<double>(bm.total_dijkstra_expanded - bm.total_astar_expanded) /
        static_cast<double>(std::max(1, bm.total_dijkstra_expanded)) * 100.0;
    bm.pruned_pct = std::round(avg_pruned * 10.0) / 10.0;
    return bm;
}

std::string CampusMap::get_station_name(int sid) const {
    auto it = nodes_.find(sid);
    return (it != nodes_.end()) ? it->second.name : ("站点" + std::to_string(sid));
}

std::string CampusMap::get_node_name(int nid) const {
    auto it = nodes_.find(nid);
    return (it != nodes_.end()) ? it->second.name : ("节点" + std::to_string(nid));
}

bool CampusMap::is_valid_station(int sid) const {
    auto it = nodes_.find(sid);
    return it != nodes_.end() && it->second.is_station;
}

double CampusMap::station_angle_from_depot(int depot_id, int station_id) const {
    const auto& dpos = nodes_.at(depot_id).pos_minimal;
    const auto& spos = nodes_.at(station_id).pos_minimal;
    return std::atan2(
        (spos.second - dpos.second) * SCALE_Y_METERS,
        (spos.first - dpos.first) * SCALE_X_METERS
    );
}

}  // namespace courier
