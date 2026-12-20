# 河北师范大学 · 校园无人驾驶快递车路线规划系统

![Standard](https://img.shields.io/badge/C%2B%2B-ISO%20C%2B%2B17-00599C?style=flat-square&logo=cplusplus)
![Dependencies](https://img.shields.io/badge/Dependencies-Zero%20External%20Libs-10B981?style=flat-square)
![Audit](https://img.shields.io/badge/15%20Datasets%20Audit-100%25%20PASS%20(0%20Violations)-059669?style=flat-square)
![A*](https://img.shields.io/badge/A*%20vs%20Dijkstra-42.1%25%20Pruned%20(Exact)-7C3AED?style=flat-square)
![ALNS](https://img.shields.io/badge/ALNS%20vs%20Greedy-%2B14.40%25%20Distance%20Saved-2563EB?style=flat-square)

> 河北师范大学 2025 级《数据结构与算法》课程设计 —— **校园无人驾驶快递车路线规划的设计与实现**。  
> 面向河北师范大学裕华校区（1400m × 1000m）双快递充电中心（**国培中心 0** / **启智园 1**）、22 个校园业务站点（共 24 站）与双无人车（**小食** / **小饭**），基于 **纯 ISO C++17 核心引擎 + 零依赖微 HTTP 服务 + 原生 ES Modules 可视化指挥台** 构建，全面求解多车场、多班次、带动态载重与返航电量约束的同时取送货路径问题（MD-VRPSPD-EV）。

---

## 一、核心亮点

- **零第三方依赖、绿色便携**：不依赖 Qt、Boost、Python、Node.js 或任何外部库；Windows 静态链接编译（`-static -static-libgcc -static-libstdc++`）产物仅依赖系统自带 DLL，**拷至无编译器、断网的 Windows 10/11 裸机即可直接双击运行**。
- **100% 纯手写五大底层数据结构**：顺序栈 `ArrayStack`、循环队列 `CircularQueue`、带 `seq_` 稳定破平的二叉最小堆 `MinHeap`、稳定归并排序 `merge_sort`、指针单链表邻接表图 `AdjacencyListGraph`（集成堆优化 Dijkstra 与欧氏启发 A*），全部独立成模块并配逐行中文注释。
- **双层防穿楼路网 + 割边守卫**：24 个业务站点仅通过度数为 1 的专属接驳支路接入 39 个真实道路交叉口（75 条无向边），从图拓扑根治“穿楼”；动态封路自动触发连通性割边守卫，拦截会导致站点孤立的非法封锁。
- **精确 `O(1)` VRPSPD 校验 + 8 条红线独立审计**：通过维护 `prefix_peak_load` 与 `cur_picked_total` 双不变量，在 `O(1)` 内精确校验“先卸后装、任意时刻载重 ≤ 100 件”与“返航电量 ≥ 1%”，并由独立审计器复核 8 项物理/拓扑红线（全量 15 组场景 51 趟行程 **0 违规**）。
- **三档阶梯路径优化 + 双车跨中心协同**：内置「最小堆贪心」→「极角扫描 + Clarke-Wright 节约 + 2-Opt/Relocate/Or-Opt-2」→「ALNS 自适应大邻域 + 模拟退火 + 残余积压前瞻 + 双车跨路径 Relocate/Swap」三档可对比引擎，15 组场景总节距 **+14.40%**。
- **浅/深双主题可视化调度台**：支持手绘立体图 / 正交极简图双底图切换、60fps 双车弧长插值动画、同步播放游标的 SVG 动态载重锯齿波与实时电量曲线、画布点击实时封路/拥堵重规划、全量 15 组一键审计与 Markdown 实验报告导出。

---

## 二、四层单向无环架构与目录结构

系统严格遵循 **`ds ← core ← algo ← server / web`** 四层单向无环依赖（工具包 `run check` 自动审计 `missing = 0, upward_violations = 0, cycles = 0`），核心引擎 `campus_courier_engine` 与测试套件对 HTTP 服务和前端零依赖：

```mermaid
flowchart TB
    L4["L4 外围展示与服务层：server/(http_server, json_codec) + web/(HTML/CSS/4 ES Modules) + src/main.cpp"]
    L3["L3 核心路线规划算法层：algo/(planner, alns, routing_heuristics, validator)"]
    L2["L2 领域建模与文件 IO 层：core/(campus_map, io_manager, models)"]
    L1["L1 纯手写底层数据结构层：ds/(array_stack, circular_queue, min_heap, merge_sort, adjacency_list_graph)"]
    L4 --> L3 --> L2 --> L1
```

```text
campus_courier/
├── CMakeLists.txt               # 跨平台 CMake 构建脚本（核心引擎库 campus_courier_engine 与服务层解耦）
├── tools/                       # IDE 终端开发工具包（run.bat + courier.ps1，零全局环境污染）
├── include/courier/             # 四层单向无环 C++17 头文件
│   ├── ds/                      # 【核心 1：五大纯手写底层数据结构】
│   │   ├── array_stack.hpp          # 动态扩容顺序栈（RAII + Rule of Five，路径回溯与状态回滚）
│   │   ├── circular_queue.hpp       # 动态扩容循环队列（环形数组 + 扩容自动拉直，班次 FIFO 分流）
│   │   ├── min_heap.hpp             # 完全二叉树最小堆（seq_ 二级稳定破平，驱动 5 大核心算法）
│   │   ├── merge_sort.hpp           # 稳定归并排序 O(n log n)（单块复用辅助缓冲区）
│   │   └── adjacency_list_graph.hpp # 指针单链表邻接表图 + 堆优化 Dijkstra + 欧氏 A* + 栈回溯
│   ├── core/                    # 【领域建模与文件 IO】
│   │   ├── models.hpp               # 领域实体模型（MapNode / Parcel / SimConfig / TripPlan / SimulationResult）
│   │   ├── campus_map.hpp           # 裕华校区双层路网（24 站点 + 39 交叉口 + 75 边）、割边守卫与 A* 基准
│   │   └── io_manager.hpp           # UTF-8 路径解析、表 1 中文/数字化双格式解析、结转落盘与 MD 报告
│   ├── algo/                    # 【核心 2：路线规划与物理约束校验算法】
│   │   ├── validator.hpp            # O(1) VRPSPD 动态载重(<=100先卸后装) + 返航电量(>=1%) + 8 条红线独立审计器
│   │   ├── routing_heuristics.hpp   # 贪心 / 先卸后装 / Clarke-Wright 节约 / 极角扫描 / 变邻域局部精磨 / 残余前瞻
│   │   ├── alns.hpp                 # ALNS 自适应大邻域（3 破坏 + 2 修复 + SA + 权重更新）+ 跨车协同交换
│   │   └── planner.hpp              # 双车双中心协同调度、跨中心调拨、充电衔接与全天四班次仿真编排
│   └── server/                  # 【外围展示桥接层（与核心算法完全解耦）】
│       ├── json_codec.hpp           # 零依赖递归下降 JSON 解析器与领域模型序列化器
│       └── http_server.hpp          # 零依赖跨平台微 HTTP/1.1 本地服务（WinSock2 / POSIX Socket）
├── src/                         # 与 include/ 严格镜像分层（core/、algo/、server/ + 极简 main.cpp）
├── web/                         # 纯静态可视化前端（index.html / style.css / js/{api,charts,map_renderer,main}.js）
├── tests/test_core.cpp          # 6 大自动化测试与全量 15 组数据集独立审计（零 HTTP/前端依赖）
└── data/
    ├── assets/
    │   ├── campus_backdrop.jpg      # 指挥台沉浸式校园氛围背景图
    │   ├── campus_illustrated.jpg   # 河北师范大学手绘立体校园地图底图
    │   └── campus_minimal.png       # 河北师范大学正交极简校园地图底图
    ├── tests/test_01..15.txt        # 15 组覆盖常规/超载/动态容量/跨中心/低电/封路等全场景数据集
    └── output/                      # 运行期自动导出的未完成结转文件与 Markdown 实验报告
```

---

## 三、核心数据结构与算法概览

| 类别 | 模块 | 关键设计要点 | 复杂度 | 系统核心落点 |
|---|---|---|---|---|
| **顺序栈** | `ds/array_stack.hpp` | 2 倍动态扩容 + Rule of Five | `push/pop` 均摊 $O(1)$ | 最短路前驱表逆序回溯、局部搜索状态回滚 |
| **循环队列** | `ds/circular_queue.hpp` | 取模回绕 + `resize()` 按序拉直 | `enqueue/dequeue` $O(1)$ | 09:00/11:00/15:00/17:00 四班次 FIFO 三路分流 |
| **二叉最小堆** | `ds/min_heap.hpp` | 0-based 数组映射 + `seq_` 稳定破平 | `push/pop` $O(\log n)$ | Dijkstra、A*、贪心、CW 节约值、ALNS Worst/Regret-2 |
| **稳定归并排序** | `ds/merge_sort.hpp` | `!comp(R, L)` 严格保稳 + 缓冲区复用 | 最坏/平均 $O(n\log n)$ | 包裹排序、测试集排序、极角扫描、ALNS 远端补插 |
| **指针邻接表图** | `ds/adjacency_list_graph.hpp` | 原始单链表 + `EdgeKey` 无向规范化 + 懒删除 | 空间 $O(V+E)$，寻路 $O((V+E)\log V)$ | 63 节点 75 边双层校园路网、A* 剪枝、动态封路/拥堵 |
| **VRPSPD 校验** | `algo/validator.cpp` | `prefix_peak_load` + `cur_picked_total` 双不变量 | 单站校验 $O(1)$ | 动态载重 ≤ 100 精确裁剪、返航 ≥ 1% 安全兜底、8 项独立审计 |
| **三档路径优化** | `algo/{routing_heuristics,alns,planner}.cpp` | Greedy → CW+Sweep+2Opt/Relocate/OrOpt2 → ALNS+Inter-Route | 毫秒级响应 | 双车跨中心协同、四班次多波次调度与结转闭环 |

---

## 四、实测基准与 15 组场景审计结果

### 1. 堆优化 Dijkstra vs 欧氏启发 A*（6 组代表性跨区点对）

基于无畸变正交米制坐标 `pos_minimal` 计算欧氏启发函数，满足可采纳性与一致性，**100% 与 Dijkstra 最短距离完全一致**，平均搜索剪枝率 **42.1%**（崇实园 → 御风运动场最高剪枝 **73.0%**）：

| 起讫站点对 | 最优距离 (m) | Dijkstra 扩展节点 | A* 扩展节点 | 剪枝率 |
|---|---:|---:|---:|---:|
| `[0] 国培中心 → [1] 启智园` | 1462.0 | 63 | 33 | 47.6% |
| `[3] 崇实园 → [20] 御风运动场` | 1212.5 | 63 | 17 | **73.0%** |
| `[11] 科技楼 → [23] 综合楼` | 1615.6 | 63 | 36 | 42.9% |
| `[10] 凌云运动场 → [19] 人工智能大厦` | 1484.5 | 63 | 39 | 38.1% |
| `[4] 餐厅123 → [14] 后勤集团` | 1613.4 | 63 | 55 | 12.7% |
| `[2] 行政楼 → [15] 职技楼` | 1457.9 | 63 | 39 | 38.1% |
| **合计 / 平均** | — | **378** | **219** | **42.1%** |

### 2. 全量 15 组测试数据集三档算法对比与独立审计

| 指标 | 第 1 档：最小堆贪心 | 第 2 档：CW 节约 + 2-Opt | 第 3 档：ALNS + 跨车协同 |
|---|---:|---:|---:|
| **15 组累计总行驶里程** | 348,430.6 m | 298,508.3 m | **298,261.9 m** |
| **相对贪心总节距** | 基准 | +14.33% | **+14.40%**（较第 2 档再省 **+246.4 m**） |
| **单项最高节距（`test_07` 单边积压）** | 15,869.7 m | 9,786.3 m | **9,786.3 m（+38.3%）** |
| **15 组 51 趟独立约束审计违规次数** | 0 | 0 | **0（100% PASS）** |

---

## 五、快速上手与跨平台构建

### 1. IDE 集成终端一键工具包（Windows 推荐，零全局污染）

已通过外层 `.vscode/settings.json` 将 `campus_courier/tools` 自动加入 IDE 终端 `PATH`，新开终端无需 `cd` 即可直接执行：

```powershell
run              # 智能检测源码变更（需要时自动静态重编译）并启动可视化系统
run start 8088   # 指定端口 8088 启动
run test         # 自动编译并运行 6 大自动化测试 + 全量 15 组数据集约束审计
run check        # 校验 g++ 环境 + 四层架构零逆向依赖 + 前端 ES 模块语法
run build        # 严格模式（-Wall -Wextra -Wpedantic）全量编译双目标
run clean        # 清理 build/*.exe 与 data/output/ 临时导出文件（保留 .gitkeep）
```

> 同时支持 IDE 原生快捷键（`.vscode/tasks.json`）：按 `Ctrl + Shift + B` 一键编译，或 `Ctrl + Shift + P` → `Tasks: Run Task` 图形化点选启动 / 测试 / 体检任务。

### 2. 手动单行编译（推荐在 Windows 中文路径下使用）

```powershell
cd campus_courier
mkdir -Force build | Out-Null

# 编译主程序（Windows 加 -static* 静态链接运行库，可直接拷贝到未装 MinGW 的裸机双击运行；Linux/macOS 去掉 -static* 和 -lws2_32 -lshell32）
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -static -static-libgcc -static-libstdc++ -Iinclude src/core/campus_map.cpp src/core/io_manager.cpp src/algo/validator.cpp src/algo/routing_heuristics.cpp src/algo/alns.cpp src/algo/planner.cpp src/server/json_codec.cpp src/server/http_server.cpp src/main.cpp -o build/campus_courier.exe -lws2_32 -lshell32

# 编译全量自动化测试与审计程序（不依赖 http_server 与网络库）
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -static -static-libgcc -static-libstdc++ -Iinclude src/core/campus_map.cpp src/core/io_manager.cpp src/algo/validator.cpp src/algo/routing_heuristics.cpp src/algo/alns.cpp src/algo/planner.cpp src/server/json_codec.cpp tests/test_core.cpp -o build/test_campus_courier.exe
```

### 3. 标准 CMake 构建（Linux / macOS / Windows 英文路径）

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### 4. 裸机免环境移植说明（答辩演示）

编译完成后，只需将包含 `build/campus_courier.exe`、`web/` 与 `data/` 的 `campus_courier/` 目录拷贝到任意 Windows 10/11 电脑（**无需安装 MinGW、VS Code、Python、Node.js，且完全支持断网运行**），直接双击 `build/campus_courier.exe` 即可自动在系统浏览器中打开可视化调度台（默认监听 `http://127.0.0.1:8080/`）。

---

## 六、输入数据格式与本地 REST 接口

### 1. 包裹输入文件双格式兼容

支持注释行（`#` 开头）、**任务书表 1 中文原格式**与**数字化编码格式**混合输入：

```text
# 编号  快递中心(0=国培/1=启智)  类型(0=派送/1=揽收)  时间  站点(2~23)  是否完成(0/1)
0 0 0 0720 2 0
1 1 1 1350 6 0
2 国培中心 派送 08:15 崇实园 否
3 启智园 揽收 14:30 图书馆 否
```

### 2. 内置微 HTTP/1.1 服务接口

| 方法与路径 | 功能说明 |
|---|---|
| `GET /api/init` | 返回双层路网拓扑、15 组测试集元信息与 A* vs Dijkstra 寻路基准 |
| `GET /api/test_content?file=<name>` | 读取指定内置测试集原始文本供前端在线编辑 |
| `POST /api/road_events` | 切换交通预设或自由封路/拥堵（触发割边守卫与 24×24 最短路重算） |
| `POST /api/plan` | 执行单算法规划或三算法阶梯对比，返回行程时刻表、遥测曲线与未完成结转文本 |
| `POST /api/benchmark_all` | 一键批处理全量 15 组测试集并执行独立约束审计 |
| `POST /api/export_md` / `GET /api/download_report` | 将当前调度结果导出并下载为 Markdown 实验报告 |
