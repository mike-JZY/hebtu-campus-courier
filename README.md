# 校园无人驾驶快递车路线规划系统（纯 ISO C++17 核心 + 可视化图形界面）

河北师范大学 2025 级《数据结构与算法》课程设计 —— **校园无人驾驶快递车路线规划的设计与实现**。

本系统采用 **纯标准 ISO C++17 核心引擎 + 零外部依赖跨平台轻量 HTTP 服务 + 模块化原生 ES 浏览器图形界面** 架构：
- **零第三方依赖**：不依赖 Qt、Boost、Python、Node.js 或任何外部库；
- **纯图形界面交互**：双击运行 `build/campus_courier.exe` 即可自动弹出浏览器界面，告别繁琐黑框命令行输入；
- **100% 纯手写数据结构与算法**：顺序栈、循环队列、最小堆、稳定归并排序、指针链表邻接表、堆优化 Dijkstra、欧氏启发 A*、VRPSPD 动态载重校验、ALNS 自适应大邻域搜索与递归下降 JSON 解析器全部亲手实现并配有详细注释。

---

## 一、目录结构

```text
campus_courier/
├── CMakeLists.txt               # 标准跨平台 CMake 构建脚本（核心引擎与界面服务解耦）
├── tools/                       # IDE 终端开发工具包（run.bat + courier.ps1，零全局污染）
├── include/courier/             # 四层单向无环头文件架构（ds -> core -> algo -> server）
│   ├── ds/                      # 【核心 1：纯手写数据结构】栈 / 循环队列 / 最小堆 / 归并排序 / 邻接表+Dijkstra/A*
│   │   ├── array_stack.hpp          # 动态扩容顺序栈（RAII + Rule of Five）
│   │   ├── circular_queue.hpp       # 动态扩容循环队列（环形数组 + 自动拉直）
│   │   ├── min_heap.hpp             # 完全二叉树最小堆（带插入序号稳定破平）
│   │   ├── merge_sort.hpp           # 稳定归并排序 O(n log n)
│   │   └── adjacency_list_graph.hpp # 指针单链表邻接表 + Dijkstra + A* + Tarjan 割边保护
│   ├── algo/                    # 【核心 2：路线规划与约束校验算法】
│   │   ├── validator.hpp            # 精确 VRPSPD 动态载重(<=100先卸后装) + 返航电量(>=1%) + 独立审计器
│   │   ├── routing_heuristics.hpp   # 构造启发式（Greedy / 先卸后装 / CW / 极角扫描）+ 局部精磨 + 残余前瞻
│   │   ├── alns.hpp                 # ALNS 自适应大邻域 + 跨车 Inter-Route Relocate/Swap
│   │   └── planner.hpp              # 双车双中心协同调度与全天四班次仿真编排
│   ├── core/                    # 【领域建模与文件 IO】
│   │   ├── models.hpp               # 领域模型（MapNode / Parcel / SimConfig / TripPlan / SimulationResult）
│   │   ├── campus_map.hpp           # 裕华校区双层路网（24站点+39交叉口+75边）、动态封路与 A* 基准
│   │   └── io_manager.hpp           # UTF-8 路径解析、表 1 中文/数字化双格式解析、结转文件与 MD 报告
│   └── server/                  # 【外围展示桥接层（与算法核心解耦）】
│       ├── json_codec.hpp           # 零依赖递归下降 JSON 解析器与领域序列化器
│       └── http_server.hpp          # 零依赖跨平台微 HTTP/1.1 本地服务（WinSock2 / POSIX Socket）
├── src/                         # 与 include/ 严格镜像分层（core/、algo/、server/ + 极简 main.cpp）
├── web/                         # 纯静态可视化前端（index.html / style.css / js/ 4 个 ES 模块）
├── tests/test_core.cpp          # 6 大自动化测试与全量 15 组数据集独立审计（零前端/网络依赖）
└── data/
    ├── assets/
    │   ├── campus_backdrop.jpg    # 指挥台沉浸式校园氛围背景图
    │   ├── campus_illustrated.jpg # 河北师范大学手绘立体校园地图底图
    │   └── campus_minimal.png     # 河北师范大学正交极简校园地图底图
    ├── tests/test_01..15.txt     # 15 组覆盖全场景的标准测试数据集
    └── output/                   # 自动导出的未完成结转文件与 Markdown 实验报告
```

---

## 二、快捷启动与跨平台编译

### 0. 一键工具包（IDE 集成终端直接运行，零全局修改）
```powershell
# 在 IDE 新开终端中直接运行（已通过 .vscode/settings.json 自动加入 PATH，无需先 cd）：
run                    # 智能检测改动（需要时自动重编译）并启动可视化系统
run start 8088         # 指定端口启动
run test               # 一键跑全量 6 大自动化测试 + 15 组场景约束审计
run check              # 四层单向依赖检查 + 前端 ES 模块语法体检
run build              # 强制全量编译主程序与测试程序
run clean              # 清理 build/*.exe 与 data/output/ 临时文件
```
> 同时支持 IDE 原生快捷键：按 `Ctrl+Shift+B` 一键编译，或 `Ctrl+Shift+P` → `Tasks: Run Task` 图形化点选启动 / 测试 / 体检任务。

### 1. 手动编译主程序与测试套件

**方式 A：单行命令直接编译（推荐在 Windows 中文路径下使用）**
```powershell
cd campus_courier
mkdir -Force build | Out-Null

# 编译主程序（Windows 加 -static 静态链接 C++ 运行库，可拷贝到未装 MinGW 的裸机直接双击运行；Linux/macOS 去掉 -static* 和 -lws2_32 -lshell32）
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -static -static-libgcc -static-libstdc++ -Iinclude src/core/campus_map.cpp src/core/io_manager.cpp src/algo/validator.cpp src/algo/routing_heuristics.cpp src/algo/alns.cpp src/algo/planner.cpp src/server/json_codec.cpp src/server/http_server.cpp src/main.cpp -o build/campus_courier.exe -lws2_32 -lshell32

# 编译全量自动化测试与审计程序（不依赖 http_server 与网络库）
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -static -static-libgcc -static-libstdc++ -Iinclude src/core/campus_map.cpp src/core/io_manager.cpp src/algo/validator.cpp src/algo/routing_heuristics.cpp src/algo/alns.cpp src/algo/planner.cpp src/server/json_codec.cpp tests/test_core.cpp -o build/test_campus_courier.exe
```

**方式 B：标准 CMake 构建（Linux / macOS / Windows Visual Studio / Ninja / 英文路径）**
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### 2. 启动可视化图形界面

直接双击 `campus_courier/build/campus_courier.exe`，或在终端运行：
```powershell
.\build\campus_courier.exe
```
程序会在 `http://127.0.0.1:8080/` 启动本地 C++17 核心引擎并**自动弹出浏览器界面**。

### 3. 运行全量自动化测试与 15 组数据集约束审计
```powershell
.\build\test_campus_courier.exe
```
