# 校园无人驾驶快递车路线规划系统 · 零基础使用说明书

> 面向没有接触过本项目、甚至刚学完 C++ 基础语法的队员。
> 读完这份文档，你应该能回答三个问题：**程序怎么跑起来**、**每个文件是干什么的**、**这个项目把数据结构知识用在了哪里**。

---

## 目录

- [0. 先说人话：这个项目在解决什么问题](#0-先说人话这个项目在解决什么问题)
- [1. 第一次上手：怎么把程序跑起来](#1-第一次上手怎么把程序跑起来)
- [2. 一张图看懂整体架构](#2-一张图看懂整体架构)
- [3. 数据是怎么流动的](#3-数据是怎么流动的)
- [4. 【重点】数据结构知识在哪里](#4-重点数据结构知识在哪里)
- [5. 算法层在做什么](#5-算法层在做什么)
- [6. 服务层与前端](#6-服务层与前端)
- [7. 每个代码文件的作用（逐文件速查）](#7-每个代码文件的作用逐文件速查)
- [8. 给零基础队员的代码阅读路线](#8-给零基础队员的代码阅读路线)
- [9. 常见问题](#9-常见问题)

---

## 0. 先说人话：这个项目在解决什么问题

把校园快递配送想象成一个"最强大脑"游戏：

- 学校里有 **2 个快递中心**（国培中心、启智园）和 **24 个站点**，两辆无人车（小食、小饭）要从中心出发，把包裹送到站点，再把要寄出的包裹带回中心。
- 约束很现实：车上**最多同时装 100 件**、必须**先卸后装**、每公里耗电 1%、回到充电桩时**电量至少剩 1%**；道路还可能**施工封路**或**高峰拥堵**；一天有 **09:00、11:00、15:00、17:00 四个发车班次**。
- 系统要回答：每辆车走哪条路、先去哪站后去哪站、什么时候出发、能不能安全回来，以及如果装不下怎么办（留下结转文件下一趟再送）。

这个"回答"的过程，就是把**图论、栈、队列、堆、排序**这些数据结构知识，变成能跑的代码。

**输入**：`data/tests/` 下的 15 个 `.txt` 文件（每行一个包裹请求），或网页上手动粘贴的文本。
**输出**：网页上的双车动画路线、时刻表、电量/载重曲线、三档算法对比表，以及 `data/output/` 下的结转文件和 Markdown 实验报告。

一句话概括：**这是一个"读包裹文本 → 建校园路网图 → 用数据结构和算法排路线 → 在网页上演示并出报告"的完整系统。**

---

## 1. 第一次上手：怎么把程序跑起来

### 1.1 推荐方式：`run` 工具包（Windows，零环境污染）

项目自带 `tools/` 工具包。在 VS Code 的**集成终端**里（进入项目根目录）：

```powershell
run              # 智能检测源码变更，必要时自动重新编译，然后启动网页界面
run start 8088   # 指定端口 8088 启动（默认 8080）
run test         # 编译并运行全部 6 大测试 + 15 组数据集审计
run check        # 体检：检查编译器 + 四层架构依赖 + 前端语法
run build        # 严格警告模式全量编译两个目标
run clean        # 清理 build/ 和 data/output/ 的临时产物
```

> 如果 `run` 命令找不到，说明 `tools/` 没进终端 PATH。也可以在 PowerShell 里直接按完整路径调用：
> `powershell -ExecutionPolicy Bypass -File .\tools\courier.ps1 start`

### 1.2 手动编译（任何平台都可以）

```powershell
# 编译主程序（Windows 静态链接；Linux/macOS 去掉 -static* 和 -lws2_32 -lshell32）
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -static -static-libgcc -static-libstdc++ -Iinclude ^
  src/core/campus_map.cpp src/core/io_manager.cpp src/algo/validator.cpp ^
  src/algo/routing_heuristics.cpp src/algo/alns.cpp src/algo/planner.cpp ^
  src/server/json_codec.cpp src/server/http_server.cpp src/main.cpp ^
  -o build/campus_courier.exe -lws2_32 -lshell32
```

编译完双击 `build/campus_courier.exe`，程序会**自动打开系统浏览器**进入调度台。

> **编译器要求**：必须是 GCC 9 以上（推荐 13/16）。GCC 8.x 的 `<filesystem>` 实现残缺，连标准库头文件自身都编译不过——这是编译器的问题，不是项目代码的问题。

### 1.3 CMake 方式（跨平台）

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### 1.4 跑起来之后怎么操作网页

界面分几块：

- **中间地图**：校园底图 + 24 个站点 + 道路网；点击道路可以切换封路/拥堵，系统会立即重新规划。
- **左侧/顶部**：选择测试集（15 组）、算法档位、发车时刻、配置参数，点"规划"出结果。
- **右侧图表**：6 格 KPI、双车电量与载重曲线、三档算法对比、A* vs Dijkstra 剪枝表、逐站时刻表。
- **导出按钮**：把当前结果导出为 Markdown 实验报告。

先随便选 `test_03_dual_balanced.txt`，算法选 `ALNS`，点规划，就能看到完整效果。

---

## 2. 一张图看懂整体架构

项目严格按 **四层单向依赖** 组织，下层不知道上层，改上层不会影响下层：

```
L4  展示与服务层   server/(json_codec, http_server) + web/ + main.cpp
        ↓ 调用
L3  路线规划算法层 algo/(planner, alns, routing_heuristics, validator)
        ↓ 调用
L2  领域建模与IO层 core/(campus_map, io_manager, models)
        ↓ 调用
L1  手写数据结构层 ds/(array_stack, circular_queue, min_heap, merge_sort, adjacency_list_graph)
```

**为什么要分层？** 因为数据结构层是"地基"，算法层是"引擎"，网页只是"外壳"。这样课程设计答辩时可以说清楚：**核心算法不依赖网页、不依赖网络，可以单独测试**。

目录树与一句话职责：

```
hebtu-campus-courier-closure/
├── CMakeLists.txt               构建脚本：把源码编成 1 个引擎库 + 2 个可执行文件
├── README.md                    项目总览（已读）
├── tools/                       run 工具包（courier.ps1 + run.bat）
├── include/courier/
│   ├── ds/                      ★ 五个手写数据结构（本说明书第 4 章重点）
│   │   ├── array_stack.hpp         顺序栈：LIFO、2 倍扩容、深拷贝/移动
│   │   ├── circular_queue.hpp      循环队列：环形数组、FIFO 分流
│   │   ├── min_heap.hpp            最小堆：完全二叉树、稳定破平
│   │   ├── merge_sort.hpp          稳定归并排序：分治、保序、缓冲区复用
│   │   └── adjacency_list_graph.hpp 邻接表图 + Dijkstra + A* + 栈回溯
│   ├── core/
│   │   ├── models.hpp              所有"数据长什么样"的定义（无算法）
│   │   ├── campus_map.hpp          校园路网：63 节点 75 边，封路/拥堵、最短路缓存
│   │   └── io_manager.hpp          读写 txt、解析中文表格、结转与报告导出
│   ├── algo/
│   │   ├── validator.hpp           物理约束校验 + 独立审计器
│   │   ├── routing_heuristics.hpp  贪心 / CW 节约 / 极角扫描 / 局部搜索
│   │   ├── alns.hpp                自适应大邻域搜索 + 双车跨路径协同
│   │   └── planner.hpp             双车多班次调度总编排
│   └── server/
│       ├── json_codec.hpp          手写 JSON 解析器 + 领域对象序列化
│       └── http_server.hpp         手写本地 HTTP 服务
├── src/                          与 include/ 镜像对应的 .cpp 实现 + main.cpp
├── web/                          纯静态前端（HTML/CSS + 4 个 JS 模块）
├── tests/test_core.cpp           6 大测试 + 15 组数据集独立审计
└── data/
    ├── assets/                   3 张校园底图
    ├── tests/test_01..15.txt      15 组测试数据
    └── output/                   运行期生成的结转文件与报告
```

> `include/` 和 `src/` 是**镜像关系**：看到一个头文件，就去 `src/` 下找同路径的 `.cpp` 看实现。
> 例外：`ds/` 下的数据结构是**模板类**，实现全部写在 `.hpp` 里，没有对应 `.cpp`（C++ 模板的机制决定）。

---

## 3. 数据是怎么流动的

理解这条链，就理解了整个程序：

```
① data/tests/test_03.txt  （每行：编号 中心 类型 时间 站点 完成状态）
        ↓  io_manager.cpp 解析、去 BOM、兼容中文/数字双格式、merge_sort 排序
② std::vector<Parcel> 包裹列表
        ↓  io_manager.cpp::enqueue_eligible_parcels 用 CircularQueue 按班次分流
③ 本班次待办队列 → planner.cpp 按包裹所属中心拆成两个包裹池
        ↓  CampusMap（邻接表图）提供站点间最短距离/路径
④ routing_heuristics / alns 生成站点访问序列
        ↓  validator.cpp 逐站模拟、裁剪超载/低电行程
⑤ std::vector<TripPlan> 行程方案（时刻表、轨迹、载重、电量）
        ↓  planner.cpp 汇总 SimulationResult（KPI、遥测曲线）
⑥ json_codec.cpp 序列化成 JSON 字符串
        ↓  http_server.cpp 通过 REST 接口发给浏览器
⑦ web/js/*.js 渲染地图动画、图表、时刻表
```

**记住这个顺序**：文本 → 包裹 → 队列分流 → 图查询 → 路线序列 → 行程方案 → JSON → 网页。后文所有文件都能挂到这条链上。

---

## 4. 【重点】数据结构知识在哪里

> 这一章是课程设计拿分的核心。普通软件可以直接用标准库的 `std::stack` / `std::queue` / `std::priority_queue` / `std::sort`，但本项目**全部手写**，目的是展示对底层原理的理解。

### 4.0 先补齐几个 C++ 概念（0 基础必看）

| 概念 | 大白话解释 |
|---|---|
| **模板 `template<typename T>`** | 一个"类型通用"的模具。`ArrayStack<int>` 是装 int 的栈，`ArrayStack<Parcel>` 是装包裹的栈，代码只写一遍。 |
| **RAII** | 对象创建时申请内存（`new`），对象销毁时自动释放（`delete`）。写在析构函数里，就不会忘。 |
| **Rule of Five** | C++ 类如果自己管理内存，就要显式写 5 个特殊成员函数：析构、拷贝构造、拷贝赋值、移动构造、移动赋值。不写编译器会生成"浅拷贝"，两个对象共享一块内存 → 重复释放崩溃。本项目五个数据结构全部手写这 5 个函数。 |
| **均摊 O(1)** | 2 倍扩容虽然偶尔要搬移全部元素（那一次是 O(n)），但连续 n 次操作总搬移次数 < 2n，平均下来每次还是 O(1)。 |
| **稳定排序** | 相等的元素排完序后相对顺序不变。比如包裹 A 和 B 时间相同，排序后 A 仍在 B 前面。 |
| **严格弱序** | 比较函数要满足"自己不小于自己、a<b 则 b 不小于 a、传递性"。写比较器时必须遵守，不然排序算法行为未定义。 |

---

### 4.1 顺序栈 `ArrayStack<T>`

**文件**：`include/courier/ds/array_stack.hpp`

**课堂概念**：后进先出（LIFO），只能从一端进出。像一摞盘子。

**本项目怎么实现的**：

- 底层是堆上连续数组 `T* data_` + `size_` + `capacity_`。
- `push` 前检查容量，满了就 **2 倍扩容**：申请新数组 → 把老元素 `std::move` 过去 → 删老数组（第 122-138 行 `ensure_capacity`）。
- 五个特殊成员函数全手写：拷贝构造深拷贝、拷贝赋值"先申请新数组再释放旧的"（强异常安全）、移动构造直接"偷"指针并把源对象置空（第 33-77 行）。

**在项目的哪里用**（这是考点，要能指出来）：

1. **最短路路径回溯**：`include/courier/ds/adjacency_list_graph.hpp` 第 309 行 `reconstruct_path`。Dijkstra/A* 只记录"每个点的前驱是谁"，得到的是一条从终点倒着指回起点的链。要从终点走回起点，就把节点依次 `push` 进栈，再依次 `pop` 出来——**后进先出恰好把逆序翻成正序**，得到"起点 → 终点"的完整道路序列。
2. **局部搜索状态回滚**：`src/algo/routing_heuristics.cpp` 第 382 行 `local_search_refine`。尝试 2-Opt / Relocate 前把当前路线备份入栈，如果试探后没有变好，就 `pop` 出来恢复原样。栈的"最近一次备份最先恢复"天然适合这种撤销操作。

**复杂度**：`push`/`pop` 均摊 O(1)，`peek` O(1)，空间 O(n)。

---

### 4.2 循环队列 `CircularQueue<T>`

**文件**：`include/courier/ds/circular_queue.hpp`

**课堂概念**：先进先出（FIFO），用数组 + 两个指针模拟环形。队列满了不能简单 `realloc`，因为数据可能已经"绕回来"了。

**本项目怎么实现的**：

- 用 `head_ + size_` 方案（不是 `front/rear` 浪费一个格子的方案），空间利用率 100%（第 22-29 行）。
- 入队位置 `tail = (head_ + size_) % capacity_`，出队后 `head_ = (head_ + 1) % capacity_`——**取模实现回绕**（第 100、121 行）。
- 扩容 `resize()` 必须按 `(head_ + i) % capacity_` 的逻辑顺序搬运，把环形数据"拉直"到新数组，不能直接整块内存拷贝（第 149-160 行）。拷贝构造/赋值也顺手拉直，`head_` 归零。

**在项目的哪里用**：

1. **班次 FIFO 分流**：`src/core/io_manager.cpp` 第 360 行 `enqueue_eligible_parcels`。按发车时刻把"已到点且未完成"的包裹按时间先后入队，晚到的包裹留在 `future_parcels` 等下一班次。这正是任务书"循环队列班次筛选"的要求。
2. **调度主循环**：`src/algo/planner.cpp` 第 756 行，每个班次（09:00/11:00/15:00/17:00）调用上面的函数拿到本班次队列，再按波次派发。

**复杂度**：`enqueue`/`dequeue` O(1)（扩容时 O(n)），空间 O(n)。

---

### 4.3 二叉最小堆 `MinHeap<T, Compare>`

**文件**：`include/courier/ds/min_heap.hpp`

**课堂概念**：完全二叉树用数组隐式存储，父节点 `(i-1)/2`，左孩子 `2i+1`，右孩子 `2i+2`。每次插入向上浮，每次删除根向下沉。堆顶永远最小。

**本项目怎么实现的**：

- `std::vector<HeapEntry> heap_`，`HeapEntry` 除了元素值还带一个**单调递增序号 `seq`**。
- `is_less()` 先比业务值，值相等时比 `seq`——**稳定破平**：同优先级的元素先入堆先出堆，保证不同平台运行结果完全一致、可复现（第 67-82 行）。
- 上浮 `sift_up` 和下沉 `sift_down` 都是手写交换，最多走树高 log₂n 步（第 84-117 行）。
- 比较器可自定义（传 lambda），所以同一个堆既能按距离排，也能按节约值排。

**在项目的哪里用**（这个项目里堆的出镜率最高）：

| 位置 | 用途 |
|---|---|
| `adjacency_list_graph.hpp:174` | Dijkstra 的优先队列（按距离 `d` 最小弹出） |
| `adjacency_list_graph.hpp:262` | A* 的开放列表（按估价 `f = g + h` 最小弹出） |
| `src/algo/routing_heuristics.cpp:141` | 最近邻贪心：按到当前点的距离选下一个站 |
| `src/algo/routing_heuristics.cpp:244` | Clarke-Wright 节约值：按节约值最大合并（比较器反过来写） |
| `src/algo/alns.cpp:85` | Worst-Cost 破坏：按"移除该站能省多少绕路"排序 |
| `src/algo/alns.cpp:237` | Regret-2 修复：预筛边际代价最小的前 6 个插入位置 |

**复杂度**：`push`/`pop` O(log n)，`peek` O(1)。

---

### 4.4 稳定归并排序 `merge_sort`

**文件**：`include/courier/ds/merge_sort.hpp`

**课堂概念**：分治——把数组对半拆到长度为 1，再两两归并。归并时从左右两段各取队首比较，谁小谁进结果。

**本项目怎么实现的**：

- 递归体 `merge_sort_rec` 对左闭右开区间 `[left, right)` 排序，中点用 `left + (right-left)/2` 防溢出（第 24-36 行）。
- **稳定性的关键一行**：`if (!comp(arr[j], arr[i]))` 而不是 `if (comp(arr[i], arr[j]))`。当两元素相等时，前者优先取**左半段**的元素，从而严格保持原始相对顺序（第 42-49 行）。这是面试常考细节。
- 辅助缓冲区 `buf` 只在外层申请一次，全递归过程复用，避免每层递归反复 `new`（第 71-72 行）。

**在项目的哪里用**：

| 位置 | 用途 |
|---|---|
| `src/core/io_manager.cpp:342` | 包裹按 (时间, 编号) 稳定排序归档 |
| `src/core/io_manager.cpp:454` | 15 个测试集文件按文件名稳定升序 |
| `src/algo/routing_heuristics.cpp:295` | 极角扫描按方位角排序 |
| `src/algo/routing_heuristics.cpp:334/341` | 扇区批次去重键排序 |
| `src/algo/alns.cpp:161` | Shaw 相关性排序（相关度相同按站点 ID 保序） |
| `src/algo/alns.cpp:651` | 远端未服务站点优先注入排序 |

**复杂度**：最坏/平均 O(n log n)，空间 O(n)。

---

### 4.5 指针单链表邻接表图 `AdjacencyListGraph`

**文件**：`include/courier/ds/adjacency_list_graph.hpp`

**课堂概念**：图有两种存储——邻接矩阵（O(V²) 空间）和邻接表（O(V+E) 空间）。本项目用**原始指针单链表**实现邻接表，每个顶点挂一条链表，链表中每个节点是一条出边。

**本项目怎么实现的**：

- 边节点 `AdjEdge { to, weight, road_name, next }`，用**头插法**加边，O(1)（第 117-128 行）。
- 无向边 = 在 u 的链表插 u→v + 在 v 的链表插 v→u，用 `make_edge_key(u,v)` 规范化为 `{min,max}` 作为边的唯一键（第 28-31 行）。这样 `(104,105)` 和 `(105,104)` 在封路集合里是同一条边。
- 完整 Rule of Five；深拷贝用**二级指针尾插法** `AdjEdge** tail_ptr` 保持链表节点顺序（第 348-360 行）。
- Dijkstra 用 `std::set` 做已确定集合 + 手写 MinHeap 做开放列表；遇到已访问节点**懒删除**跳过（第 177-205 行）。
- A* 用 `f = g + h`，`h` 是欧氏直线距离。因为路网是正交米制坐标且边权是真实距离，h 满足可采纳性和一致性，所以 A* 结果和 Dijkstra **100% 一致**，但平均少扩展 42.1% 的节点（第 218-306 行）。
- 找到终点后用 4.1 的 `ArrayStack` 回溯路径（第 308-345 行）。

**在项目的哪里用**：`src/core/campus_map.cpp` 建图（63 节点：24 站点 + 39 路口，75 条边），24×24 全源最短路预计算（第 357 行），封路后的连通性检查（第 275 行），以及 Dijkstra vs A* 基准测试（第 428/430 行）。

**复杂度**：空间 O(V+E)，Dijkstra/A* 时间 O((V+E) log V)。

---

### 4.6 不变量思想：`validator.cpp` 的 O(1) 载重校验

这不是一个"数据结构"，但它是课程设计里**算法思维的亮点**，值得单独说。

朴素做法是每加一个包裹就把整条路线的载重重算一遍，O(n²)。本项目维护两个**不变量**：

- `prefix_peak_load`：已确认前缀路段的全程峰值载重；
- `cur_picked_total`：截至当前已揽收的包裹总数。

于是每站只需两个 `std::min` 就能算出本站最多能装多少（第 82-84 行）：

```cpp
int max_d = std::min(avail_d_cnt, config.max_capacity - prefix_peak_load);
int max_p = std::min(avail_p_cnt, config.max_capacity - cur_picked_total);
```

每站校验 O(1)，整条路线 O(n)。`audit_trip_plan` 再独立黑盒复核 8 条红线（时间单调、封路零穿越、包裹零重复、载重 ≤100、返航电量 ≥1% 等），15 组数据 51 趟行程 0 违规。

---

### 4.7 标准库容器的配合

手写数据结构之外，项目也合理使用标准容器，别混淆：

| 容器 | 项目中的角色 |
|---|---|
| `std::vector` | 包裹列表、行程列表、站点序列、遥测点列表——需要随机访问的动态数组 |
| `std::map` | 节点表、距离矩阵、包裹 ID 查找表——需要按 key 有序查找（红黑树） |
| `std::set` | 封路边集合、已访问站点集合——需要快速去重和成员判断 |
| `std::optional` | 表示"可能没有可行行程"（替代空指针/魔数），C++17 特性 |

---

## 5. 算法层在做什么

不用完全看懂，知道每条链在干啥就行：

### 5.1 双层路网为什么能"防穿楼"

24 个业务站点**不直接相连**，每个站点只通过一条度数为 1 的短接驳支路接到 39 个道路交叉口（编号 100~138）组成的网格上。所以最短路径不可能"穿过"建筑物直接从一个站点跳到另一个站点——这是从**图拓扑**层面根治，不是靠规则判断。

### 5.2 割边守卫

`CampusMap::apply_road_events` 封路前会检查：封了这条路，24 个站点还全部连通吗？如果某站点会变成孤岛，就**拒绝**这次封锁，并把路段记入 `rejected_blocks_`。这就是图论里的**割边（桥）检测**实际应用。

### 5.3 三档算法阶梯

| 档位 | 算法 | 核心数据结构 |
|---|---|---|
| 第 1 档 `greedy` | 最近邻贪心 | MinHeap |
| 第 2 档 `optimized` | 极角扫描 + Clarke-Wright 节约 + 2-Opt/Relocate/Or-Opt-2 局部精磨 | merge_sort、MinHeap、ArrayStack（回滚） |
| 第 3 档 `alns` | 自适应大邻域搜索（3 破坏 + 2 修复 + 模拟退火 + 权重自适应）+ 双车跨路径 Relocate/Swap | MinHeap、merge_sort |

15 组数据累计：贪心 348,430.6 m → ALNS 298,261.9 m，**节距 14.40%**，独立审计 **0 违规**。

### 5.4 四个班次与结转闭环

一天四班（09:00/11:00/15:00/17:00）。每班用 CircularQueue 筛出到期包裹；超过 100 件或电量不够的，剩下的写进 `data/output/uncompleted_*.txt` 结转文件，下一趟/次日继续送。`test_04_overload_120.txt`（120 件）就是专门测这个的。

---

## 6. 服务层与前端

### 6.1 `server/json_codec`：手写 JSON 解析器

不用 nlohmann/json 这类第三方库，自己写**递归下降解析器**：词法扫描 + 按 JSON 语法递归解析，构造 `JsonValue` 树（对象用 `std::map`，数组用 `std::vector`）。支持 `\uXXXX` 中文转义解码。同时负责把 C++ 领域对象序列化成前端要的 JSON 格式。

### 6.2 `server/http_server`：手写 HTTP 服务

Windows 用 WinSock2、Linux/macOS 用 POSIX Socket，差异全封装在这个文件里。只监听 `127.0.0.1`，端口被占用就自动往后试 20 个。主要接口：

| 接口 | 作用 |
|---|---|
| `GET /api/init` | 路网拓扑、15 组测试集清单、默认配置、A* 基准 |
| `GET /api/test_content?file=...` | 读取指定测试集原文 |
| `POST /api/road_events` | 封路/拥堵切换，触发割边守卫与最短路重算 |
| `POST /api/plan` | 执行规划或三档对比 |
| `POST /api/benchmark_all` | 15 组一键批处理 + 独立审计 |
| `POST /api/export_md` / `GET /api/download_report` | 导出/下载 Markdown 报告 |

### 6.3 前端 4 个 JS 模块（原生 ES Modules，无框架）

| 文件 | 职责 |
|---|---|
| `web/js/api.js` | 共享状态 `state`、格式化工具、Toast 提示、REST 请求封装 |
| `web/js/charts.js` | KPI 卡片、SVG 载重/电量曲线、算法对比表、A* 基准表、时刻表 |
| `web/js/map_renderer.js` | Canvas 五层渲染（底图→路网→路线→站点→双车）、弧长插值动画、点击封路交互 |
| `web/js/main.js` | 总控入口：绑定 UI 事件，串起 api/charts/map_renderer |

依赖方向是 `main.js → api.js / charts.js / map_renderer.js`，单向无环。

---

## 7. 每个代码文件的作用（逐文件速查）

### 7.1 头文件（`include/courier/`）

| 文件 | 作用 | 关键内容 |
|---|---|---|
| `ds/array_stack.hpp` | 顺序栈 | 2 倍扩容、Rule of Five、路径回溯与状态回滚 |
| `ds/circular_queue.hpp` | 循环队列 | 环形数组、取模回绕、扩容拉直、班次 FIFO |
| `ds/min_heap.hpp` | 最小堆 | 完全二叉树、上下浮、`seq_` 稳定破平 |
| `ds/merge_sort.hpp` | 稳定归并排序 | 分治、`!comp(R,L)` 保稳、缓冲区复用 |
| `ds/adjacency_list_graph.hpp` | 邻接表图 | 指针链表、无向边规范化、Dijkstra、A*、栈回溯 |
| `core/models.hpp` | 领域模型 | `Parcel`/`TripPlan`/`SimConfig`/`SimulationResult` 等纯数据定义 |
| `core/campus_map.hpp` | 校园路网 | 建图、封路/拥堵、24×24 最短路矩阵、寻路基准 |
| `core/io_manager.hpp` | 文件 IO | 解析、班次分流、结转、报告导出的接口声明 |
| `algo/validator.hpp` | 约束校验 | O(1) VRPSPD 校验、8 条红线独立审计 |
| `algo/routing_heuristics.hpp` | 构造启发式 | 贪心、先卸后装、CW 节约、极角扫描、局部搜索 |
| `algo/alns.hpp` | ALNS | 3 破坏 + 2 修复 + SA、双车跨路径协同 |
| `algo/planner.hpp` | 调度总控 | 单车单趟规划、全天四班次仿真、三档对比 |
| `server/json_codec.hpp` | JSON | `JsonValue` 树、递归下降解析、领域序列化 |
| `server/http_server.hpp` | HTTP 服务 | `run_gui_server` 启动入口 |

### 7.2 源文件（`src/`）

| 文件 | 作用 |
|---|---|
| `main.cpp` | 程序入口：设 UTF-8 控制台、解析 `--port`/`--no-open` 参数、定位项目根目录、启动 HTTP 服务 |
| `core/campus_map.cpp` | 63 节点坐标表、75 条边建图、封路连通性检查、全源最短路预计算、Dijkstra/A* 基准 |
| `core/io_manager.cpp` | 文本解析（中文/数字双格式）、BOM 处理、CircularQueue 班次分流、merge_sort 排序、结转文件与 MD 报告写出 |
| `algo/validator.cpp` | VRPSPD 双不变量校验、逐站模拟裁剪、行程审计 |
| `algo/routing_heuristics.cpp` | 贪心/CW/极角扫描/局部搜索的具体实现（用 MinHeap、merge_sort、ArrayStack） |
| `algo/alns.cpp` | 破坏/修复算子、模拟退火、权重更新、跨车协同的具体实现 |
| `algo/planner.cpp` | 包裹池拆分、波次派发、充电衔接、三档仿真编排与汇总 |
| `server/json_codec.cpp` | 递归下降 JSON 解析器与各领域对象的序列化实现 |
| `server/http_server.cpp` | Socket 通信、HTTP 请求解析与响应、静态文件托管、6 个 REST 接口路由 |

### 7.3 其他

| 文件 | 作用 |
|---|---|
| `tests/test_core.cpp` | 6 大测试：①手写数据结构+JSON ②路网/A*/封路 ③15 组三档审计 ④关键业务红线 ⑤4 种多目标 ⑥封路绕行+中文表 1 |
| `tools/courier.ps1` / `run.bat` | `run start/build/test/check/clean` 工具包（自动重编译、架构体检） |
| `CMakeLists.txt` | 编译脚本：`campus_courier_engine` 静态库 + 主程序 + 测试程序 |
| `web/index.html` + `style.css` | 页面骨架与玻璃拟态样式 |
| `web/js/*.js` | 前端四个 ES 模块（见 6.3） |
| `data/tests/*.txt` | 15 组测试集，覆盖常规/超载/动态容量/跨中心/低电/封路/晚高峰等场景 |
| `data/output/` | 运行期生成的结转文件与报告（`.gitkeep` 占位） |

---

## 8. 给零基础队员的代码阅读路线

不要一上来就从 `main.cpp` 往下啃。按这个顺序，每步都能看懂 80% 以上：

1. **先跑起来**：按第 1 章启动网页，点几下，建立感性认识。
2. **读 `README.md` 的架构图**：知道有四层。
3. **读 `core/models.hpp`**：这是"世界长什么样"的字典。`Parcel`、`TripPlan`、`SimulationResult` 三个结构体重点看。
4. **读 `ds/` 五个头文件**（第 4 章）：每个文件从头到尾读一遍，注释非常详细。这是课程设计最核心的部分。
5. **读 `tests/test_core.cpp` 的第 1 个测试函数**：它把五个数据结构各用了一遍，是最好的"使用示例"。
6. **读 `core/campus_map.cpp` 的建图与寻路**：看数据结构怎么被组装成校园路网。
7. **读 `algo/validator.cpp` 前 160 行**：理解 O(1) 载重校验的不变量。
8. **读 `algo/routing_heuristics.cpp`**：看贪心和局部搜索怎么调用数据结构。
9. **最后读 `planner.cpp`、`alns.cpp` 和服务层/前端**：这些是编排和展示，建立在前面理解之上。

> 一个小技巧：看到 `MinHeap`、`ArrayStack`、`merge_sort` 出现时，回想第 4 章的"课堂概念 + 项目实现 + 使用位置"三件套，代码就顺了。

---

## 9. 常见问题

**Q：编译时报 `no match for 'operator!='` 之类 `<filesystem>` 的错误？**
A：GCC 8.x 的 bug，换 GCC 9+（推荐 13/16）。`g++ --version` 确认。

**Q：`run` 命令找不到？**
A：VS Code 终端没把 `tools/` 加进 PATH。用完整路径 `powershell -ExecutionPolicy Bypass -File .\tools\courier.ps1 start`，或按 README 配置外层 `.vscode/settings.json`。

**Q：网页打不开 / 端口被占用？**
A：主程序会从 8080 往后自动试 20 个端口，看控制台打印的实际地址。也可以 `--port 8088` 指定。

**Q：中文乱码？**
A：程序启动时已调用 `SetConsoleOutputCP(CP_UTF8)`。如果 PowerShell 仍乱码，执行 `chcp 65001` 或换用 Windows Terminal。

**Q：为什么有些数据结构没有 `.cpp` 文件？**
A：它们是模板类，C++ 要求模板定义放在头文件里才能正确实例化，所以实现全写在 `.hpp` 中。

**Q：`data/output/` 下的文件能删吗？**
A：能。那是测试/运行生成的结转文件和报告，`run clean` 会清理它们（保留 `.gitkeep`）。

---

## 结语

这个项目的课程设计价值集中在两句话：

1. **五个底层数据结构全部手写、配逐行注释、在真实业务场景中各司其职**（第 4 章）；
2. **用图论和最短路算法解决了"无人车怎么走才安全、省电、不超载"的真实问题**（第 5 章）。

把第 4 章吃透，答辩时无论老师问"栈用在哪""堆为什么稳定""归并排序怎么保证稳定""邻接表为什么省空间"，都能直接指出代码位置回答。祝各位队员顺利上手。
