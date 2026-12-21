#include "courier/core/campus_map.hpp"

#include <algorithm>  // std::max 等通用算法
#include <cmath>      // std::hypot、std::round、std::abs、std::atan2 等数学函数
#include <stdexcept>  // 标准异常定义（如 std::map::at 越界时抛出 std::out_of_range）

namespace courier {

// 匿名命名空间（C++ 推荐做法）：其中定义的类型和常量仅在当前 .cpp 编译单元内可见，避免全局符号冲突
namespace {

/// 静态道路边定义表的一行数据结构（仅用于建图初始化）
struct RawEdgeDef {
    int u;                  // 无向边端点 A 的节点 ID
    int v;                  // 无向边端点 B 的节点 ID
    const char* road_name;  // 指向只读静态字符串字面量的道路名称（避免初始化时构造大量 std::string）
};

/**
 * 河北师范大学裕华校区完整无向道路拓扑表（共 59 条真实道路骨架边 + 24 条业务站点路边停靠支路，合计 83 条无向边）：
 * - 所有业务站点均定位在建筑门口紧贴真实马路的“路边停靠点”，以极短垂直支路（约 10~20m）接入道路层，
 *   既严格保持“业务站点度数 ≡ 1”的双层防穿楼拓扑，又彻底消除车辆斜刺穿入建筑内部的视觉与物理失真；
 * - 每条边的物理长度在 build_graph() 中由两端点正交米制坐标按欧氏距离动态算出，严格保障 A* 一致性。
 */
const std::vector<RawEdgeDef> kRoadEdges = {
    // ---- 第 1 组横向干道（Row 1）：风华路（严格沿校区顶侧真实道路横贯东西） ----
    {100, 141, "风华路"}, {141, 101, "风华路"}, {101, 142, "风华路"},
    {142, 102, "风华路"}, {102, 103, "风华路"},

    // ---- 第 2 组横向干道（Row 2）：津卫路（精确拆分为春华道口 150 与崇实东道口 133 两个错位丁字口，绝不切崇实园/公教楼角） ----
    {104, 150, "津卫路"}, {150, 133, "津卫路"},
    {133, 106, "津卫路"}, {106, 107, "津卫路"}, {107, 108, "津卫路"}, {108, 137, "津卫路"}, {137, 109, "津卫路"},

    // ---- 第 3 组横向干道（Row 3）：北洋路 — 四方广场南缘环道 — 城固路（校园中部东西大动脉，绕行四方广场绝不穿中心） ----
    {110, 112, "北洋路"}, {112, 113, "北洋路"},
    {113, 139, "四方广场环道"}, {139, 114, "四方广场环道"},
    {115, 116, "城固路"}, {116, 143, "城固路"}, {143, 117, "城固路"},
    {117, 138, "城固路"}, {138, 146, "城固路"}, {146, 119, "城固路"}, {119, 152, "城固路"},

    // ---- 第 4 组横向联络道（Row 4）：之江路 + 文博启智南路（沿美术/博物馆/启智园南缘真实道路贯通） ----
    {120, 121, "之江路"},
    {123, 151, "文博南路"}, {151, 153, "文博南路"}, {153, 124, "文博南路"}, {124, 125, "启智南路"}, {125, 130, "启智南路"},

    // ---- 第 5 组横向干道（Row 5）：京兆路（沿北门方向贯通石门道、顺天大道、文科楼南、秋实道至宣化道） ----
    {126, 127, "京兆路"}, {127, 149, "京兆路"}, {149, 128, "京兆路"}, {128, 129, "京兆路"},

    // ---- 纵向干道群（严格贴合双底图真实纵向道路，全路网零穿楼） ----
    {100, 104, "国培东路"}, {104, 132, "国培东路"}, {132, 112, "国培东路"},
    {112, 131, "石门道"},   {131, 121, "石门道"},   {121, 136, "石门道"}, {136, 126, "石门道"},
    {101, 133, "崇实东道"}, {150, 113, "春华道"},
    {115, 114, "顺天大道"}, {114, 122, "顺天大道"}, {122, 127, "顺天大道"},
    {107, 144, "秋实道"},   {144, 116, "秋实道"},   {116, 123, "秋实道"}, {151, 128, "秋实道"},
    {102, 145, "宣化道"},   {145, 108, "宣化道"},   {108, 117, "宣化道"},
    {117, 124, "宣化道"},   {124, 148, "宣化道"},   {148, 147, "宣化道"}, {147, 129, "宣化道"},
    {103, 109, "西环路"},   {109, 119, "西环路"},   {152, 130, "西环路"},

    // ---- 24 个业务站点（节点 0~23）垂直路边停靠支路：每站度数严格为 1 且紧贴真实道路路缘，零斜刺穿楼 ----
    {0, 104, "国培中心路边停靠点"},     {1, 125, "启智园路边停靠点"},
    {2, 132, "行政楼门口停靠点"},       {3, 141, "崇实园北门停靠点"},
    {4, 106, "餐厅123南门停靠点"},      {5, 142, "诚朴园北门停靠点"},
    {6, 106, "公教楼北门停靠点"},       {7, 139, "时光塔广场停靠点"},
    {8, 143, "图书馆北门停靠点"},       {9, 144, "师生活动中心停靠点"},
    {10, 145, "凌云运动场入口停靠点"},  {11, 153, "博物馆南门停靠点"},
    {12, 146, "校医院南门停靠点"},      {13, 138, "餐厅45北门停靠点"},
    {14, 147, "后勤集团门口停靠点"},    {15, 148, "职技楼门口停靠点"},
    {16, 149, "文科楼群南门停靠点"},    {17, 114, "美术楼西门停靠点"},
    {18, 122, "理科楼群东门停靠点"},    {19, 136, "人工智能大厦停靠点"},
    {20, 120, "御风运动场北门停靠点"},  {21, 120, "真知讲堂南门停靠点"},
    {22, 131, "体育楼东门停靠点"},      {23, 110, "综合楼南门停靠点"},
};

}  // namespace

/// 获取系统内置的 3 套典型校园动态交通事件预设
const std::vector<RoadEventPreset>& get_road_event_presets() {
    // static const 局部静态常量：首次调用时只构造一次并常驻内存，返回 const& 零拷贝
    // 每项聚合初始化顺序：{预设ID, 中文名称, 详细说明, 封闭路段列表, 拥堵路段列表}
    static const std::vector<RoadEventPreset> presets = {
        RoadEventPreset{
            "jinwei_closed",
            "津卫路中段施工封路",
            "截断津卫路东西贯通段（保留公教楼与餐厅支口可达），车辆自动改走风华路或北洋路-城固路绕行",
            {{104, 150}, {106, 107}},
            {},
        },
        RoadEventPreset{
            "library_congested",
            "下课高峰图书馆小路拥堵",
            "下课人流集中于图书馆周边小路与秋实道（通行代价 ×2.5），车辆自动避开拥堵段改走顺天大道或宣化道",
            {},
            {{144, 116}, {115, 116}, {116, 123}},
        },
        RoadEventPreset{
            "chenggu_closed",
            "城固路西段管网维修",
            "截断城固路贯通段（保留图书馆、餐厅45与校医院单侧可达），启智园车辆自动绕行宣化道或西环路",
            {{116, 143}, {146, 119}},
            {},
        },
    };
    return presets;
}

/// 按 preset_id 查找内置交通预设；使用 C++17 std::optional 明确表达“可能查无此项”
std::optional<RoadEventPreset> find_road_event_preset(const std::string& preset_id) {
    // 使用 const auto& 范围 for 遍历只读预设列表，避免逐项值拷贝
    for (const auto& p : get_road_event_presets()) {
        // 找到匹配 ID 时返回该预设副本（隐式包装为 std::optional<RoadEventPreset>）
        if (p.id == preset_id) {
            return p;
        }
    }
    // 遍历结束仍未命中，返回空 optional
    return std::nullopt;
}

/// CampusMap 构造函数：成员初始化列表设置拥堵倍率，随后完成“节点初始化 -> 建图 -> 应用路况并预计算最短路”三步
CampusMap::CampusMap(
    const std::vector<EdgeKey>& blocked_edges,
    const std::vector<EdgeKey>& congested_edges,
    double congestion_factor
)
    : congestion_factor_(congestion_factor) {
    // 第 1 步：加载 72 个校园业务站点与道路交叉口元数据
    init_nodes();
    // 第 2 步：构建无向加权邻接表并计算每条道路的真实物理米数
    build_graph();
    // 第 3 步：应用初始封路/拥堵事件，同时触发 24x24 全源最短路矩阵预计算
    apply_road_events(blocked_edges, congested_edges, congestion_factor);
}

/// 初始化校园双层路网全部 72 个节点（2 个快递中心 + 22 个客户站点 + 48 个道路交叉口/路边停靠口）
void CampusMap::init_nodes() {
    /**
     * 节点静态定义表，每行对应 MapNode 结构体字段顺序：
     * {node_id, 中文名称, is_station(是否业务站点), is_depot(是否快递中心),
     *  category(功能区分类), pos_handdrawn(手绘风格底图归一化坐标), pos_minimal(标准校区底图对齐归一化坐标)}
     *
     * 所有 24 个业务站点均定位在紧贴真实马路的建筑门口路边停靠点（垂直偏移 0.010~0.014，约 10~18m），
     * 彻底杜绝小车斜线扎入建筑内部。
     */
    const std::vector<MapNode> raw = {
        // ---- 分组 1：2 个快递中心（充电桩所在地，均位于建筑紧贴干道的路边停靠口） ----
        {0, "国培中心", true, true, "depot", {0.370, 0.273}, {0.382, 0.281}},
        {1, "启智园", true, true, "depot", {0.822, 0.556}, {0.859, 0.550}},

        // ---- 分组 2：22 个校园业务站点（节点 2~23，全部对齐建筑门口紧贴真实道路的路缘停靠点） ----
        {2, "行政楼", true, false, "teaching", {0.405, 0.368}, {0.415, 0.372}},
        {3, "崇实园", true, false, "living", {0.432, 0.138}, {0.434, 0.128}},
        {4, "餐厅123", true, false, "living", {0.522, 0.249}, {0.512, 0.267}},
        {5, "诚朴园", true, false, "living", {0.594, 0.132}, {0.600, 0.128}},
        {6, "公教楼", true, false, "teaching", {0.522, 0.277}, {0.512, 0.295}},
        {7, "时光塔(四方广场)", true, false, "landmark", {0.515, 0.456}, {0.515, 0.488}},
        {8, "图书馆", true, false, "teaching", {0.650, 0.427}, {0.652, 0.424}},
        {9, "师生活动中心", true, false, "sports", {0.606, 0.340}, {0.629, 0.352}},
        {10, "凌云运动场", true, false, "sports", {0.660, 0.168}, {0.738, 0.165}},
        {11, "博物馆", true, false, "teaching", {0.696, 0.560}, {0.692, 0.554}},
        {12, "校医院", true, false, "living", {0.794, 0.380}, {0.810, 0.396}},
        {13, "餐厅45", true, false, "living", {0.758, 0.411}, {0.776, 0.424}},
        {14, "后勤集团", true, false, "living", {0.780, 0.660}, {0.742, 0.662}},
        {15, "职技楼", true, false, "teaching", {0.749, 0.632}, {0.738, 0.632}},
        {16, "文科楼群", true, false, "teaching", {0.664, 0.706}, {0.640, 0.740}},
        {17, "美术楼", true, false, "teaching", {0.562, 0.492}, {0.581, 0.502}},
        {18, "理科楼群", true, false, "teaching", {0.560, 0.635}, {0.555, 0.640}},
        {19, "人工智能大厦", true, false, "teaching", {0.422, 0.682}, {0.424, 0.688}},
        {20, "御风运动场", true, false, "sports", {0.295, 0.630}, {0.300, 0.639}},
        {21, "真知讲堂", true, false, "teaching", {0.295, 0.602}, {0.300, 0.611}},
        {22, "体育楼", true, false, "teaching", {0.398, 0.502}, {0.397, 0.492}},
        {23, "综合楼", true, false, "teaching", {0.232, 0.451}, {0.232, 0.439}},

        // ---- 分组 3：48 个道路交叉口与路边停靠接入点（严格压在双底图真实道路中心线上） ----
        // 子组 3.1：风华路沿线节点（100, 141, 101, 142, 102, 103）
        {100, "风华路东拐角", false, false, "junction", {0.366, 0.135}, {0.398, 0.114}},
        {141, "风华路-崇实园口", false, false, "junction", {0.432, 0.130}, {0.434, 0.114}},
        {101, "风华路-崇实餐厅口", false, false, "junction", {0.474, 0.127}, {0.475, 0.114}},
        {142, "风华路-诚朴园口", false, false, "junction", {0.594, 0.118}, {0.600, 0.114}},
        {102, "风华路-宣化道北口", false, false, "junction", {0.638, 0.114}, {0.725, 0.114}},
        {103, "风华路西拐角", false, false, "junction", {0.762, 0.104}, {0.875, 0.114}},

        // 子组 3.2：津卫路沿线节点（104, 150, 133, 106, 107, 108, 137, 109）
        {104, "津卫路东口(国培东)", false, false, "junction", {0.382, 0.273}, {0.398, 0.281}},
        {150, "津卫路-春华道口", false, false, "junction", {0.456, 0.268}, {0.468, 0.281}},
        {133, "津卫路-崇实东道口", false, false, "junction", {0.488, 0.265}, {0.475, 0.281}},
        {106, "津卫路中段(公教餐厅口)", false, false, "junction", {0.522, 0.263}, {0.512, 0.281}},
        {107, "津卫路-秋实道口", false, false, "junction", {0.584, 0.258}, {0.616, 0.281}},
        {108, "津卫路-宣化道口", false, false, "junction", {0.668, 0.252}, {0.725, 0.281}},
        {137, "津卫路-凌云运动场口", false, false, "junction", {0.738, 0.248}, {0.760, 0.281}},
        {109, "津卫路西口", false, false, "junction", {0.812, 0.244}, {0.883, 0.281}},

        // 子组 3.3：北洋路 — 四方广场南缘环道 — 城固路沿线节点
        {110, "北洋路东段(综合楼南)", false, false, "junction", {0.232, 0.466}, {0.232, 0.453}},
        {112, "北洋路-石门道口", false, false, "junction", {0.402, 0.448}, {0.406, 0.453}},
        {113, "北洋路-春华道口(广场西)", false, false, "junction", {0.480, 0.438}, {0.475, 0.453}},
        {139, "四方广场南缘入口", false, false, "junction", {0.515, 0.468}, {0.515, 0.502}},
        {114, "顺天大道-广场东口(美术西)", false, false, "junction", {0.548, 0.486}, {0.568, 0.502}},
        {115, "顺天大道-城固西拐角", false, false, "junction", {0.582, 0.416}, {0.568, 0.410}},
        {116, "城固路-秋实道口(图书馆西)", false, false, "junction", {0.616, 0.422}, {0.616, 0.410}},
        {143, "城固路-图书馆北口", false, false, "junction", {0.650, 0.414}, {0.652, 0.410}},
        {117, "城固路-宣化道口", false, false, "junction", {0.706, 0.402}, {0.725, 0.410}},
        {138, "城固路-餐厅45北口", false, false, "junction", {0.758, 0.397}, {0.776, 0.410}},
        {146, "城固路-校医院南口", false, false, "junction", {0.794, 0.393}, {0.810, 0.410}},
        {119, "城固路-校医院东口", false, false, "junction", {0.854, 0.388}, {0.883, 0.410}},
        {152, "城固路-西门启智口", false, false, "junction", {0.886, 0.385}, {0.896, 0.410}},

        // 子组 3.4：之江路与文博启智南路沿线节点（120, 121, 122, 123, 151, 153, 124, 125, 130）
        {120, "之江路中段(真知御风间)", false, false, "junction", {0.295, 0.616}, {0.300, 0.625}},
        {121, "之江路-石门道口", false, false, "junction", {0.424, 0.594}, {0.410, 0.625}},
        {122, "顺天大道中段(理科楼东)", false, false, "junction", {0.574, 0.635}, {0.568, 0.640}},
        {123, "秋实道-美博南口", false, false, "junction", {0.654, 0.568}, {0.616, 0.568}},
        {151, "秋实道-文职北口", false, false, "junction", {0.662, 0.570}, {0.680, 0.568}},
        {153, "文博南路-博物馆口", false, false, "junction", {0.696, 0.572}, {0.692, 0.568}},
        {124, "宣化道-启智南路口", false, false, "junction", {0.748, 0.575}, {0.725, 0.568}},
        {125, "启智南路(启智园门口)", false, false, "junction", {0.822, 0.568}, {0.859, 0.568}},
        {130, "启智园西环拐角", false, false, "junction", {0.936, 0.555}, {0.896, 0.568}},

        // 子组 3.5：京兆路沿线节点（126, 127, 149, 128, 129）
        {126, "京兆路-石门道口", false, false, "junction", {0.444, 0.742}, {0.410, 0.755}},
        {127, "京兆路-顺天大道口(北门)", false, false, "junction", {0.588, 0.728}, {0.568, 0.755}},
        {149, "京兆路-文科楼群南口", false, false, "junction", {0.664, 0.718}, {0.640, 0.755}},
        {128, "京兆路-秋实道口(文职间)", false, false, "junction", {0.692, 0.716}, {0.680, 0.755}},
        {129, "京兆路-宣化道口", false, false, "junction", {0.778, 0.706}, {0.725, 0.755}},

        // 子组 3.6：纵向干道中间停靠接入点（服务行政楼、体育楼、人工智能大厦、师生活动中心、凌云运动场、职技楼、后勤集团）
        {131, "石门道中段(体育楼东)", false, false, "junction", {0.411, 0.502}, {0.410, 0.492}},
        {132, "国培东路(行政楼西口)", false, false, "junction", {0.393, 0.368}, {0.402, 0.372}},
        {136, "石门道北段(人工智能东)", false, false, "junction", {0.436, 0.682}, {0.410, 0.688}},
        {144, "秋实道北段(活动中心西)", false, false, "junction", {0.594, 0.340}, {0.616, 0.352}},
        {145, "宣化道北段(凌云运动场西)", false, false, "junction", {0.647, 0.168}, {0.725, 0.165}},
        {148, "宣化道南段(职技楼东口)", false, false, "junction", {0.761, 0.630}, {0.725, 0.632}},
        {147, "宣化道南段(后勤集团西口)", false, false, "junction", {0.768, 0.662}, {0.725, 0.662}},
    };

    // 将原始节点表写入有序映射 nodes_（键为 node_id，std::map 保证按节点 ID 升序排列）
    for (const auto& n : raw) {
        nodes_[n.node_id] = n;
    }
    // 遍历有序节点表，按角色提取业务站点 ID 列表与普通客户站点 ID 列表
    for (const auto& kv : nodes_) {
        // kv.first 是节点 ID，kv.second 是对应的 MapNode 结构体
        if (kv.second.is_station) {
            // 全部 24 个业务站点（含快递中心 0、1）加入 station_ids_
            station_ids_.push_back(kv.first);
            // 排除快递中心后，其余 22 个普通业务点加入 customer_station_ids_
            if (!kv.second.is_depot) {
                customer_station_ids_.push_back(kv.first);
            }
        }
    }
}

/// 计算任意两节点间的真实物理欧氏距离（单位：米）
double CampusMap::euclidean_meters(int u, int v) const {
    // 统一使用与当前校园底图（师大地图.png）像素对齐的 pos_minimal 坐标，
    // 且不做中途四舍五入，保证欧氏启发函数严格满足三角不等式与 A* 一致性（h(u,v) <= w(u,k) + h(k,v)）。
    // 使用 std::map::at() 进行带越界检查的只读访问（const 成员函数中不可用 operator[]）
    const auto& nu = nodes_.at(u);
    const auto& nv = nodes_.at(v);
    // 将横向归一化坐标差值换算为物理米数 dx
    double dx = (nv.pos_minimal.first - nu.pos_minimal.first) * SCALE_X_METERS;
    // 将纵向归一化坐标差值换算为物理米数 dy
    double dy = (nv.pos_minimal.second - nu.pos_minimal.second) * SCALE_Y_METERS;
    // 使用标准库 std::hypot(dx, dy) 计算 sqrt(dx^2 + dy^2)，比手写平方开根号更能避免浮点溢出与精度损失
    return std::hypot(dx, dy);
}

/// 根据节点表与静态边表构建无向加权邻接表图
void CampusMap::build_graph() {
    // 第 1 步：将全部 72 个节点注册为邻接表顶点
    for (const auto& kv : nodes_) {
        graph_.add_vertex(kv.first);
    }
    // 预先为 edges_ 分配足够容量，避免 push_back 过程中多次重新分配内存和拷贝
    edges_.reserve(kRoadEdges.size());
    // 第 2 步：遍历所有无向边定义，计算物理边长并写入图结构与辅助索引
    for (const auto& e : kRoadEdges) {
        // 用两端点欧氏距离作为该段道路的真实物理长度（米）
        double w = euclidean_meters(e.u, e.v);
        // 向手写邻接表添加双向（无向）边及其路名
        graph_.add_undirected_edge(e.u, e.v, w, e.road_name);
        // 保存静态边元数据，供前端绘制校园道路底图
        edges_.push_back(RoadEdgeInfo{e.u, e.v, w, e.road_name});
        // 使用规范化无向键 make_edge_key(u, v)（确保 first <= second）登记边权，支持 O(log E) 查边
        edge_weights_[make_edge_key(e.u, e.v)] = w;
    }
}

/// 割边守卫检测：判断在屏蔽 blocked 边集后，24 个业务站点之间是否仍全部连通
bool CampusMap::is_fully_connected(const std::set<EdgeKey>& blocked) const {
    // 以 0 号站点（国培中心）为单源运行一次无拥堵加权的 Dijkstra 可达性搜索
    DijkstraResult res = graph_.dijkstra(0, blocked);
    // 逐一检查 24 个业务站点是否均能从 0 号站到达
    for (int sid : station_ids_) {
        auto it = res.dist.find(sid);
        // 若站点未出现在距离表中，或最短距离达到 1e9 不可达哨兵阈值，说明存在孤立站点
        if (it == res.dist.end() || it->second >= 1e9) {
            return false;
        }
    }
    // 无向图中只要 0 号站能到达所有 24 个业务站点，则任意两业务站点间必然两两连通
    return true;
}

/// 应用动态封路与拥堵路段，内置割边守卫，更新后自动重算全源最短路矩阵
std::vector<EdgeKey> CampusMap::apply_road_events(
    const std::vector<EdgeKey>& blocked_edges,
    const std::vector<EdgeKey>& congested_edges,
    double congestion_factor
) {
    // 拥堵倍率下限钳位到 1.0，防止出现小于 1.0 的“越拥堵越快”非法参数
    congestion_factor_ = std::max(1.0, congestion_factor);
    // accepted_blocked 存放通过安全检验的封路边；rejected 存放被拒绝封锁的非法/割边
    std::set<EdgeKey> accepted_blocked;
    std::vector<EdgeKey> rejected;

    // 逐条审查用户或预设请求封闭的路段
    for (const auto& pair : blocked_edges) {
        // 规范化端点顺序为 (min(u,v), max(u,v))，保证无向边键值唯一
        EdgeKey ek = make_edge_key(pair.first, pair.second);
        // 若该边根本不在校园路网中，直接忽略
        if (edge_weights_.find(ek) == edge_weights_.end()) {
            continue;
        }
        // 业务站点唯一接驳支路禁止封闭（封闭必导致该站点孤立），直接记入拒绝列表
        if (nodes_.at(ek.first).is_station || nodes_.at(ek.second).is_station) {
            rejected.push_back(ek);
            continue;
        }
        // 割边守卫试探：先在已接受的封路集副本上试探性加入当前边 ek
        std::set<EdgeKey> trial = accepted_blocked;
        trial.insert(ek);
        // 仅当加入该封路边后 24 个业务站点仍全连通时，才正式批准封闭
        if (is_fully_connected(trial)) {
            accepted_blocked.insert(ek);
        } else {
            // 否则说明 ek 在当前残余路网中构成割边，拒绝封锁并反馈给调用方
            rejected.push_back(ek);
        }
    }

    // 构建拥堵边的通行代价倍率映射表
    std::map<EdgeKey, double> mults;
    for (const auto& pair : congested_edges) {
        // 同样规范化为无向边键
        EdgeKey ek = make_edge_key(pair.first, pair.second);
        // 仅对存在于路网且未被完全封闭（accepted_blocked.count(ek) == 0）的边设置拥堵倍率
        if (edge_weights_.find(ek) != edge_weights_.end() && accepted_blocked.count(ek) == 0) {
            mults[ek] = congestion_factor_;
        }
    }

    // 使用 std::move（C++11/17 移动语义）接管局部容器内存，零深拷贝更新成员变量
    blocked_edges_ = std::move(accepted_blocked);
    edge_multipliers_ = std::move(mults);
    // 记录本次被拒绝的封路边，便于状态接口查询展示
    rejected_blocks_ = rejected;
    // 路网权值与连通性已变更，立即重算 24x24 全源最短路矩阵与寻路性能基准
    precompute_shortest_paths();
    // 返回被拒绝的封路列表，提示前端或调用方哪些封路因割边守卫被拦截
    return rejected;
}

/// 预计算 24x24 业务站点间的有效通行代价矩阵、前驱路径矩阵与真实物理里程矩阵
void CampusMap::precompute_shortest_paths() {
    // 先清空旧路况下缓存的三大矩阵
    dist_matrix_.clear();
    cost_matrix_.clear();
    prev_matrix_.clear();

    // 以全部 24 个业务站点逐一作为源点执行堆优化 Dijkstra
    for (int sid : station_ids_) {
        // 在当前封路与拥堵加权下，求解源点 sid 到全图所有节点的最优有效代价与前驱表
        DijkstraResult dres = graph_.dijkstra(sid, blocked_edges_, edge_multipliers_);
        // 存入有效通行代价矩阵（用于耗时估算和诱导调度器避开拥堵路段）
        cost_matrix_[sid] = dres.dist;
        // 存入最短路径前驱表（用于后续用顺序栈 O(L) 还原完整交叉口轨迹）
        prev_matrix_[sid] = dres.prev;

        // 沿拥堵绕行后的最优路径，逐段累加真实物理长度（米）——行驶耗电只与真实里程有关，不随拥堵倍增
        std::map<int, double> phys_map;
        for (int tid : station_ids_) {
            if (sid == tid) {
                // 同站到同站物理距离为 0
                phys_map[tid] = 0.0;
            } else {
                // 使用手写顺序栈回溯还原从 sid 到 tid 的完整节点序列
                std::vector<int> path = AdjacencyListGraph::reconstruct_path(dres.prev, sid, tid);
                double phys = 0.0;
                // 累加路径上每一条相邻边 (path[k-1], path[k]) 的原始物理米数
                for (std::size_t k = 1; k < path.size(); ++k) {
                    auto it = edge_weights_.find(make_edge_key(path[k - 1], path[k]));
                    if (it != edge_weights_.end()) {
                        phys += it->second;
                    }
                }
                // 四舍五入保留两位小数（厘米级精度），防止微小浮点尾数抖动影响审计比对
                phys_map[tid] = std::round(phys * 100.0) / 100.0;
            }
        }
        // 使用 std::move 将当前源点的距离行移入物理里程矩阵
        dist_matrix_[sid] = std::move(phys_map);
    }
    // 路网更新完成后同步刷新 Dijkstra vs A* 实测基准缓存
    cached_benchmark_ = compute_dijkstra_vs_astar();
}

/// 查表获取两业务站点间的真实物理里程（米）
double CampusMap::get_distance(int u_station, int v_station) const {
    return dist_matrix_.at(u_station).at(v_station);
}

/// 查表获取两业务站点间含拥堵加权的有效通行代价（等效米数）
double CampusMap::get_effective_cost(int u_station, int v_station) const {
    return cost_matrix_.at(u_station).at(v_station);
}

/// 基于缓存的前驱表，调用手写顺序栈还原两业务站点间的完整道路节点序列
std::vector<int> CampusMap::get_path_nodes(int u_station, int v_station) const {
    return AdjacencyListGraph::reconstruct_path(prev_matrix_.at(u_station), u_station, v_station);
}

/// 在当前动态路网下，对 6 组代表性跨区起终点实测对比堆优化 Dijkstra 与欧氏启发 A* 的寻路性能
PathfindingBenchmark CampusMap::compute_dijkstra_vs_astar() const {
    // 选取 6 组覆盖校区东西/南北对角线的代表性业务站点对进行探测
    const std::vector<std::pair<int, int>> probe_pairs = {
        {0, 1}, {3, 20}, {11, 23}, {10, 19}, {4, 14}, {2, 15},
    };

    PathfindingBenchmark bm;
    // 先假设 A* 与 Dijkstra 最优代价 100% 吻合，若任一探测对出现误差则置 false
    bm.exact_match = true;
    // 记录当前生效的封路边数与拥堵边数（static_cast<int> 将无符号 size_t 显式转为 int 避免窄化警告）
    bm.blocked_count = static_cast<int>(blocked_edges_.size());
    bm.congested_count = static_cast<int>(edge_multipliers_.size());

    // 定义 C++17 Lambda 表达式，捕获当前对象指针 [this]，把欧氏距离成员函数包装成 A* 启发函数 h(a, b)
    auto heuristic = [this](int a, int b) { return this->euclidean_meters(a, b); };

    // 逐对运行 Dijkstra 与 A* 并采集扩展节点数和剪枝率
    for (const auto& pr : probe_pairs) {
        int u = pr.first;
        int v = pr.second;
        // 运行带扩展节点计数的堆优化 Dijkstra（无方向引导，盲目向外波前扩散）
        DijkstraResult dres = graph_.dijkstra_with_stats(u, blocked_edges_, edge_multipliers_);
        // 运行带欧氏直线距离启发的 A*（有目标方向引导，且因边权 >= 欧氏距离故保证最优性）
        AStarResult ares = graph_.a_star(u, v, heuristic, blocked_edges_, edge_multipliers_);

        // 验证 A* 求得的最优代价与 Dijkstra 的绝对误差是否小于 1e-3（验证启发函数可采纳性）
        bool exact = std::abs(dres.dist.at(v) - ares.cost) < 1e-3;
        if (!exact) {
            bm.exact_match = false;
        }
        // 累加 6 组测试的总扩展节点数，用于计算全局平均剪枝率
        bm.total_dijkstra_expanded += dres.expanded_nodes;
        bm.total_astar_expanded += ares.expanded_nodes;

        // 计算当前起终点对的搜索空间剪枝百分比：(Dijkstra扩展数 - A*扩展数) / Dijkstra扩展数 * 100%
        // 分母使用 std::max(1, ...) 防止除零
        double pruned =
            static_cast<double>(dres.expanded_nodes - ares.expanded_nodes) /
            static_cast<double>(std::max(1, dres.expanded_nodes)) * 100.0;

        // 将单组对比指标（代价与剪枝率保留 1 位小数）记录到基准结果列表
        bm.pairs.push_back(PathPairBench{
            u, v, get_station_name(u), get_station_name(v),
            std::round(ares.cost * 10.0) / 10.0,
            dres.expanded_nodes, ares.expanded_nodes,
            std::round(pruned * 10.0) / 10.0,
        });
    }

    // 汇总计算全部探测对的整体平均节点剪枝率（%）
    double avg_pruned =
        static_cast<double>(bm.total_dijkstra_expanded - bm.total_astar_expanded) /
        static_cast<double>(std::max(1, bm.total_dijkstra_expanded)) * 100.0;
    // 保留 1 位小数存入汇总字段
    bm.pruned_pct = std::round(avg_pruned * 10.0) / 10.0;
    return bm;
}

/// 根据业务站点 ID 查询中文站名；未找到时返回兜底名称
std::string CampusMap::get_station_name(int sid) const {
    auto it = nodes_.find(sid);
    // 三目运算符：命中则返回节点名称，否则拼接 "站点" + ID
    return (it != nodes_.end()) ? it->second.name : ("站点" + std::to_string(sid));
}

/// 校验节点 ID 是否存在且属于 24 个合法业务站点之一
bool CampusMap::is_valid_station(int sid) const {
    auto it = nodes_.find(sid);
    // 短路与运算：先确保迭代器有效再访问 it->second.is_station
    return it != nodes_.end() && it->second.is_station;
}

/// 计算客户站点相对于快递中心在真实米制平面上的方位极角（弧度），用于扫描聚类（Sweep）分区
double CampusMap::station_angle_from_depot(int depot_id, int station_id) const {
    // 分别读取快递中心与目标站点的标准对齐坐标
    const auto& dpos = nodes_.at(depot_id).pos_minimal;
    const auto& spos = nodes_.at(station_id).pos_minimal;
    // 使用 std::atan2(dy, dx) 计算四象限极角（单位：弧度，范围 (-π, π]），乘以米制比例尺还原真实纵横比
    return std::atan2(
        (spos.second - dpos.second) * SCALE_Y_METERS,
        (spos.first - dpos.first) * SCALE_X_METERS
    );
}

}  // namespace courier
