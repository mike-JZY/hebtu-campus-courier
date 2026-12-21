#include "courier/core/io_manager.hpp"

#include <atomic>     // 原子类型 std::atomic，保证结转文件递增序号在多线程下安全无竞争
#include <cctype>     // 字符分类与大小写转换（std::tolower / std::isalnum）
#include <ctime>      // 时间戳与本地时间转换（std::time / localtime_s / localtime_r）
#include <fstream>    // 文件输入输出流（std::ifstream / std::ofstream）
#include <iomanip>    // 流格式化控制（std::fixed / std::setprecision）
#include <set>        // 有序集合 std::set（用于包裹编号去重与活跃站点去重）
#include <sstream>    // 字符串内存流（std::istringstream / std::ostringstream）
#include <stdexcept>  // 标准异常类（std::invalid_argument / std::runtime_error）

#include "courier/ds/merge_sort.hpp"  // 手写稳定归并排序（对解析后的包裹与测试集文件稳定排序）

namespace courier {

// 匿名命名空间：内部辅助函数仅在当前编译单元可见（等价于 C 语言中的 static 函数）
namespace {

// 给 std::filesystem 起简短别名 fs，减少冗长前缀
namespace fs = std::filesystem;

/// 去除字符串首尾的空白字符（空格、制表符、回车、换行）
std::string trim(const std::string& s) {
    // start 从头部向右跳过所有空白字符
    std::size_t start = 0;
    while (start < s.size() &&
           (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        ++start;
    }
    // end 从尾部向左收缩，跳过所有尾部空白字符（注意保证 end > start 防止无符号下溢）
    std::size_t end = s.size();
    while (end > start &&
           (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    // 返回 [start, end) 区间内的有效子串
    return s.substr(start, end - start);
}

/// 区分大小写判断字符串 s 是否以 prefix 开头
bool starts_with(const std::string& s, const std::string& prefix) {
    // 先检查长度足够，再用 std::string::compare 零拷贝比较前 prefix.size() 个字节
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

/// 不区分大小写（ASCII）判断字符串 s 是否以 prefix 开头
bool starts_with_ci(const std::string& s, const std::string& prefix) {
    // 长度不足前缀长度时必然不匹配
    if (s.size() < prefix.size()) return false;
    // 逐字节转为 unsigned char 后再调用 std::tolower（避免 signed char 负值引发 UB）
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

/// 将单行文本按逗号、制表符、竖线或空白字符切分为字段列表
std::vector<std::string> split_fields(const std::string& line) {
    // 拷贝一份副本，将常见分隔符统一替换为空格，方便流提取
    std::string normalized = line;
    for (char& ch : normalized) {
        if (ch == ',' || ch == '\t' || ch == '|') {
            ch = ' ';
        }
    }
    // 使用 std::istringstream 的 >> 运算符自动跳过连续空格并切分每个 token
    std::istringstream iss(normalized);
    std::vector<std::string> parts;
    std::string token;
    while (iss >> token) {
        parts.push_back(token);
    }
    return parts;
}

/// 严格解析完整整数（拒绝类似 "12abc" 的尾部垃圾字符）
int parse_strict_int(const std::string& tok) {
    // 空字符串直接抛异常
    if (tok.empty()) throw std::invalid_argument("empty integer token");
    // idx 接收 std::stoi 实际消耗的字符数
    std::size_t idx = 0;
    int val = std::stoi(tok, &idx);
    // 若未完整消耗整个 token，说明后面带有非数字字符，视为非法整数
    if (idx != tok.size()) throw std::invalid_argument("invalid integer: " + tok);
    return val;
}

/// 兼容任务书表 1 中文原格式与表 2 数字化编码：快递中心（0=国培中心, 1=启智园）
int parse_center_token(const std::string& tok) {
    if (tok == "国培中心" || tok == "国培大厦" || tok == "国培") return 0;
    if (tok == "启智园" || tok == "启智圆") return 1;  // 容错兼容常见错别字“启智圆”
    // 若非中文名称，则按数字化编码（"0" 或 "1"）严格解析
    return parse_strict_int(tok);
}

/// 兼容任务书表 1 中文原格式与数字化编码：包裹类型（0=派送/到达, 1=揽收/寄出）
int parse_type_token(const std::string& tok) {
    if (tok == "派送" || tok == "到达" || tok == "送达") return 0;
    if (tok == "揽收" || tok == "寄出" || tok == "寄件") return 1;
    // 若非中文描述，则按数字（"0" 或 "1"）解析
    return parse_strict_int(tok);
}

/// 兼容任务书表 1 中文原格式与数字化编码：完成状态（0=否/未完成, 1=是/已完成）
int parse_completed_token(const std::string& tok) {
    if (tok == "否" || tok == "未完成" || tok == "false" || tok == "False") return 0;
    if (tok == "是" || tok == "已完成" || tok == "完成" || tok == "true" || tok == "True") return 1;
    // 若非中文或布尔字面量，则按数字（"0" 或 "1"）解析
    return parse_strict_int(tok);
}

/// 兼容任务书表 1 中文站点名与表 3 数字化编号（2~23）
int parse_station_token(const std::string& tok, const CampusMap& campus_map) {
    // 优先遍历所有客户站点（2~23），与路网标准名称精确匹配
    for (int sid : campus_map.customer_station_ids()) {
        if (tok == campus_map.nodes().at(sid).name) return sid;
    }
    // 兼容任务书或手工测试文件中可能出现的简称/别名
    if (tok == "时光塔" || tok == "四方广场") return 7;
    if (tok == "第一、二、三餐厅" || tok == "第一·二·三餐厅" || tok == "一二三餐厅") return 4;
    if (tok == "第四、五餐厅" || tok == "第四·五餐厅" || tok == "四五餐厅") return 13;
    if (tok == "公共教学楼") return 6;
    if (tok == "师生活动中心" || tok == "学生活动中心") return 9;
    // 若未匹配到任何中文名称，则按数字化站点编号解析
    return parse_strict_int(tok);
}

/// 包裹排序比较器：先按到达/揽收分钟数升序，时间相同时再按包裹编号升序
bool parcel_time_less(const Parcel& a, const Parcel& b) {
    int ta = a.time_minutes();
    int tb = b.time_minutes();
    if (ta != tb) return ta < tb;
    return a.parcel_id < b.parcel_id;
}

/// 获取当前系统本地时间的 HHMMSS 6 位时间戳字符串（用于结转文件防重名）
std::string current_hhmmss() {
    std::time_t now = std::time(nullptr);  // 获取当前 Unix 时间戳（秒）
    std::tm tm_buf{};                      // 值初始化 tm 结构体，避免未初始化垃圾值
#ifdef _WIN32
    // Windows 平台使用线程安全版本 localtime_s（注意参数顺序与 POSIX 相反）
    localtime_s(&tm_buf, &now);
#else
    // Linux/macOS 等 POSIX 平台使用线程安全版本 localtime_r
    localtime_r(&now, &tm_buf);
#endif
    char buf[16];
    // 格式化为两位时、两位分、两位秒（不足两位前补 0）
    std::snprintf(buf, sizeof(buf), "%02d%02d%02d", tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    return std::string(buf);
}

/// 清洗文件名标签：仅保留 ASCII 字母、数字、下划线和连字符，其余字符统一替换为 '_'
std::string sanitize_tag(const std::string& tag) {
    std::string out;
    out.reserve(tag.size());  // 预分配容量减少动态扩容次数
    for (unsigned char ch : tag) {
        if (std::isalnum(ch) || ch == '_' || ch == '-') {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('_');
        }
    }
    // 若清洗后为空串，则回退为默认标签 "run"
    return out.empty() ? "run" : out;
}

/// 判断给定目录 dir 下是否存在 data/tests 子目录（作为项目根目录特征标记）
bool has_tests_dir(const fs::path& dir) {
    // 传入 std::error_code 避免文件系统异常（权限不足、路径非法等）中断探测流程
    std::error_code ec;
    return fs::is_directory(dir / "data" / "tests", ec);
}

}  // namespace

/// 自动探测项目根目录：兼容从仓库根、campus_courier 目录或 build 子目录启动程序
std::filesystem::path resolve_project_root(const char* argv0) {
    std::error_code ec;
    // 先获取当前进程工作目录（CWD）
    fs::path cwd = fs::current_path(ec);
    if (!ec) {
        // 情况 1：当前目录本身就是 campus_courier
        if (has_tests_dir(cwd)) return cwd;
        // 情况 2：当前目录是外层工作区目录，项目在其子目录 campus_courier 下
        if (has_tests_dir(cwd / "campus_courier")) return cwd / "campus_courier";
        // 情况 3：当前目录在 build/ 等子目录下，项目根在上一级目录
        if (cwd.has_parent_path() && has_tests_dir(cwd.parent_path())) return cwd.parent_path();
    }
    // 若通过 CWD 未定位成功，则依据可执行文件路径 argv[0] 向上逐级回溯最多 3 层目录
    if (argv0 != nullptr && argv0[0] != '\0') {
        // 使用 C++17 fs::u8path 按 UTF-8 解析路径，避免 Windows 下中文目录乱码
        fs::path exe_path = fs::u8path(std::string(argv0));
        // 若 argv[0] 是相对路径，则拼在当前工作目录之后转为绝对路径
        if (!exe_path.is_absolute() && !ec) exe_path = cwd / exe_path;
        fs::path dir = exe_path.parent_path();
        for (int depth = 0; depth < 3 && !dir.empty(); ++depth) {
            if (has_tests_dir(dir)) return dir;
            // 已到达磁盘根目录（parent_path 等于自身）时停止回溯
            if (!dir.has_parent_path() || dir == dir.parent_path()) break;
            dir = dir.parent_path();
        }
    }
    // 兜底返回当前工作目录
    return cwd;
}

/// 以二进制流方式一次性读取整个文件到 std::string（既适用于 UTF-8 文本也适用于 PNG/JPG 图片）
std::string read_file_bytes(const std::filesystem::path& p) {
    // 必须使用 std::ios::binary，防止 Windows 文本模式下将 \r\n 自动改写或遇 0x1A 提前截断
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs.is_open()) {
        // 打开失败时将路径以 UTF-8 字符串拼入错误提示并抛出异常
        throw std::runtime_error("无法打开文件: " + p.u8string());
    }
    // 将文件流底层缓冲区 rdbuf() 直接导向内存字符串流，简洁高效读取全部字节
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

/// 从内存文本解析包裹列表（支持 UTF-8 BOM 剥离、表头跳过、中英文双格式兼容、错误行容错告警）
ParseResult parse_parcels_from_text(const std::string& raw_text, const CampusMap& campus_map) {
    ParseResult result;
    std::string text = raw_text;
    // 检测并剥离 Windows 记事本等编辑器可能写入的 UTF-8 BOM 头（3 字节：0xEF 0xBB 0xBF）
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    std::istringstream iss(text);
    std::string raw_line;
    std::set<int> seen_ids;               // 记录已见过的包裹 ID，防止同一文件内重复编号
    std::vector<std::string> desc_lines;  // 收集文件开头最多前 2 行 `#` 注释作为场景描述
    bool reading_header = true;           // 标记当前是否仍处于文件头部注释区
    int line_no = 0;                      // 当前 1-based 行号，用于精准定位告警位置

    // 逐行扫描文本内容
    while (std::getline(iss, raw_line)) {
        ++line_no;
        std::string line = trim(raw_line);  // 去掉首尾空白与 Windows 遗留的 '\r'
        if (line.empty()) continue;         // 空行直接忽略
        // 处理以 '#' 开头的注释行
        if (starts_with(line, "#")) {
            if (reading_header && desc_lines.size() < 2) {
                // 跳过开头连续的 '#' 符号并收集其后的说明文字
                std::size_t pos = 0;
                while (pos < line.size() && line[pos] == '#') ++pos;
                desc_lines.push_back(trim(line.substr(pos)));
            }
            continue;
        }
        // 一旦遇到首个非空非 '#' 行，结束头部描述收集阶段
        reading_header = false;
        // 跳过 C++ 风格注释行以及中英文表头行（如 "编号 快递中心..." 或 "id center..."）
        if (starts_with(line, "//") || starts_with(line, "编号") || starts_with_ci(line, "id")) {
            continue;
        }

        // 将本行切分为若干列，任务书标准每条包裹记录至少包含 6 列
        std::vector<std::string> parts = split_fields(line);
        // 容错兼容任务书表 3 中带空格的站名写法（如 "餐厅 123" / "餐厅 45" 被切为 2 列的情况）
        if (parts.size() == 7 && parts[4] == "餐厅" && (parts[5] == "123" || parts[5] == "45")) {
            parts[4] += parts[5];
            parts.erase(parts.begin() + 5);
        }
        if (parts.size() < 6) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行字段不足 6 列，已跳过: " + line);
            continue;
        }

        int pid = 0, center_id = 0, ptype = 0, station_id = 0, completed = 0;
        std::string time_raw;
        // 使用 try/catch 捕获单行格式异常，保证坏数据行仅记录告警而不导致整个文件解析崩溃
        try {
            pid = parse_strict_int(parts[0]);             // 第 1 列：包裹编号（整数）
            center_id = parse_center_token(parts[1]);     // 第 2 列：所属快递中心（0/1 或中文名）
            ptype = parse_type_token(parts[2]);           // 第 3 列：包裹类型（0 派送 / 1 揽收）
            // 第 4 列：时间字段，兼容 "08:30"、"8:30"、"830"、"0830" 等多种写法
            for (char ch : parts[3]) {
                if (ch != ':') time_raw.push_back(ch);    // 剔除冒号，统一规范为纯数字串
            }
            // 若为 3 位数字（如 "830"），在最前面补 '0' 变为标准 4 位 "0830"
            if (time_raw.size() == 3) time_raw.insert(time_raw.begin(), '0');
            // 主动调用 hhmm_to_minutes 校验小时(00~23)与分钟(00~59)合法性，非法会抛异常
            (void)hhmm_to_minutes(time_raw);
            station_id = parse_station_token(parts[4], campus_map);  // 第 5 列：站点编号或中文名
            completed = parse_completed_token(parts[5]);             // 第 6 列：是否完成（0/1 或否/是）
        } catch (const std::exception& exc) {
            result.warnings.push_back(
                "第 " + std::to_string(line_no) + " 行格式错误(" + exc.what() + ")，已跳过: " + line
            );
            continue;
        }

        // 业务值域合法性校验：快递中心仅允许 0(国培) 或 1(启智园)
        if (center_id != 0 && center_id != 1) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行快递中心编号非法(" + std::to_string(center_id) + ")");
            continue;
        }
        // 包裹类型仅允许 0(派送) 或 1(揽收)
        if (ptype != 0 && ptype != 1) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行类型非法(" + std::to_string(ptype) + ")");
            continue;
        }
        // 完成状态仅允许 0(未完成) 或 1(已完成)
        if (completed != 0 && completed != 1) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行完成状态非法(" + std::to_string(completed) + ")");
            continue;
        }
        // 目的/揽收站点必须是路网中合法的客户站点（排除不存在的编号以及 0/1 两个快递中心本身）
        if (!campus_map.is_valid_station(station_id) || station_id == 0 || station_id == 1) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行目的/揽收站点编号非法(" + std::to_string(station_id) + ")");
            continue;
        }
        // 检查包裹编号是否重复，避免重复派送或重复计件
        if (seen_ids.count(pid) != 0) {
            result.warnings.push_back("第 " + std::to_string(line_no) + " 行包裹编号重复(" + std::to_string(pid) + ")，已跳过");
            continue;
        }

        // 所有校验通过：登记编号并构造 Parcel 结构体加入结果集
        seen_ids.insert(pid);
        result.parcels.push_back(Parcel{pid, center_id, ptype, time_raw, station_id, completed});
    }

    // 拼接头部前两行非空注释作为该数据集的简要说明
    if (!desc_lines.empty()) {
        result.description = desc_lines[0];
        if (desc_lines.size() > 1 && !desc_lines[1].empty()) {
            result.description += " | " + desc_lines[1];
        }
    }

    // 纯手写稳定归并排序按 (时间, 编号) 排序归档，确保后续处理顺序确定且可复现
    result.parcels = merge_sort(result.parcels, parcel_time_less);
    return result;
}

/// 从 UTF-8 文件路径加载并解析包裹文件
ParseResult load_parcels_from_file(const std::string& filepath_utf8, const CampusMap& campus_map) {
    // 经由 fs::u8path 构造跨平台路径对象，保证 Windows 下含中文路径也能正确打开
    fs::path p = fs::u8path(filepath_utf8);
    std::string text = read_file_bytes(p);
    ParseResult res = parse_parcels_from_text(text, campus_map);
    // 若文件开头未写 `#` 说明行，则以纯文件名作为默认描述
    if (res.description.empty()) {
        res.description = p.filename().u8string();
    }
    return res;
}

/// 循环队列班次筛选：将包裹按发车时刻分流为已完工、本班次入队、未来班次三组
EligibleSplitResult enqueue_eligible_parcels(const std::vector<Parcel>& parcels, int depart_time_min) {
    // 为循环队列预估容量（至少 16，防止空输入时容量为 0，并一次性覆盖全部包裹避免中途扩容）
    std::size_t cap = std::max<std::size_t>(16, parcels.size());
    // 聚合初始化返回结果：构造容量为 cap 的 CircularQueue 以及两个空 vector
    EligibleSplitResult out{CircularQueue<Parcel>(cap), {}, {}};

    // 先用手写稳定归并排序按 (时间, 编号) 升序排列，保证先到达的包裹先入队（FIFO）
    std::vector<Parcel> ordered = merge_sort(parcels, parcel_time_less);
    // 逐条执行三路分流
    for (const auto& p : ordered) {
        if (p.completed == 1) {
            // 已在历史班次完成的包裹直接归档到 already_done
            out.already_done.push_back(p);
        } else if (p.time_minutes() <= depart_time_min) {
            // 未完成且在发车时刻（含）之前到达/提交的包裹，压入本班次循环队列
            out.eligible_queue.enqueue(p);
        } else {
            // 未完成但时间晚于发车时刻的包裹，暂存至 future_parcels 供后续班次调度
            out.future_parcels.push_back(p);
        }
    }
    return out;
}

/// 将本班次/当日未能送达的包裹落盘为结转文件，以便下一班次直接加载续跑
CarryoverFileMeta write_uncompleted_file(
    const std::vector<Parcel>& uncompleted,
    const std::string& output_dir_utf8,
    const std::string& tag,
    const std::string& header_note
) {
    // 进程级静态原子自增序号：即使在同一秒内连续生成多个结转文件也能保证文件名唯一
    static std::atomic<int> file_seq{0};
    // 解析 UTF-8 输出目录路径，若目录尚不存在则递归创建（传 error_code 忽略已存在情况）
    fs::path dir = fs::u8path(output_dir_utf8);
    std::error_code ec;
    fs::create_directories(dir, ec);

    // 清洗来源标签并拼接唯一文件名：uncompleted_<tag>_<HHMMSS>_<seq>.txt
    std::string safe = sanitize_tag(tag);
    int seq = ++file_seq;
    std::string filename = "uncompleted_" + safe + "_" + current_hhmmss() + "_" + std::to_string(seq) + ".txt";
    fs::path full_path = dir / fs::u8path(filename);

    // 写入前按 (时间, 编号) 归并排序，保持输出文件整洁有序
    std::vector<Parcel> ordered = merge_sort(uncompleted, parcel_time_less);
    // 以二进制模式打开文件，统一写入 LF ('\n') 换行与 UTF-8 字节流
    std::ofstream ofs(full_path, std::ios::binary);
    if (!ofs.is_open()) {
        throw std::runtime_error("无法写入未完成结转文件: " + full_path.u8string());
    }

    // 写入标准 `#` 文件头注释，便于人眼审阅且再次加载时会被解析器自动提取为 description
    ofs << "# 未完成包裹结转文件 | 来源: " << tag << " | 剩余件数: " << ordered.size() << "\n";
    if (!header_note.empty()) {
        ofs << "# 说明: " << header_note << "\n";
    }
    ofs << "# 格式: 编号 快递中心(0国培/1启智园) 类型(0派送/1揽收) 时间(HHMM) 站点编号 是否完成(0)\n";
    // 逐条输出 6 列标准数字化记录行
    for (const auto& p : ordered) {
        ofs << p.to_file_line() << "\n";
    }
    ofs.close();

    // 返回结转文件元信息结构体，供前端页面或报告展示下载路径与余量
    return CarryoverFileMeta{
        filename,
        full_path.u8string(),
        static_cast<int>(ordered.size()),
        tag,
        header_note,
    };
}

/// 扫描测试集目录下的全部 `.txt` 测试文件并汇总统计指标
std::vector<TestFileEntry> list_test_files(
    const std::string& tests_dir_utf8,
    const CampusMap& campus_map
) {
    fs::path dir = fs::u8path(tests_dir_utf8);
    std::error_code ec;
    // 若目录不存在或不是有效目录，直接返回空清单
    if (!fs::is_directory(dir, ec)) return {};

    // 遍历目录收集所有普通 `.txt` 文件路径
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;  // 跳过子目录或特殊文件
        if (entry.path().extension().u8string() == ".txt") {
            files.push_back(entry.path());
        }
    }

    // 使用手写归并排序 + lambda 比较器按 UTF-8 文件名升序排列（如 test_01 ~ test_15）
    files = merge_sort(files, [](const fs::path& a, const fs::path& b) {
        return a.filename().u8string() < b.filename().u8string();
    });

    std::vector<TestFileEntry> entries;
    entries.reserve(files.size());  // 预分配结果数组容量
    // 依次解析每个测试文件并统计待处理件数、活跃站点数和双中心派送/揽收分布
    for (const auto& fp : files) {
        std::string full_utf8 = fp.u8string();
        ParseResult parsed = load_parcels_from_file(full_utf8, campus_map);
        TestFileEntry item;
        item.filename = fp.filename().u8string();
        item.filepath = full_utf8;
        item.description = parsed.description;
        item.total_count = static_cast<int>(parsed.parcels.size());
        item.warnings = parsed.warnings;

        // 统计未完成包裹覆盖的独立站点集合及四类业务件数
        std::set<int> stations;
        for (const auto& p : parsed.parcels) {
            if (p.completed == 0) {
                ++item.pending_count;
                stations.insert(p.station_id);
                if (p.center_id == 0 && p.parcel_type == 0) ++item.guopei_delivery;       // 国培派送
                else if (p.center_id == 0 && p.parcel_type == 1) ++item.guopei_pickup;    // 国培揽收
                else if (p.center_id == 1 && p.parcel_type == 0) ++item.qizhi_delivery;   // 启智园派送
                else if (p.center_id == 1 && p.parcel_type == 1) ++item.qizhi_pickup;     // 启智园揽收
            }
        }
        item.active_stations = static_cast<int>(stations.size());
        // 使用 std::move 转移 item 内部字符串和向量，避免不必要的深拷贝
        entries.push_back(std::move(item));
    }
    return entries;
}

/// 将本次路线规划结果、三算法对比与寻路基准导出为排版清晰的 Markdown 实验报告
bool export_markdown_report(
    const std::string& filepath_utf8,
    const SimulationResult& result,
    const CampusMap& campus_map,
    const SimConfig& config,
    const std::optional<ComparisonMetrics>& comparison
) {
    // 转换 UTF-8 目标路径并在父目录不存在时自动创建
    fs::path p = fs::u8path(filepath_utf8);
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    // 二进制模式写入 UTF-8 Markdown 文本；打开失败时返回 false
    std::ofstream ofs(p, std::ios::binary);
    if (!ofs.is_open()) return false;

    // 绑定摘要结果的只读引用（const auto&），避免拷贝且书写更简洁
    const auto& s = result.summary;
    // 设置浮点数默认以定点小数形式输出，保留 1 位小数
    ofs << std::fixed << std::setprecision(1);
    ofs << "# 校园无人驾驶快递车路线规划实验报告\n\n";
    // 第 1 节：输出数据源、调度模式、双车初始状态、路网拓扑及核心 KPI
    ofs << "## 1. 实验配置与总览\n\n";
    ofs << "- 数据源：`" << result.source_name << "` | 调度模式：`" << result.mode
        << "` | 算法：`" << result.algorithm << "` | 多目标策略：`" << config.objective_mode << "`\n";
    ofs << "- 早晨出发中心：小食=`" << campus_map.get_station_name(config.initial_depot_xiaoshi)
        << "`（初电 `" << config.initial_battery_xiaoshi << "%`），小饭=`"
        << campus_map.get_station_name(config.initial_depot_xiaofan) << "`（初电 `"
        << config.initial_battery_xiaofan << "%`）\n";
    ofs << "- 路网状态：`" << campus_map.station_ids().size() << "` 站点 / `"
        << (campus_map.nodes().size() - campus_map.station_ids().size()) << "` 交叉口 / `"
        << campus_map.edges().size() << "` 边 | 封路 `" << campus_map.blocked_edges().size()
        << "` 段 | 拥堵 `" << campus_map.edge_multipliers().size() << "` 段\n";
    ofs << "- 完成件数：`" << s.newly_completed << "/" << s.initial_pending << "`（`"
        << std::setprecision(2) << s.completion_rate_pct << "%`） | 总里程：`"
        << std::setprecision(1) << s.total_distance_m << " m` | 总活跃时长：`"
        << s.total_active_sec << " s` | 峰值载重：`" << s.max_peak_load << "/" << config.max_capacity
        << "` | 最低返航电量：`" << std::setprecision(2) << s.min_end_battery << "%`\n\n";

    // 第 2 节（可选）：仅当本次运行启用了三算法对比（std::optional 有值）时输出对比表格
    if (comparison.has_value()) {
        ofs << "## 2. 三算法阶梯对比\n\n| 算法 | 总里程 (m) | 活跃时长 (s) | 总耗电 (%) | 趟次 | 完成件数 |\n"
            << "| :--- | ---: | ---: | ---: | ---: | ---: |\n";
        // 逐行输出贪心、CW+2Opt、ALNS 三阶算法的量化指标
        for (const auto& t : comparison->tiers) {
            ofs << "| " << t.name << " | " << std::setprecision(1) << t.distance_m << " | "
                << t.active_sec << " | " << std::setprecision(2) << t.battery_used << " | "
                << t.trips << " | " << t.served << " |\n";
        }
        ofs << "\n- ALNS 相对贪心基准节距：`" << std::setprecision(1) << comparison->distance_saved_m
            << " m`（`" << std::setprecision(2) << comparison->distance_saved_pct
            << "%`），较 CW+2Opt 进一步节距：`" << std::setprecision(1) << comparison->alns_vs_cw_saved_m
            << " m`\n\n";
    }

    // 第 3 节：输出堆优化 Dijkstra 与欧氏启发 A* 的最优性校验与节点剪枝率
    const auto& bm = result.pathfinding_benchmark;
    ofs << "## 3. 寻路算法基准（堆优化 Dijkstra vs 欧氏启发 A*）\n\n";
    ofs << "- 最优性一致性：`" << (bm.exact_match ? "100% 一致" : "存在偏差")
        << "` | 扩展节点：`A* " << bm.total_astar_expanded << " vs Dijkstra "
        << bm.total_dijkstra_expanded << "`（平均剪枝 `" << std::setprecision(1) << bm.pruned_pct << "%`）\n\n";

    // 第 4 节：逐趟列出每辆车的出发/返回中心、时段、里程、装卸件数、电量变化与完整站点序列
    ofs << "## 4. 逐趟行程汇总与站点序列\n\n";
    for (const auto& t : result.trips) {
        ofs << "### 行程 #" << t.trip_index << "（" << t.vehicle_name << " · " << t.slot_label
            << " 第" << t.wave_in_slot << "趟）\n\n";
        ofs << "- 区间：`" << campus_map.get_station_name(t.start_depot) << " -> "
            << campus_map.get_station_name(t.end_depot) << "` | 时段：`"
            << seconds_to_clock(t.start_time_sec) << " -> " << seconds_to_clock(t.end_time_sec)
            << "` | 里程：`" << std::setprecision(1) << t.total_distance_m << " m` | 派送 `"
            << t.total_delivered << "` / 揽收 `" << t.total_picked << "` | 峰值载重 `"
            << t.peak_load << "` | 电量 `" << std::setprecision(2) << t.start_battery
            << "% -> " << t.end_battery << "%`";
        // 若该趟次附带特殊备注（如跨中心转场、低电返航等），追加展示
        if (!t.note.empty()) ofs << " | 备注：" << t.note;
        ofs << "\n- 停靠序列：`";
        // 拼接用 " -> " 连接的停靠站点链路，客户站点额外标出 (-派送数/+揽收数)
        for (std::size_t i = 0; i < t.stops.size(); ++i) {
            if (i > 0) ofs << " -> ";
            ofs << "[" << t.stops[i].station_id << "]" << t.stops[i].station_name;
            if (t.stops[i].role == "visit") {
                ofs << "(-" << t.stops[i].delivered_count << "/+" << t.stops[i].picked_count << ")";
            }
        }
        ofs << "`\n\n";
    }

    // 第 5 节（条件输出）：仅当存在未完成包裹结转文件时列出结转清单
    if (!result.carryover_files.empty()) {
        ofs << "## 5. 未完成包裹结转记录\n\n";
        for (const auto& cf : result.carryover_files) {
            ofs << "- `" << cf.filename << "`（余 `" << cf.count << "` 件）：" << cf.note << "\n";
        }
        ofs << "\n";
    }
    // 返回文件流是否全程处于良好无错误状态（RAII：函数结束时 ofs 析构会自动 flush 并关闭文件）
    return ofs.good();
}

}  // namespace courier
