#pragma once                     // 防止头文件在同一编译单元中被重复包含

/**
 * @file ds/merge_sort.hpp
 * @brief 纯手写稳定归并排序 merge_sort<T, Compare>（最坏/平均时间复杂度 O(n log n)，空间 O(n)）。
 *
 * 工程用途：
 * - 包裹按 (下单时间, 编号) 稳定排序归档（io_manager.cpp）；
 * - 极角扫描按方位角排序、扇区去重键排序（routing_heuristics.cpp）；
 * - ALNS Shaw 相关性排序与远端未服务站点优先注入排序（alns.cpp）。
 */

#include <cstddef>               // 提供无符号整数尺寸类型 std::size_t
#include <functional>            // 提供默认比较器 std::less<T>
#include <utility>               // 提供移动语义工具 std::move
#include <vector>                // 排序输入输出动态数组 std::vector

namespace courier {              // 全系统统一命名空间

namespace detail {               // 内部实现细节命名空间（对外隐藏递归辅助函数）

/// 归并排序分治递归体：对左闭右开区间 [left, right) 排序，复用全局临时数组 buf 避免递归反复 new
template <typename T, typename Compare>
void merge_sort_rec(
    std::vector<T>& arr,         // 待排序数组（原地写回结果）
    std::vector<T>& buf,         // 预先一次性分配好的辅助归并缓冲区
    std::size_t left,            // 当前子区间左边界（包含）
    std::size_t right,           // 当前子区间右边界（不包含）
    Compare& comp                // 严格弱序比较器
) {
    if (right - left <= 1) {     // 递归出口：区间长度 <= 1 时天然有序
        return;
    }
    std::size_t mid = left + (right - left) / 2; // 防整数溢出的中点计算公式
    merge_sort_rec(arr, buf, left, mid, comp);   // 递归排好左半段 [left, mid)
    merge_sort_rec(arr, buf, mid, right, comp);  // 递归排好右半段 [mid, right)

    std::size_t i = left;        // 左半段双指针游标
    std::size_t j = mid;         // 右半段双指针游标
    std::size_t k = left;        // 辅助数组写入游标
    // 二路归并主循环：比较左右两段队首元素，谁小谁进 buf
    while (i < mid && j < right) {
        // !comp(arr[j], arr[i]) 等价于 arr[i] <= arr[j]：
        // 当两元素相等时优先取左半段的 arr[i]，从而严格保持原始相对顺序（排序稳定性）
        if (!comp(arr[j], arr[i])) {
            buf[k++] = std::move(arr[i++]);
        } else {
            buf[k++] = std::move(arr[j++]);
        }
    }
    while (i < mid) {            // 把左半段剩余元素全部拷贝到缓冲区尾部
        buf[k++] = std::move(arr[i++]);
    }
    while (j < right) {          // 把右半段剩余元素全部拷贝到缓冲区尾部
        buf[k++] = std::move(arr[j++]);
    }
    for (std::size_t p = left; p < right; ++p) { // 将本轮归并好的有序段写回原数组 arr
        arr[p] = std::move(buf[p]);
    }
}

}  // namespace detail

/// 对外暴露的纯手写稳定归并排序接口（不破坏原输入向量，返回排好序的新向量）
template <typename T, typename Compare = std::less<T>>
std::vector<T> merge_sort(const std::vector<T>& items, Compare comp = Compare{}) {
    std::vector<T> result = items; // 复制一份作为工作数组
    if (result.size() <= 1) {      // 0 或 1 个元素无需排序，直接返回
        return result;
    }
    std::vector<T> buf(result.size()); // 一次性申请 O(n) 辅助缓冲区供全递归过程复用
    detail::merge_sort_rec(result, buf, 0, result.size(), comp); // 启动分治递归排序
    return result;
}

}  // namespace courier
