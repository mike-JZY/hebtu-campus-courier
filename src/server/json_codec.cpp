#include "courier/server/json_codec.hpp"

#include <cctype>     // 字符判定函数（std::isdigit）
#include <cmath>      // 数学判定函数（std::isfinite，过滤 NaN / Inf）
#include <cstdio>     // 格式化输出函数（std::snprintf，用于 \u00xx 控制字符转义）
#include <iomanip>    // 流小数精度控制（std::fixed / std::setprecision）
#include <sstream>    // 内存字符串流 std::ostringstream（高效拼接大段 JSON 文本）
#include <stdexcept>  // 标准运行时异常 std::runtime_error

namespace courier {

// 匿名命名空间：隐藏 UTF-8 编码与递归下降解析器实现细节，仅对外暴露头文件声明的接口
namespace {

/**
 * @brief 将一个 Unicode 码点（Code Point, U+0000 ~ U+10FFFF）按 UTF-8 变长规则追加到 out
 * UTF-8 通过首字节高位前缀标识总字节数，后续字节统一以二进制 10xxxxxx (0x80) 开头。
 */
void append_utf8(std::string& out, unsigned int cp) {
    if (cp <= 0x7F) {
        // 1 字节 ASCII（0xxxxxxx）：码点范围 U+0000 ~ U+007F
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        // 2 字节（110xxxxx 10xxxxxx）：高 5 位填入 0xC0，低 6 位填入 0x80
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        // 3 字节（1110xxxx 10xxxxxx 10xxxxxx）：覆盖绝大多数常用中文汉字（BMP 基本多文种平面）
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        // 4 字节（11110xxx 10xxxxxx 10xxxxxx 10xxxxxx）：覆盖 Emoji 与生僻扩展汉字（由代理对合出）
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

/**
 * @brief 手写 LL(1) 递归下降 JSON 语法分析器
 * 状态仅由只读输入引用 src_ 与当前扫描下标 pos_ 组成；
 * 根据当前首字符直接分派到对象、数组、字符串、字面量或数字解析子程序，无需回溯。
 */
class JsonParser {
public:
    // explicit 禁止单参数构造函数发生隐式类型转换；成员初始化列表绑定输入串并将游标归零
    explicit JsonParser(const std::string& src) : src_(src), pos_(0) {}

    /// 解析完整 JSON 文档，并校验末尾不存在非法残留字符
    JsonValue parse() {
        skip_ws();                      // 跳过文档开头的空白字符
        JsonValue val = parse_value();  // 递归解析根节点 JSON 值
        skip_ws();                      // 跳过文档末尾的空白字符
        // 若解析完根节点后仍有未消费字符，说明输入包含多余非法内容
        if (pos_ != src_.size()) {
            throw std::runtime_error("JSON 末尾存在多余字符");
        }
        return val;
    }

private:
    /// 跳过 RFC 8259 定义的 4 种 JSON 空白符（空格、水平制表符、回车、换行）
    void skip_ws() {
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) {
            ++pos_;
        }
    }

    /// 向前偷看当前游标处的 1 个字符但不推进游标（LL(1) 预测基础；越界则报错）
    char peek() const {
        if (pos_ >= src_.size()) throw std::runtime_error("JSON 意外提前结束");
        return src_[pos_];
    }

    /// 读取并消费当前游标处的 1 个字符，游标前移 1 位
    char get() {
        char c = peek();
        ++pos_;
        return c;
    }

    /// 递归下降核心分派器：根据首个非空白字符唯一确定当前值的语法分支
    JsonValue parse_value() {
        skip_ws();
        char c = peek();
        if (c == '{') return parse_object();                         // '{' -> 解析对象
        if (c == '[') return parse_array();                          // '[' -> 解析数组
        if (c == '"') return parse_string_val();                     // '"' -> 解析字符串
        if (c == 't') return parse_literal("true", true);            // 't' -> 匹配关键字 true
        if (c == 'f') return parse_literal("false", false);          // 'f' -> 匹配关键字 false
        if (c == 'n') return parse_null();                           // 'n' -> 匹配关键字 null
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return parse_number();  // 负号或数字 -> 解析数值
        throw std::runtime_error(std::string("JSON 非法起始字符: ") + c);
    }

    /// 逐字符精确匹配布尔字面量（"true" 或 "false"）并构造对应 Bool 节点
    JsonValue parse_literal(const char* lit, bool val) {
        for (const char* p = lit; *p != '\0'; ++p) {
            if (get() != *p) throw std::runtime_error("JSON 布尔字面量错误");
        }
        JsonValue out;
        out.type = JsonValue::Type::Bool;
        out.bool_val = val;
        return out;
    }

    /// 逐字符精确匹配 "null" 字面量并返回默认构造的 Null 类型 JsonValue
    JsonValue parse_null() {
        for (const char* p = "null"; *p != '\0'; ++p) {
            if (get() != *p) throw std::runtime_error("JSON null 字面量错误");
        }
        return JsonValue{};
    }

    /// 解析 \uXXXX 转义后的 4 位十六进制数字，返回对应的 16 位无符号码元值
    unsigned int parse_hex4() {
        unsigned int val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = get();
            val <<= 4;  // 每读入 1 位十六进制数，已有数值左移 4 比特（乘以 16）
            if (c >= '0' && c <= '9') val |= static_cast<unsigned int>(c - '0');
            else if (c >= 'a' && c <= 'f') val |= static_cast<unsigned int>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') val |= static_cast<unsigned int>(10 + c - 'A');
            else throw std::runtime_error("JSON \\u 转义非法");
        }
        return val;
    }

    /// 解析带双引号的 JSON 字符串字面量（支持全部标准转义符与 UTF-16 代理对解码）
    std::string parse_string_raw() {
        // 消费起始双引号
        if (get() != '"') throw std::runtime_error("JSON 字符串缺少起始引号");
        std::string out;
        while (pos_ < src_.size()) {
            char c = get();
            // 遇到未转义的结束双引号，字符串解析完成
            if (c == '"') return out;
            // 遇到反斜杠进入转义字符状态
            if (c == '\\') {
                char esc = get();
                switch (esc) {
                    case '"': out.push_back('"'); break;    // 转义双引号
                    case '\\': out.push_back('\\'); break;  // 转义反斜杠
                    case '/': out.push_back('/'); break;    // 转义正斜杠
                    case 'b': out.push_back('\b'); break;   // 退格符 BS
                    case 'f': out.push_back('\f'); break;   // 换页符 FF
                    case 'n': out.push_back('\n'); break;   // 换行符 LF
                    case 'r': out.push_back('\r'); break;   // 回车符 CR
                    case 't': out.push_back('\t'); break;   // 制表符 TAB
                    case 'u': {
                        // 解析 4 位十六进制 UTF-16 码元
                        unsigned int cp = parse_hex4();
                        // UTF-16 代理对（Surrogate Pair）解码：
                        // 若首码元落在高代理区 [0xD800, 0xDBFF] 且紧随其后又是 "\u"，则继续读取低代理码元
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 2 <= src_.size() &&
                            src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                            pos_ += 2;  // 跳过紧随的 "\u" 两字符
                            unsigned int low = parse_hex4();
                            // 若低码元落在低代理区 [0xDC00, 0xDFFF]，按公式还原为 U+10000 以上的完整 Unicode 码点：
                            // codepoint = 0x10000 + ((high - 0xD800) << 10) + (low - 0xDC00)
                            if (low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            }
                        }
                        // 将最终 Unicode 码点编码为 1~4 字节 UTF-8 并追加到结果字符串
                        append_utf8(out, cp);
                        break;
                    }
                    default: throw std::runtime_error("JSON 未知转义字符");
                }
            } else {
                // 普通字符（含原样 UTF-8 多字节汉字）直接追加
                out.push_back(c);
            }
        }
        // 扫描到输入末尾仍未遇到闭合双引号
        throw std::runtime_error("JSON 字符串未闭合");
    }

    /// 将解析出的原始字符串封装为 String 类型的 JsonValue 节点
    JsonValue parse_string_val() {
        JsonValue v;
        v.type = JsonValue::Type::String;
        v.str_val = parse_string_raw();
        return v;
    }

    /// 解析 JSON 数值（支持可选负号、整数部分、可选小数部分及科学计数法 e/E 指数）
    JsonValue parse_number() {
        std::size_t start = pos_;  // 记录数值子串起始位置
        // 可选前导负号
        if (src_[pos_] == '-') ++pos_;
        // 扫描整数部分数字序列
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        // 可选小数部分：'.' 后跟若干十进制数字
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        // 可选指数部分：'e' 或 'E'，后跟可选 '+'/'-' 及若干指数位数字
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        // 截取整段数值文本交由 std::stod 转为 IEEE-754 double 双精度浮点数
        JsonValue v;
        v.type = JsonValue::Type::Number;
        v.num_val = std::stod(src_.substr(start, pos_ - start));
        return v;
    }

    /// 递归解析 JSON 数组：[ value1, value2, ... ]
    JsonValue parse_array() {
        (void)get();  // 消费起始左方括号 '['
        JsonValue v;
        v.type = JsonValue::Type::Array;
        skip_ws();
        // 处理空数组 "[]" 的特例：若下一个字符就是 ']'，直接消费并返回
        if (peek() == ']') { (void)get(); return v; }
        // 循环解析逗号分隔的数组元素
        while (true) {
            v.arr_val.push_back(parse_value());  // 递归解析任意类型的数组元素
            skip_ws();
            char c = get();
            if (c == ']') break;                 // 遇到 ']' 表示数组正常闭合
            if (c != ',') throw std::runtime_error("JSON 数组缺少逗号");
        }
        return v;
    }

    /// 递归解析 JSON 对象：{ "key1": value1, "key2": value2, ... }
    JsonValue parse_object() {
        (void)get();  // 消费起始左花括号 '{'
        JsonValue v;
        v.type = JsonValue::Type::Object;
        skip_ws();
        // 处理空对象 "{}" 的特例：若下一个字符就是 '}'，直接消费并返回
        if (peek() == '}') { (void)get(); return v; }
        // 循环解析逗号分隔的 "键:值" 对
        while (true) {
            skip_ws();
            std::string key = parse_string_raw();  // JSON 规范要求对象键必须是双引号字符串
            skip_ws();
            if (get() != ':') throw std::runtime_error("JSON 对象缺少冒号");
            // 使用 std::move 转移键字符串所有权，并递归解析对应的值节点
            v.obj_val[std::move(key)] = parse_value();
            skip_ws();
            char c = get();
            if (c == '}') break;                   // 遇到 '}' 表示对象正常闭合
            if (c != ',') throw std::runtime_error("JSON 对象缺少逗号");
        }
        return v;
    }

    const std::string& src_;  // 指向待解析 JSON 原文的只读引用（零拷贝）
    std::size_t pos_;         // 当前词法/语法扫描游标位置（0-based 字节偏移）
};

}  // namespace

/// 对外公开的 JSON 解析入口函数
JsonValue parse_json(const std::string& text) {
    JsonParser parser(text);
    return parser.parse();
}

/// 按 RFC 8259 规范转义 JSON 字符串内部特殊字符，防止破坏 JSON 语法结构
std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);  // 预留略大于原长度的空间，减少字符串扩容重分配
    // 转为 unsigned char 遍历，确保 < 0x20 比较不受平台默认 signed char 影响
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;   // 双引号 -> \"
            case '\\': out += "\\\\"; break;  // 反斜杠 -> "\\"
            case '\b': out += "\\b"; break;   // 退格 -> \b
            case '\f': out += "\\f"; break;   // 换页 -> \f
            case '\n': out += "\\n"; break;   // 换行 -> \n
            case '\r': out += "\\r"; break;   // 回车 -> \r
            case '\t': out += "\\t"; break;   // 制表符 -> \t
            default:
                if (c < 0x20) {
                    // 其余 ASCII 不可见控制字符（0x00~0x1F）按规范编码为 \u00xx 形式
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    // 常规可打印 ASCII 与 UTF-8 多字节序列直接原样输出
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

/// 生成带外层双引号的完整 JSON 字符串值
std::string json_str(const std::string& s) {
    return "\"" + json_escape(s) + "\"";
}

/// 生成合法的 JSON 数值文本（JSON 标准不允许 NaN/Infinity，非法浮点统一兜底为 "0"）
std::string json_num(double v, int prec) {
    if (!std::isfinite(v)) return "0";
    std::ostringstream oss;
    // 以固定小数位格式输出，避免出现前端难以阅读的长尾浮点误差（如 12.300000000000001）
    oss << std::fixed << std::setprecision(prec) << v;
    return oss.str();
}

/// 序列化寻路基准测试结果（Dijkstra vs A* 的一致性、扩展节点总数、剪枝率及各代表性起终点对）
std::string serialize_pathfinding_benchmark(const PathfindingBenchmark& bm) {
    std::ostringstream j;
    // 写入顶层汇总指标
    j << "{"
      << "\"exact_match\":" << (bm.exact_match ? "true" : "false") << ","
      << "\"total_dijkstra_expanded\":" << bm.total_dijkstra_expanded << ","
      << "\"total_astar_expanded\":" << bm.total_astar_expanded << ","
      << "\"pruned_pct\":" << json_num(bm.pruned_pct, 1) << ","
      << "\"blocked_count\":" << bm.blocked_count << ","
      << "\"congested_count\":" << bm.congested_count << ","
      << "\"pairs\":[";
    // 逐对序列化代表性起终点测试样本，使用 i > 0 控制逗号分隔避免尾随多余逗号
    for (std::size_t i = 0; i < bm.pairs.size(); ++i) {
        if (i > 0) j << ",";
        const auto& pr = bm.pairs[i];
        j << "{\"from_id\":" << pr.from_id << ",\"to_id\":" << pr.to_id
          << ",\"from\":" << json_str(pr.from_name)
          << ",\"to\":" << json_str(pr.to_name)
          << ",\"cost_m\":" << json_num(pr.cost_m, 1)
          << ",\"dijkstra_expanded\":" << pr.dijkstra_expanded
          << ",\"astar_expanded\":" << pr.astar_expanded
          << ",\"pruned_pct\":" << json_num(pr.pruned_pct, 1) << "}";
    }
    j << "]}";
    return j.str();
}

/// 序列化完整校园路网拓扑与动态路况（供前端 Canvas 双底图渲染、点击设障与寻路基准展示）
std::string serialize_map_json(const CampusMap& campus_map) {
    std::ostringstream j;
    // 写入路网规模统计与当前激活的施工/拥堵预设
    j << "{"
      << "\"station_count\":" << campus_map.station_ids().size() << ","
      << "\"junction_count\":" << (campus_map.nodes().size() - campus_map.station_ids().size()) << ","
      << "\"edge_count\":" << campus_map.edges().size() << ","
      << "\"active_preset\":" << json_str(campus_map.active_preset_id()) << ","
      << "\"congestion_factor\":" << json_num(campus_map.congestion_factor(), 1) << ","
      << "\"nodes\":{";
    // 序列化全部节点字典（以字符串化 node_id 为键；包含极简底图坐标 x/y 与手绘底图坐标 ix/iy）
    bool first = true;
    for (const auto& kv : campus_map.nodes()) {
        if (!first) j << ",";
        first = false;
        const auto& n = kv.second;
        j << "\"" << n.node_id << "\":{"
          << "\"id\":" << n.node_id
          << ",\"name\":" << json_str(n.name)
          << ",\"is_station\":" << (n.is_station ? "true" : "false")
          << ",\"is_depot\":" << (n.is_depot ? "true" : "false")
          << ",\"category\":" << json_str(n.category)
          << ",\"x\":" << json_num(n.pos_minimal.first, 4)
          << ",\"y\":" << json_num(n.pos_minimal.second, 4)
          << ",\"ix\":" << json_num(n.pos_illustrated.first, 4)
          << ",\"iy\":" << json_num(n.pos_illustrated.second, 4) << "}";
    }
    // 序列化所有无向道路边，并标注当前是否处于封路、拥堵或站点支路（is_spur）状态
    j << "},\"edges\":[";
    for (std::size_t i = 0; i < campus_map.edges().size(); ++i) {
        if (i > 0) j << ",";
        const auto& e = campus_map.edges()[i];
        EdgeKey ek = make_edge_key(e.u, e.v);  // 规范化无向边键 (min(u,v), max(u,v)) 便于集合查询
        bool blocked = campus_map.blocked_edges().count(ek) != 0;
        bool congested = campus_map.edge_multipliers().count(ek) != 0;
        // 只要任一端点是站点（非纯交叉口），即判定为接入站点的末梢支路（前端禁止对其进行封路）
        bool spur = campus_map.nodes().at(e.u).is_station || campus_map.nodes().at(e.v).is_station;
        j << "{\"u\":" << e.u << ",\"v\":" << e.v
          << ",\"weight\":" << json_num(e.weight, 1)
          << ",\"road_name\":" << json_str(e.road_name)
          << ",\"blocked\":" << (blocked ? "true" : "false")
          << ",\"congested\":" << (congested ? "true" : "false")
          << ",\"is_spur\":" << (spur ? "true" : "false") << "}";
    }
    // 序列化内置校园动态路况预设清单（供前端一键切换施工/下课高峰等场景）
    j << "],\"road_presets\":[";
    const auto& presets = get_road_event_presets();
    for (std::size_t i = 0; i < presets.size(); ++i) {
        if (i > 0) j << ",";
        const auto& pr = presets[i];
        j << "{\"id\":" << json_str(pr.id)
          << ",\"name\":" << json_str(pr.name)
          << ",\"desc\":" << json_str(pr.desc) << "}";
    }
    // 序列化因触发“割边保护”（封路会导致图不连通）而被自动拒绝的封路请求列表
    j << "],\"rejected_blocks\":[";
    for (std::size_t i = 0; i < campus_map.rejected_blocks().size(); ++i) {
        if (i > 0) j << ",";
        const auto& ek = campus_map.rejected_blocks()[i];
        j << "[" << ek.first << "," << ek.second << "]";
    }
    // 附带当前路况下重新实测的 Dijkstra vs A* 寻路基准
    j << "],\"pathfinding_benchmark\":"
      << serialize_pathfinding_benchmark(campus_map.benchmark_dijkstra_vs_astar()) << "}";
    return j.str();
}

/// 序列化测试集目录中各 `.txt` 测试场景的摘要数组
std::string serialize_test_files_json(const std::vector<TestFileEntry>& entries) {
    std::ostringstream j;
    j << "[";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) j << ",";
        const auto& e = entries[i];
        j << "{\"filename\":" << json_str(e.filename)
          << ",\"description\":" << json_str(e.description)
          << ",\"total_count\":" << e.total_count
          << ",\"pending_count\":" << e.pending_count
          << ",\"active_stations\":" << e.active_stations
          << ",\"guopei_delivery\":" << e.guopei_delivery
          << ",\"guopei_pickup\":" << e.guopei_pickup
          << ",\"qizhi_delivery\":" << e.qizhi_delivery
          << ",\"qizhi_pickup\":" << e.qizhi_pickup << "}";
    }
    j << "]";
    return j.str();
}

/// 序列化仿真配置参数对象 SimConfig（与前端控制面板各项输入控件一一对应）
std::string serialize_config_json(const SimConfig& config) {
    std::ostringstream j;
    j << "{"
      << "\"max_capacity\":" << config.max_capacity << ","
      << "\"speed_mps\":" << json_num(config.speed_mps, 1) << ","
      << "\"charge_rate_per_min\":" << json_num(config.charge_rate_per_min, 2) << ","
      << "\"battery_safety_margin\":" << json_num(config.battery_safety_margin, 1) << ","
      << "\"initial_battery_xiaoshi\":" << json_num(config.initial_battery_xiaoshi, 1) << ","
      << "\"initial_battery_xiaofan\":" << json_num(config.initial_battery_xiaofan, 1) << ","
      << "\"initial_depot_xiaoshi\":" << config.initial_depot_xiaoshi << ","
      << "\"initial_depot_xiaofan\":" << config.initial_depot_xiaofan << ","
      << "\"objective_mode\":" << json_str(config.objective_mode) << ","
      << "\"alns_iterations\":" << config.alns_iterations
      << "}";
    return j.str();
}

/// 序列化 `/api/plan` 完整响应 JSON（整合配置、告警、指标摘要、行程动画轨迹、结转、遥测、ALNS 与三算法对比）
std::string serialize_plan_response_json(
    const SimulationResult& result,
    const CampusMap& campus_map,
    const SimConfig& config,
    const std::optional<ComparisonMetrics>& comparison,
    const std::vector<std::string>& warnings
) {
    std::ostringstream j;
    const auto& s = result.summary;  // 汇总统计只读引用

    // 1. 基础元信息与输入解析告警数组
    j << "{"
      << "\"ok\":true,"
      << "\"source_name\":" << json_str(result.source_name) << ","
      << "\"mode\":" << json_str(result.mode) << ","
      << "\"algorithm\":" << json_str(result.algorithm) << ","
      << "\"config\":" << serialize_config_json(config) << ","
      << "\"warnings\":[";
    for (std::size_t i = 0; i < warnings.size(); ++i) {
        if (i > 0) j << ",";
        j << json_str(warnings[i]);
    }
    // 2. 全局 KPI 汇总对象（完成率、趟次、总里程、驾驶/停靠时长、耗电量、峰值载重等）
    j << "],\"summary\":{"
      << "\"initial_total\":" << s.initial_total << ","
      << "\"initial_pending\":" << s.initial_pending << ","
      << "\"newly_completed\":" << s.newly_completed << ","
      << "\"total_delivered\":" << s.total_delivered << ","
      << "\"total_picked\":" << s.total_picked << ","
      << "\"uncompleted_count\":" << s.uncompleted_count << ","
      << "\"completion_rate_pct\":" << json_num(s.completion_rate_pct, 2) << ","
      << "\"trip_count\":" << s.trip_count << ","
      << "\"cross_center_trips\":" << s.cross_center_trips << ","
      << "\"total_distance_m\":" << json_num(s.total_distance_m, 1) << ","
      << "\"total_drive_sec\":" << json_num(s.total_drive_sec, 1) << ","
      << "\"total_stop_sec\":" << json_num(s.total_stop_sec, 1) << ","
      << "\"total_active_sec\":" << json_num(s.total_active_sec, 1) << ","
      << "\"total_battery_used\":" << json_num(s.total_battery_used, 2) << ","
      << "\"max_peak_load\":" << s.max_peak_load << ","
      << "\"min_end_battery\":" << json_num(s.min_end_battery, 2) << ","
      << "\"inter_route_improvements\":" << s.inter_route_improvements
      << "},\"trips\":[";

    // 3. 逐趟行程数组（每趟内嵌所有停靠站 stops 及每段真实道路节点序列 path，支撑前端车辆平滑动画）
    for (std::size_t ti = 0; ti < result.trips.size(); ++ti) {
        if (ti > 0) j << ",";
        const auto& t = result.trips[ti];
        j << "{"
          << "\"trip_index\":" << t.trip_index << ","
          << "\"slot_label\":" << json_str(t.slot_label) << ","
          << "\"wave_in_slot\":" << t.wave_in_slot << ","
          << "\"vehicle_id\":" << json_str(t.vehicle_id) << ","
          << "\"vehicle_name\":" << json_str(t.vehicle_name) << ","
          << "\"start_depot\":" << t.start_depot << ","
          << "\"end_depot\":" << t.end_depot << ","
          << "\"start_depot_name\":" << json_str(campus_map.get_station_name(t.start_depot)) << ","
          << "\"end_depot_name\":" << json_str(campus_map.get_station_name(t.end_depot)) << ","
          << "\"start_time_sec\":" << json_num(t.start_time_sec, 1) << ","
          << "\"end_time_sec\":" << json_num(t.end_time_sec, 1) << ","
          << "\"start_clock\":" << json_str(seconds_to_clock(t.start_time_sec)) << ","
          << "\"end_clock\":" << json_str(seconds_to_clock(t.end_time_sec)) << ","
          << "\"start_battery\":" << json_num(t.start_battery, 2) << ","
          << "\"end_battery\":" << json_num(t.end_battery, 2) << ","
          << "\"total_distance_m\":" << json_num(t.total_distance_m, 1) << ","
          << "\"total_delivered\":" << t.total_delivered << ","
          << "\"total_picked\":" << t.total_picked << ","
          << "\"peak_load\":" << t.peak_load << ","
          << "\"note\":" << json_str(t.note) << ","
          << "\"stops\":[";
        // 序列化该趟行程中的每个停靠点（含到达/离站时间、派送/揽收数、实时在车件数、电量与道路折线）
        for (std::size_t si = 0; si < t.stops.size(); ++si) {
            if (si > 0) j << ",";
            const auto& st = t.stops[si];
            j << "{"
              << "\"station_id\":" << st.station_id << ","
              << "\"station_name\":" << json_str(st.station_name) << ","
              << "\"role\":" << json_str(st.role) << ","
              << "\"arrive_sec\":" << json_num(st.arrive_time_sec, 1) << ","
              << "\"depart_sec\":" << json_num(st.depart_time_sec, 1) << ","
              << "\"arrive_clock\":" << json_str(seconds_to_clock(st.arrive_time_sec)) << ","
              << "\"depart_clock\":" << json_str(seconds_to_clock(st.depart_time_sec)) << ","
              << "\"deliv\":" << st.delivered_count << ","
              << "\"pick\":" << st.picked_count << ","
              << "\"on_deliv\":" << st.onboard_delivery_after << ","
              << "\"on_pick\":" << st.onboard_pickup_after << ","
              << "\"bat_arr\":" << json_num(st.battery_arrive, 2) << ","
              << "\"bat_dep\":" << json_num(st.battery_depart, 2) << ","
              << "\"dist_m\":" << json_num(st.dist_from_prev_m, 1) << ","
              << "\"path\":[";
            // 输出从上一站点沿校园路网行驶至本站所途经的完整节点 ID 序列
            for (std::size_t pi = 0; pi < st.road_path_nodes.size(); ++pi) {
                if (pi > 0) j << ",";
                j << st.road_path_nodes[pi];
            }
            j << "]}";
        }
        j << "]}";
    }

    // 4. 未完成结转文本预览与已落盘的结转文件元信息列表
    std::ostringstream uncomp_text;
    for (std::size_t i = 0; i < result.uncompleted_parcels.size(); ++i) {
        if (i > 0) uncomp_text << "\n";
        uncomp_text << result.uncompleted_parcels[i].to_file_line();
    }
    j << "],\"uncompleted_text\":" << json_str(uncomp_text.str()) << ",\"carryover_files\":[";
    for (std::size_t i = 0; i < result.carryover_files.size(); ++i) {
        if (i > 0) j << ",";
        const auto& cf = result.carryover_files[i];
        j << "{\"filename\":" << json_str(cf.filename)
          << ",\"filepath\":" << json_str(cf.filepath)
          << ",\"count\":" << cf.count
          << ",\"note\":" << json_str(cf.note) << "}";
    }

    // 5. 仿真结束时双车最终停靠中心、剩余电量与下次可用时刻
    j << "],\"final_vehicles\":[";
    for (std::size_t i = 0; i < result.final_vehicles.size(); ++i) {
        if (i > 0) j << ",";
        const auto& fv = result.final_vehicles[i];
        j << "{\"vehicle_id\":" << json_str(fv.vehicle_id)
          << ",\"name\":" << json_str(fv.name)
          << ",\"depot\":" << fv.current_depot
          << ",\"depot_name\":" << json_str(fv.current_depot_name)
          << ",\"battery\":" << json_num(fv.battery, 2)
          << ",\"available_clock\":" << json_str(fv.available_clock) << "}";
    }

    // 6. 分车辆的时序遥测采样点字典（用于前端绘制电量与实时载重双折线图）
    j << "],\"telemetry\":{";
    bool first_veh = true;
    for (const auto& kv : result.telemetry_curves) {
        if (!first_veh) j << ",";
        first_veh = false;
        j << json_str(kv.first) << ":[";
        for (std::size_t i = 0; i < kv.second.size(); ++i) {
            if (i > 0) j << ",";
            const auto& pt = kv.second[i];
            j << "{\"sec\":" << json_num(pt.sec, 1)
              << ",\"clock\":" << json_str(pt.clock)
              << ",\"bat\":" << json_num(pt.battery, 2)
              << ",\"deliv\":" << pt.deliv
              << ",\"pick\":" << pt.pick
              << ",\"load\":" << pt.load
              << ",\"station\":" << json_str(pt.station) << "}";
        }
        j << "]";
    }

    // 7. ALNS 元启发式统计（可选：若未使用 ALNS，则输出 JSON null）
    j << "},\"alns\":";
    if (result.alns_stats.has_value()) {
        const auto& a = *result.alns_stats;  // 解引用 std::optional 获取 ALNS 统计对象
        j << "{"
          << "\"trips_optimized\":" << a.trips_optimized << ","
          << "\"inter_route_improvements\":" << a.inter_route_improvements << ","
          << "\"initial_m\":" << json_num(a.featured_initial_m, 1) << ","
          << "\"final_m\":" << json_num(a.featured_final_m, 1) << ","
          << "\"improved_m\":" << json_num(a.featured_improved_m, 1) << ","
          << "\"destroy_weights\":{";
        // 输出各破坏（Destroy）算子自适应学习后的最终权重
        bool fk = true;
        for (const auto& kv : a.destroy_weights) {
            if (!fk) j << ",";
            fk = false;
            j << json_str(kv.first) << ":" << json_num(kv.second, 2);
        }
        // 输出各修复（Repair）算子自适应学习后的最终权重
        j << "},\"repair_weights\":{";
        fk = true;
        for (const auto& kv : a.repair_weights) {
            if (!fk) j << ",";
            fk = false;
            j << json_str(kv.first) << ":" << json_num(kv.second, 2);
        }
        // 输出代表性行程的迭代收敛轨迹（迭代轮次、当前解里程、历史最优解里程及所用算子）
        j << "},\"convergence\":[";
        for (std::size_t i = 0; i < a.convergence.size(); ++i) {
            if (i > 0) j << ",";
            const auto& pt = a.convergence[i];
            j << "{\"iter\":" << pt.iter
              << ",\"cur\":" << json_num(pt.current_dist, 1)
              << ",\"best\":" << json_num(pt.best_dist, 1)
              << ",\"op\":" << json_str(pt.op) << "}";
        }
        j << "]}";
    } else {
        j << "null";
    }

    // 8. 三算法阶梯对比指标（可选：单算法模式下输出 JSON null）
    j << ",\"comparison\":";
    if (comparison.has_value()) {
        const auto& c = *comparison;
        j << "{"
          << "\"dist_saved_m\":" << json_num(c.distance_saved_m, 1) << ","
          << "\"dist_saved_pct\":" << json_num(c.distance_saved_pct, 2) << ","
          << "\"alns_vs_cw_m\":" << json_num(c.alns_vs_cw_saved_m, 1) << ","
          << "\"time_saved_pct\":" << json_num(c.time_saved_pct, 2) << ","
          << "\"bat_saved_pct\":" << json_num(c.battery_saved_pct, 2) << ","
          << "\"tiers\":[";
        // 依次输出 Greedy / CW+2Opt / ALNS 三级算法柱状图对比数据
        for (std::size_t i = 0; i < c.tiers.size(); ++i) {
            if (i > 0) j << ",";
            const auto& t = c.tiers[i];
            j << "{\"id\":" << json_str(t.id)
              << ",\"name\":" << json_str(t.name)
              << ",\"dist\":" << json_num(t.distance_m, 1)
              << ",\"sec\":" << json_num(t.active_sec, 1)
              << ",\"bat\":" << json_num(t.battery_used, 2)
              << ",\"trips\":" << t.trips
              << ",\"served\":" << t.served << "}";
        }
        j << "]}";
    } else {
        j << "null";
    }

    // 9. 附加本次运行对应的 Dijkstra vs A* 寻路基准并闭合顶层 JSON 对象
    j << ",\"pathfinding_benchmark\":"
      << serialize_pathfinding_benchmark(result.pathfinding_benchmark) << "}";
    return j.str();
}

}  // namespace courier
