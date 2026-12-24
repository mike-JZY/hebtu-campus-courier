# 河北师范大学 · 校园无人驾驶快递车路线规划系统

> 河北师范大学《数据结构与算法》课程设计项目。  
> 基于 **纯 ISO C++17**（零第三方库依赖）实现的校园双快递中心（国培中心 / 启智园）、24 站点、双无人车（小食 / 小饭）同时取送货路线规划与 Web 可视化仿真系统，内置手写五大底层数据结构、72 节点 83 边防穿楼双层路网、A* 寻路、三档路径优化算法与动态交通封路/拥堵绕行。

---

## 一、克隆项目到本地

确保本机已安装 [Git](https://git-scm.com/)，打开终端执行：

```bash
git clone https://github.com/mike-JZY/hebtu-campus-courier.git
cd hebtu-campus-courier
```

### 环境要求

- **Windows**：安装支持 C++17 的 MinGW-w64（提供 `g++` 并加入系统 `PATH`）即可编译运行。
- **Linux / macOS**：任意支持 C++17 的 `g++` 或 `clang++`。
- **免环境直接演示**：若已编译生成 `build/campus_courier.exe`，将该程序与 `web/`、`data/` 目录一起拷贝到任意 Windows 10/11 电脑，**无需安装编译器、断网即可直接双击运行**。

---

## 二、运行项目

### 方式一：Windows 一键脚本（推荐）

在项目根目录的终端中执行：

```powershell
.\tools\run.bat              # 自动检测改动、编译并启动可视化系统
.\tools\run.bat start 8088   # 指定 8088 端口启动
.\tools\run.bat test         # 编译并运行 6 大单元测试与 15 组场景审计
.\tools\run.bat clean        # 清理构建产物与临时导出文件
```

> 若使用 VS Code 打开仓库，在集成终端里直接输入 `run` 即可（也可按 `Ctrl + Shift + B` 一键编译）。

### 方式二：手动编译运行

**Windows（PowerShell / CMD）**：

```powershell
mkdir -Force build | Out-Null
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -static -static-libgcc -static-libstdc++ -Iinclude src/core/campus_map.cpp src/core/io_manager.cpp src/algo/validator.cpp src/algo/routing_heuristics.cpp src/algo/alns.cpp src/algo/planner.cpp src/server/json_codec.cpp src/server/http_server.cpp src/main.cpp -o build/campus_courier.exe -lws2_32 -lshell32
.\build\campus_courier.exe
```

**Linux / macOS**：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/campus_courier
```

启动成功后会自动打开浏览器；如未自动打开，请手动访问：

```text
http://127.0.0.1:8080/
```

在终端按 `Ctrl + C` 或直接关闭终端窗口即可停止服务。

---

## 三、基本使用指南

1. **选择或导入包裹数据**  
   左侧「包裹数据场景」内置了 `01_国培派送.txt` ~ `15_晚高峰压测.txt` 共 15 组测试集，也支持点击 **「导入 .txt」** 上传自定义文件（同时兼容中文格式和数字编码格式）：
   ```text
   # 编号  快递中心(0=国培/1=启智)  类型(0=派送/1=揽收)  时间  站点(2~23)  是否完成(0/1)
   0 0 0 0720 2 0
   1 国培中心 派送 08:15 崇实园 否
   ```
2. **开始路径规划与动画播放**  
   切换数据集时会自动匹配推荐发车班次，点击 **「开始路径规划」** 后即可查看双车沿校园真实道路行驶的动画、逐站时刻表，以及同步联动的载重/电量曲线。
3. **算法对比与动态路况**  
   - 可在左侧切换「三算法对比（贪心 / CW+2Opt / ALNS）」及多目标策略（综合均衡 / 最短里程 / 最短耗时 / 最低耗电）；
   - 点击「动态交通事件」预设或直接点击地图上的路段，即可模拟施工封路或高峰拥堵并实时重算绕行路线；
   - 顶部支持切换**手绘立体图 / 极简平面图**，以及一键执行「15 组审计」与「导出报告」。
4. **未完成包裹结转续跑**  
   若当前班次存在超载、低电或晚于发车时间的未完成包裹，点击 **「一键载入未完成结转并续跑」** 即可自动推进到下一班次继续配送。
