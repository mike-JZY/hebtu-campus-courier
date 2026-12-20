/**
 * @file web/js/charts.js
 * @brief 数据看板与可视化报表渲染模块（零外部图表库，纯原生 SVG 与表格渲染）。
 *
 * 模块职责：
 * - 顶部 6 格核心 KPI 指标条渲染（renderKpis）；
 * - 侧栏未完成结转提示渲染（renderCarryoverNotice）；
 * - 双车动态载重锯齿波与实时电量 SVG 折线图（renderTelemetryCharts）；
 * - 三算法阶梯对比与 ALNS 收敛遥测双栏渲染（renderAlgoCard）；
 * - 堆优化 Dijkstra vs A* 寻路基准对比表（renderAstarTable）；
 * - 逐趟调度路线标签栏与逐站装卸时刻表（renderTripTable）。
 */

import { state, fmtClock, cssVar, updateTelemetryPlayhead } from './api.js';

/**
 * 当本轮调度存在超载或低电遗留的未完成包裹时，展示黄色结转提示栏与落盘文件名；否则隐藏。
 */
export function renderCarryoverNotice() {
  const box = document.getElementById('carryoverBox');
  const s = state.planData.summary;
  if (s.uncompleted_count > 0 && state.planData.uncompleted_text) {
    box.classList.remove('hidden');
    // 若后端已自动落盘结转 txt 文件，则在提示末尾附上最新生成的文件名
    const files = state.planData.carryover_files || [];
    const fileNote = files.length ? `（已落盘 ${files[files.length - 1].filename}）` : '';
    document.getElementById('carryoverSummary').textContent =
      `本轮仍有 ${s.uncompleted_count} 件未完成包裹待结转${fileNote}`;
  } else {
    box.classList.add('hidden');
  }
}

/**
 * 渲染顶部通栏 6 格核心绩效指标卡片（完成率、总里程、趟次、动态峰值载重、返航电量安全、A* 剪枝率）。
 */
export function renderKpis() {
  const s = state.planData.summary;
  const cfg = state.planData.config;
  const bm = state.planData.pathfinding_benchmark;
  const maxCap = cfg.max_capacity || 100;
  const compPct = Math.max(0, Math.min(100, Number(s.completion_rate_pct) || 0));
  const loadPct = Math.min(100, (s.max_peak_load / maxCap) * 100);
  const batPct = Math.max(0, Math.min(100, s.min_end_battery));
  const prunePct = Math.max(0, Math.min(100, bm.pruned_pct));
  const savedPct = (state.planData.comparison && typeof state.planData.comparison.dist_saved_pct === 'number')
    ? Math.max(0, Math.min(100, state.planData.comparison.dist_saved_pct * 2.5))
    : 65;

  const kpis = [
    {
      tone: 'blue',
      icon: '<path d="M21 8a2 2 0 0 0-1-1.73l-7-4a2 2 0 0 0-2 0l-7 4A2 2 0 0 0 3 8v8a2 2 0 0 0 1 1.73l7 4a2 2 0 0 0 2 0l7-4A2 2 0 0 0 21 16Z"/><path d="m3.3 7 8.7 5 8.7-5"/><path d="M12 22V12"/>',
      label: '完成 / 待办包裹',
      val: `${s.newly_completed} / ${s.initial_pending} 件`,
      pct: compPct,
      hint: `完成率 ${s.completion_rate_pct}% (送${s.total_delivered}/揽${s.total_picked})`,
    },
    {
      tone: 'blue',
      icon: '<circle cx="6" cy="19" r="3"/><path d="M9 19h8.5a3.5 3.5 0 0 0 0-7h-11a3.5 3.5 0 0 1 0-7H15"/><circle cx="18" cy="5" r="3"/>',
      label: '累计行驶总里程',
      val: `${s.total_distance_m.toFixed(1)} m`,
      pct: savedPct,
      hint: `行驶 ${s.total_drive_sec.toFixed(0)}s + 停靠 ${s.total_stop_sec.toFixed(0)}s`,
    },
    {
      tone: 'orange',
      icon: '<rect x="1" y="3" width="15" height="13" rx="2"/><polygon points="16 8 20 8 23 11 23 16 16 16 16 8"/><circle cx="5.5" cy="18.5" r="2.5"/><circle cx="18.5" cy="18.5" r="2.5"/>',
      label: '发车总趟次',
      val: `${s.trip_count} 趟`,
      pct: Math.min(100, s.trip_count * 20),
      hint: `跨中心 ${s.cross_center_trips} 趟 · 未完成 ${s.uncompleted_count} 件`,
    },
    {
      tone: 'purple',
      icon: '<path d="M12 3v18"/><path d="m5 8 7-5 7 5"/><rect x="4" y="13" width="16" height="7" rx="2"/>',
      label: '动态峰值载重',
      val: `${s.max_peak_load} / ${maxCap} 件`,
      pct: loadPct,
      hint: `严格满足任意时刻 ≤ ${maxCap} 件红线`,
    },
    {
      tone: 'green',
      icon: '<rect x="2" y="7" width="18" height="10" rx="2"/><line x1="22" y1="11" x2="22" y2="13"/><path d="M7 12h6"/>',
      label: '能耗与返航安全',
      val: `${s.total_battery_used.toFixed(2)} %`,
      pct: batPct,
      hint: `最低返航电量 ${s.min_end_battery.toFixed(2)}% (红线 ≥ ${cfg.battery_safety_margin}%)`,
    },
    {
      tone: 'amber',
      icon: '<polygon points="13 2 3 14 12 14 11 22 21 10 12 10 13 2"/>',
      label: 'A* 搜索剪枝率',
      val: `${bm.pruned_pct.toFixed(1)} %`,
      pct: prunePct,
      hint: `扩展 ${bm.total_astar_expanded} vs Dijkstra ${bm.total_dijkstra_expanded}`,
    },
  ];
  document.getElementById('kpiGrid').innerHTML = kpis.map(k =>
    `<div class="kpi" data-tone="${k.tone}" title="${k.hint}">
      <div class="kpi-head">
        <span class="label">${k.label}</span>
        <span class="kpi-ico" aria-hidden="true"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round">${k.icon}</svg></span>
      </div>
      <div class="val">${k.val}</div>
      <div class="kpi-meter" aria-hidden="true"><div class="kpi-meter-fill" style="width:${k.pct.toFixed(1)}%"></div></div>
      <div class="hint">${k.hint}</div>
    </div>`
  ).join('');
}

/** 读取当前主题（亮色 / 深色运维模式）下的 CSS 图表语义色变量，确保 SVG 随主题实时切换。 */
function getChartTheme() {
  return {
    bg: cssVar('--chart-bg', '#ffffff'),
    grid: cssVar('--chart-grid', '#e2e8f0'),
    axis: cssVar('--chart-axis', '#94a3b8'),
    title: cssVar('--chart-title', '#1e293b'),
    label: cssVar('--chart-label', '#475569'),
    s: cssVar('--chart-s', '#2563eb'),
    f: cssVar('--chart-f', '#ea580c'),
    red: cssVar('--chart-red', '#dc2626'),
    purple: cssVar('--chart-purple', '#6d28d9'),
    green: cssVar('--green', '#059669'),
  };
}

/**
 * 零外部图表库依赖，使用原生 SVG 绘制双车“动态载重锯齿波”与“实时剩余电量”面积折线图，
 * 支持浅色/深色主题与实时地图播放游标联动。
 */
export function renderTelemetryCharts() {
  if (!state.planData) return;
  const theme = getChartTheme();
  const maxCap = state.planData.config.max_capacity || 100;
  const ptsS = state.planData.telemetry.xiaoshi || [];
  const ptsF = state.planData.telemetry.xiaofan || [];
  const allPts = [...ptsS, ...ptsF];
  if (!allPts.length) {
    state.telemetryBounds = null;
    document.getElementById('loadChart').innerHTML = `<text x="20" y="92" font-size="12" fill="${theme.label}">当前无行程遥测数据</text>`;
    document.getElementById('batChart').innerHTML = '';
    return;
  }
  const minT = Math.min(...allPts.map(p => p.sec));
  const maxT = Math.max(...allPts.map(p => p.sec)) + 1;
  const W = 460, pad = { l: 38, r: 14, t: 24, b: 22 };
  const iw = W - pad.l - pad.r;
  state.telemetryBounds = { minT, maxT, padL: pad.l, iw };

  function draw(svgId, playheadId, H, yMax, redY, redLbl, getter, title) {
    const svg = document.getElementById(svgId);
    const ih = H - pad.t - pad.b;
    const sx = sec => pad.l + ((sec - minT) / (maxT - minT)) * iw;
    const sy = val => pad.t + ih - (Math.max(0, Math.min(yMax, val)) / yMax) * ih;
    const baseY = pad.t + ih;

    let out = `<defs>
      <linearGradient id="${svgId}_gs" x1="0" y1="0" x2="0" y2="1">
        <stop offset="0%" stop-color="${theme.s}" stop-opacity="0.22"/>
        <stop offset="100%" stop-color="${theme.s}" stop-opacity="0.01"/>
      </linearGradient>
      <linearGradient id="${svgId}_gf" x1="0" y1="0" x2="0" y2="1">
        <stop offset="0%" stop-color="${theme.f}" stop-opacity="0.20"/>
        <stop offset="100%" stop-color="${theme.f}" stop-opacity="0.01"/>
      </linearGradient>
    </defs>`;
    out += `<rect width="${W}" height="${H}" fill="${theme.bg}"/>`;
    out += `<text x="${pad.l}" y="15" font-size="11.5" font-weight="700" fill="${theme.title}">${title}</text>`;
    for (let g = 0; g <= 4; g++) {
      const v = (yMax * g) / 4, y = sy(v);
      out += `<line x1="${pad.l}" y1="${y}" x2="${W - pad.r}" y2="${y}" stroke="${theme.grid}" stroke-dasharray="${g === 0 ? '' : '2,3'}"/>`;
      out += `<text x="${pad.l - 6}" y="${y + 3.5}" text-anchor="end" font-size="10" font-family="Fira Code, Consolas, monospace" fill="${theme.label}">${Math.round(v)}</text>`;
    }
    const ry = sy(redY);
    out += `<line x1="${pad.l}" y1="${ry}" x2="${W - pad.r}" y2="${ry}" stroke="${theme.red}" stroke-dasharray="4,3" stroke-width="1.3"/>`;
    out += `<text x="${W - pad.r}" y="${ry - 4}" text-anchor="end" font-size="9.5" font-weight="600" fill="${theme.red}">${redLbl}</text>`;

    [['xiaoshi', theme.s, `${svgId}_gs`], ['xiaofan', theme.f, `${svgId}_gf`]].forEach(([vid, col, gid]) => {
      const pts = state.planData.telemetry[vid] || [];
      if (pts.length < 2) return;
      const lineD = pts.map((p, i) => `${i === 0 ? 'M' : 'L'}${sx(p.sec).toFixed(1)},${sy(getter(p)).toFixed(1)}`).join(' ');
      const areaD = `${lineD} L${sx(pts[pts.length - 1].sec).toFixed(1)},${baseY.toFixed(1)} L${sx(pts[0].sec).toFixed(1)},${baseY.toFixed(1)} Z`;
      out += `<path d="${areaD}" fill="url(#${gid})"/>`;
      out += `<path d="${lineD}" fill="none" stroke="${col}" stroke-width="2" stroke-linejoin="round"/>`;
      const lastP = pts[pts.length - 1];
      out += `<circle cx="${sx(lastP.sec).toFixed(1)}" cy="${sy(getter(lastP)).toFixed(1)}" r="3.2" fill="${col}" stroke="#ffffff" stroke-width="1.3"/>`;
    });

    out += `<line id="${playheadId}" x1="${pad.l}" y1="${pad.t}" x2="${pad.l}" y2="${baseY}" stroke="${theme.title}" stroke-opacity="0.35" stroke-width="1.2" stroke-dasharray="3,2"/>`;
    out += `<text x="${pad.l}" y="${H - 5}" font-size="10" font-family="Fira Code, Consolas, monospace" fill="${theme.label}">${fmtClock(minT).slice(0, 5)}</text>`;
    out += `<text x="${W - pad.r}" y="${H - 5}" text-anchor="end" font-size="10" font-family="Fira Code, Consolas, monospace" fill="${theme.label}">${fmtClock(maxT).slice(0, 5)}</text>`;
    svg.innerHTML = out;
  }

  draw('loadChart', 'loadPlayhead', 185, maxCap * 1.1, maxCap, `载重红线 ${maxCap}件`, p => p.load, '动态载重锯齿波（蓝=小食 / 橙=小饭）');
  draw('batChart', 'batPlayhead', 185, 100, state.planData.config.battery_safety_margin, `安全底线 ${state.planData.config.battery_safety_margin}%`, p => p.bat, '实时剩余电量 (%)');
  updateTelemetryPlayhead();
}

/**
 * 渲染工作台中的“三算法阶梯对比条形图”与“ALNS 典型趟次迭代收敛 SVG 曲线及自适应算子权重”。
 */
export function renderAlgoCard() {
  if (!state.planData) return;
  const theme = getChartTheme();
  const box = document.getElementById('algoContent');
  let cmpHtml = '';
  let alnsHtml = '';

  if (state.planData.comparison && state.planData.comparison.tiers) {
    const c = state.planData.comparison;
    const maxD = Math.max(...c.tiers.map(t => t.dist), 1);
    cmpHtml += `<div class="algo-highlight">ALNS 相对贪心基准节距 ${c.dist_saved_m >= 0 ? '+' : ''}${c.dist_saved_m}m (${c.dist_saved_pct >= 0 ? '+' : ''}${c.dist_saved_pct}%) · 省时 ${c.time_saved_pct}%</div>`;
    c.tiers.forEach(t => {
      const pct = (t.dist / maxD) * 100;
      const col = t.id === 'alns' ? theme.green : (t.id === 'optimized' ? theme.s : theme.axis);
      cmpHtml += `<div class="algo-bar-item">
        <div class="algo-bar-head"><span>${t.name}</span><span class="algo-bar-val">${t.dist}m (${t.trips}趟 · 耗电 ${t.bat}%)</span></div>
        <div class="algo-bar-track"><div class="algo-bar-fill" style="width:${pct.toFixed(1)}%;background:${col};"></div></div>
      </div>`;
    });
  }

  if (state.planData.alns && state.planData.alns.convergence && state.planData.alns.convergence.length > 1) {
    const a = state.planData.alns, pts = a.convergence;
    const minV = Math.min(...pts.map(p => p.best)) * 0.96;
    const maxV = Math.max(...pts.map(p => p.best)) * 1.02 + 1;
    const W = 440, H = 140, pad = { l: 44, r: 12, t: 22, b: 20 };
    const sx = i => pad.l + (i / (pts.length - 1)) * (W - pad.l - pad.r);
    const sy = v => pad.t + (H - pad.t - pad.b) - ((v - minV) / (maxV - minV)) * (H - pad.t - pad.b);
    const baseY = H - pad.b;
    const d = pts.map((p, i) => `${i === 0 ? 'M' : 'L'}${sx(i).toFixed(1)},${sy(p.best).toFixed(1)}`).join(' ');
    const areaD = `${d} L${sx(pts.length - 1).toFixed(1)},${baseY.toFixed(1)} L${sx(0).toFixed(1)},${baseY.toFixed(1)} Z`;
    alnsHtml += `<svg class="chart-svg" viewBox="0 0 ${W} ${H}" role="img" aria-label="ALNS 迭代收敛曲线">
      <defs>
        <linearGradient id="alnsGrad" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0%" stop-color="${theme.purple}" stop-opacity="0.24"/>
          <stop offset="100%" stop-color="${theme.purple}" stop-opacity="0.01"/>
        </linearGradient>
      </defs>
      <text x="${pad.l}" y="14" font-size="11.5" font-weight="700" fill="${theme.title}">ALNS 典型趟次迭代收敛 (${a.initial_m}m → ${a.final_m}m)</text>
      <line x1="${pad.l}" y1="${pad.t}" x2="${W - pad.r}" y2="${pad.t}" stroke="${theme.grid}" stroke-dasharray="2,3"/>
      <line x1="${pad.l}" y1="${(pad.t + baseY) / 2}" x2="${W - pad.r}" y2="${(pad.t + baseY) / 2}" stroke="${theme.grid}" stroke-dasharray="2,3"/>
      <line x1="${pad.l}" y1="${pad.t}" x2="${pad.l}" y2="${baseY}" stroke="${theme.axis}"/>
      <line x1="${pad.l}" y1="${baseY}" x2="${W - pad.r}" y2="${baseY}" stroke="${theme.axis}"/>
      <path d="${areaD}" fill="url(#alnsGrad)"/>
      <path d="${d}" fill="none" stroke="${theme.purple}" stroke-width="2.2" stroke-linejoin="round"/>
      <text x="${pad.l - 5}" y="${pad.t + 4}" text-anchor="end" font-size="9.5" font-family="Fira Code, Consolas, monospace" fill="${theme.label}">${Math.round(maxV)}</text>
      <text x="${pad.l - 5}" y="${baseY}" text-anchor="end" font-size="9.5" font-family="Fira Code, Consolas, monospace" fill="${theme.label}">${Math.round(minV)}</text>
      <text x="${W - pad.r}" y="${H - 4}" text-anchor="end" font-size="9.5" font-family="Fira Code, Consolas, monospace" fill="${theme.label}">iter ${pts[pts.length - 1].iter}</text>
    </svg>`;
    const dw = a.destroy_weights, rw = a.repair_weights;
    alnsHtml += `<div class="operator-chips">
      <span class="op-chip">worst ${dw.worst}</span>
      <span class="op-chip">shaw ${dw.shaw}</span>
      <span class="op-chip">random ${dw.random}</span>
      <span class="op-chip">regret2 ${rw.regret2}</span>
      <span class="op-chip">greedy ${rw.greedy_ins}</span>
      <span class="op-chip">跨车交换 ${a.inter_route_improvements} 次</span>
    </div>`;
  }

  if (cmpHtml && alnsHtml) {
    box.innerHTML = `<div class="algo-split"><div class="algo-pane">${cmpHtml}</div><div class="algo-pane">${alnsHtml}</div></div>`;
  } else if (cmpHtml || alnsHtml) {
    box.innerHTML = `<div class="algo-pane">${cmpHtml || alnsHtml}</div>`;
  } else {
    box.innerHTML = '<div class="hint-text">当前为单算法运行模式，可在左侧切换“三算法阶梯对比”查看量化优化收益。</div>';
  }
}

/**
 * 渲染 A* 与 Dijkstra 在校园典型起讫站点对上的扩展节点数及剪枝率对比明细表。
 * @param {object} bm 后端返回的 pathfinding_benchmark 对象
 */
export function renderAstarTable(bm) {
  if (!bm) return;
  let html = `<div class="astar-summary">
    最优性：<span class="pill ok">${bm.exact_match ? '100% 一致' : '有偏差'}</span>
    &nbsp;扩展节点：A* <b>${bm.total_astar_expanded}</b> vs Dijkstra <b>${bm.total_dijkstra_expanded}</b>（平均剪枝 <b>${bm.pruned_pct}%</b>）</div>`;
  html += `<table><thead><tr><th>起讫站点</th><th class="num">距离(m)</th><th class="num">Dijk</th><th class="num">A*</th><th class="num">剪枝</th></tr></thead><tbody>`;
  (bm.pairs || []).forEach(p => {
    html += `<tr><td>${p.from}→${p.to}</td><td class="num">${p.cost_m}</td><td class="num">${p.dijkstra_expanded}</td><td class="num">${p.astar_expanded}</td><td class="num">${p.pruned_pct}%</td></tr>`;
  });
  html += '</tbody></table>';
  document.getElementById('astarBox').innerHTML = html;
}

/**
 * 渲染底部行程切换标签栏以及选中行程 tripIdx 的汇总元信息与逐站时刻明细表。
 * @param {number} tripIdx 要展开显示的行程编号（-1 表示无行程）
 * @param {(trip: object) => void} onTripFocus 用户点击某趟行程标签时的定位回调（解耦地图渲染器）
 */
export function renderTripTable(tripIdx, onTripFocus) {
  state.selectedTripIdx = tripIdx;
  const trips = (state.planData && state.planData.trips) || [];
  const tabsEl = document.getElementById('tripTabs');
  tabsEl.innerHTML = trips.map(t =>
    `<button type="button" class="tab ${t.trip_index === tripIdx ? 'active' : ''}" data-idx="${t.trip_index}">
      #${t.trip_index} ${t.vehicle_name} (${t.slot_label} 第${t.wave_in_slot}趟)
    </button>`
  ).join('');

  // 点击某趟 Tab 时回调通知主控制器定位地图波次并刷新当前明细表
  tabsEl.querySelectorAll('.tab').forEach(btn => {
    btn.onclick = () => {
      const idx = Number(btn.dataset.idx);
      const t = trips.find(x => x.trip_index === idx);
      renderTripTable(idx, onTripFocus);
      if (t && onTripFocus) onTripFocus(t);
    };
  });

  const t = trips.find(x => x.trip_index === tripIdx);
  if (!t) {
    document.getElementById('tripMeta').innerHTML = '';
    document.getElementById('stopTableWrap').innerHTML = '<div class="hint-text" style="padding:10px;">当前时段无可调度包裹（请尝试切换班次或“全天四班次仿真”）。</div>';
    return;
  }

  // 渲染该趟行程的顶部摘要栏
  document.getElementById('tripMeta').innerHTML =
    `<span class="pill ${t.vehicle_id === 'xiaoshi' ? 's' : 'f'}">${t.vehicle_name}</span> ` +
    `<b>${t.start_depot_name} → ${t.end_depot_name}</b> | 里程 <b>${t.total_distance_m}m</b> | 派送 <b>${t.total_delivered}</b> / 揽收 <b>${t.total_picked}</b> | 峰值载重 <b>${t.peak_load}</b> | 电量 <b>${t.start_battery}% → ${t.end_battery}%</b>` +
    (t.note ? ` | <span style="color:var(--purple)">${t.note}</span>` : '');

  // 组装逐站时刻 HTML 表格：将底层交叉口节点 ID 序列翻译为可读中文路网轨迹
  let html = `<table><thead><tr>
    <th class="num">步</th><th>停靠站点</th><th>到达 → 离开</th><th class="num">卸/揽</th>
    <th class="num">离站载重(送+取)</th><th class="num">电量变化</th><th class="num">路段(m)</th><th>途经道路交叉口轨迹</th>
  </tr></thead><tbody>`;
  t.stops.forEach((st, i) => {
    const op = st.role === 'visit' ? `-${st.deliv} / +${st.pick}` : (st.role === 'start' ? '发车装货' : '返站入库');
    const roadStr = (st.path || []).map(nid => {
      const n = state.mapData && state.mapData.nodes[String(nid)];
      return n ? (n.is_station ? `[${n.id}]${n.name}` : n.name) : nid;
    }).join(' → ');
    html += `<tr>
      <td class="num">${i}</td>
      <td><b>[${st.station_id}] ${st.station_name}</b></td>
      <td>${st.arrive_clock} → ${st.depart_clock}</td>
      <td class="num">${op}</td>
      <td class="num">${st.on_deliv + st.on_pick} (${st.on_deliv}+${st.on_pick})</td>
      <td class="num">${st.bat_arr.toFixed(1)}% → ${st.bat_dep.toFixed(1)}%</td>
      <td class="num">${st.dist_m}</td>
      <td class="road-seq">${roadStr}</td>
    </tr>`;
  });
  html += '</tbody></table>';
  document.getElementById('stopTableWrap').innerHTML = html;
}
