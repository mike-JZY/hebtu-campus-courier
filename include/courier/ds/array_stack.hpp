#pragma once                     // 防止头文件在同一编译单元中被重复包含

/**
 * @file ds/array_stack.hpp
 * @brief 纯手写动态扩容顺序栈 ArrayStack<T>（后进先出 LIFO，RAII 裸数组 + Rule of Five）。
 *
 * 工程用途：
 * 1. 最短路前驱映射逆序回溯还原完整路径（AdjacencyListGraph::reconstruct_path）；
 * 2. 局部搜索尝试候选路径失败时的历史状态备份与回滚（local_search_refine）。
 */

#include <cstddef>               // 提供无符号整数尺寸类型 std::size_t
#include <stdexcept>             // 提供越界异常 std::out_of_range
#include <utility>               // 提供移动语义工具 std::move

namespace courier {              // 全系统统一命名空间

template <typename T>            // 类模板：支持存放任意元素类型 T（如 int 或 vector<int>）
class ArrayStack {
public:
    /// 构造函数：explicit 禁止隐式把整数转成栈；默认初始容量 8，最小保底为 4
    explicit ArrayStack(std::size_t initial_capacity = 8)
        : data_(nullptr), size_(0), capacity_(initial_capacity < 4 ? 4 : initial_capacity) {
        data_ = new T[capacity_]; // 在堆上动态申请连续数组空间
    }

    /// 析构函数：对象离开作用域时自动释放堆内存，遵循 RAII 原则杜绝内存泄漏
    ~ArrayStack() {
        delete[] data_;          // 释放 new[] 申请的数组（对 nullptr 执行 delete[] 在 C++ 中安全）
    }

    /// 拷贝构造函数（深拷贝）：防止默认浅拷贝导致两个栈共享同一块内存并二次释放
    ArrayStack(const ArrayStack& other)
        : data_(new T[other.capacity_]), size_(other.size_), capacity_(other.capacity_) {
        for (std::size_t i = 0; i < size_; ++i) { // 逐个复制有效元素（0 ~ size_-1）
            data_[i] = other.data_[i];
        }
    }

    /// 拷贝赋值运算符（强异常安全）：处理 b = a 场景
    ArrayStack& operator=(const ArrayStack& other) {
        if (this == &other) {    // 自赋值守卫：遇到 a = a 时直接返回自身，防止误删数据
            return *this;
        }
        T* new_data = new T[other.capacity_]; // 先申请新数组（若内存不足抛异常，原对象保持完好）
        for (std::size_t i = 0; i < other.size_; ++i) { // 把源栈元素逐一拷入新数组
            new_data[i] = other.data_[i];
        }
        delete[] data_;          // 新数组拷贝成功后，再安全释放旧数组
        data_ = new_data;        // 指针切换到新数组
        size_ = other.size_;     // 更新元素个数
        capacity_ = other.capacity_; // 更新数组容量
        return *this;            // 返回自身引用以支持链式赋值 c = b = a
    }

    /// 移动构造函数（O(1) 接管资源）：遇到临时右值或 std::move 时直接“偷”走指针
    ArrayStack(ArrayStack&& other) noexcept
        : data_(other.data_), size_(other.size_), capacity_(other.capacity_) {
        other.data_ = nullptr;   // 必须把源对象指针置空，防止源对象析构时误删已接管的内存
        other.size_ = 0;         // 源对象元素数归零
        other.capacity_ = 0;     // 源对象容量归零
    }

    /// 移动赋值运算符（O(1) 接管资源）：处理 c = std::move(b) 场景
    ArrayStack& operator=(ArrayStack&& other) noexcept {
        if (this == &other) {    // 自移动守卫
            return *this;
        }
        delete[] data_;          // 先释放自己原本持有的堆数组，防止内存泄漏
        data_ = other.data_;     // 接管源对象的数组指针
        size_ = other.size_;     // 接管源对象的元素数
        capacity_ = other.capacity_; // 接管源对象的容量
        other.data_ = nullptr;   // 掏空源对象，避免二次释放
        other.size_ = 0;         // 源对象元素数归零
        other.capacity_ = 0;     // 源对象容量归零
        return *this;            // 返回自身引用
    }

    /// 左值拷贝入栈，倍增扩容下均摊时间复杂度 O(1)
    void push(const T& item) {
        ensure_capacity(size_ + 1); // 若数组已满则先执行 2 倍扩容
        data_[size_++] = item;      // 写入末尾槽位，然后元素数加 1（后置 ++）
    }

    /// 右值移动入栈，均摊时间复杂度 O(1)（避免大对象深拷贝）
    void push(T&& item) {
        ensure_capacity(size_ + 1);       // 确保至少还能放 1 个元素
        data_[size_++] = std::move(item); // 用移动赋值把临时对象装入栈顶
    }

    /// 出栈并返回原栈顶元素，时间复杂度 O(1)
    T pop() {
        if (is_empty()) {        // 空栈保护：防止 size_==0 时无符号数下溢导致越界崩溃
            throw std::out_of_range("pop from empty ArrayStack");
        }
        T val = std::move(data_[--size_]); // 前置 -- 先把 size_ 减 1 定位栈顶，再移出返回值
        return val;                        // 返回弹出的元素
    }

    /// 查看栈顶元素（可修改版本），时间复杂度 O(1)
    T& peek() {
        if (is_empty()) {        // 空栈保护
            throw std::out_of_range("peek from empty ArrayStack");
        }
        return data_[size_ - 1]; // 栈顶始终位于下标 size_ - 1
    }

    /// 查看栈顶元素（const 只读重载，供 const 引用对象调用），时间复杂度 O(1)
    const T& peek() const {
        if (is_empty()) {        // 空栈保护
            throw std::out_of_range("peek from empty ArrayStack");
        }
        return data_[size_ - 1]; // 返回只读引用
    }

    bool is_empty() const noexcept { return size_ == 0; } // 判空：逻辑元素数为 0 即空
    std::size_t size() const noexcept { return size_; }   // 查询当前元素总数
    void clear() noexcept { size_ = 0; }                  // 逻辑清空（保留已申请内存供下次复用）

private:
    /// 容量检查与 2 倍几何扩容（保证连续 push n 次总搬移次数 < 2n，均摊 O(1)）
    void ensure_capacity(std::size_t required) {
        if (required <= capacity_) { // 当前容量足够，直接返回
            return;
        }
        // 若对象曾被 move 置空导致 capacity_==0，则从 8 起步，否则直接翻倍
        std::size_t new_cap = capacity_ == 0 ? 8 : capacity_ * 2;
        while (new_cap < required) { // 兜底循环确保新容量不小于需求值
            new_cap *= 2;
        }
        T* new_data = new T[new_cap];            // 申请 2 倍大的新数组
        for (std::size_t i = 0; i < size_; ++i) { // 将原有元素逐一移动搬家到新数组
            new_data[i] = std::move(data_[i]);
        }
        delete[] data_;          // 释放旧数组
        data_ = new_data;        // 切换底层指针
        capacity_ = new_cap;     // 记录新容量
    }

    T* data_;                    // 堆上连续数组指针
    std::size_t size_;           // 当前栈中有效元素数量
    std::size_t capacity_;       // 当前数组已分配总容量
};

}  // namespace courier
