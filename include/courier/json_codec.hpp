#pragma once

/**
 * @file json_codec.hpp
 * @brief 零第三方依赖的轻量 JSON 递归下降解析器与领域模型序列化器（ISO C++17）。
 *
 * 工程思维示例：
 * - 不引入臃肿外部库，通过手写词法扫描 + 递归下降语法分析实现标准 JSON 子集解析；
 * - 将前后端通信协议集中在此模块，核心算法模块完全不感知 JSON 或 HTTP。
 */

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "courier/campus_map.hpp"
#include "courier/io_manager.hpp"
#include "courier/models.hpp"

namespace courier {

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool bool_val = false;
    double num_val = 0.0;
    std::string str_val;
    std::vector<JsonValue> arr_val;
    std::map<std::string, JsonValue> obj_val;

    bool is_object() const noexcept { return type == Type::Object; }
    bool is_array() const noexcept { return type == Type::Array; }
    bool is_string() const noexcept { return type == Type::String; }
    bool is_number() const noexcept { return type == Type::Number; }
    bool is_bool() const noexcept { return type == Type::Bool; }

    bool has(const std::string& key) const {
        return is_object() && obj_val.find(key) != obj_val.end();
    }

    const JsonValue* find(const std::string& key) const {
        if (!is_object()) return nullptr;
        auto it = obj_val.find(key);
        return (it == obj_val.end()) ? nullptr : &it->second;
    }

    std::string get_string(const std::string& key, const std::string& def = "") const {
        const JsonValue* v = find(key);
        return (v != nullptr && v->is_string()) ? v->str_val : def;
    }

    double get_double(const std::string& key, double def = 0.0) const {
        const JsonValue* v = find(key);
        return (v != nullptr && v->is_number()) ? v->num_val : def;
    }

    int get_int(const std::string& key, int def = 0) const {
        const JsonValue* v = find(key);
        return (v != nullptr && v->is_number()) ? static_cast<int>(v->num_val) : def;
    }

    bool get_bool(const std::string& key, bool def = false) const {
        const JsonValue* v = find(key);
        return (v != nullptr && v->is_bool()) ? v->bool_val : def;
    }
};

/// 递归下降 JSON 解析器（遇到语法错误抛出 std::runtime_error）
JsonValue parse_json(const std::string& text);

/// JSON 字符串转义与基础格式化工具
std::string json_escape(const std::string& s);
std::string json_str(const std::string& s);
std::string json_num(double v, int prec = 2);

/// 领域模型序列化函数
std::string serialize_pathfinding_benchmark(const PathfindingBenchmark& bm);
std::string serialize_map_json(const CampusMap& campus_map);
std::string serialize_test_files_json(const std::vector<TestFileEntry>& entries);
std::string serialize_config_json(const SimConfig& config);

std::string serialize_plan_response_json(
    const SimulationResult& result,
    const CampusMap& campus_map,
    const SimConfig& config,
    const std::optional<ComparisonMetrics>& comparison = std::nullopt,
    const std::vector<std::string>& warnings = {}
);

}  // namespace courier
