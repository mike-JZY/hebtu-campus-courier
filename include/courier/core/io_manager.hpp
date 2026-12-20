#pragma once  // 头文件保护指令：防止同一编译单元重复包含本头文件

/**
 * @file io_manager.hpp
 * @brief 跨平台 UTF-8 路径解析、表 1 中文/数字化双格式包裹解析、循环队列班次筛选、结转与报告导出。
 */

#include <filesystem>  // C++17 标准文件系统库（std::filesystem::path 等）
#include <optional>    // C++17 可选值模板（std::optional / std::nullopt），表达“可能有也可能没有”的参数
#include <string>      // 标准字符串 std::string
#include <vector>      // 动态数组容器 std::vector

#include "courier/core/campus_map.hpp"         // 校园路网模型 CampusMap（用于校验站点合法性与解析中文站名）
#include "courier/ds/circular_queue.hpp"  // 手写动态扩容循环队列 CircularQueue（用于按发车时刻分流）
#include "courier/core/models.hpp"             // 领域数据模型（Parcel、SimConfig、SimulationResult 等）

namespace courier {

/**
 * @brief 包裹文本/文件解析结果结构体
 * 封装一次解析后得到的合法包裹集合、容错跳过产生的告警以及文件头说明文字。
 */
struct ParseResult {
    std::vector<Parcel> parcels;        // 解析并校验通过的包裹列表（已按时间与编号稳定排序）
    std::vector<std::string> warnings;  // 格式错误、非法编号或重复 ID 等跳过行产生的告警信息
    std::string description;            // 从文件头部 `#` 注释行提取的场景描述（若无则回退为文件名）
};

/**
 * @brief 按班次发车时刻进行三路分流后的结果结构体
 * 对应任务书“循环队列班次筛选”要求，将包裹划分为已完工、本班次可发车与后续班次三类。
 */
struct EligibleSplitResult {
    CircularQueue<Parcel> eligible_queue;  // 满足 completed==0 且到达/揽收时间 <= 发车时刻的本班次待调度队列
    std::vector<Parcel> future_parcels;    // 未完成但时间晚于本班次发车时刻的包裹（留待后续班次）
    std::vector<Parcel> already_done;      // 输入中已标记完成（completed==1）的历史包裹
};

/**
 * @brief 测试集目录中单个 `.txt` 文件的摘要信息
 * 供命令行菜单或前端页面下拉框展示每个测试场景的规模与双中心收派分布。
 */
struct TestFileEntry {
    std::string filename;               // 纯文件名（UTF-8 编码，如 test_03_dual_balanced.txt）
    std::string filepath;               // 完整文件路径（UTF-8 编码）
    std::string description;            // 从文件首部注释提取的测试场景中文说明
    int total_count = 0;                // 文件内合法包裹总条数（含已完成与未完成）
    int pending_count = 0;              // 待处理包裹条数（completed == 0）
    int active_stations = 0;            // 待处理包裹涉及的去重站点数量
    int guopei_delivery = 0;            // 国培中心（center=0）待派送（type=0）件数
    int guopei_pickup = 0;              // 国培中心（center=0）待揽收（type=1）件数
    int qizhi_delivery = 0;             // 启智园（center=1）待派送（type=0）件数
    int qizhi_pickup = 0;               // 启智园（center=1）待揽收（type=1）件数
    std::vector<std::string> warnings;  // 解析该测试文件时收集到的格式告警
};

/// 根据当前工作目录与可执行文件路径 argv[0]，自动定位包含 data/tests 的项目根目录
std::filesystem::path resolve_project_root(const char* argv0);

/// 以二进制模式一次性读取指定路径文件的全部原始字节（保留 UTF-8 原样内容）
std::string read_file_bytes(const std::filesystem::path& p);

/// 解析内存中的包裹文本（自动去除 UTF-8 BOM，兼容中文表 1 与数字化表 2 双格式）
ParseResult parse_parcels_from_text(const std::string& text, const CampusMap& campus_map);

/// 从 UTF-8 路径读取包裹文件并完成解析（若文本无头部注释，则以文件名作为描述）
ParseResult load_parcels_from_file(const std::string& filepath_utf8, const CampusMap& campus_map);

/// 按发车时间（距 00:00 的分钟数）筛选本班次包裹并压入自定义循环队列 CircularQueue
EligibleSplitResult enqueue_eligible_parcels(const std::vector<Parcel>& parcels, int depart_time_min);

/**
 * @brief 将未完成包裹持久化写入结转文本文件（供下一班次或次日继续调度）
 * @param uncompleted 未完成包裹列表（按 const 引用传入避免拷贝）
 * @param output_dir_utf8 输出目录路径（UTF-8 字符串，不存在时自动递归创建）
 * @param tag 来源标签（会被清洗为安全文件名字符）
 * @param header_note 可选文件头附加说明（默认空字符串）
 * @return 生成的结转文件元信息（文件名、完整路径、件数等）
 */
CarryoverFileMeta write_uncompleted_file(
    const std::vector<Parcel>& uncompleted,
    const std::string& output_dir_utf8,
    const std::string& tag,
    const std::string& header_note = ""
);

/// 扫描测试集目录下所有 `.txt` 文件并汇总其统计摘要（按文件名稳定升序排列）
std::vector<TestFileEntry> list_test_files(
    const std::string& tests_dir_utf8,
    const CampusMap& campus_map
);

/**
 * @brief 将路线规划仿真结果导出为结构化 Markdown 实验报告
 * @param filepath_utf8 导出目标文件路径（UTF-8 编码）
 * @param result 本次仿真的完整结果对象
 * @param campus_map 当前校园路网状态（含封路、拥堵统计）
 * @param config 本次仿真使用的配置参数
 * @param comparison 可选的三算法阶梯对比指标（std::optional 默认为空 std::nullopt）
 * @return 文件流最终写入状态是否正常（true 表示导出成功）
 */
bool export_markdown_report(
    const std::string& filepath_utf8,
    const SimulationResult& result,
    const CampusMap& campus_map,
    const SimConfig& config,
    const std::optional<ComparisonMetrics>& comparison = std::nullopt
);

}  // namespace courier
