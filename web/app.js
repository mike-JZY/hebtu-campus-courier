// 河北师范大学校园无人驾驶快递车路线规划系统 — 前端交互与动画脚本
// 通过 6 个轻量 REST JSON 接口直接与纯 C++17 核心引擎通信

let MAP_DATA = null;
let TESTS = [];
let PLAN_DATA = null;

const canvas = document.getElementById('mapCanvas');
const ctx = canvas.getContext('2d');
const mapImgs = {
  illustrated: new Image(),
  minimal: new Image(),
};
const imgReadyMap = { illustrated: false, minimal: false };
let mapStyle = 'illustrated';

let activeTrips = [];
let waveGroups = [];
let tMin = 9 * 3600;
let tMax = 9 * 3600 + 60;
let curTime = tMin;
let playing = true;
let lastTs = 0;
let selectedTripIdx = -1;

// ==================== 工具函数 ====================
function fmtClock(sec) {
  const s = Math.max(0, Math.round(sec));
  const hh = String(Math.floor(s / 3600) % 24).padStart(2, '0');
  const mm = String(Math.floor((s % 3600) / 60)).padStart(2, '0');
  const ss = String(s % 60).padStart(2, '0');
  return `${hh}:${mm}:${ss}`;
}

let toastTimer = null;
function showToast(msg, kind = 'ok') {
  const el = document.getElementById('toast');
  el.textContent = msg;
  el.className = `toast ${kind}`;
  if (toastTimer) clearTimeout(toastTimer);
  toastTimer = setTimeout(() => el.classList.add('hidden'), 3600);
}

async function apiGet(url) {
  const r = await fetch(url);
  const data = await r.json();
  if (!r.ok || data.ok === false) throw new Error(data.error || `HTTP ${r.status}`);
  return data;
}

async function apiPost(url, payload) {
  const r = await fetch(url, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(payload || {}),
  });
  const data = await r.json();
  if (!r.ok || data.ok === false) throw new Error(data.error || `HTTP ${r.status}`);
  return data;
}

// ==================== 初始化加载 ====================
function syncCanvasSizeForMap() {
  const curImg = mapImgs[mapStyle];
  if (imgReadyMap[mapStyle] && curImg.naturalWidth > 0) {
    const ratio = curImg.naturalHeight / curImg.naturalWidth;
    canvas.width = 1280;
    canvas.height = Math.round(1280 * ratio);
  }
}

async function initApp() {
  mapImgs.illustrated.onload = () => {
    imgReadyMap.illustrated = true;
    if (mapStyle === 'illustrated') { syncCanvasSizeForMap(); drawFrame(); }
  };
  mapImgs.illustrated.onerror = () => {
    // 若未放置插画底图则自动回退到极简平面图
    mapStyle = 'minimal';
    const sel = document.getElementById('mapStyleSelect');
    if (sel) sel.value = 'minimal';
    syncCanvasSizeForMap();
    drawFrame();
  };
  mapImgs.minimal.onload = () => {
    imgReadyMap.minimal = true;
    if (mapStyle === 'minimal') { syncCanvasSizeForMap(); drawFrame(); }
  };
  mapImgs.illustrated.src = '/assets/campus_illustrated.jpg';
  mapImgs.minimal.src = '/assets/campus_minimal.png';

  try {
    const init = await apiGet('/api/init');
    MAP_DATA = init.map;
    TESTS = init.tests || [];
    populateDatasets();
    renderRoadPresets();
    renderAstarTable(MAP_DATA.pathfinding_benchmark);
    await loadSelectedTestText();
    await runPlan();
  } catch (err) {
    showToast(`初始化失败: ${err.message}`, 'err');
  }
}

function populateDatasets() {
  const sel = document.getElementById('datasetSelect');
  sel.innerHTML = TESTS.map(t =>
    `<option value="${t.filename}">${t.filename} (${t.pending_count}件 · ${t.active_stations}站)</option>`
  ).join('');
  // 默认选中双车均衡场景，直观展现小食与小饭同步运行
  const def = TESTS.find(t => t.filename.includes('test_03_dual_balanced'));
  if (def) sel.value = def.filename;
  updateDatasetDesc();
}

function updateDatasetDesc() {
  const fname = document.getElementById('datasetSelect').value;
  const item = TESTS.find(t => t.filename === fname);
  const el = document.getElementById('datasetDesc');
  if (!item) { el.textContent = ''; return; }
  el.textContent = `${item.description} | 国培(送${item.guopei_delivery}/揽${item.guopei_pickup}) · 启智(送${item.qizhi_delivery}/揽${item.qizhi_pickup})`;
}

async function loadSelectedTestText() {
  const fname = document.getElementById('datasetSelect').value;
  if (!fname) return;
  try {
    const res = await apiGet(`/api/test_content?file=${encodeURIComponent(fname)}`);
    document.getElementById('parcelText').value = res.content || '';
  } catch (_) {}
}

// ==================== 动态交通事件 ====================
function renderRoadPresets() {
  const box = document.getElementById('presetBtns');
  const active = MAP_DATA ? MAP_DATA.active_preset : 'none';
  const items = [{ id: 'none', name: '恢复正常通行' }, ...(MAP_DATA.road_presets || [])];
  box.innerHTML = items.map(p =>
    `<button type="button" class="preset-btn ${active === p.id ? 'active' : ''}" data-preset="${p.id}">${p.name}</button>`
  ).join('');

  box.querySelectorAll('.preset-btn').forEach(btn => {
    btn.onclick = async () => {
      try {
        const res = await apiPost('/api/road_events', { preset: btn.dataset.preset });
        MAP_DATA = res.map;
        renderRoadPresets();
        renderAstarTable(MAP_DATA.pathfinding_benchmark);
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

function updateRoadStatus() {
  const blocked = MAP_DATA.edges.filter(e => e.blocked).length;
  const congested = MAP_DATA.edges.filter(e => e.congested).length;
  const el = document.getElementById('roadStatusText');
  if (blocked === 0 && congested === 0) {
    el.textContent = '当前状态：全校道路正常通行（可在下方开启“点击地图道路”自由测试封路/拥堵）。';
  } else {
    el.textContent = `当前生效：封路 ${blocked} 段，拥堵 ${congested} 段（通行代价 ×${MAP_DATA.congestion_factor}），24×24 最短路已重算。`;
  }
}

// ==================== 核心规划调用 ====================
async function runPlan() {
  const btn = document.getElementById('btnRunPlan');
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

    PLAN_DATA = await apiPost('/api/plan', payload);
    const depotName = id => (id === 0 ? '国培中心' : '启智园');
    document.getElementById('hudSTitle').textContent = `小食（始发: ${depotName(PLAN_DATA.config.initial_depot_xiaoshi)}）`;
    document.getElementById('hudFTitle').textContent = `小饭（始发: ${depotName(PLAN_DATA.config.initial_depot_xiaofan)}）`;
    renderKpis();
    renderTelemetryCharts();
    renderAlgoCard();
    renderAstarTable(PLAN_DATA.pathfinding_benchmark);
    rebuildWaveSelector();
    renderCarryoverNotice();

    if (PLAN_DATA.trips.length) {
      renderTripTable(PLAN_DATA.trips[0].trip_index);
    } else {
      renderTripTable(-1);
    }
    setScope('ALL');

    const wTag = document.getElementById('warningTag');
    wTag.textContent = PLAN_DATA.warnings && PLAN_DATA.warnings.length
      ? `解析跳过 ${PLAN_DATA.warnings.length} 行异常记录` : '';
  } catch (err) {
    showToast(`规划执行失败: ${err.message}`, 'err');
  } finally {
    btn.disabled = false;
    btn.textContent = '开始路径规划';
  }
}

function renderCarryoverNotice() {
  const box = document.getElementById('carryoverBox');
  const s = PLAN_DATA.summary;
  if (s.uncompleted_count > 0 && PLAN_DATA.uncompleted_text) {
    box.classList.remove('hidden');
    const fileNote = (PLAN_DATA.carryover_files && PLAN_DATA.carryover_files.length)
      ? `（已落盘 ${PLAN_DATA.carryover_files[PLAN_DATA.carryover_files.length - 1].filename}）` : '';
    document.getElementById('carryoverSummary').textContent =
      `本轮仍有 ${s.uncompleted_count} 件未完成包裹待结转${fileNote}`;
  } else {
    box.classList.add('hidden');
  }
}

function renderKpis() {
  const s = PLAN_DATA.summary, cfg = PLAN_DATA.config;
  const kpis = [
    { label: '完成 / 待办包裹', val: `${s.newly_completed} / ${s.initial_pending} 件`, hint: `完成率 ${s.completion_rate_pct}% (派送 ${s.total_delivered} / 揽收 ${s.total_picked})` },
    { label: '累计行驶总里程', val: `${s.total_distance_m.toFixed(1)} m`, hint: `行驶 ${s.total_drive_sec.toFixed(0)}s + 停靠 ${s.total_stop_sec.toFixed(0)}s` },
    { label: '发车总趟次', val: `${s.trip_count} 趟`, hint: `跨中心取送 ${s.cross_center_trips} 趟 | 未完成 ${s.uncompleted_count} 件` },
    { label: '动态峰值载重', val: `${s.max_peak_load} / ${cfg.max_capacity} 件`, hint: `严格满足任意时刻 <= ${cfg.max_capacity} 件红线` },
    { label: '能耗与返航安全', val: `${s.total_battery_used.toFixed(2)} %`, hint: `最低返航电量 ${s.min_end_battery.toFixed(2)}% (红线 >= ${cfg.battery_safety_margin}%)` },
    { label: 'A* 搜索剪枝率', val: `${PLAN_DATA.pathfinding_benchmark.pruned_pct.toFixed(1)} %`, hint: `扩展 ${PLAN_DATA.pathfinding_benchmark.total_astar_expanded} vs Dijkstra ${PLAN_DATA.pathfinding_benchmark.total_dijkstra_expanded}` },
  ];
  document.getElementById('kpiGrid').innerHTML = kpis.map(k =>
    `<div class="kpi"><div class="label">${k.label}</div><div class="val">${k.val}</div><div class="hint">${k.hint}</div></div>`
  ).join('');
}

// ==================== SVG 遥测图表与算法分析 ====================
function renderTelemetryCharts() {
  const maxCap = PLAN_DATA.config.max_capacity || 100;
  const ptsS = PLAN_DATA.telemetry.xiaoshi || [];
  const ptsF = PLAN_DATA.telemetry.xiaofan || [];
  const allPts = [...ptsS, ...ptsF];
  if (!allPts.length) {
    document.getElementById('loadChart').innerHTML = '<text x="20" y="90" font-size="12" fill="#64748b">当前无行程遥测数据</text>';
    document.getElementById('batChart').innerHTML = '';
    return;
  }
  const minT = Math.min(...allPts.map(p => p.sec));
  const maxT = Math.max(...allPts.map(p => p.sec)) + 1;

  function draw(svgId, H, yMax, redY, redLbl, getter, title) {
    const svg = document.getElementById(svgId);
    const W = 460, pad = { l: 38, r: 12, t: 22, b: 20 };
    const iw = W - pad.l - pad.r, ih = H - pad.t - pad.b;
    const sx = sec => pad.l + ((sec - minT) / (maxT - minT)) * iw;
    const sy = val => pad.t + ih - (Math.max(0, Math.min(yMax, val)) / yMax) * ih;

    let out = `<rect width="${W}" height="${H}" fill="#fff"/>`;
    out += `<text x="${pad.l}" y="14" font-size="11" font-weight="700" fill="#334155">${title}</text>`;
    for (let g = 0; g <= 4; g++) {
      const v = (yMax * g) / 4, y = sy(v);
      out += `<line x1="${pad.l}" y1="${y}" x2="${W - pad.r}" y2="${y}" stroke="#e2e8f0"/>`;
      out += `<text x="${pad.l - 5}" y="${y + 3}" text-anchor="end" font-size="10" fill="#64748b">${Math.round(v)}</text>`;
    }
    const ry = sy(redY);
    out += `<line x1="${pad.l}" y1="${ry}" x2="${W - pad.r}" y2="${ry}" stroke="#dc2626" stroke-dasharray="4,3" stroke-width="1.2"/>`;
    out += `<text x="${W - pad.r}" y="${ry - 3}" text-anchor="end" font-size="9.5" fill="#dc2626">${redLbl}</text>`;
    [['xiaoshi', '#0284c7'], ['xiaofan', '#ea580c']].forEach(([vid, col]) => {
      const pts = PLAN_DATA.telemetry[vid] || [];
      if (pts.length < 2) return;
      const d = pts.map((p, i) => `${i === 0 ? 'M' : 'L'}${sx(p.sec).toFixed(1)},${sy(getter(p)).toFixed(1)}`).join(' ');
      out += `<path d="${d}" fill="none" stroke="${col}" stroke-width="2" stroke-linejoin="round"/>`;
    });
    out += `<text x="${pad.l}" y="${H - 4}" font-size="10" fill="#64748b">${fmtClock(minT).slice(0, 5)}</text>`;
    out += `<text x="${W - pad.r}" y="${H - 4}" text-anchor="end" font-size="10" fill="#64748b">${fmtClock(maxT).slice(0, 5)}</text>`;
    svg.innerHTML = out;
  }

  draw('loadChart', 170, maxCap * 1.1, maxCap, `载重红线 ${maxCap}件`, p => p.load, '动态载重锯齿波（蓝=小食 / 橙=小饭）');
  draw('batChart', 140, 100, PLAN_DATA.config.battery_safety_margin, `安全底线 ${PLAN_DATA.config.battery_safety_margin}%`, p => p.bat, '实时剩余电量 (%)');
}

function renderAlgoCard() {
  const box = document.getElementById('algoContent');
  let html = '';
  if (PLAN_DATA.comparison && PLAN_DATA.comparison.tiers) {
    const c = PLAN_DATA.comparison;
    const maxD = Math.max(...c.tiers.map(t => t.dist), 1);
    html += `<div style="margin-bottom:8px;font-size:12px;color:#047857;font-weight:700;">
      ALNS 相对贪心基准节距 ${c.dist_saved_m >= 0 ? '+' : ''}${c.dist_saved_m}m (${c.dist_saved_pct >= 0 ? '+' : ''}${c.dist_saved_pct}%) · 省时 ${c.time_saved_pct}%</div>`;
    c.tiers.forEach(t => {
      const pct = (t.dist / maxD) * 100;
      const col = t.id === 'alns' ? '#059669' : (t.id === 'optimized' ? '#0284c7' : '#94a3b8');
      html += `<div style="margin-bottom:6px;font-size:12px;">
        <div style="display:flex;justify-content:space-between;"><span>${t.name}</span><b>${t.dist}m (${t.trips}趟)</b></div>
        <div style="height:8px;background:#e2e8f0;border-radius:99px;overflow:hidden;margin-top:2px;">
          <div style="width:${pct.toFixed(1)}%;height:100%;background:${col};"></div>
        </div></div>`;
    });
  }
  if (PLAN_DATA.alns && PLAN_DATA.alns.convergence && PLAN_DATA.alns.convergence.length > 1) {
    const a = PLAN_DATA.alns, pts = a.convergence;
    const minV = Math.min(...pts.map(p => p.best)) * 0.96;
    const maxV = Math.max(...pts.map(p => p.best)) * 1.02 + 1;
    const W = 440, H = 115, pad = { l: 42, r: 10, t: 18, b: 18 };
    const sx = i => pad.l + (i / (pts.length - 1)) * (W - pad.l - pad.r);
    const sy = v => pad.t + (H - pad.t - pad.b) - ((v - minV) / (maxV - minV)) * (H - pad.t - pad.b);
    const d = pts.map((p, i) => `${i === 0 ? 'M' : 'L'}${sx(i).toFixed(1)},${sy(p.best).toFixed(1)}`).join(' ');
    html += `<svg class="chart-svg" viewBox="0 0 ${W} ${H}" style="margin-top:6px;">
      <text x="${pad.l}" y="12" font-size="10.5" font-weight="700" fill="#334155">ALNS 典型趟次迭代收敛 (${a.initial_m}m → ${a.final_m}m)</text>
      <line x1="${pad.l}" y1="${pad.t}" x2="${pad.l}" y2="${H - pad.b}" stroke="#cbd5e1"/>
      <line x1="${pad.l}" y1="${H - pad.b}" x2="${W - pad.r}" y2="${H - pad.b}" stroke="#cbd5e1"/>
      <path d="${d}" fill="none" stroke="#7c3aed" stroke-width="2.2"/>
      <text x="${pad.l - 4}" y="${pad.t + 5}" text-anchor="end" font-size="9.5" fill="#64748b">${Math.round(maxV)}</text>
      <text x="${pad.l - 4}" y="${H - pad.b}" text-anchor="end" font-size="9.5" fill="#64748b">${Math.round(minV)}</text>
      <text x="${W - pad.r}" y="${H - 4}" text-anchor="end" font-size="9.5" fill="#64748b">iter ${pts[pts.length - 1].iter}</text>
    </svg>`;
    const dw = a.destroy_weights, rw = a.repair_weights;
    html += `<div style="font-size:11.5px;color:#475569;margin-top:4px;">
      算子权重：worst=${dw.worst} / shaw=${dw.shaw} / random=${dw.random} | regret2=${rw.regret2} / greedy=${rw.greedy_ins} · 跨车交换改进 ${a.inter_route_improvements} 次</div>`;
  }
  if (!html) html = '<div class="hint-text">当前为单算法运行模式，可在左侧切换“三算法阶梯对比”查看量化优化收益。</div>';
  box.innerHTML = html;
}

function renderAstarTable(bm) {
  if (!bm) return;
  let html = `<div style="font-size:12px;margin-bottom:7px;">
    最优性：<span class="pill ok">${bm.exact_match ? '100% 一致' : '有偏差'}</span>
    &nbsp;扩展节点：A* <b>${bm.total_astar_expanded}</b> vs Dijkstra <b>${bm.total_dijkstra_expanded}</b>（平均剪枝 <b>${bm.pruned_pct}%</b>）</div>`;
  html += `<table><thead><tr><th>起讫站点</th><th class="num">距离(m)</th><th class="num">Dijk</th><th class="num">A*</th><th class="num">剪枝</th></tr></thead><tbody>`;
  (bm.pairs || []).forEach(p => {
    html += `<tr><td>${p.from}→${p.to}</td><td class="num">${p.cost_m}</td><td class="num">${p.dijkstra_expanded}</td><td class="num">${p.astar_expanded}</td><td class="num">${p.pruned_pct}%</td></tr>`;
  });
  html += '</tbody></table>';
  document.getElementById('astarBox').innerHTML = html;
}

// ==================== 地图动画与实时交互 ====================
function rebuildWaveSelector() {
  waveGroups = [];
  const map = new Map();
  (PLAN_DATA.trips || []).forEach(t => {
    const key = `${t.slot_label}_w${t.wave_in_slot}`;
    if (!map.has(key)) {
      const g = { key, label: `班次 ${t.slot_label} 第${t.wave_in_slot}轮`, trips: [] };
      map.set(key, g);
      waveGroups.push(g);
    }
    map.get(key).trips.push(t);
  });
  const sel = document.getElementById('waveSelect');
  sel.innerHTML = `<option value="ALL">全部波次 (${(PLAN_DATA.trips || []).length}趟)</option>` +
    waveGroups.map(w => `<option value="${w.key}">${w.label} (${w.trips.length}车)</option>`).join('');
}

function setScope(scopeKey) {
  if (!PLAN_DATA) return;
  if (scopeKey === 'ALL') {
    activeTrips = PLAN_DATA.trips || [];
  } else {
    const g = waveGroups.find(w => w.key === scopeKey);
    activeTrips = g ? g.trips : (PLAN_DATA.trips || []);
  }
  if (activeTrips.length) {
    tMin = Math.min(...activeTrips.map(t => t.start_time_sec));
    tMax = Math.max(...activeTrips.map(t => t.end_time_sec));
    if (tMax <= tMin) tMax = tMin + 60;
  } else {
    tMin = 9 * 3600; tMax = 9 * 3600 + 60;
  }
  curTime = tMin;
  syncSlider();
  drawFrame();
}

function syncSlider() {
  const ratio = (curTime - tMin) / Math.max(1, tMax - tMin);
  document.getElementById('timeSlider').value = Math.round(Math.max(0, Math.min(1, ratio)) * 1000);
  document.getElementById('clockLabel').textContent = fmtClock(curTime);
}

function nodeXY(nid) {
  const n = MAP_DATA && MAP_DATA.nodes[String(nid)];
  if (!n) return [0, 0];
  const nx = (mapStyle === 'illustrated' && n.ix !== undefined) ? n.ix : n.x;
  const ny = (mapStyle === 'illustrated' && n.iy !== undefined) ? n.iy : n.y;
  return [nx * canvas.width, ny * canvas.height];
}

function interpPolyline(pathIds, frac) {
  if (!pathIds || !pathIds.length) return [0, 0];
  if (pathIds.length === 1) return nodeXY(pathIds[0]);
  const pts = pathIds.map(nodeXY);
  let total = 0;
  const segs = [];
  for (let i = 1; i < pts.length; i++) {
    const d = Math.hypot(pts[i][0] - pts[i - 1][0], pts[i][1] - pts[i - 1][1]);
    segs.push(d);
    total += d;
  }
  if (total < 1e-6) return pts[pts.length - 1];
  let target = Math.max(0, Math.min(1, frac)) * total;
  for (let i = 0; i < segs.length; i++) {
    if (target <= segs[i] || i === segs.length - 1) {
      const f = segs[i] > 1e-6 ? target / segs[i] : 1;
      return [pts[i][0] + (pts[i + 1][0] - pts[i][0]) * f, pts[i][1] + (pts[i + 1][1] - pts[i][1]) * f];
    }
    target -= segs[i];
  }
  return pts[pts.length - 1];
}

function evalVehicle(vid, now) {
  const vTrips = activeTrips.filter(t => t.vehicle_id === vid).sort((a, b) => a.start_time_sec - b.start_time_sec);
  if (!vTrips.length) return null;

  const chargeRate = (PLAN_DATA && PLAN_DATA.config.charge_rate_per_min) || 1.0;

  // 1) 首趟发车之前：在起始快递中心满电/待命，尚未装车
  if (now < vTrips[0].start_time_sec) {
    const firstStop = vTrips[0].stops[0];
    const [x, y] = nodeXY(firstStop.station_id);
    return {
      x, y, deliv: 0, pick: 0, bat: firstStop.bat_dep,
      status: `待命等待发车: ${firstStop.station_name} (${vTrips[0].slot_label})`,
      tripIndex: -1, stopIdx: -1, segFrac: 0,
    };
  }

  let idxTrip = 0;
  for (let i = 0; i < vTrips.length; i++) {
    if (now >= vTrips[i].start_time_sec) idxTrip = i;
  }
  const chosen = vTrips[idxTrip];
  const nextTrip = (idxTrip + 1 < vTrips.length) ? vTrips[idxTrip + 1] : null;
  const stops = chosen.stops || [];
  if (!stops.length) return null;

  if (now <= stops[0].depart_sec) {
    const [x, y] = nodeXY(stops[0].station_id);
    return {
      x, y, deliv: stops[0].on_deliv, pick: stops[0].on_pick, bat: stops[0].bat_dep,
      status: `发车装货: ${stops[0].station_name} (${chosen.slot_label} 第${chosen.wave_in_slot}趟)`,
      tripIndex: chosen.trip_index, stopIdx: 0, segFrac: 0,
    };
  }
  for (let i = 1; i < stops.length; i++) {
    const prev = stops[i - 1], cur = stops[i];
    if (now <= cur.arrive_sec) {
      const f = (now - prev.depart_sec) / Math.max(0.1, cur.arrive_sec - prev.depart_sec);
      const [x, y] = interpPolyline(cur.path, f);
      const bat = prev.bat_dep + (cur.bat_arr - prev.bat_dep) * f;
      return {
        x, y, deliv: prev.on_deliv, pick: prev.on_pick, bat,
        status: `行驶中: ${prev.station_name} → ${cur.station_name}`,
        tripIndex: chosen.trip_index, stopIdx: i, segFrac: f,
      };
    }
    if (now <= cur.depart_sec) {
      const [x, y] = nodeXY(cur.station_id);
      const f = (now - cur.arrive_sec) / Math.max(0.1, cur.depart_sec - cur.arrive_sec);
      const bat = cur.bat_arr + (cur.bat_dep - cur.bat_arr) * f;
      const op = cur.role === 'visit' ? `停靠装卸: ${cur.station_name} (-${cur.deliv}/+${cur.pick})` : `返航入库卸件: ${cur.station_name}`;
      return {
        x, y, deliv: cur.on_deliv, pick: cur.on_pick, bat, status: op,
        tripIndex: chosen.trip_index, stopIdx: i, segFrac: 1,
      };
    }
  }
  const last = stops[stops.length - 1];
  const [x, y] = nodeXY(last.station_id);
  // 2) 两趟间隔停桩：按真实充电速率平滑插值展示充电过程
  let idleBat = last.bat_dep;
  let status = `已返站入库充电: ${last.station_name}`;
  if (now > last.depart_sec) {
    const elapsedMin = (now - last.depart_sec) / 60.0;
    const capBat = nextTrip ? Math.min(100, Math.max(last.bat_dep, nextTrip.start_battery)) : 100;
    idleBat = Math.min(capBat, last.bat_dep + elapsedMin * chargeRate);
    status = idleBat >= 99.95
      ? `满电待命: ${last.station_name}` + (nextTrip ? ` (下趟 ${nextTrip.slot_label})` : '')
      : `入库充电中: ${last.station_name} (${idleBat.toFixed(1)}%)`;
  }
  return {
    x, y, deliv: 0, pick: 0, bat: idleBat, status,
    tripIndex: chosen.trip_index, stopIdx: stops.length, segFrac: 1,
  };
}

function drawPolylinePartial(pathIds, frac) {
  if (!pathIds || pathIds.length < 2 || frac <= 0) return;
  const pts = pathIds.map(nodeXY);
  let total = 0;
  const segs = [];
  for (let i = 1; i < pts.length; i++) {
    const d = Math.hypot(pts[i][0] - pts[i - 1][0], pts[i][1] - pts[i - 1][1]);
    segs.push(d);
    total += d;
  }
  if (total < 1e-6) return;
  let rem = Math.min(1, frac) * total;
  ctx.beginPath();
  ctx.moveTo(pts[0][0], pts[0][1]);
  for (let i = 0; i < segs.length; i++) {
    if (rem >= segs[i]) {
      ctx.lineTo(pts[i + 1][0], pts[i + 1][1]);
      rem -= segs[i];
    } else {
      const f = segs[i] > 1e-6 ? rem / segs[i] : 0;
      ctx.lineTo(pts[i][0] + (pts[i + 1][0] - pts[i][0]) * f, pts[i][1] + (pts[i + 1][1] - pts[i][1]) * f);
      break;
    }
  }
  ctx.stroke();
}

function drawDirectionArrow(pathIds, col, alpha) {
  if (!pathIds || pathIds.length < 2) return;
  const pts = pathIds.map(nodeXY);
  let total = 0;
  const segs = [];
  for (let i = 1; i < pts.length; i++) {
    const d = Math.hypot(pts[i][0] - pts[i - 1][0], pts[i][1] - pts[i - 1][1]);
    segs.push(d);
    total += d;
  }
  if (total < 36) return;
  let target = total * 0.55;
  for (let i = 0; i < segs.length; i++) {
    if (target <= segs[i] || i === segs.length - 1) {
      const f = segs[i] > 1e-6 ? target / segs[i] : 0.5;
      const mx = pts[i][0] + (pts[i + 1][0] - pts[i][0]) * f;
      const my = pts[i][1] + (pts[i + 1][1] - pts[i][1]) * f;
      const ang = Math.atan2(pts[i + 1][1] - pts[i][1], pts[i + 1][0] - pts[i][0]);
      ctx.save();
      ctx.translate(mx, my);
      ctx.rotate(ang);
      ctx.globalAlpha = alpha;
      ctx.fillStyle = col;
      ctx.beginPath();
      ctx.moveTo(6, 0);
      ctx.lineTo(-4, -4);
      ctx.lineTo(-4, 4);
      ctx.closePath();
      ctx.fill();
      ctx.restore();
      return;
    }
    target -= segs[i];
  }
}

function updateHud(prefix, st) {
  const maxCap = (PLAN_DATA && PLAN_DATA.config.max_capacity) || 100;
  document.getElementById(`hud${prefix}Clock`).textContent = fmtClock(curTime);
  if (!st) {
    document.getElementById(`hud${prefix}Status`).textContent = '本波次待命（快递中心充电）';
    document.getElementById(`bar${prefix}D`).style.width = '0%';
    document.getElementById(`bar${prefix}P`).style.width = '0%';
    document.getElementById(`hud${prefix}Load`).textContent = `0/${maxCap}`;
    return;
  }
  const tot = st.deliv + st.pick;
  document.getElementById(`hud${prefix}Status`).textContent = st.status;
  document.getElementById(`bar${prefix}D`).style.width = `${(st.deliv / maxCap) * 100}%`;
  document.getElementById(`bar${prefix}P`).style.width = `${(st.pick / maxCap) * 100}%`;
  document.getElementById(`bar${prefix}B`).style.width = `${Math.max(0, Math.min(100, st.bat))}%`;
  document.getElementById(`hud${prefix}Load`).textContent = `${tot}/${maxCap} (送${st.deliv}+取${st.pick})`;
  document.getElementById(`hud${prefix}Bat`).textContent = `${st.bat.toFixed(1)}%`;
}

function drawFrame() {
  if (!MAP_DATA) return;
  ctx.clearRect(0, 0, canvas.width, canvas.height);
  const curImg = mapImgs[mapStyle];
  if (imgReadyMap[mapStyle]) {
    ctx.drawImage(curImg, 0, 0, canvas.width, canvas.height);
    ctx.fillStyle = mapStyle === 'illustrated' ? 'rgba(255, 255, 255, 0.10)' : 'rgba(255, 255, 255, 0.14)';
    ctx.fillRect(0, 0, canvas.width, canvas.height);
  } else {
    ctx.fillStyle = '#faf8f4';
    ctx.fillRect(0, 0, canvas.width, canvas.height);
  }

  const showRoads = document.getElementById('chkRoads').checked;
  const showRoutes = document.getElementById('chkRoutes').checked;
  const showLabels = document.getElementById('chkLabels').checked;

  // 1) 路网与动态交通状态
  if (showRoads) {
    MAP_DATA.edges.forEach(e => {
      const [x1, y1] = nodeXY(e.u), [x2, y2] = nodeXY(e.v);
      ctx.save();
      ctx.beginPath();
      ctx.moveTo(x1, y1);
      ctx.lineTo(x2, y2);
      if (e.blocked) {
        ctx.strokeStyle = '#dc2626'; ctx.lineWidth = 4.5; ctx.setLineDash([7, 5]);
      } else if (e.congested) {
        ctx.strokeStyle = '#d97706'; ctx.lineWidth = 4; ctx.setLineDash([8, 4]);
      } else {
        ctx.strokeStyle = e.is_spur ? 'rgba(100,116,139,0.28)' : 'rgba(51,65,85,0.24)';
        ctx.lineWidth = e.is_spur ? 1.5 : 2.2;
      }
      ctx.stroke();
      if (e.blocked) {
        const mx = (x1 + x2) / 2, my = (y1 + y2) / 2;
        ctx.setLineDash([]);
        ctx.fillStyle = '#dc2626';
        ctx.beginPath(); ctx.arc(mx, my, 9, 0, Math.PI * 2); ctx.fill();
        ctx.fillStyle = '#fff'; ctx.font = 'bold 11px sans-serif'; ctx.textAlign = 'center';
        ctx.fillText('✕', mx, my + 4);
      }
      ctx.restore();
    });
  }

  // 2) 独立计算已访问站点与活跃任务站点（不依赖“规划完整路线”勾选状态）
  const visitedNow = new Set();
  const activeStationIds = new Set();
  activeTrips.forEach(t => {
    t.stops.forEach((st, idx) => {
      if (idx === 0) return;
      if (st.role === 'visit') {
        activeStationIds.add(st.station_id);
        if (curTime >= st.arrive_sec) visitedNow.add(st.station_id);
      }
    });
  });

  // 规划路线：底层淡色预绘全路径 + 实时高亮已驶过轨迹 + 方向箭头
  if (showRoutes) {
    activeTrips.forEach(t => {
      const isFocus = (t.trip_index === selectedTripIdx);
      const col = t.vehicle_id === 'xiaoshi' ? '#0284c7' : '#ea580c';
      t.stops.forEach((st, idx) => {
        if (idx === 0 || !st.path || st.path.length < 2) return;
        const prev = t.stops[idx - 1];
        ctx.save();
        ctx.strokeStyle = col;
        ctx.lineCap = 'round'; ctx.lineJoin = 'round';

        // 完整段作为预告轨迹
        ctx.beginPath();
        st.path.forEach((nid, k) => {
          const [px, py] = nodeXY(nid);
          if (k === 0) ctx.moveTo(px, py); else ctx.lineTo(px, py);
        });
        ctx.lineWidth = isFocus ? 3.8 : 2.4;
        ctx.globalAlpha = isFocus ? 0.34 : 0.22;
        ctx.stroke();

        // 已行进部分实线高亮
        if (curTime > prev.depart_sec) {
          const frac = (curTime >= st.arrive_sec)
            ? 1.0
            : (curTime - prev.depart_sec) / Math.max(0.1, st.arrive_sec - prev.depart_sec);
          ctx.lineWidth = isFocus ? 4.8 : 3.2;
          ctx.globalAlpha = 0.9;
          drawPolylinePartial(st.path, frac);
          drawDirectionArrow(st.path, col, 0.85);
        } else if (isFocus) {
          drawDirectionArrow(st.path, col, 0.45);
        }
        ctx.restore();
      });
    });
  }

  // 3) 24 个业务站点（区分活跃任务站点与无任务闲置站点）
  Object.values(MAP_DATA.nodes).forEach(n => {
    if (!n.is_station) return;
    const [x, y] = nodeXY(n.id);
    const done = visitedNow.has(n.id);
    const active = n.is_depot || activeStationIds.has(n.id);
    ctx.save();
    ctx.globalAlpha = active ? 1.0 : 0.48;
    ctx.beginPath();
    ctx.arc(x, y, n.is_depot ? 11 : (active ? 7.5 : 5.5), 0, Math.PI * 2);
    ctx.fillStyle = n.is_depot ? (n.id === 0 ? '#0284c7' : '#ea580c') : (done ? '#059669' : '#ffffff');
    ctx.fill();
    ctx.lineWidth = n.is_depot ? 2.5 : 2;
    ctx.strokeStyle = n.is_depot ? '#ffffff' : (done ? '#ffffff' : (active ? '#0f172a' : '#64748b'));
    ctx.stroke();
    if (showLabels && (active || n.is_depot)) {
      ctx.font = n.is_depot ? 'bold 12px sans-serif' : '600 10.5px sans-serif';
      ctx.textAlign = 'center';
      const shortName = n.name.replace('(四方广场)', '');
      const lbl = n.is_depot ? `[${n.id}]${shortName}` : `${n.id}·${shortName}`;
      const tw = ctx.measureText(lbl).width + 7;
      ctx.fillStyle = done ? 'rgba(236,253,245,0.92)' : 'rgba(255,255,255,0.9)';
      ctx.fillRect(x - tw / 2, y - (n.is_depot ? 28 : 22), tw, 15);
      ctx.fillStyle = n.is_depot ? '#0f172a' : (done ? '#047857' : '#1e293b');
      ctx.fillText(lbl, x, y - (n.is_depot ? 16 : 11));
    }
    ctx.restore();
  });

  // 4) 小食 & 小饭车辆动画（同点停靠时自动左右错开，避免重叠遮挡）
  const stS = evalVehicle('xiaoshi', curTime);
  const stF = evalVehicle('xiaofan', curTime);
  updateHud('S', stS);
  updateHud('F', stF);

  let offSX = 0, offFX = 0;
  if (stS && stF && Math.hypot(stS.x - stF.x, stS.y - stF.y) < 16) {
    offSX = -13;
    offFX = 13;
  }

  [[stS, '食', '#0284c7', offSX], [stF, '饭', '#ea580c', offFX]].forEach(([st, ch, col, dx]) => {
    if (!st) return;
    const vx = st.x + dx, vy = st.y;
    ctx.save();
    ctx.beginPath(); ctx.arc(vx, vy, 18, 0, Math.PI * 2);
    ctx.fillStyle = col; ctx.globalAlpha = 0.22; ctx.fill();
    ctx.globalAlpha = 1;
    ctx.beginPath(); ctx.arc(vx, vy, 12, 0, Math.PI * 2);
    ctx.fillStyle = col; ctx.fill();
    ctx.lineWidth = 2.5; ctx.strokeStyle = '#fff'; ctx.stroke();
    ctx.fillStyle = '#fff'; ctx.font = 'bold 10.5px sans-serif'; ctx.textAlign = 'center';
    ctx.fillText(ch, vx, vy + 3.5);
    ctx.restore();
  });
}

function tick(ts) {
  if (!lastTs) lastTs = ts;
  const dt = Math.min(0.08, (ts - lastTs) / 1000);
  lastTs = ts;
  if (playing && activeTrips.length) {
    const spd = Number(document.getElementById('speedSelect').value) || 40;
    curTime += dt * spd;
    if (curTime > tMax) curTime = tMin;
    syncSlider();
    drawFrame();
  }
  requestAnimationFrame(tick);
}

// ==================== 点击地图道路动态切换封路/拥堵 ====================
function pointToSegDist(px, py, x1, y1, x2, y2) {
  const dx = x2 - x1, dy = y2 - y1;
  const l2 = dx * dx + dy * dy;
  if (l2 < 1e-6) return Math.hypot(px - x1, py - y1);
  const t = Math.max(0, Math.min(1, ((px - x1) * dx + (py - y1) * dy) / l2));
  return Math.hypot(px - (x1 + t * dx), py - (y1 + t * dy));
}

canvas.addEventListener('click', async e => {
  const mode = document.getElementById('roadClickMode').value;
  if (mode === 'view' || !MAP_DATA) return;

  const rect = canvas.getBoundingClientRect();
  const mx = (e.clientX - rect.left) * (canvas.width / rect.width);
  const my = (e.clientY - rect.top) * (canvas.height / rect.height);

  let hitEdge = null, bestD = 12;
  MAP_DATA.edges.forEach(edge => {
    const [x1, y1] = nodeXY(edge.u), [x2, y2] = nodeXY(edge.v);
    const d = pointToSegDist(mx, my, x1, y1, x2, y2);
    if (d < bestD) { bestD = d; hitEdge = edge; }
  });
  if (!hitEdge) return;

  const blocked = MAP_DATA.edges.filter(x => x.blocked).map(x => [x.u, x.v]);
  const congested = MAP_DATA.edges.filter(x => x.congested).map(x => [x.u, x.v]);
  const same = (a, b) => (a[0] === b.u && a[1] === b.v) || (a[0] === b.v && a[1] === b.u);

  if (mode === 'block') {
    const idx = blocked.findIndex(p => same(p, hitEdge));
    if (idx >= 0) blocked.splice(idx, 1);
    else blocked.push([hitEdge.u, hitEdge.v]);
  } else {
    const idx = congested.findIndex(p => same(p, hitEdge));
    if (idx >= 0) congested.splice(idx, 1);
    else congested.push([hitEdge.u, hitEdge.v]);
  }

  try {
    const res = await apiPost('/api/road_events', { blocked, congested, congestion_factor: 2.5 });
    MAP_DATA = res.map;
    renderRoadPresets();
    renderAstarTable(MAP_DATA.pathfinding_benchmark);
    if (MAP_DATA.rejected_blocks && MAP_DATA.rejected_blocks.length > 0) {
      showToast(`割边保护已拦截：路段「${hitEdge.road_name}」封闭会导致站点孤立，已拒绝封闭！`, 'warn');
    } else {
      showToast(`已更新路段「${hitEdge.road_name}」状态并重算路径！`, 'ok');
    }
    await runPlan();
  } catch (err) {
    showToast(`更新道路失败: ${err.message}`, 'err');
  }
});

// 站点悬停提示
const tooltip = document.getElementById('mapTooltip');
canvas.addEventListener('mousemove', e => {
  if (!MAP_DATA) return;
  const rect = canvas.getBoundingClientRect();
  const mx = (e.clientX - rect.left) * (canvas.width / rect.width);
  const my = (e.clientY - rect.top) * (canvas.height / rect.height);
  let hit = null, bestD = 18;
  Object.values(MAP_DATA.nodes).forEach(n => {
    if (!n.is_station) return;
    const [nx, ny] = nodeXY(n.id);
    const d = Math.hypot(nx - mx, ny - my);
    if (d < bestD) { bestD = d; hit = n; }
  });
  if (hit) {
    let dSum = 0, pSum = 0;
    if (PLAN_DATA && PLAN_DATA.trips) {
      PLAN_DATA.trips.forEach(t => t.stops.forEach(st => {
        if (st.role === 'visit' && st.station_id === hit.id) { dSum += st.deliv; pSum += st.pick; }
      }));
    }
    tooltip.innerHTML = `<b>[${hit.id}] ${hit.name}</b><br>类别: ${hit.is_depot ? '快递中心(充电桩)' : hit.category}<br>本次规划: 派送 ${dSum} 件 / 揽收 ${pSum} 件`;
    tooltip.style.display = 'block';
    tooltip.style.left = `${Math.min(rect.width - 210, e.clientX - rect.left + 12)}px`;
    tooltip.style.top = `${Math.max(8, e.clientY - rect.top - 10)}px`;
  } else {
    tooltip.style.display = 'none';
  }
});
canvas.addEventListener('mouseleave', () => { tooltip.style.display = 'none'; });

// ==================== 逐趟时刻明细表 ====================
function renderTripTable(tripIdx) {
  selectedTripIdx = tripIdx;
  const trips = (PLAN_DATA && PLAN_DATA.trips) || [];
  const tabsEl = document.getElementById('tripTabs');
  tabsEl.innerHTML = trips.map(t =>
    `<button type="button" class="tab ${t.trip_index === tripIdx ? 'active' : ''}" data-idx="${t.trip_index}">
      #${t.trip_index} ${t.vehicle_name} (${t.slot_label} 第${t.wave_in_slot}趟)
    </button>`
  ).join('');

  tabsEl.querySelectorAll('.tab').forEach(btn => {
    btn.onclick = () => {
      const idx = Number(btn.dataset.idx);
      const t = trips.find(x => x.trip_index === idx);
      if (t) {
        const key = `${t.slot_label}_w${t.wave_in_slot}`;
        document.getElementById('waveSelect').value = key;
        setScope(key);
      }
      renderTripTable(idx);
      drawFrame();
    };
  });

  const t = trips.find(x => x.trip_index === tripIdx);
  if (!t) {
    document.getElementById('tripMeta').innerHTML = '';
    document.getElementById('stopTableWrap').innerHTML = '<div class="hint-text" style="padding:10px;">当前时段无可调度包裹（请尝试切换班次或“全天四班次仿真”）。</div>';
    return;
  }

  document.getElementById('tripMeta').innerHTML =
    `<span class="pill ${t.vehicle_id === 'xiaoshi' ? 's' : 'f'}">${t.vehicle_name}</span> ` +
    `<b>${t.start_depot_name} → ${t.end_depot_name}</b> | 里程 <b>${t.total_distance_m}m</b> | 派送 <b>${t.total_delivered}</b> / 揽收 <b>${t.total_picked}</b> | 峰值载重 <b>${t.peak_load}</b> | 电量 <b>${t.start_battery}% → ${t.end_battery}%</b>` +
    (t.note ? ` | <span style="color:#7c3aed">${t.note}</span>` : '');

  let html = `<table><thead><tr>
    <th class="num">步</th><th>停靠站点</th><th>到达 → 离开</th><th class="num">卸/揽</th>
    <th class="num">离站载重(送+取)</th><th class="num">电量变化</th><th class="num">路段(m)</th><th>途经道路交叉口轨迹</th>
  </tr></thead><tbody>`;
  t.stops.forEach((st, i) => {
    const op = st.role === 'visit' ? `-${st.deliv} / +${st.pick}` : (st.role === 'start' ? '发车装货' : '返站入库');
    const roadStr = (st.path || []).map(nid => {
      const n = MAP_DATA.nodes[String(nid)];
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
      <td style="color:#64748b;font-size:11px;max-width:340px;">${roadStr}</td>
    </tr>`;
  });
  html += '</tbody></table>';
  document.getElementById('stopTableWrap').innerHTML = html;
}

// ==================== 控件事件绑定 ====================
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
  if (!PLAN_DATA || !PLAN_DATA.uncompleted_text) return;
  document.getElementById('parcelText').value =
    `# 未完成包裹结转续跑（来源：${PLAN_DATA.source_name}）\n` + PLAN_DATA.uncompleted_text;
  document.getElementById('editorBox').classList.remove('hidden');
  document.getElementById('chkUseCustom').checked = true;
  showToast('已一键载入未完成结转包裹，正在续跑下一趟...', 'ok');
  await runPlan();
};

document.getElementById('btnRunPlan').onclick = runPlan;

function syncModeSlotState() {
  const isFullDay = document.getElementById('modeSelect').value === 'full_day';
  document.getElementById('slotSelect').disabled = isFullDay;
}
document.getElementById('modeSelect').onchange = syncModeSlotState;
syncModeSlotState();

document.getElementById('btnPlay').onclick = () => {
  playing = !playing;
  document.getElementById('btnPlay').textContent = playing ? '暂停' : '播放';
};
document.getElementById('btnRestart').onclick = () => {
  curTime = tMin; playing = true;
  document.getElementById('btnPlay').textContent = '暂停';
  syncSlider(); drawFrame();
};
document.getElementById('waveSelect').onchange = e => setScope(e.target.value);
document.getElementById('timeSlider').oninput = e => {
  const r = Number(e.target.value) / 1000;
  curTime = tMin + r * (tMax - tMin);
  syncSlider(); drawFrame();
};
['chkRoads', 'chkRoutes', 'chkLabels'].forEach(id => {
  document.getElementById(id).onchange = drawFrame;
});
document.getElementById('mapStyleSelect').onchange = e => {
  mapStyle = e.target.value;
  syncCanvasSizeForMap();
  drawFrame();
};

// 全量 15 组审计弹窗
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
    let html = `<div style="margin-bottom:12px;padding:10px 12px;background:#ecfdf5;border:1px solid #a7f3d0;border-radius:10px;font-size:13px;color:#065f46;">
      <b>全量 15 组测试集审计完成 ${roadNote}：</b>独立约束审计总违规 <b>${t.violations}</b> 次 |
      ALNS 相对贪心总计节距 <b>${fmtSign(t.saved_pct)}%</b>（${t.greedy_m}m → ${t.alns_m}m，较 CW+2Opt 进一步节省 <b>${fmtSign(t.alns_vs_cw_m)}m</b>）
    </div>`;
    html += `<table><thead><tr>
      <th>测试数据集</th><th class="num">件数</th><th class="num">贪心(m)</th><th class="num">CW+2Opt(m)</th>
      <th class="num">ALNS(m)</th><th class="num">ALNS节距</th><th class="num">趟数</th><th>约束审计</th>
    </tr></thead><tbody>`;
    res.rows.forEach(r => {
      const col = r.saved_pct >= 0 ? '#047857' : '#b91c1c';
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
    body.innerHTML = `<div style="color:#b91c1c;">批处理审计失败: ${err.message}</div>`;
  }
};
document.getElementById('btnCloseBench').onclick = () => {
  document.getElementById('benchModal').classList.add('hidden');
};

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

initApp();
requestAnimationFrame(tick);
