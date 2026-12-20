#pragma once  // 头文件保护指令：避免同一翻译单元重复包含

/**
 * @file json_codec.hpp
 * @brief 零第三方依赖的轻量 JSON 递归下降解析器与领域模型序列化器（ISO C++17）。
 *
 * 工程思维示例：
 * - 不引入臃肿外部库，通过手写词法扫描 + 递归下降语法分析实现标准 JSON 子集解析；
 * - 将前后端通信协议集中在此模块，核心算法模块完全不感知 JSON 或 HTTP。
 */

#include <map>       // 有序映射 std::map（存储 JSON 对象的键值对，键按字典序稳定排列）
#include <optional>  // C++17 可选值 std::optional（表示可选的三算法对比结果）
#include <string>    // 标准字符串 std::string
#include <vector>    // 动态数组 std::vector（存储 JSON 数组元素）

#include "courier/core/campus_map.hpp"  // 校园路网模型（序列化地图节点、边、预设与寻路基准）
#include "courier/core/io_manager.hpp"  // 测试文件摘要结构 TestFileEntry
#include "courier/core/models.hpp"      // 仿真配置、行程、遥测、ALNS 统计与对比指标模型

namespace courier {

/**
 * @brief 通用 JSON 树节点（Tagged Union 风格结构体）
 * 一个 JsonValue 实例可表示 JSON 规范定义的全部 6 种值类型之一，
 * 通过 type 枚举标记当前有效字段，并支持数组与对象的任意深度递归嵌套。
 */
struct JsonValue {
    /// C++11 强类型枚举（enum class）：避免枚举名污染外层作用域
    enum class Type {
        Null,    // null 空值
        Bool,    // true / false 布尔值
        Number,  // 数值（统一以 double 双精度浮点存储，兼容整数与小数）
        String,  // UTF-8 字符串
        Array,   // 有序值数组 [...]
        Object   // 键值对字典 {...}
    };

    Type type = Type::Null;                    // 当前节点保存的实际 JSON 类型（默认 Null）
    bool bool_val = false;                     // 当 type == Bool 时有效
    double num_val = 0.0;                      // 当 type == Number 时有效
    std::string str_val;                       // 当 type == String 时有效
    std::vector<JsonValue> arr_val;            // 当 type == Array 时有效（递归持有子节点）
    std::map<std::string, JsonValue> obj_val;  // 当 type == Object 时有效（按 key 索引子节点）

    // --- 类型判断谓词（const 表示不修改对象状态，noexcept 承诺绝不抛出异常） ---
    bool is_object() const noexcept { return type == Type::Object; }  // 是否为 JSON 对象 {...}
    bool is_array() const noexcept { return type == Type::Array; }    // 是否为 JSON 数组 [...]
    bool is_string() const noexcept { return type == Type::String; }  // 是否为 JSON 字符串 "..."
    bool is_number() const noexcept { return type == Type::Number; }  // 是否为 JSON 数值
    bool is_bool() const noexcept { return type == Type::Bool; }      // 是否为 JSON 布尔值

    /// 判断当前 JSON 对象是否包含指定键 key（若当前不是 Object，直接返回 false）
    bool has(const std::string& key) const {
        return is_object() && obj_val.find(key) != obj_val.end();
    }

    /// 按键查找只读子节点指针：未找到或当前非 Object 时返回 nullptr（避免抛异常或插入默认项）
    const JsonValue* find(const std::string& key) const {
        if (!is_object()) return nullptr;
        auto it = obj_val.find(key);
        return (it == obj_val.end()) ? nullptr : &it->second;
    }

    /// 安全读取字符串字段：键不存在或类型非 String 时返回默认值 def
    std::string get_string(const std::string& key, const std::string& def = "") const {
        const JsonValue* v = find(key);
        return (v != nullptr && v->is_string()) ? v->str_val : def;
    }

    /// 安全读取浮点数字段：键不存在或类型非 Number 时返回默认值 def
    double get_double(const std::string& key, double def = 0.0) const {
        const JsonValue* v = find(key);
        return (v != nullptr && v->is_number()) ? v->num_val : def;
    }

    /// 安全读取整数字段：将 Number 底层 double 显式 static_cast<int> 截断为整数；缺失或类型不符返回 def
    int get_int(const std::string& key, int def = 0) const {
        const JsonValue* v = find(key);
        return (v != nullptr && v->is_number()) ? static_cast<int>(v->num_val) : def;
    }

    /// 安全读取布尔字段：键不存在或类型非 Bool 时返回默认值 def
    bool get_bool(const std::string& key, bool def = false) const {
        const JsonValue* v = find(key);
        return (v != nullptr && v->is_bool()) ? v->bool_val : def;
    }
};

/// 递归下降 JSON 解析器入口（将 JSON 文本解析为 JsonValue 树，遇到语法错误抛出 std::runtime_error）
JsonValue parse_json(const std::string& text);

/// JSON 字符串内容转义（处理引号、反斜杠、换行、制表符及 ASCII 控制字符 < 0x20）
std::string json_escape(const std::string& s);

/// 将普通字符串转义并用双引号包裹，生成合法的 JSON 字符串字面量
std::string json_str(const std::string& s);

/// 将浮点数按指定小数位数 prec 格式化为合法 JSON 数字（自动把 NaN/Inf 兜底为 "0"）
std::string json_num(double v, int prec = 2);

/// 领域模型序列化函数：将寻路基准对比数据（Dijkstra vs A*）编码为 JSON 字符串
std::string serialize_pathfinding_benchmark(const PathfindingBenchmark& bm);

/// 将校园路网（站点、交叉口、道路边、封路/拥堵状态、路况预设及寻路基准）编码为 JSON 字符串
std::string serialize_map_json(const CampusMap& campus_map);

/// 将测试文件摘要列表编码为 JSON 数组字符串
std::string serialize_test_files_json(const std::vector<TestFileEntry>& entries);

/// 将仿真运行参数 SimConfig 编码为 JSON 对象字符串
std::string serialize_config_json(const SimConfig& config);

/**
 * @brief 将一次完整规划请求的结果组装为 `/api/plan` 接口响应 JSON
 * 包含摘要、逐趟行程与道路轨迹、未完成结转清单、车辆终态、时序遥测曲线、ALNS 收敛统计及可选三算法对比。
 */
std::string serialize_plan_response_json(
    const SimulationResult& result,
    const CampusMap& campus_map,
    const SimConfig& config,
    const std::optional<ComparisonMetrics>& comparison = std::nullopt,
    const std::vector<std::string>& warnings = {}
);

}  // namespace courier
