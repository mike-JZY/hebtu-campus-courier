# 校园无人驾驶快递车路线规划系统（纯 ISO C++17 核心 + 可视化图形界面）

河北师范大学 2025 级《数据结构与算法》课程设计 —— **校园无人驾驶快递车路线规划的设计与实现**。

本系统采用 **纯标准 ISO C++17 核心引擎 + 零外部依赖跨平台轻量 HTTP 服务 + 清爽 3 文件浏览器图形界面** 架构：
- **零第三方依赖**：不依赖 Qt、Boost、Python、Node.js 或任何外部库；
- **纯图形界面交互**：双击运行 `build/campus_courier.exe` 即可自动弹出浏览器界面，告别繁琐黑框命令行输入；
- **100% 纯手写数据结构与算法**：顺序栈、循环队列、最小堆、稳定归并排序、指针链表邻接表、堆优化 Dijkstra、欧氏启发 A*、VRPSPD 动态载重校验、ALNS 自适应大邻域搜索与递归下降 JSON 解析器全部亲手实现并配有详细注释。

---

## 一、目录结构

```text
campus_courier/
├── CMakeLists.txt               # 标准跨平台 CMake 构建脚本（GCC / Clang / MSVC）
├── include/courier/
│   ├── data_structures.hpp      # 纯手写 ArrayStack / CircularQueue / MinHeap / merge_sort / AdjacencyListGraph
│   ├── models.hpp               # 领域模型（MapNode / Parcel / SimConfig / TripPlan / SimulationResult）
│   ├── campus_map.hpp           # 裕华校区双层路网（24站点+39交叉口+75边）、动态封路与 A* 基准
│   ├── io_manager.hpp           # UTF-8 路径解析、表 1 中文/数字化双格式解析、结转文件与 MD 报告
│   ├── validator.hpp            # 精确 VRPSPD 动态载重(<=100先卸后装) + 返航电量(>=1%) + 独立审计器
│   ├── alns.hpp                 # ALNS 自适应大邻域 + 跨车 Inter-Route Relocate/Swap
│   ├── planner.hpp              # 双车双中心协同调度与三档对比（Greedy / CW+2Opt / ALNS）
│   ├── json_codec.hpp           # 零依赖递归下降 JSON 解析器与领域序列化器
│   └── http_server.hpp          # 零依赖跨平台微 HTTP/1.1 本地服务（WinSock2 / POSIX Socket）
├── src/                         # 对应 .cpp 实现 + 40 行极简 main.cpp
├── web/                         # 纯静态图形界面（index.html / style.css / app.js）
├── tests/test_core.cpp          # 6 大自动化测试与全量 15 组数据集独立审计
└── data/
    ├── assets/
    │   ├── campus_illustrated.jpg # 河北师范大学手绘立体校园地图底图
    │   └── campus_minimal.png     # 河北师范大学正交极简校园地图底图
    ├── tests/test_01..15.txt     # 15 组覆盖全场景的标准测试数据集
    └── output/                   # 自动导出的未完成结转文件与 Markdown 实验报告
```

---

## 二、跨平台编译与运行

### 1. 编译主程序与测试套件

**方式 A：单行命令直接编译（推荐在 Windows 中文路径下使用）**
```powershell
cd campus_courier
mkdir -Force build | Out-Null

# 编译主程序（Windows 链接内置 ws2_32 与 shell32；Linux/macOS 去掉 -lws2_32 -lshell32 即可）
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Iinclude src/campus_map.cpp src/io_manager.cpp src/validator.cpp src/alns.cpp src/planner.cpp src/json_codec.cpp src/http_server.cpp src/main.cpp -o build/campus_courier.exe -lws2_32 -lshell32

# 编译全量自动化测试与审计程序
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Iinclude src/campus_map.cpp src/io_manager.cpp src/validator.cpp src/alns.cpp src/planner.cpp src/json_codec.cpp tests/test_core.cpp -o build/test_campus_courier.exe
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
