# 校园无人驾驶快递车路线规划系统 · 快速上手与核心讲解

> 面向刚学完 C++ 基础语法的队员。**重点在第 4、5 章：手写数据结构与算法**——这是课程设计的得分核心。前端与服务层只需知道"有这么个东西"，一笔带过即可。

---

## 30 秒速览（先看这段，够用了）

| 想知道 | 一句话答案 |
|---|---|
| **项目在干嘛** | 2 个快递中心 + 22 个客户站点（共 24 站点），2 辆无人车（小食、小饭），读包裹文本文件 → 建校园路网图 → 用数据结构和算法排路线 → 网页演示并出报告。 |
| **怎么跑起来** | VS Code 里按 `Ctrl+Shift+B` 一键编译；或在任意终端进项目根目录执行 `.\tools\run.bat`。启动后浏览器打开 `http://127.0.0.1:8080/`。 |
| **重点是什么** | **五个手写数据结构**（顺序栈、循环队列、最小堆、稳定归并排序、邻接表图）+ **三档路线优化算法**（贪心 / CW+2Opt / ALNS）+ **A\* 寻路与图论防穿楼**。 |
| **数据结构用在哪** | 见[第 4 章](#4-核心一五个手写数据结构)：栈做路径回溯与状态回滚、队列做班次分流、堆做所有"取最小/最大"、归并排序做保序归档、邻接表图做路网与最短路。 |
| **前端/服务层** | 手写 JSON + 手写 HTTP 服务 + 4 个原生 JS 模块，仅作展示，**不参与核心算法**，知道接口即可。 |
| **答辩怎么拿分** | 吃透第 4 章每个数据结构的"课堂概念 → 手写实现 → 项目落点"，能直接指出代码位置回答老师的提问。 |

---

## 目录

- [1. 怎么把程序跑起来](#1-怎么把程序跑起来)
- [2. 一张图看懂整体架构](#2-一张图看懂整体架构)
- [3. 数据是怎么流动的](#3-数据是怎么流动的)
- [4. 【核心一】五个手写数据结构](#4-核心一五个手写数据结构)
- [5. 【核心二】算法层在做什么](#5-核心二算法层在做什么)
- [6. 服务层与前端（一笔带过）](#6-服务层与前端一笔带过)
- [7. 逐文件速查](#7-逐文件速查)
- [8. 代码阅读路线](#8-代码阅读路线)
- [9. 常见问题](#9-常见问题)

---

## 1. 怎么把程序跑起来

### 1.1 最省事：`Ctrl+Shift+B`（VS Code）

按 `Ctrl+Shift+B` 会执行 `.vscode/tasks.json` 里配置的默认生成任务，直接调用 `${workspaceFolder}/tools/run.bat build`——**走绝对路径，不依赖 PATH，永远能用**。

### 1.2 任意终端：`.\tools\run.bat`

在项目根目录打开 PowerShell / CMD：

```powershell
.\tools\run.bat            # 智能检测源码变更，必要时自动重编译，然后启动网页
.\tools\run.bat start 8088 # 指定端口 8088（默认 8080）
.\tools\run.bat test       # 编译并运行全部 6 大测试 + 15 组数据集审计
.\tools\run.bat check      # 体检：编译器 + 四层架构依赖 + 前端语法
.\tools\run.bat build      # 严格警告模式全量编译两个目标
.\tools\run.bat clean      # 清理 build/ 与 data/output/ 的临时产物
```

> **关于 `run` 命令为什么有时敲不出来**：项目里并没有叫 `run` 的可执行文件，`run` 只是靠 `.vscode/settings.json` 把 `tools/` 加进 PATH，让 PowerShell 自动补全成 `tools\run.bat`。这个注入**只对 VS Code 新建的集成终端生效**：独立的 PowerShell、Windows Terminal、或在设置写入前就已打开的旧终端，PATH 里都没有 `tools/`，敲 `run` 就会报"无法识别"。而 `Ctrl+Shift+B` 走 `.vscode/tasks.json` 的绝对路径，所以不受影响。想在当前终端立刻能用，执行 `$env:PATH = "$PWD\tools;$env:PATH"`；或者直接老老实实用 `.\tools\run.bat`。

### 1.3 手动编译 / CMake（跨平台）

```powershell
# Windows（GCC 9+，静态链接）
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -static -static-libgcc -static-libstdc++ -Iinclude ^
  src/core/campus_map.cpp src/core/io_manager.cpp src/algo/validator.cpp ^
  src/algo/routing_heuristics.cpp src/algo/alns.cpp src/algo/planner.cpp ^
  src/server/json_codec.cpp src/server/http_server.cpp src/main.cpp ^
  -o build/campus_courier.exe -lws2_32 -lshell32
```

```bash
# Linux / macOS / CMake
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

编译后运行 `build/campus_courier.exe`，会自动打开浏览器。手动访问 `http://127.0.0.1:8080/`。

> **编译器要求**：GCC 9 以上（推荐 13/16）。GCC 8.x 的 `<filesystem>` 实现残缺，连标准库头文件自身都编不过——是编译器的问题，不是项目代码的问题。

### 1.4 跑起来后点什么

选 `test_03_dual_balanced.txt`，算法选 `alns`，点"开始路径规划"，就能看到双车沿校园真实道路行驶的动画、逐站时刻表、载重/电量曲线和三档算法对比。这些交互由前端完成，下面不展开。

---

## 2. 一张图看懂整体架构

项目严格按**四层单向依赖**组织，下层不知道上层，改上层不会影响下层：

```
L4  展示与服务层   server/(json_codec, http_server) + web/ + main.cpp   ← 一笔带过
        ↓ 调用
L3  路线规划算法层 algo/(planner, alns, routing_heuristics, validator)  ← 重点
        ↓ 调用
L2  领域建模与IO层 core/(campus_map, io_manager, models)
        ↓ 调用
L1  手写数据结构层 ds/(array_stack, circular_queue, min_heap,
                       merge_sort, adjacency_list_graph)                ← 重点
```

**为什么要分层？** 数据结构层是"地基"，算法层是"引擎"，网页只是"外壳"。这样答辩时可以说清楚：**核心算法不依赖网页、不依赖网络，可以单独编译测试**（`test_campus_courier.exe` 就是纯算法测试，不启服务）。

```
hebtu-campus-courier/
├── include/courier/
│   ├── ds/       ★ 五个手写数据结构（第 4 章重点，模板类，实现全在 .hpp）
│   ├── core/     领域模型 + 校园路网 + 文件 IO
│   ├── algo/     约束校验 + 启发式 + ALNS + 调度总控
│   └── server/   手写 JSON + 手写 HTTP
├── src/          与 include/ 镜像对应的 .cpp 实现 + main.cpp
├── web/          纯静态前端（HTML/CSS + 4 个 JS 模块）
├── tests/test_core.cpp   6 大测试 + 15 组数据集独立审计
├── tools/        run 工具包（courier.ps1 + run.bat）
└── data/         assets/ 底图、tests/test_01..15.txt、output/ 结转与报告
```

> `include/` 与 `src/` 是**镜像关系**：看到头文件就去 `src/` 同路径找 `.cpp`。例外：`ds/` 下五个是**模板类**，实现全部写在 `.hpp` 里，没有 `.cpp`（C++ 模板机制决定）。

---

## 3. 数据是怎么流动的

理解这条链，就能把后面每个文件挂上去：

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
        ↓  json_codec.cpp 序列化成 JSON → http_server.cpp 发给浏览器
⑥ web/js/*.js 渲染动画、图表、时刻表
```

**记住这个顺序**：文本 → 包裹 → 队列分流 → 图查询 → 路线序列 → 行程方案 → JSON → 网页。

---

## 4. 【核心一】五个手写数据结构

> **这是课程设计拿分的核心。** 标准库有 `std::stack` / `std::queue` / `std::priority_queue` / `std::sort`，但本项目**全部手写**，目的是展示对底层原理的理解。下面每个都按「课堂概念 → 手写实现 → 项目落点 → 复杂度」四段讲，答辩就按这个结构回答。

### 4.0 先补齐几个 C++ 概念（0 基础必看）

| 概念 | 大白话解释 |
|---|---|
| **模板 `template<typename T>`** | "类型通用"的模具。`ArrayStack<int>` 装 int，`ArrayStack<Parcel>` 装包裹，代码只写一遍。 |
| **RAII** | 对象创建时申请内存（`new`），销毁时自动释放（`delete`）。写在析构函数里就不会忘。 |
| **Rule of Five** | 自己管理内存的类要显式写 5 个特殊成员函数：析构、拷贝构造、拷贝赋值、移动构造、移动赋值。不写会生成"浅拷贝"，两个对象共享一块内存 → 重复释放崩溃。本项目五个数据结构全部手写这 5 个函数。 |
| **均摊 O(1)** | 2 倍扩容偶尔搬移全部元素（那一次 O(n)），但连续 n 次操作总搬移 < 2n，平均每次还是 O(1)。 |
| **稳定排序** | 相等元素排完序后相对顺序不变。包裹 A、B 时间相同，排序后 A 仍在 B 前。 |
| **严格弱序** | 比较函数要满足"自己不小于自己、a<b 则 b 不小于 a、传递性"，否则排序行为未定义。 |

---

### 4.1 顺序栈 `ArrayStack<T>`

**文件**：`include/courier/ds/array_stack.hpp`

- **课堂概念**：后进先出（LIFO），只能从一端进出，像一摞盘子。
- **手写实现**：底层堆上连续数组 `T* data_` + `size_` + `capacity_`。`push` 前检查容量，满了 **2 倍扩容**（`ensure_capacity`，第 122 行）：申请新数组 → `std::move` 老元素 → 删老数组。五个特殊成员函数全手写：拷贝赋值"先申请新数组再释放旧的"（强异常安全），移动构造直接"偷"指针并把源对象置空。
- **项目落点**（考点，要能指出来）：
  1. **最短路路径回溯**：`adjacency_list_graph.hpp` 的 `reconstruct_path`（第 309 行）。Dijkstra/A* 只记录"每个点的前驱是谁"，得到的是从终点倒指回起点的链。把节点依次 `push` 进栈再 `pop` 出来，**后进先出恰好把逆序翻成正序**，得到"起点 → 终点"的道路序列。
  2. **局部搜索状态回滚**：`src/algo/routing_heuristics.cpp` 的 `local_search_refine`。尝试 2-Opt / Relocate 前把当前路线备份入栈；试探后没变好就 `pop` 恢复。栈"最近一次备份最先恢复"天然适合撤销操作。
- **复杂度**：`push`/`pop` 均摊 O(1)，`peek` O(1)，空间 O(n)。

---

### 4.2 循环队列 `CircularQueue<T>`

**文件**：`include/courier/ds/circular_queue.hpp`

- **课堂概念**：先进先出（FIFO），数组 + 两个指针模拟环形。队列满时不能简单 `realloc`，因为数据可能已经"绕回来"了。
- **手写实现**：采用 `head_ + size_` 方案（不是 `front/rear` 浪费一格），空间利用率 100%。入队 `tail = (head_ + size_) % capacity_`，出队 `head_ = (head_ + 1) % capacity_`——**取模实现回绕**。`resize()` 必须按 `(head_ + i) % capacity_` 的逻辑顺序搬运，把环形数据"拉直"到新数组，不能直接整块内存拷贝；拷贝构造/赋值也顺手拉直，`head_` 归零。
- **项目落点**：
  1. **班次 FIFO 分流**：`src/core/io_manager.cpp` 的 `enqueue_eligible_parcels`（第 360 行）。按发车时刻把"已到点且未完成"的包裹按时间先后入队，晚到的留在 `future_parcels` 等下一班次。
  2. **调度主循环**：`src/algo/planner.cpp` 调用上面的函数，每个班次（09:00 / 11:00 / 15:00 / 17:00）拿到本班次队列再按波次派发。
- **复杂度**：`enqueue`/`dequeue` O(1)（扩容 O(n)），空间 O(n)。

---

### 4.3 二叉最小堆 `MinHeap<T, Compare>`

**文件**：`include/courier/ds/min_heap.hpp`

- **课堂概念**：完全二叉树用数组隐式存储，父节点 `(i-1)/2`，左孩子 `2i+1`，右孩子 `2i+2`。插入向上浮、删根向下沉，堆顶永远最小。
- **手写实现**：`std::vector<HeapEntry> heap_`，每个 `HeapEntry` 除元素值外带一个**单调递增序号 `seq`**。`is_less()`（第 74 行）先比业务值，相等时比 `seq`——**稳定破平**：同优先级元素先入堆先出堆，保证不同平台结果完全一致、可复现。上浮 `sift_up`、下沉 `sift_down` 手写交换，最多走树高 log₂n 步。比较器可自定义（传 lambda），所以同一个堆既能按距离排，也能按节约值排。
- **项目落点**（**堆是本项目出镜率最高的数据结构**）：

| 位置 | 用途 |
|---|---|
| `adjacency_list_graph.hpp` | Dijkstra 的优先队列（按距离 `d` 最小弹出） |
| `adjacency_list_graph.hpp` | A\* 的开放列表（按估价 `f = g + h` 最小弹出） |
| `src/algo/routing_heuristics.cpp` | 最近邻贪心：按到当前点的距离选下一站 |
| `src/algo/routing_heuristics.cpp` | Clarke-Wright 节约值：按节约值最大合并（比较器反过来写） |
| `src/algo/alns.cpp` | Worst-Cost 破坏：按"移除该站能省多少绕路"排序 |
| `src/algo/alns.cpp` | Regret-2 修复：预筛边际代价最小的前 6 个插入位置 |

- **复杂度**：`push`/`pop` O(log n)，`peek` O(1)。

---

### 4.4 稳定归并排序 `merge_sort`

**文件**：`include/courier/ds/merge_sort.hpp`

- **课堂概念**：分治——把数组对半拆到长度为 1，再两两归并。归并时从左右两段各取队首比较，谁小谁进结果。
- **手写实现**：递归体对左闭右开区间 `[left, right)` 排序，中点用 `left + (right-left)/2` 防溢出。**稳定性的关键一行**：`if (!comp(arr[j], arr[i]))` 而不是 `if (comp(arr[i], arr[j]))`。两元素相等时前者优先取**左半段**元素，严格保持原始相对顺序——面试常考细节。辅助缓冲区 `buf` 只在外层申请一次，全递归过程复用，避免每层 `new`。
- **项目落点**：

| 位置 | 用途 |
|---|---|
| `src/core/io_manager.cpp` | 包裹按 (时间, 编号) 稳定排序归档；15 个测试集文件按文件名稳定升序 |
| `src/algo/routing_heuristics.cpp` | 极角扫描按方位角排序；扇区批次去重键排序 |
| `src/algo/alns.cpp` | Shaw 相关性排序（相关度相同按站点 ID 保序）；远端未服务站点优先注入 |

- **复杂度**：最坏/平均 O(n log n)，空间 O(n)。

---

### 4.5 指针单链表邻接表图 `AdjacencyListGraph`

**文件**：`include/courier/ds/adjacency_list_graph.hpp`

- **课堂概念**：图有两种存储——邻接矩阵 O(V²) 空间、邻接表 O(V+E) 空间。本项目用**原始指针单链表**实现邻接表：每个顶点挂一条链表，链表中每个节点是一条出边。
- **手写实现**：
  - 边节点 `AdjEdge { to, weight, road_name, next }`，**头插法**加边 O(1)。
  - 无向边 = 在 u 链表插 u→v + 在 v 链表插 v→u，用 `make_edge_key(u,v)` 规范化为 `{min,max}` 作为边的唯一键——这样 `(104,105)` 和 `(105,104)` 在封路集合里是同一条边。
  - 完整 Rule of Five；深拷贝用**二级指针尾插法** `AdjEdge** tail_ptr` 保持链表节点顺序。
  - Dijkstra 用 `std::set` 做已确定集合 + 手写 `MinHeap` 做开放列表，遇已访问节点**懒删除**跳过。
  - A\* 用 `f = g + h`，`h` 是欧氏直线距离。路网是正交米制坐标且边权为真实距离，h 满足可采纳性与一致性，所以 A\* 与 Dijkstra 结果 **100% 一致**，但平均少扩展 **53.5%** 的节点（实测 201 vs 432）。
  - 找到终点后用 4.1 的 `ArrayStack` 回溯路径（`reconstruct_path`）。
- **项目落点**：`src/core/campus_map.cpp` 建图（**72 节点：24 站点 + 48 交叉口，83 条无向边**），24×24 全源最短路预计算，封路后的连通性检查，以及 Dijkstra vs A\* 基准测试。
- **复杂度**：空间 O(V+E)，Dijkstra/A\* 时间 O((V+E) log V)。

---

### 4.6 不变量思想：`validator.cpp` 的 O(1) 载重校验

这不是"数据结构"，但是课程设计里**算法思维的亮点**，值得单独说。

朴素做法是每加一个包裹就把整条路线载重重算一遍，O(n²)。本项目维护两个**不变量**（`src/algo/validator.cpp` 第 62-63 行）：

- `prefix_peak_load`：已确认前缀路段的全程峰值载重；
- `cur_picked_total`：截至当前已揽收的包裹总数。

于是每站只需两个 `std::min` 就能算出本站最多能装多少（第 82-84 行）：

```cpp
int max_d = std::min(avail_d_cnt, config.max_capacity - prefix_peak_load);
int max_p = std::min(avail_p_cnt, config.max_capacity - cur_picked_total);
```

每站校验 O(1)，整条路线 O(n)。`audit_trip_plan` 再独立黑盒复核 8 条红线（时间单调、封路零穿越、包裹零重复、载重 ≤100、返航电量 ≥1% 等），**15 组数据 0 违规**。

---

### 4.7 标准库容器的配合（别和手写数据结构混淆）

| 容器 | 项目中的角色 |
|---|---|
| `std::vector` | 包裹列表、行程列表、站点序列、遥测点列表——需要随机访问的动态数组 |
| `std::map` | 节点表、距离矩阵、包裹 ID 查找表——按 key 有序查找（红黑树） |
| `std::set` | 封路边集合、已访问站点集合——快速去重和成员判断 |
| `std::optional` | 表示"可能没有可行行程"（替代空指针/魔数），C++17 特性 |

---

## 5. 【核心二】算法层在做什么

### 5.1 双层路网为什么能"防穿楼"

24 个业务站点**不直接相连**，每个站点只通过一条度数为 1 的短接驳支路接到 48 个道路交叉口组成的网格上（72 节点 / 83 边）。所以最短路径不可能"穿过"建筑物直接从一个站点跳到另一个站点——这是从**图拓扑**层面根治，不是靠规则判断。这是全项目最漂亮的图论应用，答辩务必讲清楚。

### 5.2 割边守卫（桥检测的实际应用）

`CampusMap::apply_road_events` 封路前会检查：封了这条路，24 个站点还全部连通吗？如果某站点会变成孤岛，就**拒绝**这次封锁，并记入 `rejected_blocks_`。这就是图论里的**割边（桥）检测**。

### 5.3 寻路：Dijkstra 与 A\*

- 两者都用手写 `MinHeap` 做优先队列，路径用 `ArrayStack` 回溯。
- A\* 的启发函数 `h` 取欧氏直线距离，因路网正交米制 + 边权为真实距离而满足一致性，故与 Dijkstra **100% 等优**，但平均剪枝 **53.5%**（201 vs 432 节点）。

### 5.4 三档算法阶梯

| 档位 | 算法 | 核心数据结构 |
|---|---|---|
| 第 1 档 `greedy` | 最近邻贪心 | MinHeap |
| 第 2 档 `optimized` | 极角扫描 + Clarke-Wright 节约 + 2-Opt / Relocate / Or-Opt-2 局部精磨 | merge_sort、MinHeap、ArrayStack（回滚） |
| 第 3 档 `alns` | 自适应大邻域搜索（3 破坏 + 2 修复 + 模拟退火 + 权重自适应）+ 双车跨路径 Relocate/Swap | MinHeap、merge_sort |

**15 组数据实测**：贪心累计 237,767.9 m → ALNS 204,156.4 m，**节距 14.14%**（较 CW+2Opt 再省 1,837.9 m），独立审计 **0 违规**。

### 5.5 四个班次与结转闭环

一天四班（09:00 / 11:00 / 15:00 / 17:00）。每班用 `CircularQueue` 筛出到期包裹；超过 100 件或电量不够的，剩下的写进 `data/output/uncompleted_*.txt` 结转文件，下一趟/次日继续送。`test_04_overload_120.txt`（120 件）专门测这个。

---

## 6. 服务层与前端（一笔带过）

**非重点，知道有这些即可，不需要深究：**

- `server/json_codec`：不用第三方库，手写递归下降 JSON 解析器（构造 `JsonValue` 树，支持 `\uXXXX` 中文转义）+ 领域对象序列化。
- `server/http_server`：WinSock2 / POSIX Socket 封装的本地 HTTP 服务，只监听 `127.0.0.1`，端口占用自动后试 20 个。核心接口 `GET /api/init`、`POST /api/plan`、`POST /api/road_events`、`POST /api/benchmark_all`、`POST /api/export_md`。
- `web/`：纯静态前端，HTML/CSS + 4 个原生 ES 模块（`api.js`、`charts.js`、`map_renderer.js`、`main.js`），只负责把后端 JSON 画成地图动画和图表，**不参与任何算法计算**。

---

## 7. 逐文件速查

### 7.1 头文件（`include/courier/`）—— 重点看 ds/ 与 algo/

| 文件 | 作用 |
|---|---|
| `ds/array_stack.hpp` | ★ 顺序栈：2 倍扩容、Rule of Five、路径回溯与状态回滚 |
| `ds/circular_queue.hpp` | ★ 循环队列：环形数组、取模回绕、扩容拉直、班次 FIFO |
| `ds/min_heap.hpp` | ★ 最小堆：完全二叉树、上下浮、`seq_` 稳定破平 |
| `ds/merge_sort.hpp` | ★ 稳定归并排序：分治、`!comp(R,L)` 保稳、缓冲区复用 |
| `ds/adjacency_list_graph.hpp` | ★ 邻接表图：指针链表、无向边规范化、Dijkstra、A\*、栈回溯 |
| `core/models.hpp` | 领域模型：`Parcel`/`TripPlan`/`SimConfig`/`SimulationResult` 纯数据定义 |
| `core/campus_map.hpp` | 校园路网：建图、封路/拥堵、24×24 最短路矩阵、寻路基准 |
| `core/io_manager.hpp` | 文件 IO：解析、班次分流、结转、报告导出接口 |
| `algo/validator.hpp` | 约束校验：O(1) VRPSPD 校验、8 条红线独立审计 |
| `algo/routing_heuristics.hpp` | 构造启发式：贪心、先卸后装、CW 节约、极角扫描、局部搜索 |
| `algo/alns.hpp` | ALNS：3 破坏 + 2 修复 + SA、双车跨路径协同 |
| `algo/planner.hpp` | 调度总控：单车单趟、全天四班次仿真、三档对比 |
| `server/json_codec.hpp` / `server/http_server.hpp` | 手写 JSON / HTTP 服务（非重点） |

### 7.2 源文件（`src/`）

| 文件 | 作用 |
|---|---|
| `core/campus_map.cpp` | 72 节点坐标、83 条边建图、割边守卫、全源最短路、Dijkstra/A\* 基准 |
| `core/io_manager.cpp` | 文本解析（中文/数字双格式）、CircularQueue 班次分流、merge_sort、结转与报告 |
| `algo/validator.cpp` | VRPSPD 双不变量 O(1) 校验、逐站模拟裁剪、行程审计 |
| `algo/routing_heuristics.cpp` | 贪心/CW/极角扫描/局部搜索（用 MinHeap、merge_sort、ArrayStack） |
| `algo/alns.cpp` | 破坏/修复算子、模拟退火、权重更新、跨车协同 |
| `algo/planner.cpp` | 包裹池拆分、波次派发、充电衔接、三档仿真编排 |
| `main.cpp` | 入口：UTF-8 控制台、解析 `--port`/`--no-open`、启动 HTTP 服务 |
| `server/json_codec.cpp` / `server/http_server.cpp` | JSON 解析与序列化 / Socket 与 REST 路由（非重点） |

### 7.3 其他

| 文件 | 作用 |
|---|---|
| `tests/test_core.cpp` | 6 大测试：①数据结构+JSON ②路网/A\*/封路 ③15 组三档审计 ④业务红线 ⑤4 种多目标 ⑥封路绕行+中文表 |
| `tools/courier.ps1` / `run.bat` | `run` 工具包（自动重编译、架构体检） |
| `CMakeLists.txt` | 编译脚本：引擎静态库 + 主程序 + 测试程序 |
| `data/tests/*.txt` | 15 组测试集，覆盖常规/超载/动态容量/跨中心/低电/封路/晚高峰 |
| `data/output/` | 运行期生成的结转文件与报告 |

---

## 8. 代码阅读路线

不要一上来就啃 `main.cpp`。按这个顺序，每步都能看懂 80% 以上，重心全在数据结构与算法：

1. **先跑起来**：按第 1 章启动网页，点几下建立感性认识。
2. **读 `core/models.hpp`**：这是"世界长什么样"的字典，重点看 `Parcel`、`TripPlan`、`SimulationResult`。
3. **读 `ds/` 五个头文件**（第 4 章）：每个从头到尾读一遍，注释很详细。**这是最核心的部分**。
4. **读 `tests/test_core.cpp` 第 1 个测试函数**：它把五个数据结构各用了一遍，是最好的"使用示例"。
5. **读 `core/campus_map.cpp` 的建图与寻路**：看数据结构怎么被组装成校园路网、A\* 怎么剪枝。
6. **读 `algo/validator.cpp` 前 160 行**：理解 O(1) 载重校验的两个不变量。
7. **读 `algo/routing_heuristics.cpp`**：看贪心和局部搜索怎么调用数据结构。
8. **最后读 `planner.cpp`、`alns.cpp`**：编排逻辑，建立在前面的理解之上。服务层与前端可跳过。

> 技巧：看到 `MinHeap`、`ArrayStack`、`merge_sort` 出现时，回想第 4 章的「课堂概念 + 手写实现 + 项目落点」三件套，代码就顺了。

---

## 9. 常见问题

**Q：`Ctrl+Shift+B` 能用，但在 PowerShell 里敲 `run` 报"无法识别"？**
A：`run` 靠 `.vscode/settings.json` 把 `tools/` 加进 PATH，只对 VS Code **新建**的集成终端生效；独立 PowerShell 或旧终端 PATH 里没有 `tools/`。`Ctrl+Shift+B` 走 `.vscode/tasks.json` 的绝对路径，所以不受影响。直接用 `.\tools\run.bat`，或在当前终端执行 `$env:PATH = "$PWD\tools;$env:PATH"`。

**Q：编译时报 `<filesystem>` / `operator!=` 错误？**
A：GCC 8.x 的 bug，换 GCC 9+（推荐 13/16），用 `g++ --version` 确认。

**Q：网页打不开 / 端口被占用？**
A：程序从 8080 往后自动试 20 个端口，看控制台打印的实际地址，也可 `--port 8088` 指定。

**Q：中文乱码？**
A：程序已调用 `SetConsoleOutputCP(CP_UTF8)`。PowerShell 仍乱码就执行 `chcp 65001` 或换 Windows Terminal。

**Q：为什么 `ds/` 下的数据结构没有 `.cpp` 文件？**
A：它们是模板类，C++ 要求模板定义放在头文件里才能正确实例化，所以实现全写在 `.hpp` 中。

---

## 结语

课程设计的价值集中在两句话：

1. **五个底层数据结构全部手写、配逐行注释、在真实业务场景中各司其职**（第 4 章）；
2. **用图论和最短路算法解决了"无人车怎么走才安全、省电、不超载"的真实问题**（第 5 章）。

把第 4、5 章吃透，答辩时无论老师问"栈用在哪""堆为什么稳定""归并排序怎么保证稳定""邻接表为什么省空间""A\* 为什么和 Dijkstra 一样优"，都能直接指出代码位置回答。前端部分不必深究。
