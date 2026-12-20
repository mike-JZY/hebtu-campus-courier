#pragma once                     // 防止头文件在同一编译单元中被重复包含

/**
 * @file ds/min_heap.hpp
 * @brief 纯手写完全二叉树最小堆 MinHeap<T, Compare>（带单调插入序号稳定破平）。
 *
 * 工程用途：
 * - 驱动堆优化 Dijkstra、欧氏启发 A*、贪心最近邻构造、Clarke-Wright 节约值合并、
 *   以及 ALNS Worst-Cost 破坏与 Greedy 插入候选位置预筛。
 */

#include <algorithm>             // 提供 std::swap（用于上下浮交换，不使用 std::sort）
#include <cstddef>               // 提供无符号整数尺寸类型 std::size_t
#include <functional>            // 提供默认比较器 std::less<T>
#include <stdexcept>             // 提供越界异常 std::out_of_range
#include <utility>               // 提供移动语义工具 std::move
#include <vector>                // 用紧凑一维数组隐式表示完全二叉树

namespace courier {              // 全系统统一命名空间

template <typename T, typename Compare = std::less<T>> // Compare 默认 std::less<T>（小顶堆）
class MinHeap {
public:
    /// 构造函数：允许传入自定义比较器（如 lambda），插入序号计数器 counter_ 归零
    explicit MinHeap(Compare comp = Compare{}) : comp_(std::move(comp)), counter_(0) {}

    /// 左值元素入堆并执行上浮调整（sift-up），时间复杂度 O(log n)
    void push(const T& item) {
        heap_.push_back(HeapEntry{item, ++counter_}); // 附带全局递增序号放到底层数组末尾
        sift_up(heap_.size() - 1);                    // 从末尾节点向上恢复最小堆序
    }

    /// 右值元素移动入堆并上浮，时间复杂度 O(log n)
    void push(T&& item) {
        heap_.push_back(HeapEntry{std::move(item), ++counter_}); // 移动写入末尾并赋唯一序号
        sift_up(heap_.size() - 1);                               // 上浮维护堆序
    }

    /// 弹出堆顶最小元素并执行下沉调整（sift-down），时间复杂度 O(log n)
    T pop() {
        if (is_empty()) {        // 空堆保护
            throw std::out_of_range("pop from empty MinHeap");
        }
        T top = std::move(heap_[0].value); // 取出根节点（全堆最小元素）
        if (heap_.size() > 1) {
            heap_[0] = std::move(heap_.back()); // 把完全二叉树最后一个叶子挪到根顶替
            heap_.pop_back();                   // 删掉尾部空壳
            sift_down(0);                       // 从根节点向下沉降，恢复最小堆性质
        } else {
            heap_.pop_back();                   // 若堆中仅剩 1 个元素，直接清空即可
        }
        return top;
    }

    /// 查看堆顶最小元素（不出堆），时间复杂度 O(1)
    const T& peek() const {
        if (is_empty()) {        // 空堆保护
            throw std::out_of_range("peek from empty MinHeap");
        }
        return heap_[0].value;   // 根节点始终为最小元素
    }

    bool is_empty() const noexcept { return heap_.empty(); } // 判空
    std::size_t size() const noexcept { return heap_.size(); } // 返回堆内元素数

private:
    /// 堆节点包装：附加单调递增插入序号 seq，实现“等优先级元素先入先出”的稳定破平
    struct HeapEntry {
        T value;                 // 业务元素值
        std::size_t seq;         // 入堆次序编号（保证不同平台运行结果完全确定可复现）
    };

    /// 判断下标 i 的节点是否严格排在下标 j 前面（仅依赖严格弱序 comp_，无需 operator==）
    bool is_less(std::size_t i, std::size_t j) const {
        if (comp_(heap_[i].value, heap_[j].value)) { // i 严格小于 j
            return true;
        }
        if (comp_(heap_[j].value, heap_[i].value)) { // j 严格小于 i
            return false;
        }
        return heap_[i].seq < heap_[j].seq;          // 业务键值相等时，先入堆者优先弹出
    }

    /// 上浮调整：新节点不断与父节点比较，若更小则交换向上爬，最多走树高 log2(n) 步
    void sift_up(std::size_t idx) {
        while (idx > 0) {                      // 只要还没爬到根节点 0
            std::size_t parent = (idx - 1) / 2; // 0-based 完全二叉树父节点下标公式
            if (is_less(idx, parent)) {         // 当前节点比父节点更小，违反小顶堆性质
                std::swap(heap_[idx], heap_[parent]); // 与父节点交换位置
                idx = parent;                         // 继续向上一层检查
            } else {
                break;                          // 已满足堆序，提前结束上浮
            }
        }
    }

    /// 下沉调整：将根节点不断与更小的子节点交换往下沉，最多走树高 log2(n) 步
    void sift_down(std::size_t idx) {
        const std::size_t n = heap_.size();    // 当前堆节点总数
        while (true) {
            std::size_t left = 2 * idx + 1;    // 左孩子下标
            std::size_t right = 2 * idx + 2;   // 右孩子下标
            std::size_t smallest = idx;        // 先假设当前节点是三者中最小的
            if (left < n && is_less(left, smallest)) {   // 若左孩子存在且更小
                smallest = left;
            }
            if (right < n && is_less(right, smallest)) { // 若右孩子存在且比当前最小还小
                smallest = right;
            }
            if (smallest != idx) {             // 若最小者是某个孩子，则交换并继续下沉
                std::swap(heap_[idx], heap_[smallest]);
                idx = smallest;
            } else {
                break;                         // 当前节点已小于等于两个孩子，堆序恢复完成
            }
        }
    }

    std::vector<HeapEntry> heap_; // 用紧凑一维数组隐式表达完全二叉树
    Compare comp_;                // 比较器对象（决定优先级规则）
    std::size_t counter_;         // 单调递增入堆序号生成器
};

}  // namespace courier
