#pragma once                     // 防止头文件在同一编译单元中被重复包含

/**
 * @file ds/circular_queue.hpp
 * @brief 纯手写动态扩容循环队列 CircularQueue<T>（先进先出 FIFO，RAII 环形数组实现）。
 *
 * 工程用途：
 * - 按 09:00 / 11:00 / 15:00 / 17:00 发车时刻，将已到点的待处理包裹请求按 FIFO 顺序入队缓冲
 *   （io_manager.cpp::enqueue_eligible_parcels）。
 */

#include <cstddef>               // 提供无符号整数尺寸类型 std::size_t
#include <stdexcept>             // 提供越界异常 std::out_of_range
#include <utility>               // 提供移动语义工具 std::move
#include <vector>                // 提供非破坏性快照导出返回类型 std::vector

namespace courier {              // 全系统统一命名空间

template <typename T>            // 类模板：项目中主要用于缓冲 Parcel 包裹队列
class CircularQueue {
public:
    /// 构造函数：采用 head_ + size_ 方案，满队时不浪费 1 个数组槽位（空间利用率 100%）
    explicit CircularQueue(std::size_t initial_capacity = 32)
        : buffer_(nullptr),
          capacity_(initial_capacity < 4 ? 4 : initial_capacity), // 最小保底容量为 4
          head_(0),                                               // 队首下标初始在 0
          size_(0) {                                              // 初始队列为空
        buffer_ = new T[capacity_];                               // 申请环形缓冲区数组
    }

    /// 析构函数：自动释放堆上环形数组
    ~CircularQueue() {
        delete[] buffer_;
    }

    /// 拷贝构造函数：深拷贝并顺手将环形数据按逻辑顺序“拉直”到新缓冲区 [0 .. size_-1]
    CircularQueue(const CircularQueue& other)
        : buffer_(new T[other.capacity_]),
          capacity_(other.capacity_),
          head_(0),              // 新数组从 0 开始连续存放，head_ 重置为 0
          size_(other.size_) {
        for (std::size_t i = 0; i < size_; ++i) {
            // (other.head_ + i) % other.capacity_ 实现环形下标回绕取元素
            buffer_[i] = other.buffer_[(other.head_ + i) % other.capacity_];
        }
    }

    /// 拷贝赋值运算符（强异常安全 + 顺便拉直环形布局）
    CircularQueue& operator=(const CircularQueue& other) {
        if (this == &other) {    // 自赋值保护
            return *this;
        }
        T* new_buf = new T[other.capacity_]; // 先分配新缓冲区
        for (std::size_t i = 0; i < other.size_; ++i) {
            // 按 FIFO 逻辑顺序依次拷入新数组
            new_buf[i] = other.buffer_[(other.head_ + i) % other.capacity_];
        }
        delete[] buffer_;        // 释放旧缓冲区
        buffer_ = new_buf;       // 切换指针
        capacity_ = other.capacity_;
        head_ = 0;               // 已拉直，队首重置为 0
        size_ = other.size_;
        return *this;
    }

    /// 移动构造函数（O(1) 接管资源）
    CircularQueue(CircularQueue&& other) noexcept
        : buffer_(other.buffer_),
          capacity_(other.capacity_),
          head_(other.head_),
          size_(other.size_) {
        other.buffer_ = nullptr; // 掏空源对象防止二次释放
        other.capacity_ = 0;
        other.head_ = 0;
        other.size_ = 0;
    }

    /// 移动赋值运算符（O(1) 接管资源）
    CircularQueue& operator=(CircularQueue&& other) noexcept {
        if (this == &other) {    // 自移动保护
            return *this;
        }
        delete[] buffer_;        // 先释放自身旧数组
        buffer_ = other.buffer_;
        capacity_ = other.capacity_;
        head_ = other.head_;
        size_ = other.size_;
        other.buffer_ = nullptr; // 掏空源对象
        other.capacity_ = 0;
        other.head_ = 0;
        other.size_ = 0;
        return *this;
    }

    /// 左值拷贝入队（队尾写入），均摊时间复杂度 O(1)
    void enqueue(const T& item) {
        if (size_ == capacity_) { // 队满时自动执行 2 倍扩容并拉直
            resize(capacity_ == 0 ? 4 : capacity_ * 2);
        }
        std::size_t tail = (head_ + size_) % capacity_; // 计算环形队尾空槽下标
        buffer_[tail] = item;                           // 写入队尾
        ++size_;                                        // 队列长度加 1
    }

    /// 右值移动入队（队尾写入），均摊时间复杂度 O(1)
    void enqueue(T&& item) {
        if (size_ == capacity_) { // 队满触发 2 倍扩容
            resize(capacity_ == 0 ? 4 : capacity_ * 2);
        }
        std::size_t tail = (head_ + size_) % capacity_; // 计算环形队尾空槽下标
        buffer_[tail] = std::move(item);                // 移动写入队尾
        ++size_;                                        // 队列长度加 1
    }

    /// 出队（队首弹出），严格时间复杂度 O(1)
    T dequeue() {
        if (is_empty()) {        // 空队保护
            throw std::out_of_range("dequeue from empty CircularQueue");
        }
        T item = std::move(buffer_[head_]); // 取出当前队首元素
        head_ = (head_ + 1) % capacity_;    // 队首指针顺时针前进一格（到末尾自动回绕到 0）
        --size_;                            // 队列长度减 1
        return item;                        // 返回出队元素
    }

    /// 查看队首元素但不出队，时间复杂度 O(1)
    const T& peek() const {
        if (is_empty()) {        // 空队保护
            throw std::out_of_range("peek from empty CircularQueue");
        }
        return buffer_[head_];   // 返回队首只读引用
    }

    bool is_empty() const noexcept { return size_ == 0; } // 判空
    std::size_t size() const noexcept { return size_; }   // 查询当前队内元素个数

    /// 按 FIFO 顺序导出队列快照（不破坏队列内部内容），时间复杂度 O(n)
    std::vector<T> to_vector() const {
        std::vector<T> result;   // 结果动态数组
        result.reserve(size_);   // 预先分配精确容量避免反复扩容
        for (std::size_t i = 0; i < size_; ++i) {
            // 从 head_ 开始沿环形顺序逐个复制
            result.push_back(buffer_[(head_ + i) % capacity_]);
        }
        return result;
    }

private:
    /// 环形扩容：必须按逻辑顺序 (head_ + i) % capacity_ 搬运，不能直接内存整块拷贝
    void resize(std::size_t new_capacity) {
        T* new_buf = new T[new_capacity]; // 申请新容量缓冲区
        for (std::size_t i = 0; i < size_; ++i) {
            // 将可能跨数组末尾回绕的元素按 FIFO 顺序拉直存到新数组 [0 .. size_-1]
            new_buf[i] = std::move(buffer_[(head_ + i) % capacity_]);
        }
        delete[] buffer_;        // 释放旧缓冲区
        buffer_ = new_buf;       // 切换指针
        capacity_ = new_capacity;// 更新容量
        head_ = 0;               // 拉直后队首回到下标 0
    }

    T* buffer_;                  // 堆上环形数组首地址
    std::size_t capacity_;       // 缓冲区总槽位数
    std::size_t head_;           // 当前队首元素下标
    std::size_t size_;           // 当前队内有效元素个数
};

}  // namespace courier
