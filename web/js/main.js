/**
 * @file web/js/main.js
 * @brief 前端总控入口模块：编排数据初始化、路径规划调度、动态交通控制与全量 UI 事件绑定。
 *
 * 模块依赖拓扑（严格单向无环）：
 *   main.js ──▶ api.js（共享状态 + REST 通信）
 *          ├──▶ charts.js（KPI / SVG 曲线 / 算法对比 / A* 表 / 时刻表）
 *          └──▶ map_renderer.js（双底图 / Canvas 五层动画 / 地图鼠标交互）
 */

import { state, showToast, apiGet, apiPost } from './api.js';
import {
  renderCarryoverNotice,
  renderKpis,
  renderTelemetryCharts,
  renderAlgoCard,
  renderAstarTable,
  renderTripTable,
} from './charts.js';
import {
  initMapImages,
  syncCanvasSizeForMap,
  rebuildWaveSelector,
  setScope,
  syncSlider,
  drawFrame,
  startAnimationLoop,
  bindMapInteractions,
} from './map_renderer.js';

// ==================== 数据集清单与包裹文本管理 ====================

/** 将 15 组内置测试集填充到左侧下拉菜单，默认选中双车均衡场景 test_03。 */
function populateDatasets() {
  const sel = document.getElementById('datasetSelect');
  sel.innerHTML = state.tests.map(t =>
    `<option value="${t.filename}">${t.filename} (${t.pending_count}件 · ${t.active_stations}站)</option>`
  ).join('');
  const def = state.tests.find(t => t.filename.includes('test_03_dual_balanced'));
  if (def) sel.value = def.filename;
  updateDatasetDesc();
}

/** 刷新当前选中测试集的中文描述与双中心派送/揽收统计摘要。 */
function updateDatasetDesc() {
  const fname = document.getElementById('datasetSelect').value;
  const item = state.tests.find(t => t.filename === fname);
  const el = document.getElementById('datasetDesc');
  if (!item) { el.textContent = ''; return; }
  el.textContent = `${item.description} | 国培(送${item.guopei_delivery}/揽${item.guopei_pickup}) · 启智(送${item.qizhi_delivery}/揽${item.qizhi_pickup})`;
}

/** 向后端请求当前选中测试集的原始文本内容，填入在线文本编辑器。 */
async function loadSelectedTestText() {
  const fname = document.getElementById('datasetSelect').value;
  if (!fname) return;
  try {
    const res = await apiGet(`/api/test_content?file=${encodeURIComponent(fname)}`);
    document.getElementById('parcelText').value = res.content || '';
  } catch (_) {}
}

// ==================== 动态交通事件面板 ====================

/** 渲染动态封路/拥堵快捷预设按钮并绑定点击切换逻辑。 */
function renderRoadPresets() {
  const box = document.getElementById('presetBtns');
  const active = state.mapData ? state.mapData.active_preset : 'none';
  const items = [{ id: 'none', name: '恢复正常通行' }, ...(state.mapData.road_presets || [])];
  box.innerHTML = items.map(p =>
    `<button type="button" class="preset-btn ${active === p.id ? 'active' : ''}" data-preset="${p.id}">${p.name}</button>`
  ).join('');

  box.querySelectorAll('.preset-btn').forEach(btn => {
    btn.onclick = async () => {
      try {
        const res = await apiPost('/api/road_events', { preset: btn.dataset.preset });
        state.mapData = res.map;
        renderRoadPresets();
        renderAstarTable(state.mapData.pathfinding_benchmark);
        updateRoadStatus();
        showToast(`已切换交通场景：${btn.textContent}，正在重新规划路线...`, 'ok');
        await runPlan();
      } catch (err) {
        showToast(`切换交通事件失败: ${err.message}`, 'err');
      }
    };
  });
  updateRoadStatus();
}

/** 刷新侧栏底部的封路/拥堵路段计数状态文案。 */
function updateRoadStatus() {
  const blocked = state.mapData.edges.filter(e => e.blocked).length;
  const congested = state.mapData.edges.filter(e => e.congested).length;
  const el = document.getElementById('roadStatusText');
  if (blocked === 0 && congested === 0) {
    el.textContent = '当前状态：全校道路正常通行（可在上方开启“地图点击道路”自由测试封路/拥堵）。';
  } else {
    el.textContent = `当前生效：封路 ${blocked} 段，拥堵 ${congested} 段（通行代价 ×${state.mapData.congestion_factor}），24×24 最短路已重算。`;
  }
}

// ==================== 核心路径规划调用 ====================

/** 点击时刻表某趟行程标签时，同步定位上方地图动画到该趟所属波次并聚焦高亮。 */
function handleTripFocus(trip) {
  const key = `${trip.slot_label}_w${trip.wave_in_slot}`;
  document.getElementById('waveSelect').value = key;
  setScope(key);
  drawFrame();
}

/** 根据播放状态刷新播放/暂停按钮的矢量图标与无障碍状态。 */
function renderPlayBtn() {
  const btn = document.getElementById('btnPlay');
  if (!btn) return;
  const icon = state.playing
    ? '<svg class="ico sm" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><rect x="6" y="4" width="4" height="16"/><rect x="14" y="4" width="4" height="16"/></svg>'
    : '<svg class="ico sm" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><polygon points="6 4 20 12 6 20 6 4"/></svg>';
  btn.innerHTML = `${icon}<span>${state.playing ? '暂停' : '播放'}</span>`;
  btn.setAttribute('aria-pressed', String(state.playing));
}

/** 收集左侧全部调度与物理参数，调用 C++17 核心 /api/plan 接口并刷新全页面各模块视图。 */
async function runPlan() {
  const btn = document.getElementById('btnRunPlan');
  const defaultRunHtml = '<svg class="ico" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><polygon points="6 3 20 12 6 21 6 3"/></svg><span>开始路径规划</span>';
  btn.disabled = true;
  btn.textContent = 'C++17 引擎计算中...';
  try {
    const useCustom = document.getElementById('chkUseCustom').checked;
    const payload = {
      file: document.getElementById('datasetSelect').value,
      custom_text: useCustom ? document.getElementById('parcelText').value : '',
      source_name: useCustom ? 'custom_input.txt' : document.getElementById('datasetSelect').value,
      mode: document.getElementById('modeSelect').value,
      slot_index: Number(document.getElementById('slotSelect').value),
      algorithm: document.getElementById('algoSelect').value,
      objective_mode: document.getElementById('objSelect').value,
      speed_mps: Number(document.getElementById('speedInput').value) || 4.0,
      alns_iterations: Number(document.getElementById('alnsIterInput').value) || 55,
      initial_battery_xiaoshi: Number(document.getElementById('batSInput').value) || 100,
      initial_battery_xiaofan: Number(document.getElementById('batFInput').value) || 100,
      initial_depot_xiaoshi: Number(document.getElementById('depotSSelect').value),
      initial_depot_xiaofan: Number(document.getElementById('depotFSelect').value),
      save_carryover: document.getElementById('chkSaveCarryover').checked,
    };

    state.planData = await apiPost('/api/plan', payload);
    const depotName = id => (id === 0 ? '国培中心' : '启智园');
    document.getElementById('hudSTitle').textContent = `小食 · ${depotName(state.planData.config.initial_depot_xiaoshi)}`;
    document.getElementById('hudFTitle').textContent = `小饭 · ${depotName(state.planData.config.initial_depot_xiaofan)}`;

    // 分模块依次刷新 KPI、遥测双图、算法对比、A* 表格、波次下拉与结转提示
    renderKpis();
    renderTelemetryCharts();
    renderAlgoCard();
    renderAstarTable(state.planData.pathfinding_benchmark);
    rebuildWaveSelector();
    renderCarryoverNotice();

    if (state.planData.trips.length) {
      renderTripTable(state.planData.trips[0].trip_index, handleTripFocus);
    } else {
      renderTripTable(-1, handleTripFocus);
    }
    setScope('ALL');

    const wTag = document.getElementById('warningTag');
    wTag.textContent = state.planData.warnings && state.planData.warnings.length
      ? `解析跳过 ${state.planData.warnings.length} 行异常记录` : '';
  } catch (err) {
    showToast(`规划执行失败: ${err.message}`, 'err');
  } finally {
    btn.disabled = false;
    btn.innerHTML = defaultRunHtml;
  }
}

// ==================== 全量 UI 控件事件绑定 ====================

/** 联动“调度模式”与“发车班次”下拉框：全天四班次模式下禁用单班次选择。 */
function syncModeSlotState() {
  document.getElementById('slotSelect').disabled =
    document.getElementById('modeSelect').value === 'full_day';
}

function bindUiEvents() {
  // 1) 数据集与文本编辑器事件
  document.getElementById('datasetSelect').onchange = async () => {
    updateDatasetDesc();
    document.getElementById('chkUseCustom').checked = false;
    await loadSelectedTestText();
  };
  document.getElementById('btnToggleEditor').onclick = () => {
    document.getElementById('editorBox').classList.toggle('hidden');
  };
  document.getElementById('btnResetText').onclick = async () => {
    await loadSelectedTestText();
    document.getElementById('chkUseCustom').checked = false;
  };
  document.getElementById('fileUpload').onchange = e => {
    const f = e.target.files && e.target.files[0];
    if (!f) return;
    const reader = new FileReader();
    reader.onload = () => {
      document.getElementById('parcelText').value = String(reader.result || '');
      document.getElementById('editorBox').classList.remove('hidden');
      document.getElementById('chkUseCustom').checked = true;
      showToast(`已导入本地文件：${f.name}，点击“开始路径规划”即可运行`, 'ok');
    };
    reader.readAsText(f, 'utf-8');
  };
  document.getElementById('btnRunCarryover').onclick = async () => {
    if (!state.planData || !state.planData.uncompleted_text) return;
    document.getElementById('parcelText').value =
      `# 未完成包裹结转续跑（来源：${state.planData.source_name}）\n` + state.planData.uncompleted_text;
    document.getElementById('editorBox').classList.remove('hidden');
    document.getElementById('chkUseCustom').checked = true;
    showToast('已一键载入未完成结转包裹，正在续跑下一趟...', 'ok');
    await runPlan();
  };

  // 2) 规划与调度模式控制
  document.getElementById('btnRunPlan').onclick = runPlan;
  document.getElementById('modeSelect').onchange = syncModeSlotState;
  syncModeSlotState();

  // 3) 地图播放控制栏与图层开关
  renderPlayBtn();
  document.getElementById('btnPlay').onclick = () => {
    state.playing = !state.playing;
    renderPlayBtn();
  };
  document.getElementById('btnRestart').onclick = () => {
    state.curTime = state.tMin;
    state.playing = true;
    renderPlayBtn();
    syncSlider();
    drawFrame();
  };
  document.getElementById('waveSelect').onchange = e => setScope(e.target.value);
  document.getElementById('timeSlider').oninput = e => {
    const r = Number(e.target.value) / 1000;
    state.curTime = state.tMin + r * (state.tMax - state.tMin);
    syncSlider();
    drawFrame();
  };
  ['chkRoads', 'chkRoutes', 'chkLabels'].forEach(id => {
    document.getElementById(id).onchange = drawFrame;
  });
  document.getElementById('mapStyleSelect').onchange = e => {
    state.mapStyle = e.target.value;
    syncCanvasSizeForMap();
    drawFrame();
  };

  // 4) 左侧控制舱折叠开关 + 底部悬浮导航触发上滑液态玻璃分析窗
  const dockToggleBtn = document.getElementById('btnToggleDock');
  const controlDock = document.getElementById('controlDock');
  const spatialApp = document.getElementById('spatialApp');
  if (dockToggleBtn && controlDock && spatialApp) {
    dockToggleBtn.onclick = () => {
      const collapsed = controlDock.classList.toggle('collapsed');
      spatialApp.classList.toggle('dock-collapsed', collapsed);
      dockToggleBtn.classList.toggle('active', !collapsed);
      dockToggleBtn.setAttribute('aria-expanded', String(!collapsed));
    };
  }

  const workbenchSheet = document.getElementById('workbenchCard');
  function collapseWorkbenchSheet() {
    if (!workbenchSheet) return;
    workbenchSheet.classList.add('collapsed');
    workbenchSheet.classList.remove('tiled-all');
    document.querySelectorAll('#wbTabs .wb-tab').forEach(b => {
      b.classList.remove('active');
      b.setAttribute('aria-selected', 'false');
    });
    const tileBtn = document.getElementById('btnTileAll');
    if (tileBtn) {
      tileBtn.classList.remove('active');
      const sp = tileBtn.querySelector('span');
      if (sp) sp.textContent = '平铺全部面板';
    }
  }

  document.querySelectorAll('#wbTabs .wb-tab').forEach(btn => {
    btn.onclick = () => {
      const target = btn.dataset.panel;
      const isAlreadyOpen = !workbenchSheet.classList.contains('collapsed');
      const isSameActive = btn.classList.contains('active') && !workbenchSheet.classList.contains('tiled-all');
      // 再次点击当前已激活标签时平滑收起分析窗，回到全屏沉浸地图视图
      if (isAlreadyOpen && isSameActive) {
        collapseWorkbenchSheet();
        return;
      }
      workbenchSheet.classList.remove('collapsed');
      workbenchSheet.classList.remove('tiled-all');
      const tileBtn = document.getElementById('btnTileAll');
      if (tileBtn) {
        tileBtn.classList.remove('active');
        const sp = tileBtn.querySelector('span');
        if (sp) sp.textContent = '平铺全部面板';
      }
      document.querySelectorAll('#wbTabs .wb-tab').forEach(b => {
        const isAct = b === btn;
        b.classList.toggle('active', isAct);
        b.setAttribute('aria-selected', String(isAct));
      });
      document.querySelectorAll('#wbBody .wb-panel').forEach(p => p.classList.toggle('active', p.dataset.panel === target));
    };
  });

  const closeSheetBtn = document.getElementById('btnCloseSheet');
  if (closeSheetBtn) {
    closeSheetBtn.onclick = collapseWorkbenchSheet;
  }

  document.getElementById('btnTileAll').onclick = () => {
    const btn = document.getElementById('btnTileAll');
    workbenchSheet.classList.remove('collapsed');
    const tiled = workbenchSheet.classList.toggle('tiled-all');
    btn.classList.toggle('active', tiled);
    const span = btn.querySelector('span');
    if (span) span.textContent = tiled ? '返回单页视图' : '平铺全部面板';
    else btn.textContent = tiled ? '返回单页视图' : '平铺全部面板';
  };

  // 5) 全量 15 组审计弹窗、浅色/深色主题切换、键盘快捷键与 Markdown 报告下载
  function closeBenchModal() {
    const modal = document.getElementById('benchModal');
    if (!modal.classList.contains('hidden')) {
      modal.classList.add('hidden');
      document.getElementById('btnBenchmarkAll').focus();
    }
  }

  document.getElementById('btnBenchmarkAll').onclick = async () => {
    const modal = document.getElementById('benchModal');
    const body = document.getElementById('benchBody');
    modal.classList.remove('hidden');
    body.innerHTML = '<div style="padding:20px;text-align:center;">C++17 核心正在高速批处理 15 组测试集并执行独立约束审计...</div>';
    try {
      const res = await apiPost('/api/benchmark_all', {});
      const t = res.totals;
      const roadNote = (t.blocked_count || t.congested_count)
        ? `（当前路网事件：封路 ${t.blocked_count} 段 / 拥堵 ${t.congested_count} 段）`
        : '（全校道路正常通行）';
      const fmtSign = v => `${v >= 0 ? '+' : ''}${v}`;
      let html = `<div class="bench-summary">
        <b>全量 15 组测试集审计完成 ${roadNote}：</b>独立约束审计总违规 <b>${t.violations}</b> 次 |
        ALNS 相对贪心总计节距 <b>${fmtSign(t.saved_pct)}%</b>（${t.greedy_m}m → ${t.alns_m}m，较 CW+2Opt 进一步节省 <b>${fmtSign(t.alns_vs_cw_m)}m</b>）
      </div>`;
      html += `<table><thead><tr>
        <th>测试数据集</th><th class="num">件数</th><th class="num">贪心(m)</th><th class="num">CW+2Opt(m)</th>
        <th class="num">ALNS(m)</th><th class="num">ALNS节距</th><th class="num">趟数</th><th>约束审计</th>
      </tr></thead><tbody>`;
      res.rows.forEach(r => {
        const col = r.saved_pct >= 0 ? 'var(--green)' : 'var(--red)';
        html += `<tr>
          <td>${r.filename}</td><td class="num">${r.count}</td><td class="num">${r.greedy_m}</td>
          <td class="num">${r.cw_m}</td><td class="num"><b>${r.alns_m}</b></td>
          <td class="num" style="color:${col};font-weight:700;">${fmtSign(r.saved_pct)}%</td>
          <td class="num">${r.trips}</td>
          <td><span class="pill ${r.violations === 0 ? 'ok' : 'err'}">${r.violations === 0 ? 'PASS (0违规)' : 'FAIL'}</span></td>
        </tr>`;
      });
      html += '</tbody></table>';
      body.innerHTML = html;
    } catch (err) {
      body.innerHTML = `<div style="color:var(--red);">批处理审计失败: ${err.message}</div>`;
    }
    document.getElementById('btnCloseBench').focus();
  };
  document.getElementById('btnCloseBench').onclick = closeBenchModal;
  document.getElementById('benchModal').addEventListener('click', e => {
    if (e.target.id === 'benchModal') closeBenchModal();
  });

  const themeBtn = document.getElementById('btnThemeToggle');
  if (themeBtn) {
    const syncThemeAria = () => {
      themeBtn.setAttribute('aria-pressed', String(document.documentElement.getAttribute('data-theme') === 'dark'));
    };
    syncThemeAria();
    themeBtn.onclick = () => {
      const isDark = document.documentElement.getAttribute('data-theme') === 'dark';
      if (isDark) document.documentElement.removeAttribute('data-theme');
      else document.documentElement.setAttribute('data-theme', 'dark');
      syncThemeAria();
      try { localStorage.setItem('cc_theme', isDark ? 'light' : 'dark'); } catch (_) {}
      if (state.planData) {
        renderTelemetryCharts();
        renderAlgoCard();
      }
      drawFrame();
      showToast(isDark ? '已切换至浅色液态玻璃主题' : '已切换至深邃暗夜玻璃主题', 'ok');
    };
  }

  document.addEventListener('keydown', e => {
    if (e.key === 'Escape') {
      const modal = document.getElementById('benchModal');
      if (modal && !modal.classList.contains('hidden')) {
        closeBenchModal();
      } else {
        collapseWorkbenchSheet();
      }
      return;
    }
    if (e.code === 'Space') {
      const tag = (document.activeElement && document.activeElement.tagName || '').toLowerCase();
      if (['input', 'textarea', 'select', 'button'].includes(tag)) return;
      e.preventDefault();
      state.playing = !state.playing;
      renderPlayBtn();
    }
  });
  document.getElementById('btnExportMd').onclick = async () => {
    try {
      const res = await apiPost('/api/export_md', {});
      showToast(`Markdown 实验报告已保存至：${res.filepath}，并开始下载`, 'ok');
      const a = document.createElement('a');
      a.href = '/api/download_report';
      a.download = 'campus_courier_report.md';
      document.body.appendChild(a);
      a.click();
      a.remove();
    } catch (err) {
      showToast(`导出失败: ${err.message}`, 'err');
    }
  };

  // 6) 绑定地图点击封路与悬停提示（路网更新后刷新预设状态、A* 表并重跑规划）
  bindMapInteractions(async () => {
    renderRoadPresets();
    renderAstarTable(state.mapData.pathfinding_benchmark);
    await runPlan();
  });
}

// ==================== 应用启动主流程 ====================

async function initApp() {
  initMapImages();
  bindUiEvents();
  startAnimationLoop();

  try {
    const init = await apiGet('/api/init');
    state.mapData = init.map;
    state.tests = init.tests || [];
    populateDatasets();
    renderRoadPresets();
    renderAstarTable(state.mapData.pathfinding_benchmark);
    await loadSelectedTestText();
    await runPlan();
  } catch (err) {
    showToast(`初始化失败: ${err.message}`, 'err');
  }
}

initApp();
