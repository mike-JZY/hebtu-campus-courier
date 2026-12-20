#include "courier/algo/alns.hpp"  // 本模块头文件：声明 ALNS 单车搜索与双车跨路径优化接口

#include <algorithm>  // std::min, std::max, std::find, std::shuffle, std::reverse
#include <cmath>      // std::abs, std::exp, std::round
#include <cstdint>    // std::uint32_t：固定宽度无符号整型（用于构造 mt19937 种子）
#include <limits>     // std::numeric_limits<double>::infinity()：双精度正无穷常量
#include <random>     // std::mt19937 梅森旋转伪随机数引擎与均匀分布模板
#include <set>        // std::set：红黑树有序去重集合（记录已认领包裹 ID、剩余站点等）
#include <tuple>      // std::tuple, std::make_tuple, std::get, std::tie（多返回值解包）

#include "courier/ds/merge_sort.hpp"       // 课程设计手写数据结构：稳定归并排序（远端未服务站优先排序）
#include "courier/ds/min_heap.hpp"         // 课程设计手写数据结构：二叉最小堆（Worst-Cost / Regret-2 候选排序）
#include "courier/algo/routing_heuristics.hpp"  // 共享包裹池查询、站点序列提取、标量代价与残余前瞻估算

namespace courier {

// 匿名命名空间（internal linkage）：以下辅助函数与算子仅在本编译单元（alns.cpp）内可见，避免污染全局符号表
namespace {

/** 生成 [0.0, 1.0) 区间内均匀分布的随机浮点数（用于轮盘赌、幂次随机选择与模拟退火接收判定）。 */
double rand_unit(std::mt19937& rng) {
    return std::uniform_real_distribution<double>(0.0, 1.0)(rng);
}

/** 生成闭区间 [lo, hi] 内的均匀随机整数；若 hi <= lo 则防御性返回 lo。 */
int rand_int(std::mt19937& rng, int lo, int hi) {
    if (hi <= lo) return lo;  // 防止传给 uniform_int_distribution 非法区间导致未定义行为
    return std::uniform_int_distribution<int>(lo, hi)(rng);
}

/**
 * 计算将站点 sid 插入到访问序列 seq 的下标 pos 位置所带来的“边际绕路增量”Δ：
 * 原路径为 prev_n -> next_n，插入后变为 prev_n -> sid -> next_n，
 * 故 Δ = cost(prev_n, sid) + cost(sid, next_n) - cost(prev_n, next_n)。
 * （时间复杂度 O(1)，基于预计算好的全源最短路矩阵直接查表。）
 */
double insertion_delta(
    const CampusMap& campus_map,
    int start_depot,
    int end_depot,
    const std::vector<int>& seq,
    std::size_t pos,
    int sid,
    const SimConfig& config
) {
    // 若插在序列最前端（pos == 0），前驱节点为出发中心 start_depot；否则为 seq[pos - 1]
    int prev_n = (pos == 0) ? start_depot : seq[pos - 1];
    // 若插在序列最末端（pos == seq.size()），后继节点为返航中心 end_depot；否则为 seq[pos]
    int next_n = (pos == seq.size()) ? end_depot : seq[pos];
    // 三角不等式绕路增量公式：新增两条边减去被拆断的一条旧边
    return routing_edge_cost(campus_map, prev_n, sid, config) +
           routing_edge_cost(campus_map, sid, next_n, config) -
           routing_edge_cost(campus_map, prev_n, next_n, config);
}

/**
 * Worst-Cost Removal（最差绕路破坏算子）：
 * 利用手写 MinHeap 按“移除该站可节约的绕路代价”降序排列，并采用 Ropke 幂次随机选择 (p=3)
 * 优先剔除高绕路代价站点，同时保留一定多样性以跳出局部极小。
 *
 * 算法直觉：若某站点偏离当前主干路线很远，删掉它能省下大量绕路里程（saving 很大）；
 * 每移除 1 个站点后其左右邻居会直接相连，因此每一步都重新建堆计算最新 saving，共重复 q 步。
 * 返回值：{剩余部分序列 partial, 被移除站点列表 removed}。
 */
std::pair<std::vector<int>, std::vector<int>> destroy_worst_cost(
    const CampusMap& campus_map,
    int start_depot,
    int end_depot,
    const std::vector<int>& seq,
    int q,
    const SimConfig& config,
    std::mt19937& rng
) {
    std::vector<int> cur = seq;  // 拷贝当前访问序列作为可修改工作副本
    std::vector<int> removed;    // 存放被破坏算子摘除的站点列表（稍后交由修复算子重插）
    int limit = std::min(q, static_cast<int>(cur.size()));  // 实际摘除数量不超过当前序列长度

    // 逐步摘除最多 limit 个高绕路站点
    for (int step = 0; step < limit && !cur.empty(); ++step) {
        // 局部结构体：用负节约值 neg_saving 存入最小堆，从而实现按“节约值从大到小”依次弹出
        struct Item { double neg_saving; std::size_t idx; };
        // Lambda 比较器：neg_saving 越小意味着 saving 越大，优先级越高
        auto cmp = [](const Item& a, const Item& b) { return a.neg_saving < b.neg_saving; };
        // 借助 C++ decltype(cmp) 推导 lambda 匿名类型，实例化手写最小堆 MinHeap
        MinHeap<Item, decltype(cmp)> heap(cmp);

        // 遍历当前剩余序列的每个站点，评估移除它能省下的绕路代价 saving
        for (std::size_t idx = 0; idx < cur.size(); ++idx) {
            int sid = cur[idx];
            int prev_n = (idx == 0) ? start_depot : cur[idx - 1];           // 前驱节点（首站前驱为出发中心）
            int next_n = (idx + 1 == cur.size()) ? end_depot : cur[idx + 1];  // 后继节点（末站后继为返航中心）
            // 移除 sid 的节约值 = (前驱->当前 + 当前->后继) - (前驱直接->后继)
            double saving = routing_edge_cost(campus_map, prev_n, sid, config) +
                            routing_edge_cost(campus_map, sid, next_n, config) -
                            routing_edge_cost(campus_map, prev_n, next_n, config);
            heap.push(Item{-saving, idx});  // 取负后压入最小堆，最大 saving 位于堆顶
        }

        // 将堆中元素依次弹出，得到按 saving 从大到小排好序的索引表 ranked
        std::vector<std::size_t> ranked;
        ranked.reserve(cur.size());  // 预分配容量，减少动态扩容次数
        while (!heap.is_empty()) ranked.push_back(heap.pop().idx);

        // Ropke & Pisinger (2006) 确定性随机化公式：rank = floor(u^p * |L|)，此处 p = 3
        // 由于 u ∈ [0,1)，u^3 强烈偏向 0，因此大概率选中最差绕路站点，同时保留小概率选中次差站点以防搜索循环
        double u = rand_unit(rng);
        std::size_t pick_rank = static_cast<std::size_t>((u * u * u) * static_cast<double>(ranked.size()));
        if (pick_rank >= ranked.size()) pick_rank = ranked.size() - 1;  // 防止浮点舍入越界
        std::size_t rem_idx = ranked[pick_rank];  // 映射到 cur 中的真实下标
        removed.push_back(cur[rem_idx]);          // 记录被移除的站点编号
        // std::ptrdiff_t 是迭代器差值的标准有符号类型，用于消除无符号 size_t 与迭代器相加时的编译警告
        cur.erase(cur.begin() + static_cast<std::ptrdiff_t>(rem_idx));
    }
    // std::move（C++11/17 移动语义）：将局部 vector 底层内存所有权直接转移给返回值，零拷贝开销
    return {std::move(cur), std::move(removed)};
}

/**
 * Shaw Relatedness Removal（相关性簇破坏算子，Shaw 1998）：
 * 按“地理距离 + 取送净需求差异”度量站点相关性，用稳定 merge_sort 选出相关局部簇整体移除。
 *
 * 算法直觉：随机挑选一个“种子站点”，再反复挑选与已移除站点在空间位置和取送结构上最相似的站点一起拆掉；
 * 因为位置相近、需求特征相似的站点更容易在重插时互换顺序产生更好的局部拓扑结构。
 */
std::pair<std::vector<int>, std::vector<int>> destroy_shaw(
    const CampusMap& campus_map,
    const std::vector<int>& seq,
    int q,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    std::mt19937& rng
) {
    if (seq.empty()) return {{}, {}};  // 空序列直接返回空对
    std::vector<int> cur = seq;
    // 第一步：随机选取一个种子站点并从当前序列中摘除
    int seed_idx = rand_int(rng, 0, static_cast<int>(cur.size()) - 1);
    int seed = cur[static_cast<std::size_t>(seed_idx)];
    cur.erase(cur.begin() + seed_idx);
    std::vector<int> removed = {seed};  // 已移除集合初始仅包含种子站点

    // 不断扩展相关性簇，直到摘除数量达到 q 或原序列清空
    while (static_cast<int>(removed.size()) < q && !cur.empty()) {
        // 从已移除集合中随机抽一个参考站点 ref，作为本轮相关性度量的锚点
        int ref = removed[static_cast<std::size_t>(rand_int(rng, 0, static_cast<int>(removed.size()) - 1))];
        // 计算参考站的“净派送量” = 派送件数 - 揽收件数（正数偏卸货腾容，负数偏装货占容）
        int ref_net = pool_count(delivery_pool, ref) - pool_count(pickup_pool, ref);

        // 相关性评分项：rel 越小代表与 ref 越“相似/紧密”
        struct RelItem { double rel; int sid; };
        std::vector<RelItem> scored;
        scored.reserve(cur.size());
        for (int sid : cur) {
            // 归一化地理距离项（校园典型尺度约 1600 米）
            double d = campus_map.get_distance(ref, sid) / 1600.0;
            // 归一化取送净需求差（最大载重尺度约 100 件），权重 0.35 平衡空间近邻与载重特征
            int cur_net = pool_count(delivery_pool, sid) - pool_count(pickup_pool, sid);
            double net_diff = std::abs(cur_net - ref_net) / 100.0;
            scored.push_back(RelItem{d + 0.35 * net_diff, sid});
        }
        // 使用手写稳定归并排序 merge_sort 按相关性由近到远排序（相关度相同时按站点 ID 升序保确定性）
        auto ordered = merge_sort(scored, [](const RelItem& a, const RelItem& b) {
            return (a.rel != b.rel) ? (a.rel < b.rel) : (a.sid < b.sid);
        });

        // 幂次随机选择（p = 4，u^4 比 u^3 更集中在最相关簇头部）
        double u = rand_unit(rng);
        double u4 = u * u * u * u;
        std::size_t pick_rank = static_cast<std::size_t>(u4 * static_cast<double>(ordered.size()));
        if (pick_rank >= ordered.size()) pick_rank = ordered.size() - 1;  // 防越界保护
        int chosen_sid = ordered[pick_rank].sid;
        // 在当前残余序列 cur 中定位并移除该站点，加入 removed 簇
        auto it = std::find(cur.begin(), cur.end(), chosen_sid);
        if (it != cur.end()) cur.erase(it);
        removed.push_back(chosen_sid);
    }
    return {std::move(cur), std::move(removed)};
}

/**
 * Random Removal（随机破坏算子）：
 * 等概率无偏随机摘除 q 个站点，作为 ALNS 的“全局扰动/多样性兜底”算子，防止确定性算子陷入固定吸引域。
 */
std::pair<std::vector<int>, std::vector<int>> destroy_random(
    const std::vector<int>& seq,
    int q,
    std::mt19937& rng
) {
    std::vector<int> cur = seq;
    std::vector<int> removed;
    int limit = std::min(q, static_cast<int>(cur.size()));
    for (int i = 0; i < limit && !cur.empty(); ++i) {
        int idx = rand_int(rng, 0, static_cast<int>(cur.size()) - 1);  // 等概率抽取待删下标
        removed.push_back(cur[static_cast<std::size_t>(idx)]);
        cur.erase(cur.begin() + idx);
    }
    return {std::move(cur), std::move(removed)};
}

/**
 * Greedy Best-Insertion（最小增量贪心修复算子）：
 * 用手写 MinHeap 预筛前 6 个边际距离最优位置，再经物理仿真器精确评估择优插入。
 *
 * 两阶段评估思想（粗筛 + 精算）：
 * 1. 先用 O(1) 的 insertion_delta 快速估算全部 n+1 个插槽的绕路增量，用最小堆取出 Top-6 候选位置；
 * 2. 针对“有派送需求强制试探队首（先卸腾容）”、“有揽收需求强制试探队尾（后装不占容）”补充端点候选；
 * 3. 对这不超过 8 个候选位置调用完整物理仿真器 simulate_and_trim_trip，选出真实目标代价最低的位置落地。
 */
std::pair<std::vector<int>, std::optional<TripPlan>> repair_greedy_insertion(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& partial_seq,
    const std::vector<int>& to_insert,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot,
    std::mt19937& rng
) {
    std::vector<int> seq = partial_seq;  // 当前已修复的站点序列
    std::vector<int> pool = to_insert;   // 待重新插入的站点集合
    // 随机打乱插入顺序（Fisher-Yates 洗牌），避免因固定顺序产生贪心偏置
    std::shuffle(pool.begin(), pool.end(), rng);

    for (int sid : pool) {
        // 若该站点已在当前序列中（去重防御），直接跳过
        if (std::find(seq.begin(), seq.end(), sid) != seq.end()) continue;

        // 粗筛阶段：把所有可能插入位置 pos ∈ [0, seq.size()] 按边际增量 delta 压入最小堆
        struct PosDelta { double delta; std::size_t pos; };
        auto cmp = [](const PosDelta& a, const PosDelta& b) { return a.delta < b.delta; };
        MinHeap<PosDelta, decltype(cmp)> pos_heap(cmp);
        for (std::size_t pos = 0; pos <= seq.size(); ++pos) {
            pos_heap.push(PosDelta{insertion_delta(campus_map, start_depot, end_depot, seq, pos, sid, config), pos});
        }

        // 从堆顶取出边际绕路增量最小的至多 6 个候选位置
        std::vector<std::size_t> top_positions;
        std::size_t take_k = std::min<std::size_t>(6, seq.size() + 1);
        for (std::size_t k = 0; k < take_k && !pos_heap.is_empty(); ++k) {
            top_positions.push_back(pos_heap.pop().pos);
        }
        // 取送协同启发式补丁：若该站有派送件，把位置 0（最先卸货以释放车厢空间）纳入精算候选
        if (pool_count(delivery_pool, sid) > 0 &&
            std::find(top_positions.begin(), top_positions.end(), 0) == top_positions.end()) {
            top_positions.push_back(0);
        }
        // 若该站有揽收件，把队尾位置 seq.size()（最后装货以减少中途载重峰值）纳入精算候选
        if (pool_count(pickup_pool, sid) > 0 &&
            std::find(top_positions.begin(), top_positions.end(), seq.size()) == top_positions.end()) {
            top_positions.push_back(seq.size());
        }

        // 精算阶段：对每个候选位置调用完整物理仿真器（同时检验载重上限、电量安全线与动态裁剪）
        std::size_t best_pos = top_positions.front();
        double best_cost = std::numeric_limits<double>::infinity();
        for (std::size_t pos : top_positions) {
            std::vector<int> cand = seq;
            cand.insert(cand.begin() + static_cast<std::ptrdiff_t>(pos), sid);
            auto t = simulate_and_trim_trip(
                campus_map, config, vehicle, start_depot, end_depot, cand, delivery_pool,
                pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "alns"
            );
            double c = trip_cost_scalar(t, config);  // 计算综合标量代价（不可行时为 1e12）
            if (c < best_cost) { best_cost = c; best_pos = pos; }  // 记录更优位置
        }
        // 将该站点正式插入最佳位置
        seq.insert(seq.begin() + static_cast<std::ptrdiff_t>(best_pos), sid);
    }

    // 全部待插站点落地后，做一次最终物理仿真与超载/低电尾部裁剪
    auto trip = simulate_and_trim_trip(
        campus_map, config, vehicle, start_depot, end_depot, seq, delivery_pool, pickup_pool,
        start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "alns"
    );
    if (!trip.has_value()) return {std::move(seq), std::nullopt};  // 整个序列不可行时返回空 optional
    // 返回实际通过物理校验后的真实访问序列（已被仿真器裁掉无法服务的冗余站点）及对应行程
    return {extract_visit_seq(*trip), std::move(trip)};
}

/**
 * Regret-2（后悔值-2 前瞻修复算子）：
 * 优先插入“次佳位置代价 - 最佳位置代价”最大的瓶颈站点，避免短视贪心挤占关键位置。
 *
 * 算法直觉：如果站点 A 在最佳位置增量为 50m、次佳位置增量为 500m（后悔值 450m），
 * 而站点 B 在最佳/次佳位置增量分别为 30m 和 40m（后悔值 10m），则必须优先安放站点 A，
 * 否则一旦最佳位置被别人占掉，A 就会被迫承受巨大的绕路代价。
 */
std::pair<std::vector<int>, std::optional<TripPlan>> repair_regret_2(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& partial_seq,
    const std::vector<int>& to_insert,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot
) {
    std::vector<int> seq = partial_seq;
    std::vector<int> remaining;
    // 构建去重后的待插入站点列表（既不在当前 seq 中，也不在 remaining 中重复出现）
    for (int s : to_insert) {
        if (std::find(seq.begin(), seq.end(), s) == seq.end() &&
            std::find(remaining.begin(), remaining.end(), s) == remaining.end()) {
            remaining.push_back(s);
        }
    }

    // 每轮从 remaining 中选出“后悔值最大”的 1 个站点插入其最佳位置，直至全部插完
    while (!remaining.empty()) {
        int best_sid = remaining.front();
        std::size_t best_pos = 0;
        double best_regret = -1e18;  // 初始化为极小值以寻找最大后悔值

        for (int sid : remaining) {
            double c1 = std::numeric_limits<double>::infinity();  // 最佳位置插入增量
            double c2 = std::numeric_limits<double>::infinity();  // 次佳位置插入增量
            std::size_t p1 = 0;                                   // 最佳位置下标
            int d_cnt = pool_count(delivery_pool, sid);           // 该站待派送件数
            int p_cnt = pool_count(pickup_pool, sid);             // 该站待揽收件数
            std::size_t n = seq.size();

            // 扫描全部 n+1 个合法插入槽位，维护最小 (c1) 与次小 (c2) 代价
            for (std::size_t pos = 0; pos <= n; ++pos) {
                double delta = insertion_delta(campus_map, start_depot, end_depot, seq, pos, sid, config);
                // 混合取送（Simultaneous Pickup & Delivery）顺序软偏置：
                // - 若派送多于揽收（净卸货站），越靠后（ratio 越大）施加越大惩罚，鼓励前期先卸货腾容；
                // - 若揽收多于派送（净装货站），越靠前（1 - ratio 越大）施加越大惩罚，鼓励后期再装货降低载重峰值。
                if (n > 0) {
                    double ratio = static_cast<double>(pos) / static_cast<double>(n);
                    if (d_cnt > p_cnt) delta += ratio * std::min(80.0, static_cast<double>(d_cnt - p_cnt) * 2.2);
                    else if (p_cnt > d_cnt) delta += (1.0 - ratio) * std::min(80.0, static_cast<double>(p_cnt - d_cnt) * 2.2);
                }
                // 经典“维护最小值 c1 与次小值 c2”的二元更新逻辑
                if (delta < c1) { c2 = c1; c1 = delta; p1 = pos; }
                else if (delta < c2) { c2 = delta; }
            }

            // 后悔值 = c2 - c1；当序列为空只有一个插槽（无次佳位置，c2 仍为 inf）时退化为优先选 c1 最小者
            double regret = (c2 < 1e11) ? (c2 - c1) : (1e6 - c1);
            if (regret > best_regret) {
                best_regret = regret;
                best_sid = sid;
                best_pos = p1;
            }
        }

        // 将本轮最紧迫的瓶颈站点从待插列表移出，并插入它的最佳位置 best_pos
        auto rit = std::find(remaining.begin(), remaining.end(), best_sid);
        if (rit != remaining.end()) remaining.erase(rit);
        seq.insert(seq.begin() + static_cast<std::ptrdiff_t>(best_pos), best_sid);
    }

    // 全部插入完成后调用物理仿真器一次性精算真实指标与可行性裁剪（比每插一点都仿真快得多）
    auto trip = simulate_and_trim_trip(
        campus_map, config, vehicle, start_depot, end_depot, seq, delivery_pool, pickup_pool,
        start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "alns"
    );
    if (!trip.has_value()) return {std::move(seq), std::nullopt};
    return {extract_visit_seq(*trip), std::move(trip)};
}

/**
 * 统一行程代价评估函数（复用 routing_heuristics::estimate_leftover_tour_cost）：
 * - 若行程为空（不可行），返回极大惩罚 1e12；
 * - 若未开启 overflow_aware，直接返回单趟标量代价 trip_cost_scalar；
 * - 若开启 overflow_aware，加上 0.85 倍残余站点加跑估算代价（0.85 为折现系数，防止过度牺牲当趟效率）。
 */
double eval_trip_cost(
    const std::optional<TripPlan>& trip,
    const CampusMap& campus_map,
    const SimConfig& config,
    int start_depot,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    bool overflow_aware
) {
    if (!trip.has_value()) return 1e12;
    double base = trip_cost_scalar(*trip, config);
    if (!overflow_aware) return base;
    double leftover = estimate_leftover_tour_cost(
        campus_map, config, start_depot, *trip, delivery_pool, pickup_pool
    );
    return base + leftover * 0.85;
}

/**
 * 复合局部搜索精磨算子（Variable Neighborhood Descent 风格）：
 * 依次尝试三种经典路径邻域操作：
 * 1. 2-Opt 区间反转：消除路径中的“8 字形”交叉边；
 * 2. Relocate 单点重插：把单个绕路站点挪到更顺路的位置；
 * 3. Or-Opt-2 相邻双点平移：将连续两个站点作为一个整体搬移到更优位置。
 * 采用 First-Improvement（首次改进即接受并重启新一轮）策略，最多执行 6 轮。
 */
std::pair<std::vector<int>, TripPlan> quick_2opt_polish(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& seq,
    const TripPlan& trip,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot,
    bool overflow_aware = false
) {
    std::vector<int> best_seq = seq;
    TripPlan best_trip = trip;
    double best_cost = eval_trip_cost(
        best_trip, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
    );

    // 内部 lambda 表达式（按引用捕获外部局部状态 [&]）：评估候选序列并在严格更优时立即更新当前最优解
    auto try_cand = [&](const std::vector<int>& cand) -> bool {
        auto t = simulate_and_trim_trip(
            campus_map, config, vehicle, start_depot, end_depot, cand, delivery_pool,
            pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "alns"
        );
        double c = eval_trip_cost(
            t, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
        );
        // 1e-6 浮点容差：避免极小舍入噪声导致无意义的震荡更新
        if (t.has_value() && c < best_cost - 1e-6) {
            best_cost = c;
            best_trip = std::move(*t);
            best_seq = extract_visit_seq(best_trip);
            return true;
        }
        return false;
    };

    // 最多做 6 轮局部精磨（若某一轮三种邻域均无改进，说明已达局部最优，立即提前终止）
    for (int pass = 0; pass < 6; ++pass) {
        bool improved = false;
        std::size_t n = best_seq.size();
        // 1) 2-Opt 区间反转：枚举子区间 [i, j]，将其翻转后验证是否消除绕路/交叉
        for (std::size_t i = 0; i + 1 < n && !improved; ++i) {
            for (std::size_t j = i + 1; j < n; ++j) {
                std::vector<int> cand = best_seq;
                // std::reverse 接收左闭右开区间 [first, last)，故右端点为 j + 1
                std::reverse(cand.begin() + static_cast<std::ptrdiff_t>(i),
                             cand.begin() + static_cast<std::ptrdiff_t>(j + 1));
                if (try_cand(cand)) { improved = true; break; }
            }
        }
        if (improved) continue;  // 一旦有改进立即进入下一轮从 2-Opt 重新扫描

        // 2) Relocate 单点重插：取出第 i 个站点，尝试插回剩余序列的每个其他位置 j
        for (std::size_t i = 0; i < n && !improved; ++i) {
            int node = best_seq[i];
            std::vector<int> base = best_seq;
            base.erase(base.begin() + static_cast<std::ptrdiff_t>(i));
            for (std::size_t j = 0; j <= base.size(); ++j) {
                if (j == i) continue;  // 跳过原位置（与当前序列完全相同）
                std::vector<int> cand = base;
                cand.insert(cand.begin() + static_cast<std::ptrdiff_t>(j), node);
                if (try_cand(cand)) { improved = true; break; }
            }
        }
        if (improved) continue;

        // 3) Or-Opt-2 相邻双点平移：长度至少为 4 时，把连续两个站点 (s0, s1) 整体搬移到位置 j
        if (n >= 4) {
            for (std::size_t i = 0; i + 1 < n && !improved; ++i) {
                int s0 = best_seq[i], s1 = best_seq[i + 1];
                std::vector<int> base = best_seq;
                base.erase(base.begin() + static_cast<std::ptrdiff_t>(i),
                           base.begin() + static_cast<std::ptrdiff_t>(i + 2));
                for (std::size_t j = 0; j <= base.size(); ++j) {
                    if (j == i) continue;  // 跳过原位置
                    std::vector<int> cand = base;
                    cand.insert(cand.begin() + static_cast<std::ptrdiff_t>(j), {s0, s1});
                    if (try_cand(cand)) { improved = true; break; }
                }
            }
        }
        if (!improved) break;  // 三种邻域均未找到更优解，收敛退出
    }
    return {std::move(best_seq), std::move(best_trip)};
}

/**
 * 轮盘赌自适应选择（Roulette Wheel Selection）：
 * 按照当前算子权重占比随机抽取一个算子名称，权重越大的算子被抽中的概率越高。
 */
std::string roulette_select(
    const std::vector<std::string>& keys,
    const std::map<std::string, double>& weights,
    std::mt19937& rng
) {
    double total = 0.0;
    for (const auto& k : keys) total += weights.at(k);  // 计算所有候选算子的权重总和
    double r = rand_unit(rng) * total;                  // 在 [0, total) 上投掷随机指针 r
    double acc = 0.0;                                   // 累加前缀和，找到第一个覆盖指针 r 的区间
    for (const auto& k : keys) {
        acc += weights.at(k);
        if (acc >= r) return k;
    }
    return keys.front();  // 极端浮点误差兜底返回首个算子
}

}  // namespace

/**
 * 单车单趟 ALNS（自适应大邻域搜索）主驱动函数：
 * 结合 3 种破坏算子（Worst-Cost / Shaw / Random）与 2 种修复算子（Regret-2 / Greedy），
 * 辅以模拟退火（SA）概率接收劣解跳出局部最优，以及分段自适应权重奖励机制。
 */
AlnsSingleResult run_alns_single_trip(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& vehicle,
    int start_depot,
    int end_depot,
    const std::vector<int>& initial_seq,
    const std::vector<int>& all_active_stations,
    const StationParcelPool& delivery_pool,
    const StationParcelPool& pickup_pool,
    double start_time_sec,
    double start_battery,
    int trip_index,
    const std::string& slot_label,
    int wave_in_slot,
    int seed,
    bool overflow_aware
) {
    // 第 1 步：用物理仿真器校验并裁剪初始序列；若连初始序列都不可行（如电量不足以跑任何一站），直接返回空
    auto init_trip_opt = simulate_and_trim_trip(
        campus_map, config, vehicle, start_depot, end_depot, initial_seq, delivery_pool,
        pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, "alns"
    );
    if (!init_trip_opt.has_value()) return {std::nullopt, std::nullopt};

    // 初始化“当前解（cur）”与“历史全局最优解（best）”
    TripPlan init_trip = *init_trip_opt;
    std::vector<int> cur_seq = extract_visit_seq(init_trip);
    TripPlan cur_trip = init_trip;
    double cur_cost = eval_trip_cost(
        cur_trip, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
    );

    std::vector<int> best_seq = cur_seq;
    TripPlan best_trip = cur_trip;
    double best_cost = cur_cost;

    // 首轮做一次复合精磨作为基线参照，确保 ALNS 不会劣于局部搜索结果
    {
        // C++17 结构化绑定（Structured Binding）：自动将 std::pair 解包为 p_seq 与 p_trip
        auto [p_seq, p_trip] = quick_2opt_polish(
            campus_map, config, vehicle, start_depot, end_depot, cur_seq, cur_trip,
            delivery_pool, pickup_pool, start_time_sec, start_battery, trip_index,
            slot_label, wave_in_slot, overflow_aware
        );
        double p_cost = eval_trip_cost(
            p_trip, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
        );
        if (p_cost < best_cost - 1e-6) {
            best_seq = p_seq; best_trip = p_trip; best_cost = p_cost;
            cur_seq = p_seq; cur_trip = p_trip; cur_cost = p_cost;
        }
    }

    // 根据序列规模动态决定迭代次数：至少 4 站时限制在 [12, 80] 轮之间，不足 4 站时仅轻跑 6 轮
    int iterations = (cur_seq.size() >= 4) ? std::max(12, std::min(80, config.alns_iterations)) : 6;
    // 构造确定性梅森旋转随机数引擎：将种子与行程序号、起止中心混合哈希，既区分不同趟次又保证可复现
    std::mt19937 rng(static_cast<std::uint32_t>(seed + trip_index * 131 + start_depot * 17 + end_depot * 31));

    // 自适应算子池定义：3 个破坏算子 + 2 个修复算子
    const std::vector<std::string> d_keys = {"worst", "shaw", "random"};
    const std::vector<std::string> r_keys = {"regret2", "greedy_ins"};
    // 算子当前权重（regret2 初始略高 1.2，因其前瞻性在取送问题上表现更稳健）
    std::map<std::string, double> d_weights = {{"worst", 1.0}, {"shaw", 1.0}, {"random", 1.0}};
    std::map<std::string, double> r_weights = {{"regret2", 1.2}, {"greedy_ins", 1.0}};
    // 当前统计分段（segment）内各算子的累计得分与调用次数，用于分段末更新权重
    std::map<std::string, double> d_scores = {{"worst", 0.0}, {"shaw", 0.0}, {"random", 0.0}};
    std::map<std::string, double> r_scores = {{"regret2", 0.0}, {"greedy_ins", 0.0}};
    std::map<std::string, int> d_uses = {{"worst", 0}, {"shaw", 0}, {"random", 0}};
    std::map<std::string, int> r_uses = {{"regret2", 0}, {"greedy_ins", 0}};
    // 全程刷新全局最优解的“获胜次数”，最终透传给前端展示算子贡献度
    std::map<std::string, int> d_wins = {{"worst", 0}, {"shaw", 0}, {"random", 0}};
    std::map<std::string, int> r_wins = {{"regret2", 0}, {"greedy_ins", 0}};

    // 模拟退火（Simulated Annealing）与自适应权重超参数
    double temp = std::max(80.0, init_trip.total_distance_m * 0.045);  // 初始温度 T0：与初始路程成正比（保底 80）
    const double cooling = 0.955;   // 几何降温系数：每步 T <- T * 0.955，前期大胆探索、后期稳健收敛
    const double rho = 0.25;        // 反应因子 ρ：控制新分段表现对历史权重的平滑融合比例
    const int segment_len = 10;     // 权重更新周期：每 10 次迭代结算一次各算子平均得分

    // 记录每次迭代的收敛遥测点（第 0 步记录初始状态），用于前端绘制 ALNS 收敛曲线图
    std::vector<AlnsIterPoint> history;
    history.reserve(static_cast<std::size_t>(iterations) + 1);
    history.push_back(AlnsIterPoint{
        0, std::round(cur_trip.total_distance_m * 10.0) / 10.0,
        std::round(best_trip.total_distance_m * 10.0) / 10.0,
        best_trip.total_delivered + best_trip.total_picked,
        std::round(temp * 10.0) / 10.0, "init",
    });

    // 本波次所有有包裹待服务的站点集合（包含因载重/电量限制尚未塞进本趟的站点）
    std::set<int> all_set(all_active_stations.begin(), all_active_stations.end());

    // ALNS 主迭代循环
    for (int it = 1; it <= iterations; ++it) {
        int n = static_cast<int>(cur_seq.size());
        if (n <= 2) break;  // 站点不超过 2 个时破坏重建无组合优化空间，直接结束
        // 动态确定本次破坏规模 q：在 [2, min(n/2, 0.42*n)] 范围内随机抽取，兼顾局部微调与大跨度跳跃
        int hi_q = std::max(2, static_cast<int>(static_cast<double>(n) * 0.42));
        int q = std::max(2, std::min(std::max(2, n / 2), rand_int(rng, 2, hi_q)));

        // 按自适应权重轮盘赌抽取 1 个破坏算子 + 1 个修复算子，并累加本分段调用次数
        std::string d_op = roulette_select(d_keys, d_weights, rng);
        std::string r_op = roulette_select(r_keys, r_weights, rng);
        ++d_uses[d_op];
        ++r_uses[r_op];

        // 阶段 A：执行破坏算子，std::tie 将返回的 pair 分别解包赋值到 partial（残留序列）和 removed（待重插站点）
        std::vector<int> partial, removed;
        if (d_op == "worst") {
            std::tie(partial, removed) = destroy_worst_cost(campus_map, start_depot, end_depot, cur_seq, q, config, rng);
        } else if (d_op == "shaw") {
            std::tie(partial, removed) = destroy_shaw(campus_map, cur_seq, q, delivery_pool, pickup_pool, rng);
        } else {
            std::tie(partial, removed) = destroy_random(cur_seq, q, rng);
        }

        // 找出当前趟次尚未覆盖的活跃站点 unserved，提供“换站”机会以跳出固定站点子集
        std::set<int> cur_set(cur_seq.begin(), cur_seq.end());
        std::vector<int> unserved;
        for (int sid : all_set) {
            if (cur_set.count(sid) == 0) unserved.push_back(sid);
        }
        if (!unserved.empty()) {
            // 使用手写稳定归并排序优先将距出发中心更远的未服务站点注入重插，
            // 引导首趟优先消化远端集群、把近端紧致站点留给后续加跑趟次
            unserved = merge_sort(unserved, [&](int a, int b) {
                double da = campus_map.get_distance(start_depot, a);
                double db = campus_map.get_distance(start_depot, b);
                return (da != db) ? (da > db) : (a < b);  // 按距中心距离降序排列（距离相同按站点 ID 升序）
            });
            int extra_cnt = std::min(3, static_cast<int>(unserved.size()));  // 最多注入 3 个远端未服务站点参与重插竞争
            for (int k = 0; k < extra_cnt; ++k) removed.push_back(unserved[static_cast<std::size_t>(k)]);
        }

        // 阶段 B：执行修复算子，将 removed 站点重新插入 partial 序列并经物理仿真验证
        std::vector<int> cand_seq;
        std::optional<TripPlan> cand_trip_opt;
        if (r_op == "regret2") {
            std::tie(cand_seq, cand_trip_opt) = repair_regret_2(
                campus_map, config, vehicle, start_depot, end_depot, partial, removed,
                delivery_pool, pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot
            );
        } else {
            std::tie(cand_seq, cand_trip_opt) = repair_greedy_insertion(
                campus_map, config, vehicle, start_depot, end_depot, partial, removed,
                delivery_pool, pickup_pool, start_time_sec, start_battery, trip_index, slot_label, wave_in_slot, rng
            );
        }

        // 若修复后的候选解物理不可行，降温后跳过本轮迭代
        if (!cand_trip_opt.has_value()) { temp *= cooling; continue; }

        TripPlan cand_trip = *cand_trip_opt;
        double cand_cost = eval_trip_cost(
            cand_trip, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
        );
        double reward = 0.0;  // 本轮给予 (d_op, r_op) 的自适应奖励分（经典 Ropke σ1=33, σ2=13, σ3=5 三档分制）

        // 阶段 C：接收准则判定（优先全局更优 -> 其次优于当前解 -> 最后模拟退火概率接受劣解）
        if (cand_cost < best_cost - 1e-6) {
            // 发现历史新低：立即补做一次 2-Opt/Relocate/Or-Opt-2 局部精磨，压榨出该吸引域的极限质量
            std::tie(cand_seq, cand_trip) = quick_2opt_polish(
                campus_map, config, vehicle, start_depot, end_depot, cand_seq, cand_trip,
                delivery_pool, pickup_pool, start_time_sec, start_battery, trip_index,
                slot_label, wave_in_slot, overflow_aware
            );
            cand_cost = eval_trip_cost(
                cand_trip, campus_map, config, start_depot, delivery_pool, pickup_pool, overflow_aware
            );
            // 同步更新全局最优解与当前工作解
            best_seq = cand_seq; best_trip = cand_trip; best_cost = cand_cost;
            cur_seq = cand_seq; cur_trip = cand_trip; cur_cost = cand_cost;
            reward = 33.0;  // 最高奖励 σ1 = 33：刷新全局最优
            ++d_wins[d_op]; ++r_wins[r_op];  // 记录两算子获胜次数
        } else if (cand_cost < cur_cost - 1e-6) {
            // 未刷新全局最优但优于当前解：直接接受为新的当前解
            cur_seq = cand_seq; cur_trip = cand_trip; cur_cost = cand_cost;
            reward = 13.0;  // 次高奖励 σ2 = 13：改善当前解
        } else {
            // 候选解劣于当前解：仅在“不减少服务包裹件数”的前提下，按 Metropolis 准则 P = exp(-Δ/T) 概率接受
            bool same_served = (cand_trip.total_delivered + cand_trip.total_picked) >=
                               (cur_trip.total_delivered + cur_trip.total_picked);
            double delta = cand_cost - cur_cost;  // 代价恶化幅度（正数）
            // std::min(50.0, delta / temp) 防止指数参数过大导致浮点下溢
            if (same_served && temp > 1e-3 &&
                rand_unit(rng) < std::exp(-std::min(50.0, delta / temp))) {
                cur_seq = cand_seq; cur_trip = cand_trip; cur_cost = cand_cost;
                reward = 5.0;  // 探索奖励 σ3 = 5：通过退火接受新解，促进搜索空间多样性
            }
        }

        // 将本轮奖励累加到对应破坏/修复算子的当前分段得分中
        d_scores[d_op] += reward;
        r_scores[r_op] += reward;

        // 阶段 D：每隔 segment_len (10) 步执行自适应权重平滑更新
        // 公式：w_new = max(0.2, (1 - ρ) * w_old + ρ * (score / uses))，保底 0.2 防止某算子被彻底饿死
        if (it % segment_len == 0) {
            for (const auto& k : d_keys) {
                if (d_uses[k] > 0) {
                    d_weights[k] = std::max(0.2, (1.0 - rho) * d_weights[k] + rho * (d_scores[k] / static_cast<double>(d_uses[k])));
                    d_scores[k] = 0.0; d_uses[k] = 0;  // 清零本分段统计，开启下一分段
                }
            }
            for (const auto& k : r_keys) {
                if (r_uses[k] > 0) {
                    r_weights[k] = std::max(0.2, (1.0 - rho) * r_weights[k] + rho * (r_scores[k] / static_cast<double>(r_uses[k])));
                    r_scores[k] = 0.0; r_uses[k] = 0;
                }
            }
        }

        // 几何降温并记录本步收敛轨迹点（数值保留 1 位小数）
        temp *= cooling;
        history.push_back(AlnsIterPoint{
            it, std::round(cur_trip.total_distance_m * 10.0) / 10.0,
            std::round(best_trip.total_distance_m * 10.0) / 10.0,
            best_trip.total_delivered + best_trip.total_picked,
            std::round(temp * 10.0) / 10.0, d_op + "+" + r_op,
        });
    }

    // 汇总本次 ALNS 运行统计报告（初终里程、优化降幅、最终算子权重保留 3 位小数、获胜数与完整收敛曲线）
    AlnsRunStats stats;
    stats.iterations = static_cast<int>(history.size()) - 1;
    stats.initial_dist_m = std::round(init_trip.total_distance_m * 10.0) / 10.0;
    stats.final_dist_m = std::round(best_trip.total_distance_m * 10.0) / 10.0;
    stats.improved_m = std::round((init_trip.total_distance_m - best_trip.total_distance_m) * 10.0) / 10.0;
    for (const auto& k : d_keys) stats.destroy_weights[k] = std::round(d_weights[k] * 1000.0) / 1000.0;
    for (const auto& k : r_keys) stats.repair_weights[k] = std::round(r_weights[k] * 1000.0) / 1000.0;
    stats.destroy_wins = std::move(d_wins);
    stats.repair_wins = std::move(r_wins);
    stats.convergence = std::move(history);
    return {std::move(best_trip), std::move(stats)};
}

/**
 * 双车跨路径协同局部搜索（Inter-Route Optimize）：
 * 包含两大跨车算子 + 事后单路径精磨：
 * 1. Inter-Route Relocate（跨车单站转移）：将车 A 的某站点移交给车 B 并插入其最佳绕路位置；
 * 2. Inter-Route Swap（跨车双站互换）：交换车 A 的站点 a 与车 B 的站点 b；
 * 3. 事后 2-Opt 精磨：若跨车操作产生了改进，分别对两条更新后的子路径做一次单路径精磨消除潜在交叉边。
 */
InterRouteResult inter_route_optimize(
    const CampusMap& campus_map,
    const SimConfig& config,
    const VehicleState& v0,
    const VehicleState& v1,
    const TripPlan& t0,
    const TripPlan& t1,
    const std::map<int, StationParcelPool>& full_deliv_pools,
    const std::map<int, StationParcelPool>& full_pick_pools,
    const std::string& slot_label,
    int wave_in_slot,
    const std::string& algorithm
) {
    int s0 = t0.start_depot, e0 = t0.end_depot;
    int s1 = t1.start_depot, e1 = t1.end_depot;
    // 若两车的出发中心和返航中心完全不相交（既不共享派送池也不共享揽收池），站点归属不可互换，直接返回原方案
    if (s0 != s1 && e0 != e1) return {t0, t1, 0};

    TripPlan best_t0 = t0, best_t1 = t1;
    std::vector<int> best_seq0 = extract_visit_seq(t0);
    std::vector<int> best_seq1 = extract_visit_seq(t1);
    double best_cost = trip_cost_scalar(t0, config) + trip_cost_scalar(t1, config);  // 双车联合总代价
    int improvements = 0;

    // 联动双车评估 lambda：先仿真车 0，扣除车 0 已认领的包裹 ID 后再仿真车 1，严格杜绝两车重复服务同一包裹
    auto eval_pair = [&](const std::vector<int>& cand0,
                         const std::vector<int>& cand1) -> std::optional<std::tuple<TripPlan, TripPlan, double>> {
        auto nt0 = simulate_and_trim_trip(
            campus_map, config, v0, s0, e0, cand0, full_deliv_pools.at(s0), full_pick_pools.at(e0),
            v0.available_time_sec, v0.battery, t0.trip_index, slot_label, wave_in_slot, algorithm
        );
        if (!nt0.has_value()) return std::nullopt;
        // 收集车 0 本趟已经派送或揽收的全部包裹 ID
        std::set<int> claimed;
        for (const auto& st : nt0->stops) {
            claimed.insert(st.delivered_ids.begin(), st.delivered_ids.end());
            claimed.insert(st.picked_ids.begin(), st.picked_ids.end());
        }
        // 从完整包裹池中剔除已被车 0 认领的包裹，得到车 1 真正可用的残余派送池 d1_rem 与残余揽收池 p1_rem
        StationParcelPool d1_rem, p1_rem;
        for (const auto& kv : full_deliv_pools.at(s1)) {
            std::vector<Parcel> rem;
            for (const auto& p : kv.second) if (claimed.count(p.parcel_id) == 0) rem.push_back(p);
            if (!rem.empty()) d1_rem[kv.first] = std::move(rem);
        }
        for (const auto& kv : full_pick_pools.at(e1)) {
            std::vector<Parcel> rem;
            for (const auto& p : kv.second) if (claimed.count(p.parcel_id) == 0) rem.push_back(p);
            if (!rem.empty()) p1_rem[kv.first] = std::move(rem);
        }
        // 在扣除后的余池上仿真车 1
        auto nt1 = simulate_and_trim_trip(
            campus_map, config, v1, s1, e1, cand1, d1_rem, p1_rem, v1.available_time_sec,
            v1.battery, t1.trip_index, slot_label, wave_in_slot, algorithm
        );
        if (!nt1.has_value()) return std::nullopt;
        // 打包返回 (车0新行程, 车1新行程, 双车联合总代价)
        return std::make_tuple(std::move(*nt0), std::move(*nt1),
                               trip_cost_scalar(*nt0, config) + trip_cost_scalar(*nt1, config));
    };

    // 最多执行 5 轮跨车搜索（首次改进即接受并开启下一轮）
    for (int round = 0; round < 5; ++round) {
        bool found = false;
        // 阶段 1：Inter-Route Relocate（direction=0 表示车 0 -> 车 1；direction=1 表示车 1 -> 车 0）
        for (int direction = 0; direction < 2; ++direction) {
            const auto& src = (direction == 0) ? best_seq0 : best_seq1;  // 迁出车序列（只读引用）
            const auto& dst = (direction == 0) ? best_seq1 : best_seq0;  // 迁入车序列（只读引用）
            int dst_s = (direction == 0) ? s1 : s0;                      // 迁入车出发中心
            int dst_e = (direction == 0) ? e1 : e0;                      // 迁入车返航中心
            if (src.size() <= 1) continue;  // 避免把迁出车掏空成空路径
            for (std::size_t idx = 0; idx < src.size(); ++idx) {
                int sid = src[idx];
                // 若目标车已经包含该站点，跳过重复迁入
                if (std::find(dst.begin(), dst.end(), sid) != dst.end()) continue;
                // 可行性前置检查：目标车的起止中心必须对该站点存在可派送或可揽收包裹
                if (pool_count(full_deliv_pools.at(dst_s), sid) == 0 &&
                    pool_count(full_pick_pools.at(dst_e), sid) == 0) continue;
                // 从迁出车删掉该站点
                std::vector<int> new_src = src;
                new_src.erase(new_src.begin() + static_cast<std::ptrdiff_t>(idx));
                // 在迁入车中扫描全部插槽，寻找边际绕路增量最小的插入位置 best_ins
                std::size_t best_ins = 0;
                double best_delta = std::numeric_limits<double>::infinity();
                for (std::size_t pos = 0; pos <= dst.size(); ++pos) {
                    double d = insertion_delta(campus_map, dst_s, dst_e, dst, pos, sid, config);
                    if (d < best_delta) { best_delta = d; best_ins = pos; }
                }
                std::vector<int> new_dst = dst;
                new_dst.insert(new_dst.begin() + static_cast<std::ptrdiff_t>(best_ins), sid);
                // 按原始车辆顺序传入 eval_pair 精确校验双车联合代价（std::get<2> 取出 tuple 第 3 项总代价）
                auto res = (direction == 0) ? eval_pair(new_src, new_dst) : eval_pair(new_dst, new_src);
                if (res.has_value() && std::get<2>(*res) < best_cost - 1e-4) {
                    best_t0 = std::move(std::get<0>(*res));
                    best_t1 = std::move(std::get<1>(*res));
                    best_cost = std::get<2>(*res);
                    best_seq0 = extract_visit_seq(best_t0);
                    best_seq1 = extract_visit_seq(best_t1);
                    ++improvements; found = true; break;
                }
            }
            if (found) break;
        }
        if (found) continue;  // Relocate 已找到改进，直接开始下一轮

        // 阶段 2：Inter-Route Swap（跨车 1-1 站点互换：将车 0 的第 i 站与车 1 的第 j 站对调）
        for (std::size_t i = 0; i < best_seq0.size(); ++i) {
            int a = best_seq0[i];
            for (std::size_t j = 0; j < best_seq1.size(); ++j) {
                int b = best_seq1[j];
                // 跳过相同站点或互换后会造成车内站点重复的组合
                if (a == b || std::find(best_seq1.begin(), best_seq1.end(), a) != best_seq1.end() ||
                    std::find(best_seq0.begin(), best_seq0.end(), b) != best_seq0.end()) continue;
                // 校验互换后车 1 能否服务站点 a，且车 0 能否服务站点 b
                bool a_ok = pool_count(full_deliv_pools.at(s1), a) > 0 || pool_count(full_pick_pools.at(e1), a) > 0;
                bool b_ok = pool_count(full_deliv_pools.at(s0), b) > 0 || pool_count(full_pick_pools.at(e0), b) > 0;
                if (!a_ok || !b_ok) continue;
                // 执行原地互换并调用双车联动仿真评估
                std::vector<int> c0 = best_seq0, c1 = best_seq1;
                c0[i] = b; c1[j] = a;
                auto res = eval_pair(c0, c1);
                if (res.has_value() && std::get<2>(*res) < best_cost - 1e-4) {
                    best_t0 = std::move(std::get<0>(*res));
                    best_t1 = std::move(std::get<1>(*res));
                    best_cost = std::get<2>(*res);
                    best_seq0 = extract_visit_seq(best_t0);
                    best_seq1 = extract_visit_seq(best_t1);
                    ++improvements; found = true; break;
                }
            }
            if (found) break;
        }
        if (!found) break;  // Relocate 与 Swap 均无改进，提前结束循环
    }

    // 跨车交换/转移产生改进后，对两条子路径补做一次单路径局部精磨，进一步消除交叉边
    if (improvements > 0) {
        // 先精磨车 0 路径，再用 eval_pair 联动验证整体代价是否下降
        auto [p_seq0, p_t0] = quick_2opt_polish(
            campus_map, config, v0, s0, e0, best_seq0, best_t0,
            full_deliv_pools.at(s0), full_pick_pools.at(e0),
            v0.available_time_sec, v0.battery, best_t0.trip_index, slot_label, wave_in_slot
        );
        auto polished = eval_pair(p_seq0, best_seq1);
        if (polished.has_value() && std::get<2>(*polished) < best_cost - 1e-4) {
            best_t0 = std::move(std::get<0>(*polished));
            best_t1 = std::move(std::get<1>(*polished));
            best_cost = std::get<2>(*polished);
            best_seq0 = extract_visit_seq(best_t0);
            best_seq1 = extract_visit_seq(best_t1);
        }
        // 同时用 t0 扣除后的余池对 t1 做 2-Opt 精磨（保证两车包裹集合完全不重叠）
        std::set<int> claimed0;
        for (const auto& st : best_t0.stops) {
            claimed0.insert(st.delivered_ids.begin(), st.delivered_ids.end());
            claimed0.insert(st.picked_ids.begin(), st.picked_ids.end());
        }
        StationParcelPool d1_rem, p1_rem;
        for (const auto& kv : full_deliv_pools.at(s1)) {
            std::vector<Parcel> rem;
            for (const auto& p : kv.second) if (claimed0.count(p.parcel_id) == 0) rem.push_back(p);
            if (!rem.empty()) d1_rem[kv.first] = std::move(rem);
        }
        for (const auto& kv : full_pick_pools.at(e1)) {
            std::vector<Parcel> rem;
            for (const auto& p : kv.second) if (claimed0.count(p.parcel_id) == 0) rem.push_back(p);
            if (!rem.empty()) p1_rem[kv.first] = std::move(rem);
        }
        auto [p_seq1, p_t1] = quick_2opt_polish(
            campus_map, config, v1, s1, e1, best_seq1, best_t1,
            d1_rem, p1_rem, v1.available_time_sec, v1.battery, best_t1.trip_index, slot_label, wave_in_slot
        );
        // 若精磨后的车 1 使双车总代价更低，则采纳并同步算法标签
        if (trip_cost_scalar(best_t0, config) + trip_cost_scalar(p_t1, config) < best_cost - 1e-4) {
            best_t1 = std::move(p_t1);
            best_t1.algorithm = algorithm;
        }
    }
    return {std::move(best_t0), std::move(best_t1), improvements};
}

}  // namespace courier
