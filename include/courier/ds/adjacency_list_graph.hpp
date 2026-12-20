#pragma once                     // 防止头文件在同一编译单元中被重复包含

/**
 * @file ds/adjacency_list_graph.hpp
 * @brief 纯手写指针单链表邻接表无向加权图 AdjacencyListGraph（集成堆优化 Dijkstra、欧氏 A* 与顺序栈路径回溯）。
 *
 * 显式依赖：
 * - courier/ds/array_stack.hpp：用于前驱表逆序回溯还原完整路径；
 * - courier/ds/min_heap.hpp   ：用于驱动 Dijkstra 与 A* 的开放列表优先队列。
 */

#include <functional>            // 提供启发式函数回调包装 std::function
#include <limits>                // 提供浮点无穷大 std::numeric_limits<double>::infinity()
#include <map>                   // 提供顶点邻接表头指针、距离表与前驱表 std::map
#include <set>                   // 提供永久标号集/关闭集与封路边集 std::set
#include <stdexcept>             // 提供非法负权边异常 std::invalid_argument
#include <string>                // 提供道路名称 std::string
#include <utility>               // 提供无向边键 std::pair 与 std::move
#include <vector>                // 提供顶点列表与还原路径返回值 std::vector

#include "courier/ds/array_stack.hpp" // 手写顺序栈（用于 reconstruct_path）
#include "courier/ds/min_heap.hpp"    // 手写最小堆（用于 Dijkstra / A* 优先队列）

namespace courier {              // 全系统统一命名空间

using EdgeKey = std::pair<int, int>; // 无向边规范化键类型（始终存 {较小顶点, 较大顶点}）

/// 将无向边两端点 (u, v) 规范化为有序对 (min, max)，确保 (u, v) 与 (v, u) 在集合中视为同一条边
inline EdgeKey make_edge_key(int u, int v) noexcept {
    return (u < v) ? EdgeKey{u, v} : EdgeKey{v, u};
}

/// 邻接表单链表边节点（每个顶点的所有出边用原始指针串联成单链表）
struct AdjEdge {
    int to;                      // 该边指向的相邻顶点编号
    double weight;               // 该边的物理距离权重（米，要求 >= 0）
    std::string road_name;       // 所属校园道路名称（如 "津卫路"、"顺天大道"）
    AdjEdge* next;               // 指向同一顶点的下一条邻边节点（链表尾为 nullptr）

    AdjEdge(int t, double w, std::string name, AdjEdge* nxt)
        : to(t), weight(w), road_name(std::move(name)), next(nxt) {}
};

/// 单源最短路 Dijkstra 的返回结果打包
struct DijkstraResult {
    std::map<int, double> dist;  // 起点到每个顶点的最短有效代价（不可达为 +inf）
    std::map<int, int> prev;     // 最短路径树前驱映射（-1 表示起点或不可达，无前驱）
    int expanded_nodes = 0;      // 统计从最小堆弹出并正式扩展的节点数（用于和 A* 对比剪枝率）
};

/// 点对点启发式搜索 A* 的返回结果打包
struct AStarResult {
    double cost = std::numeric_limits<double>::infinity(); // 起终点最短有效代价（不可达为 +inf）
    std::vector<int> path;                                 // 还原出的完整道路节点序列
    int expanded_nodes = 0;                                // 统计 A* 扩展节点数
};

/// 指针单链表邻接表无向加权图（完整实现 Rule of Five 防止链表内存泄漏）
class AdjacencyListGraph {
public:
    AdjacencyListGraph() = default; // 默认构造空图

    ~AdjacencyListGraph() {      // 析构时释放所有顶点的邻边单链表
        clear();
    }

    AdjacencyListGraph(const AdjacencyListGraph& other) { // 深拷贝构造整张图
        copy_from(other);
    }

    AdjacencyListGraph& operator=(const AdjacencyListGraph& other) { // 深拷贝赋值
        if (this != &other) {    // 自赋值保护
            clear();             // 清空旧图链表
            copy_from(other);    // 深拷贝新图链表
        }
        return *this;
    }

    AdjacencyListGraph(AdjacencyListGraph&& other) noexcept // 移动构造（O(1) 接管 map）
        : heads_(std::move(other.heads_)), edge_count_(other.edge_count_) {
        other.heads_.clear();    // 清空源对象头指针表，防止源对象析构释放同一批节点
        other.edge_count_ = 0;
    }

    AdjacencyListGraph& operator=(AdjacencyListGraph&& other) noexcept { // 移动赋值
        if (this != &other) {
            clear();             // 先释放自身原有边节点
            heads_ = std::move(other.heads_);
            edge_count_ = other.edge_count_;
            other.heads_.clear();// 掏空源对象
            other.edge_count_ = 0;
        }
        return *this;
    }

    /// 释放图中全部动态分配的 AdjEdge 链表节点，恢复为空图
    void clear() noexcept {
        for (auto& kv : heads_) {          // 遍历每个顶点
            AdjEdge* curr = kv.second;     // 拿到该顶点的邻边链表头指针
            while (curr != nullptr) {      // 逐节点顺链释放
                AdjEdge* next = curr->next;// 先保存下一个节点地址再 delete 当前节点
                delete curr;
                curr = next;
            }
        }
        heads_.clear();          // 清空顶点表
        edge_count_ = 0;         // 边数归零
    }

    /// 向图中注册一个顶点（若已存在则不覆盖其链表）
    void add_vertex(int vid) {
        if (heads_.find(vid) == heads_.end()) {
            heads_[vid] = nullptr; // 新顶点初始无邻边，链表头置空
        }
    }

    /// 添加一条无向带权边 (u, v)：采用单链表头插法，时间复杂度 O(1)
    void add_undirected_edge(int u, int v, double weight, const std::string& road_name = "") {
        if (weight < 0.0) {      // Dijkstra 和 A* 数学前提要求非负边权
            throw std::invalid_argument("Dijkstra/A* graph does not allow negative edge weights");
        }
        add_vertex(u);           // 确保两端顶点均已登记
        add_vertex(v);
        // 无向图等价于在 u 的链表头插 u->v、同时在 v 的链表头插 v->u
        heads_[u] = new AdjEdge(v, weight, road_name, heads_[u]);
        heads_[v] = new AdjEdge(u, weight, road_name, heads_[v]);
        ++edge_count_;           // 无向边计数加 1
    }

    /// 获取顶点 u 的邻边链表头指针（供只读遍历使用；顶点不存在返回 nullptr）
    const AdjEdge* neighbors_head(int u) const {
        auto it = heads_.find(u);
        return (it == heads_.end()) ? nullptr : it->second;
    }

    /// 导出图中全部顶点编号列表
    std::vector<int> vertices() const {
        std::vector<int> vs;
        vs.reserve(heads_.size());
        for (const auto& kv : heads_) {
            vs.push_back(kv.first);
        }
        return vs;
    }

    int vertex_count() const noexcept { return static_cast<int>(heads_.size()); } // 顶点数 V
    int edge_count() const noexcept { return edge_count_; }                       // 无向边数 E

    /// 带扩展节点计数的堆优化 Dijkstra（支持动态封路与拥堵倍率），时间复杂度 O((V + E) log V)
    DijkstraResult dijkstra_with_stats(
        int start,                                      // 源点编号
        const std::set<EdgeKey>& blocked_edges = {},    // 当前施工封闭边集（动态跳过）
        const std::map<EdgeKey, double>& edge_multipliers = {} // 拥堵路段耗时倍率表（如 2.5x）
    ) const {
        DijkstraResult res;                             // 准备返回结果
        const double inf = std::numeric_limits<double>::infinity();
        for (const auto& kv : heads_) {                 // 初始化所有顶点距离为 +inf、前驱为 -1
            res.dist[kv.first] = inf;
            res.prev[kv.first] = -1;
        }
        if (heads_.find(start) == heads_.end()) {       // 源点不在图中则直接返回全 +inf 结果
            return res;
        }

        // 最小堆中存放的搜索状态：(当前已知距离 d, 顶点编号 u)
        struct State {
            double d;
            int u;
        };
        auto cmp = [](const State& a, const State& b) { return a.d < b.d; }; // 按距离 d 从小到大排序

        std::set<int> visited;                          // 已确定最终最短路的顶点集合（永久标号集）
        res.dist[start] = 0.0;                          // 源点到自身距离为 0
        MinHeap<State, decltype(cmp)> pq(cmp);          // 使用纯手写最小堆作为优先队列
        pq.push(State{0.0, start});                     // 源点入堆启动松弛过程

        while (!pq.is_empty()) {
            State cur = pq.pop();                       // 弹出当前距离最小的未定标候选点
            if (visited.count(cur.u) != 0) {            // 惰性删除：若该点之前已被更优路径定标则跳过
                continue;
            }
            visited.insert(cur.u);                      // 标记 cur.u 最短路正式敲定
            ++res.expanded_nodes;                       // 累计一次有效节点扩展
            if (cur.d > res.dist[cur.u]) {              // 过期堆项二次守卫
                continue;
            }
            // 遍历顶点 cur.u 的单链表邻边，尝试松弛所有邻居
            for (const AdjEdge* e = neighbors_head(cur.u); e != nullptr; e = e->next) {
                EdgeKey ek = make_edge_key(cur.u, e->to); // 生成无向边规范键
                if (blocked_edges.count(ek) != 0) {       // 若该路段施工封路，则禁止通行直接跳过
                    continue;
                }
                double mult = 1.0;                        // 默认道路通行倍率为 1.0
                auto mit = edge_multipliers.find(ek);     // 查询该边是否处于拥堵状态
                if (mit != edge_multipliers.end()) {
                    mult = mit->second;                   // 拥堵边按倍率放大有效代价（如 ×2.5）
                }
                double nd = cur.d + e->weight * mult;     // 计算经 cur.u 绕行到 e->to 的新距离
                if (nd < res.dist[e->to]) {               // 松弛成功：发现了更短路径
                    res.dist[e->to] = nd;                 // 更新最短距离
                    res.prev[e->to] = cur.u;              // 记录最短路前驱节点
                    pq.push(State{nd, e->to});            // 将更新后的邻居压入最小堆
                }
            }
        }
        return res;
    }

    /// 常规 Dijkstra 便捷包装（直接复用带统计版本）
    DijkstraResult dijkstra(
        int start,
        const std::set<EdgeKey>& blocked_edges = {},
        const std::map<EdgeKey, double>& edge_multipliers = {}
    ) const {
        return dijkstra_with_stats(start, blocked_edges, edge_multipliers);
    }

    /// 基于手写 MinHeap 与 ArrayStack 的欧氏启发式 A* 搜索（f = g + h）
    AStarResult a_star(
        int start,                                            // 起点编号
        int goal,                                             // 目标终点编号
        const std::function<double(int, int)>& heuristic_fn,  // 可采纳启发函数 h(u, goal)（如欧氏直线距离）
        const std::set<EdgeKey>& blocked_edges = {},          // 动态封路边集
        const std::map<EdgeKey, double>& edge_multipliers = {}// 动态拥堵倍率表
    ) const {
        AStarResult res;
        // 起终点任一不存在时返回不可达
        if (heads_.find(start) == heads_.end() || heads_.find(goal) == heads_.end()) {
            return res;
        }
        if (start == goal) {     // 起终点重合的特判：代价 0，路径仅含自身
            res.cost = 0.0;
            res.path = {start};
            res.expanded_nodes = 1;
            return res;
        }

        const double inf = std::numeric_limits<double>::infinity();
        std::map<int, double> g_score; // g(u)：从 start 到 u 的已知最小真实/有效代价
        std::map<int, int> prev;       // 前驱节点表，用于到达终点后用栈回溯路径
        for (const auto& kv : heads_) {
            g_score[kv.first] = inf;
            prev[kv.first] = -1;
        }

        // A* 优先队列元素：f = g + h（总估价），g（已走代价），u（顶点编号）
        struct AStarState {
            double f;
            double g;
            int u;
        };
        // 优先弹出估价 f 最小的节点；f 相同时按 g 从小到大排序
        auto cmp = [](const AStarState& a, const AStarState& b) {
            if (a.f != b.f) {
                return a.f < b.f;
            }
            return a.g < b.g;
        };

        std::set<int> closed;                          // 已扩展完成的关闭列表（Closed Set）
        g_score[start] = 0.0;                          // 起点 g = 0
        MinHeap<AStarState, decltype(cmp)> pq(cmp);    // 开放列表（Open Set）使用手写最小堆
        pq.push(AStarState{heuristic_fn(start, goal), 0.0, start}); // 起点以 f = 0 + h(start, goal) 入堆

        while (!pq.is_empty()) {
            AStarState cur = pq.pop();                 // 取出最有希望（f 最小）的候选节点
            if (closed.count(cur.u) != 0) {            // 若已在关闭列表则跳过过期副本
                continue;
            }
            closed.insert(cur.u);                      // 加入关闭列表
            ++res.expanded_nodes;                      // 统计 A* 扩展节点数

            if (cur.u == goal) {                       // 首次弹出目标点即保证找到全局最优解（h 可采纳且一致）
                res.cost = cur.g;                      // 此时 cur.g 就是精确最短距离
                res.path = reconstruct_path(prev, start, goal); // 用手写顺序栈逆序还原完整路径
                return res;
            }
            if (cur.g > g_score[cur.u]) {              // 跳过非最新 g 值的过期状态
                continue;
            }

            // 扫描 cur.u 的邻边单链表，尝试松弛相邻顶点
            for (const AdjEdge* e = neighbors_head(cur.u); e != nullptr; e = e->next) {
                if (closed.count(e->to) != 0) {        // 邻居已定标关闭则无需再扩展
                    continue;
                }
                EdgeKey ek = make_edge_key(cur.u, e->to);
                if (blocked_edges.count(ek) != 0) {    // 跳过封闭路段
                    continue;
                }
                double mult = 1.0;
                auto mit = edge_multipliers.find(ek);
                if (mit != edge_multipliers.end()) {
                    mult = mit->second;                // 应用拥堵倍率（>= 1.0，不破坏欧氏启发可采纳性）
                }
                double tentative_g = cur.g + e->weight * mult; // 经 cur.u 到达 e->to 的试探 g 值
                if (tentative_g < g_score[e->to]) {            // 找到更短前驱路径
                    g_score[e->to] = tentative_g;              // 更新 g 值
                    prev[e->to] = cur.u;                       // 记录前驱
                    double f_val = tentative_g + heuristic_fn(e->to, goal); // 计算总估价 f = g + h
                    pq.push(AStarState{f_val, tentative_g, e->to});         // 压入开放列表
                }
            }
        }
        return res;              // 队列空仍未到达 goal，说明两顶点不连通
    }

    /// 使用手写顺序栈 ArrayStack 回溯前驱映射，将“终点->起点”的逆序链翻转为“起点->终点”正序轨迹
    static std::vector<int> reconstruct_path(
        const std::map<int, int>& prev_map, // Dijkstra 或 A* 生成的前驱表
        int start,                          // 起点编号
        int target                          // 终点编号
    ) {
        if (start == target) {   // 起终点相同直接返回单点路径
            return {start};
        }
        auto it_target = prev_map.find(target);
        // 若终点不存在前驱（值为 -1），说明不可达，返回空路径
        if (it_target == prev_map.end() || it_target->second == -1) {
            return {};
        }

        ArrayStack<int> stack;   // 借助手写 LIFO 顺序栈实现逆序翻转
        int curr = target;       // 从终点开始往回顺藤摸瓜
        while (curr != -1) {
            stack.push(curr);    // 当前节点入栈
            if (curr == start) { // 一旦回溯到起点立刻终止
                break;
            }
            auto it = prev_map.find(curr);
            curr = (it == prev_map.end()) ? -1 : it->second; // 跳到前驱节点
        }

        // 校验栈顶是否确实回到了起点 start（防止断链返回半截路径）
        if (stack.is_empty() || stack.peek() != start) {
            return {};
        }

        std::vector<int> path;   // 最终正序路径数组
        path.reserve(stack.size());
        while (!stack.is_empty()) { // 依次弹栈，后进先出恰好变成 start -> ... -> target 正序
            path.push_back(stack.pop());
        }
        return path;
    }

private:
    /// 内部深拷贝辅助函数：按原顺序逐条复制所有顶点的单链表
    void copy_from(const AdjacencyListGraph& other) {
        edge_count_ = other.edge_count_;
        for (const auto& kv : other.heads_) {
            AdjEdge* new_head = nullptr;       // 新链表头指针
            AdjEdge** tail_ptr = &new_head;    // 二级指针尾插法：保持与原链表完全相同的节点顺序
            for (const AdjEdge* cur = kv.second; cur != nullptr; cur = cur->next) {
                *tail_ptr = new AdjEdge(cur->to, cur->weight, cur->road_name, nullptr);
                tail_ptr = &((*tail_ptr)->next); // 尾指针前进到新节点的 next 字段地址
            }
            heads_[kv.first] = new_head;       // 登记拷贝后的顶点链表头
        }
    }

    std::map<int, AdjEdge*> heads_; // 顶点编号 -> 邻边单链表头指针（红黑树保证顶点遍历有序）
    int edge_count_ = 0;            // 无向边总条数
};

}  // namespace courier
