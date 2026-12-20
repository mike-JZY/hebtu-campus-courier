<#
.SYNOPSIS
    河北师范大学校园无人驾驶快递车路线规划系统 — 本地开发与一键运行工具包。
.DESCRIPTION
    支持子命令：
      start [port]  智能检测源码变更（必要时自动重编译）并启动可视化系统（默认命令）
      build         严格模式（-Wall -Wextra -Wpedantic）全量编译主程序与测试程序
      test          智能编译并运行全量 6 大测试套件 + 15 组场景独立约束审计
      check         四层架构依赖检查 + 前端 ES 模块语法体检
      clean         清理 build/ 与 data/output/ 临时产物（保留 .gitkeep）
      help          查看全部命令用法说明
#>

param(
    [Parameter(Position = 0)]
    [string]$Command = "start",

    [Parameter(Position = 1, ValueFromRemainingArguments = $true)]
    [string[]]$ExtraArgs
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

# 统一控制台输出为 UTF-8，确保中文日志在 CMD 与 PowerShell 下都不乱码
try {
    $OutputEncoding = [System.Text.UTF8Encoding]::new($false)
    [Console]::OutputEncoding = $OutputEncoding
} catch {}

$ProjectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BuildDir    = Join-Path $ProjectRoot "build"
$MainExe     = Join-Path $BuildDir "campus_courier.exe"
$TestExe     = Join-Path $BuildDir "test_campus_courier.exe"

$CoreAndAlgoSources = @(
    "src/core/campus_map.cpp",
    "src/core/io_manager.cpp",
    "src/algo/validator.cpp",
    "src/algo/routing_heuristics.cpp",
    "src/algo/alns.cpp",
    "src/algo/planner.cpp"
)

$MainSources = $CoreAndAlgoSources + @(
    "src/server/json_codec.cpp",
    "src/server/http_server.cpp",
    "src/main.cpp"
)

$TestSources = $CoreAndAlgoSources + @(
    "src/server/json_codec.cpp",
    "tests/test_core.cpp"
)

function Write-Info([string]$Msg) { Write-Host "[courier] $Msg" -ForegroundColor Cyan }
function Write-Ok([string]$Msg)   { Write-Host "[  OK   ] $Msg" -ForegroundColor Green }
function Write-Warn([string]$Msg) { Write-Host "[ WARN  ] $Msg" -ForegroundColor Yellow }
function Write-Err([string]$Msg)  { Write-Host "[ ERROR ] $Msg" -ForegroundColor Red }

function Assert-Compiler {
    if (-not (Get-Command "g++" -ErrorAction SilentlyContinue)) {
        Write-Err "未检测到 g++ 编译器，请先安装 MinGW-w64 并将其 bin 目录加入 PATH。"
        exit 1
    }
}

function Test-NeedsRebuild([string]$TargetExe, [bool]$IncludeTests = $false) {
    if (-not (Test-Path $TargetExe)) { return $true }
    $exeTime = (Get-Item $TargetExe).LastWriteTimeUtc
    $watchDirs = @(
        (Join-Path $ProjectRoot "include"),
        (Join-Path $ProjectRoot "src")
    )
    if ($IncludeTests) {
        $watchDirs += (Join-Path $ProjectRoot "tests")
    }
    foreach ($dir in $watchDirs) {
        $newer = Get-ChildItem -Path $dir -Recurse -File -Include *.hpp,*.cpp |
            Where-Object { $_.LastWriteTimeUtc -gt $exeTime } |
            Select-Object -First 1
        if ($newer) { return $true }
    }
    return $false
}

function Stop-RunningMainIfAny {
    $running = Get-Process -Name "campus_courier" -ErrorAction SilentlyContinue
    if ($running) {
        Write-Warn "检测到已有运行中的 campus_courier.exe（PID: $($running.Id -join ', ')），正在安全关闭以更新程序..."
        $running | Stop-Process -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 300
    }
}

function Invoke-BuildMain {
    Assert-Compiler
    New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
    Stop-RunningMainIfAny

    Write-Info "正在编译主程序 build/campus_courier.exe（ISO C++17 -O2 -Wall -Wextra -Wpedantic）..."
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    Push-Location $ProjectRoot
    try {
        $argsList = @("-std=c++17", "-O2", "-Wall", "-Wextra", "-Wpedantic",
                      "-static", "-static-libgcc", "-static-libstdc++", "-Iinclude") +
                    $MainSources + @("-o", "build/campus_courier.exe", "-lws2_32", "-lshell32")
        & g++ @argsList
        if ($LASTEXITCODE -ne 0) {
            Write-Err "主程序编译失败（退出码 $LASTEXITCODE）。若提示 Permission denied，请先关闭已打开的 campus_courier.exe 窗口。"
            exit $LASTEXITCODE
        }
    } finally {
        Pop-Location
    }
    $sw.Stop()
    $kb = [Math]::Round((Get-Item $MainExe).Length / 1KB, 1)
    Write-Ok ("主程序编译成功：{0}（{1} KB，耗时 {2:N1}s）" -f $MainExe, $kb, $sw.Elapsed.TotalSeconds)
}

function Invoke-BuildTest {
    Assert-Compiler
    New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

    Write-Info "正在编译测试与审计程序 build/test_campus_courier.exe..."
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    Push-Location $ProjectRoot
    try {
        $argsList = @("-std=c++17", "-O2", "-Wall", "-Wextra", "-Wpedantic",
                      "-static", "-static-libgcc", "-static-libstdc++", "-Iinclude") +
                    $TestSources + @("-o", "build/test_campus_courier.exe")
        & g++ @argsList
        if ($LASTEXITCODE -ne 0) {
            Write-Err "测试程序编译失败（退出码 $LASTEXITCODE）。"
            exit $LASTEXITCODE
        }
    } finally {
        Pop-Location
    }
    $sw.Stop()
    $kb = [Math]::Round((Get-Item $TestExe).Length / 1KB, 1)
    Write-Ok ("测试程序编译成功：{0}（{1} KB，耗时 {2:N1}s）" -f $TestExe, $kb, $sw.Elapsed.TotalSeconds)
}

function Invoke-Start {
    if (Test-NeedsRebuild -TargetExe $MainExe -IncludeTests:$false) {
        Invoke-BuildMain
    } else {
        Write-Ok "源码无新改动，直接复用现有 build/campus_courier.exe。"
    }

    $runArgs = @()
    if ($ExtraArgs -and $ExtraArgs.Count -gt 0) {
        if ($ExtraArgs[0] -match '^\d+$') {
            $runArgs += @("--port", $ExtraArgs[0])
            if ($ExtraArgs.Count -gt 1) { $runArgs += $ExtraArgs[1..($ExtraArgs.Count - 1)] }
        } else {
            $runArgs += $ExtraArgs
        }
    }

    Write-Info "启动校园无人驾驶快递车路线规划系统（按 Ctrl+C 停止服务）..."
    Push-Location $ProjectRoot
    try {
        & $MainExe @runArgs
        exit $LASTEXITCODE
    } finally {
        Pop-Location
    }
}

function Invoke-Test {
    if (Test-NeedsRebuild -TargetExe $TestExe -IncludeTests:$true) {
        Invoke-BuildTest
    } else {
        Write-Ok "源码无新改动，直接运行现有 build/test_campus_courier.exe。"
    }
    Write-Info "执行 6 大自动化测试与全量 15 组数据集约束审计..."
    Push-Location $ProjectRoot
    try {
        & $TestExe
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    } finally {
        Pop-Location
    }
}

function Invoke-Check {
    Write-Info "1/3 检查编译器环境..."
    Assert-Compiler
    $gxxVer = (& g++ --version | Select-Object -First 1)
    Write-Ok "编译器就绪：$gxxVer"

    Write-Info "2/3 校验 C++ 四层架构单向依赖（ds <- core <- algo <- server）..."
    $layerRank = @{ ds = 1; core = 2; algo = 3; server = 4 }
    $missing = 0
    $upward = 0
    $cppFiles = Get-ChildItem -Path (Join-Path $ProjectRoot "include"),(Join-Path $ProjectRoot "src"),(Join-Path $ProjectRoot "tests") -Recurse -File -Include *.hpp,*.cpp
    foreach ($f in $cppFiles) {
        $rel = $f.FullName.Substring($ProjectRoot.Length + 1).Replace('\', '/')
        $srcLayer = $null
        if ($rel -match '^(?:include/courier|src)/(ds|core|algo|server)/') {
            $srcLayer = $Matches[1]
        }
        $content = Get-Content -Raw -Encoding UTF8 $f.FullName
        foreach ($m in [regex]::Matches($content, '#include\s+"courier/([^"]+)"')) {
            $incRel = $m.Groups[1].Value
            $targetPath = Join-Path $ProjectRoot ("include\courier\" + $incRel.Replace('/', '\'))
            if (-not (Test-Path $targetPath)) {
                Write-Err "头文件缺失：$rel -> courier/$incRel"
                $missing++
            }
            $tLayer = ($incRel -split '/')[0]
            if ($srcLayer -and $layerRank.ContainsKey($tLayer) -and $layerRank[$tLayer] -gt $layerRank[$srcLayer]) {
                Write-Err "跨层逆向依赖：$rel ($srcLayer) -> courier/$incRel ($tLayer)"
                $upward++
            }
        }
    }
    if ($missing -gt 0 -or $upward -gt 0) {
        Write-Err "架构校验失败（缺失 $missing 处，逆向依赖 $upward 处）。"
        exit 1
    }
    Write-Ok "四层单向架构校验通过（缺失=0，逆向依赖=0）。"

    Write-Info "3/3 检查前端原生 ES 模块语法..."
    if (Get-Command "node" -ErrorAction SilentlyContinue) {
        $jsFiles = Get-ChildItem -Path (Join-Path $ProjectRoot "web\js") -File -Filter *.js
        foreach ($jf in $jsFiles) {
            Get-Content -Raw -Encoding UTF8 $jf.FullName | & node --input-type=module --check
            if ($LASTEXITCODE -ne 0) {
                Write-Err "ES 模块语法错误：$($jf.Name)"
                exit 1
            }
        }
        Write-Ok "前端 $($jsFiles.Count) 个 ES 模块语法全部通过。"
    } else {
        Write-Warn "未检测到 node，跳过前端 JS 静态语法检查（不影响 C++ 主程序运行）。"
    }
}

function Invoke-Clean {
    Write-Info "清理构建产物与临时导出文件..."
    if (Test-Path $BuildDir) {
        Get-ChildItem -Path $BuildDir -File -Filter *.exe | ForEach-Object {
            try { Remove-Item $_.FullName -Force } catch { Write-Warn "无法删除 $($_.Name)（可能正在运行）" }
        }
    }
    $outDir = Join-Path $ProjectRoot "data\output"
    if (Test-Path $outDir) {
        Get-ChildItem -Path $outDir -File | Where-Object { $_.Name -ne ".gitkeep" } | ForEach-Object {
            Remove-Item $_.FullName -Force
        }
    }
    Write-Ok "清理完成（已保留 data/output/.gitkeep）。"
}

function Show-Help {
    Write-Host ""
    Write-Host "河北师范大学 · 校园无人驾驶快递车路线规划系统 — 开发工具包" -ForegroundColor Cyan
    Write-Host "================================================================" -ForegroundColor DarkGray
    Write-Host "  run                智能增量编译并启动系统（自动打开浏览器）"
    Write-Host "  run start 8088     指定端口 8088 启动系统"
    Write-Host "  run build          严格模式全量编译主程序 + 测试程序"
    Write-Host "  run test           运行 6 大自动化测试 + 15 组场景独立审计"
    Write-Host "  run check          校验四层架构单向依赖 + 前端 ES 模块语法"
    Write-Host "  run clean          清理 build/*.exe 与 data/output/ 临时文件"
    Write-Host "  run help           显示本帮助信息"
    Write-Host ""
}

switch ($Command.ToLowerInvariant()) {
    "start" { Invoke-Start }
    "run"   { Invoke-Start }
    "build" { Invoke-BuildMain; Invoke-BuildTest }
    "test"  { Invoke-Test }
    "check" { Invoke-Check }
    "clean" { Invoke-Clean }
    "help"  { Show-Help }
    "-h"    { Show-Help }
    "--help"{ Show-Help }
    default {
        Write-Err "未知命令：$Command"
        Show-Help
        exit 1
    }
}
