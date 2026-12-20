#pragma once

/**
 * @file data_structures.hpp
 * @brief 纯手写核心数据结构与经典算法模块（ISO C++17）。
 *
 * 严格覆盖《数据结构与算法》课程设计核心要求，不依赖 std::stack / std::queue /
 * std::priority_queue / std::sort 实现核心业务结构：
 * 1. ArrayStack<T>          —— 动态扩容顺序栈（RAII 裸数组 + Rule of Five，用于路径回溯与状态回滚）
 * 2. CircularQueue<T>       —— 动态扩容循环队列（RAII 环形数组，用于各班次请求 FIFO 缓冲）
 * 3. MinHeap<T, Compare>    —— 完全二叉树最小堆（带插入序号稳定破平，驱动 Dijkstra、A*、CW、ALNS）
 * 4. merge_sort<T, Compare> —— 稳定归并排序 O(n log n)（用于订单归档、极角扫描与相关性排序）
 * 5. AdjacencyListGraph     —— 指针单链表邻接表无向加权图（支持动态封路/拥堵、Dijkstra 与 A*）
 */

#include <algorithm>
#include <cstddef>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace courier {

// ============================================================================
// 1. 顺序栈 ArrayStack<T>（后进先出 LIFO，RAII 手动管理动态数组）
// ============================================================================
template <typename T>
class ArrayStack {
public:
    explicit ArrayStack(std::size_t initial_capacity = 8)
        : data_(nullptr), size_(0), capacity_(initial_capacity < 4 ? 4 : initial_capacity) {
        data_ = new T[capacity_];
    }

    ~ArrayStack() {
        delete[] data_;
    }

    ArrayStack(const ArrayStack& other)
        : data_(new T[other.capacity_]), size_(other.size_), capacity_(other.capacity_) {
        for (std::size_t i = 0; i < size_; ++i) {
            data_[i] = other.data_[i];
        }
    }

    ArrayStack& operator=(const ArrayStack& other) {
        if (this == &other) {
            return *this;
        }
        T* new_data = new T[other.capacity_];
        for (std::size_t i = 0; i < other.size_; ++i) {
            new_data[i] = other.data_[i];
        }
        delete[] data_;
        data_ = new_data;
        size_ = other.size_;
        capacity_ = other.capacity_;
        return *this;
    }

    ArrayStack(ArrayStack&& other) noexcept
        : data_(other.data_), size_(other.size_), capacity_(other.capacity_) {
        other.data_ = nullptr;
        other.size_ = 0;
        other.capacity_ = 0;
    }

    ArrayStack& operator=(ArrayStack&& other) noexcept {
        if (this == &other) {
            return *this;
        }
        delete[] data_;
        data_ = other.data_;
        size_ = other.size_;
        capacity_ = other.capacity_;
        other.data_ = nullptr;
        other.size_ = 0;
        other.capacity_ = 0;
        return *this;
    }

    /// 入栈，均摊时间复杂度 O(1)
    void push(const T& item) {
        ensure_capacity(size_ + 1);
        data_[size_++] = item;
    }

    /// 移动入栈，均摊时间复杂度 O(1)
    void push(T&& item) {
        ensure_capacity(size_ + 1);
        data_[size_++] = std::move(item);
    }

    /// 出栈，时间复杂度 O(1)
    T pop() {
        if (is_empty()) {
            throw std::out_of_range("pop from empty ArrayStack");
        }
        T val = std::move(data_[--size_]);
        return val;
    }

    /// 查看栈顶元素，时间复杂度 O(1)
    T& peek() {
        if (is_empty()) {
            throw std::out_of_range("peek from empty ArrayStack");
        }
        return data_[size_ - 1];
    }

    const T& peek() const {
        if (is_empty()) {
            throw std::out_of_range("peek from empty ArrayStack");
        }
        return data_[size_ - 1];
    }

    bool is_empty() const noexcept { return size_ == 0; }
    std::size_t size() const noexcept { return size_; }
    void clear() noexcept { size_ = 0; }

private:
    void ensure_capacity(std::size_t required) {
        if (required <= capacity_) {
            return;
        }
        std::size_t new_cap = capacity_ == 0 ? 8 : capacity_ * 2;
        while (new_cap < required) {
            new_cap *= 2;
        }
        T* new_data = new T[new_cap];
        for (std::size_t i = 0; i < size_; ++i) {
            new_data[i] = std::move(data_[i]);
        }
        delete[] data_;
        data_ = new_data;
        capacity_ = new_cap;
    }

    T* data_;
    std::size_t size_;
    std::size_t capacity_;
};

// ============================================================================
// 2. 动态扩容循环队列 CircularQueue<T>（先进先出 FIFO，RAII 环形数组实现）
// ============================================================================
template <typename T>
class CircularQueue {
public:
    explicit CircularQueue(std::size_t initial_capacity = 32)
        : buffer_(nullptr),
          capacity_(initial_capacity < 4 ? 4 : initial_capacity),
          head_(0),
          size_(0) {
        buffer_ = new T[capacity_];
    }

    ~CircularQueue() {
        delete[] buffer_;
    }

    CircularQueue(const CircularQueue& other)
        : buffer_(new T[other.capacity_]),
          capacity_(other.capacity_),
          head_(0),
          size_(other.size_) {
        for (std::size_t i = 0; i < size_; ++i) {
            buffer_[i] = other.buffer_[(other.head_ + i) % other.capacity_];
        }
    }

    CircularQueue& operator=(const CircularQueue& other) {
        if (this == &other) {
            return *this;
        }
        T* new_buf = new T[other.capacity_];
        for (std::size_t i = 0; i < other.size_; ++i) {
            new_buf[i] = other.buffer_[(other.head_ + i) % other.capacity_];
        }
        delete[] buffer_;
        buffer_ = new_buf;
        capacity_ = other.capacity_;
        head_ = 0;
        size_ = other.size_;
        return *this;
    }

    CircularQueue(CircularQueue&& other) noexcept
        : buffer_(other.buffer_),
          capacity_(other.capacity_),
          head_(other.head_),
          size_(other.size_) {
        other.buffer_ = nullptr;
        other.capacity_ = 0;
        other.head_ = 0;
        other.size_ = 0;
    }

    CircularQueue& operator=(CircularQueue&& other) noexcept {
        if (this == &other) {
            return *this;
        }
        delete[] buffer_;
        buffer_ = other.buffer_;
        capacity_ = other.capacity_;
        head_ = other.head_;
        size_ = other.size_;
        other.buffer_ = nullptr;
        other.capacity_ = 0;
        other.head_ = 0;
        other.size_ = 0;
        return *this;
    }

    /// 入队，均摊时间复杂度 O(1)
    void enqueue(const T& item) {
        if (size_ == capacity_) {
            resize(capacity_ == 0 ? 4 : capacity_ * 2);
        }
        std::size_t tail = (head_ + size_) % capacity_;
        buffer_[tail] = item;
        ++size_;
    }

    /// 移动入队，均摊时间复杂度 O(1)
    void enqueue(T&& item) {
        if (size_ == capacity_) {
            resize(capacity_ == 0 ? 4 : capacity_ * 2);
        }
        std::size_t tail = (head_ + size_) % capacity_;
        buffer_[tail] = std::move(item);
        ++size_;
    }

    /// 出队，时间复杂度 O(1)
    T dequeue() {
        if (is_empty()) {
            throw std::out_of_range("dequeue from empty CircularQueue");
        }
        T item = std::move(buffer_[head_]);
        head_ = (head_ + 1) % capacity_;
        --size_;
        return item;
    }

    /// 查看队首元素，时间复杂度 O(1)
    const T& peek() const {
        if (is_empty()) {
            throw std::out_of_range("peek from empty CircularQueue");
        }
        return buffer_[head_];
    }

    bool is_empty() const noexcept { return size_ == 0; }
    std::size_t size() const noexcept { return size_; }

    /// 按 FIFO 顺序导出快照，不破坏队列内容
    std::vector<T> to_vector() const {
        std::vector<T> result;
        result.reserve(size_);
        for (std::size_t i = 0; i < size_; ++i) {
            result.push_back(buffer_[(head_ + i) % capacity_]);
        }
        return result;
    }

private:
    void resize(std::size_t new_capacity) {
        T* new_buf = new T[new_capacity];
        for (std::size_t i = 0; i < size_; ++i) {
            new_buf[i] = std::move(buffer_[(head_ + i) % capacity_]);
        }
        delete[] buffer_;
        buffer_ = new_buf;
        capacity_ = new_capacity;
        head_ = 0;
    }

    T* buffer_;
    std::size_t capacity_;
    std::size_t head_;
    std::size_t size_;
};

// ============================================================================
// 3. 完全二叉树最小堆 MinHeap<T, Compare>（优先队列，O(log n) 上浮/下沉）
// ============================================================================
template <typename T, typename Compare = std::less<T>>
class MinHeap {
public:
    explicit MinHeap(Compare comp = Compare{}) : comp_(std::move(comp)), counter_(0) {}

    /// 元素入堆并执行上浮调整（sift-up），时间复杂度 O(log n)
    void push(const T& item) {
        heap_.push_back(HeapEntry{item, ++counter_});
        sift_up(heap_.size() - 1);
    }

    void push(T&& item) {
        heap_.push_back(HeapEntry{std::move(item), ++counter_});
        sift_up(heap_.size() - 1);
    }

    /// 弹出堆顶最小元素并执行下沉调整（sift-down），时间复杂度 O(log n)
    T pop() {
        if (is_empty()) {
            throw std::out_of_range("pop from empty MinHeap");
        }
        T top = std::move(heap_[0].value);
        if (heap_.size() > 1) {
            heap_[0] = std::move(heap_.back());
            heap_.pop_back();
            sift_down(0);
        } else {
            heap_.pop_back();
        }
        return top;
    }

    const T& peek() const {
        if (is_empty()) {
            throw std::out_of_range("peek from empty MinHeap");
        }
        return heap_[0].value;
    }

    bool is_empty() const noexcept { return heap_.empty(); }
    std::size_t size() const noexcept { return heap_.size(); }

private:
    struct HeapEntry {
        T value;
        std::size_t seq;
    };

    bool is_less(std::size_t i, std::size_t j) const {
        if (comp_(heap_[i].value, heap_[j].value)) {
            return true;
        }
        if (comp_(heap_[j].value, heap_[i].value)) {
            return false;
        }
        return heap_[i].seq < heap_[j].seq;
    }

    void sift_up(std::size_t idx) {
        while (idx > 0) {
            std::size_t parent = (idx - 1) / 2;
            if (is_less(idx, parent)) {
                std::swap(heap_[idx], heap_[parent]);
                idx = parent;
            } else {
                break;
            }
        }
    }

    void sift_down(std::size_t idx) {
        const std::size_t n = heap_.size();
        while (true) {
            std::size_t left = 2 * idx + 1;
            std::size_t right = 2 * idx + 2;
            std::size_t smallest = idx;
            if (left < n && is_less(left, smallest)) {
                smallest = left;
            }
            if (right < n && is_less(right, smallest)) {
                smallest = right;
            }
            if (smallest != idx) {
                std::swap(heap_[idx], heap_[smallest]);
                idx = smallest;
            } else {
                break;
            }
        }
    }

    std::vector<HeapEntry> heap_;
    Compare comp_;
    std::size_t counter_;
};

// ============================================================================
// 4. 稳定归并排序 merge_sort<T, Compare>（时间复杂度 O(n log n)，空间 O(n)）
// ============================================================================
namespace detail {

template <typename T, typename Compare>
void merge_sort_rec(
    std::vector<T>& arr,
    std::vector<T>& buf,
    std::size_t left,
    std::size_t right,
    Compare& comp
) {
    if (right - left <= 1) {
        return;
    }
    std::size_t mid = left + (right - left) / 2;
    merge_sort_rec(arr, buf, left, mid, comp);
    merge_sort_rec(arr, buf, mid, right, comp);

    std::size_t i = left;
    std::size_t j = mid;
    std::size_t k = left;
    while (i < mid && j < right) {
        // !comp(arr[j], arr[i]) 等价于 arr[i] <= arr[j]，严格保持排序稳定性
        if (!comp(arr[j], arr[i])) {
            buf[k++] = std::move(arr[i++]);
        } else {
            buf[k++] = std::move(arr[j++]);
        }
    }
    while (i < mid) {
        buf[k++] = std::move(arr[i++]);
    }
    while (j < right) {
        buf[k++] = std::move(arr[j++]);
    }
    for (std::size_t p = left; p < right; ++p) {
        arr[p] = std::move(buf[p]);
    }
}

}  // namespace detail

template <typename T, typename Compare = std::less<T>>
std::vector<T> merge_sort(const std::vector<T>& items, Compare comp = Compare{}) {
    std::vector<T> result = items;
    if (result.size() <= 1) {
        return result;
    }
    std::vector<T> buf(result.size());
    detail::merge_sort_rec(result, buf, 0, result.size(), comp);
    return result;
}

// ============================================================================
// 5. 指针链表式邻接表无向加权图 AdjacencyListGraph（Dijkstra + A* + 栈回溯）
// ============================================================================
using EdgeKey = std::pair<int, int>;

inline EdgeKey make_edge_key(int u, int v) noexcept {
    return (u < v) ? EdgeKey{u, v} : EdgeKey{v, u};
}

struct AdjEdge {
    int to;
    double weight;
    std::string road_name;
    AdjEdge* next;

    AdjEdge(int t, double w, std::string name, AdjEdge* nxt)
        : to(t), weight(w), road_name(std::move(name)), next(nxt) {}
};

struct DijkstraResult {
    std::map<int, double> dist;
    std::map<int, int> prev;  // -1 表示无前驱
    int expanded_nodes = 0;
};

struct AStarResult {
    double cost = std::numeric_limits<double>::infinity();
    std::vector<int> path;
    int expanded_nodes = 0;
};

class AdjacencyListGraph {
public:
    AdjacencyListGraph() = default;

    ~AdjacencyListGraph() {
        clear();
    }

    AdjacencyListGraph(const AdjacencyListGraph& other) {
        copy_from(other);
    }

    AdjacencyListGraph& operator=(const AdjacencyListGraph& other) {
        if (this != &other) {
            clear();
            copy_from(other);
        }
        return *this;
    }

    AdjacencyListGraph(AdjacencyListGraph&& other) noexcept
        : heads_(std::move(other.heads_)), edge_count_(other.edge_count_) {
        other.heads_.clear();
        other.edge_count_ = 0;
    }

    AdjacencyListGraph& operator=(AdjacencyListGraph&& other) noexcept {
        if (this != &other) {
            clear();
            heads_ = std::move(other.heads_);
            edge_count_ = other.edge_count_;
            other.heads_.clear();
            other.edge_count_ = 0;
        }
        return *this;
    }

    void clear() noexcept {
        for (auto& kv : heads_) {
            AdjEdge* curr = kv.second;
            while (curr != nullptr) {
                AdjEdge* next = curr->next;
                delete curr;
                curr = next;
            }
        }
        heads_.clear();
        edge_count_ = 0;
    }

    void add_vertex(int vid) {
        if (heads_.find(vid) == heads_.end()) {
            heads_[vid] = nullptr;
        }
    }

    /// 添加无向带权边 (u, v)，时间复杂度 O(1)
    void add_undirected_edge(int u, int v, double weight, const std::string& road_name = "") {
        if (weight < 0.0) {
            throw std::invalid_argument("Dijkstra/A* graph does not allow negative edge weights");
        }
        add_vertex(u);
        add_vertex(v);
        heads_[u] = new AdjEdge(v, weight, road_name, heads_[u]);
        heads_[v] = new AdjEdge(u, weight, road_name, heads_[v]);
        ++edge_count_;
    }

    const AdjEdge* neighbors_head(int u) const {
        auto it = heads_.find(u);
        return (it == heads_.end()) ? nullptr : it->second;
    }

    std::vector<int> vertices() const {
        std::vector<int> vs;
        vs.reserve(heads_.size());
        for (const auto& kv : heads_) {
            vs.push_back(kv.first);
        }
        return vs;
    }

    int vertex_count() const noexcept { return static_cast<int>(heads_.size()); }
    int edge_count() const noexcept { return edge_count_; }

    /// 带扩展节点计数的堆优化 Dijkstra，时间复杂度 O((V + E) log V)
    DijkstraResult dijkstra_with_stats(
        int start,
        const std::set<EdgeKey>& blocked_edges = {},
        const std::map<EdgeKey, double>& edge_multipliers = {}
    ) const {
        DijkstraResult res;
        const double inf = std::numeric_limits<double>::infinity();
        for (const auto& kv : heads_) {
            res.dist[kv.first] = inf;
            res.prev[kv.first] = -1;
        }
        if (heads_.find(start) == heads_.end()) {
            return res;
        }

        struct State {
            double d;
            int u;
        };
        auto cmp = [](const State& a, const State& b) { return a.d < b.d; };

        std::set<int> visited;
        res.dist[start] = 0.0;
        MinHeap<State, decltype(cmp)> pq(cmp);
        pq.push(State{0.0, start});

        while (!pq.is_empty()) {
            State cur = pq.pop();
            if (visited.count(cur.u) != 0) {
                continue;
            }
            visited.insert(cur.u);
            ++res.expanded_nodes;
            if (cur.d > res.dist[cur.u]) {
                continue;
            }
            for (const AdjEdge* e = neighbors_head(cur.u); e != nullptr; e = e->next) {
                EdgeKey ek = make_edge_key(cur.u, e->to);
                if (blocked_edges.count(ek) != 0) {
                    continue;
                }
                double mult = 1.0;
                auto mit = edge_multipliers.find(ek);
                if (mit != edge_multipliers.end()) {
                    mult = mit->second;
                }
                double nd = cur.d + e->weight * mult;
                if (nd < res.dist[e->to]) {
                    res.dist[e->to] = nd;
                    res.prev[e->to] = cur.u;
                    pq.push(State{nd, e->to});
                }
            }
        }
        return res;
    }

    DijkstraResult dijkstra(
        int start,
        const std::set<EdgeKey>& blocked_edges = {},
        const std::map<EdgeKey, double>& edge_multipliers = {}
    ) const {
        return dijkstra_with_stats(start, blocked_edges, edge_multipliers);
    }

    /// 基于手写 MinHeap 与 ArrayStack 的欧氏启发式 A* 搜索
    AStarResult a_star(
        int start,
        int goal,
        const std::function<double(int, int)>& heuristic_fn,
        const std::set<EdgeKey>& blocked_edges = {},
        const std::map<EdgeKey, double>& edge_multipliers = {}
    ) const {
        AStarResult res;
        if (heads_.find(start) == heads_.end() || heads_.find(goal) == heads_.end()) {
            return res;
        }
        if (start == goal) {
            res.cost = 0.0;
            res.path = {start};
            res.expanded_nodes = 1;
            return res;
        }

        const double inf = std::numeric_limits<double>::infinity();
        std::map<int, double> g_score;
        std::map<int, int> prev;
        for (const auto& kv : heads_) {
            g_score[kv.first] = inf;
            prev[kv.first] = -1;
        }

        struct AStarState {
            double f;
            double g;
            int u;
        };
        auto cmp = [](const AStarState& a, const AStarState& b) {
            if (a.f != b.f) {
                return a.f < b.f;
            }
            return a.g < b.g;
        };

        std::set<int> closed;
        g_score[start] = 0.0;
        MinHeap<AStarState, decltype(cmp)> pq(cmp);
        pq.push(AStarState{heuristic_fn(start, goal), 0.0, start});

        while (!pq.is_empty()) {
            AStarState cur = pq.pop();
            if (closed.count(cur.u) != 0) {
                continue;
            }
            closed.insert(cur.u);
            ++res.expanded_nodes;

            if (cur.u == goal) {
                res.cost = cur.g;
                res.path = reconstruct_path(prev, start, goal);
                return res;
            }
            if (cur.g > g_score[cur.u]) {
                continue;
            }

            for (const AdjEdge* e = neighbors_head(cur.u); e != nullptr; e = e->next) {
                if (closed.count(e->to) != 0) {
                    continue;
                }
                EdgeKey ek = make_edge_key(cur.u, e->to);
                if (blocked_edges.count(ek) != 0) {
                    continue;
                }
                double mult = 1.0;
                auto mit = edge_multipliers.find(ek);
                if (mit != edge_multipliers.end()) {
                    mult = mit->second;
                }
                double tentative_g = cur.g + e->weight * mult;
                if (tentative_g < g_score[e->to]) {
                    g_score[e->to] = tentative_g;
                    prev[e->to] = cur.u;
                    double f_val = tentative_g + heuristic_fn(e->to, goal);
                    pq.push(AStarState{f_val, tentative_g, e->to});
                }
            }
        }
        return res;
    }

    /// 使用手写顺序栈 ArrayStack 回溯前驱映射，还原完整路径节点序列
    static std::vector<int> reconstruct_path(
        const std::map<int, int>& prev_map,
        int start,
        int target
    ) {
        if (start == target) {
            return {start};
        }
        auto it_target = prev_map.find(target);
        if (it_target == prev_map.end() || it_target->second == -1) {
            return {};
        }

        ArrayStack<int> stack;
        int curr = target;
        while (curr != -1) {
            stack.push(curr);
            if (curr == start) {
                break;
            }
            auto it = prev_map.find(curr);
            curr = (it == prev_map.end()) ? -1 : it->second;
        }

        if (stack.is_empty() || stack.peek() != start) {
            return {};
        }

        std::vector<int> path;
        path.reserve(stack.size());
        while (!stack.is_empty()) {
            path.push_back(stack.pop());
        }
        return path;
    }

private:
    void copy_from(const AdjacencyListGraph& other) {
        edge_count_ = other.edge_count_;
        for (const auto& kv : other.heads_) {
            AdjEdge* new_head = nullptr;
            AdjEdge** tail_ptr = &new_head;
            for (const AdjEdge* cur = kv.second; cur != nullptr; cur = cur->next) {
                *tail_ptr = new AdjEdge(cur->to, cur->weight, cur->road_name, nullptr);
                tail_ptr = &((*tail_ptr)->next);
            }
            heads_[kv.first] = new_head;
        }
    }

    std::map<int, AdjEdge*> heads_;
    int edge_count_ = 0;
};

}  // namespace courier
