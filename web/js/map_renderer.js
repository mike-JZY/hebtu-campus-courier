/**
 * @file web/js/map_renderer.js
 * @brief 校园双层路网 Canvas 五层动画渲染器、物理插值引擎与地图鼠标交互模块。
 *
 * 模块职责：
 * - 双风格校园底图（手绘立体图 / 极简正交图）异步加载与等比画布自适应；
 * - 弧长参数化折线插值（interpPolyline）与四阶段车辆状态求值（evalVehicle）；
 * - Canvas 五层渲染（底图 -> 路网/交通事件 -> 路线/轨迹高亮/方向箭头 -> 24 站点 -> 双车防重叠图标 + HUD）；
 * - 60fps requestAnimationFrame 播放循环与画布点击切换封路/悬停提示交互。
 */

import { state, fmtClock, showToast, apiPost, updateTelemetryPlayhead } from './api.js';

// 获取地图主画布 DOM 元素及其 2D 绘图上下文
const canvas = document.getElementById('mapCanvas');
const ctx = canvas.getContext('2d');

// 双风格校园底图 Image 缓存与就绪标志
const mapImgs = {
  illustrated: new Image(),
  minimal: new Image(),
};
const imgReadyMap = { illustrated: false, minimal: false };
let lastTs = 0; // 上一帧高精度时间戳（ms），用于计算与帧率无关的时间步长 dt

// ==================== 底图管理与时间轴范围 ====================

/**
 * 根据当前底图自然宽高比动态调整 Canvas 逻辑像素高度（固定宽 1280px），防止底图被拉伸变形。
 */
export function syncCanvasSizeForMap() {
  const curImg = mapImgs[state.mapStyle];
  if (imgReadyMap[state.mapStyle] && curImg.naturalWidth > 0) {
    const ratio = curImg.naturalHeight / curImg.naturalWidth;
    canvas.width = 1280;
    canvas.height = Math.round(1280 * ratio);
    document.documentElement.style.setProperty('--map-ratio', (curImg.naturalWidth / curImg.naturalHeight).toFixed(4));
  }
}

/**
 * 并行预加载“手绘立体图”与“极简平面图”两套校园底图（缺失手绘底图时自动优雅回退至极简图）。
 */
export function initMapImages() {
  mapImgs.illustrated.onload = () => {
    imgReadyMap.illustrated = true;
    if (state.mapStyle === 'illustrated') { syncCanvasSizeForMap(); drawFrame(); }
  };
  mapImgs.illustrated.onerror = () => {
    state.mapStyle = 'minimal';
    const sel = document.getElementById('mapStyleSelect');
    if (sel) sel.value = 'minimal';
    syncCanvasSizeForMap();
    drawFrame();
  };
  mapImgs.minimal.onload = () => {
    imgReadyMap.minimal = true;
    if (state.mapStyle === 'minimal') { syncCanvasSizeForMap(); drawFrame(); }
  };
  mapImgs.illustrated.src = '/assets/campus_illustrated.jpg';
  mapImgs.minimal.src = '/assets/campus_minimal.png';
}

/**
 * 将所有规划行程按“班次标签 + 波次序号”归类，重建播放控制栏中的波次筛选下拉菜单。
 */
export function rebuildWaveSelector() {
  state.waveGroups = [];
  const map = new Map();
  (state.planData.trips || []).forEach(t => {
    const key = `${t.slot_label}_w${t.wave_in_slot}`;
    if (!map.has(key)) {
      const g = { key, label: `班次 ${t.slot_label} 第${t.wave_in_slot}轮`, trips: [] };
      map.set(key, g);
      state.waveGroups.push(g);
    }
    map.get(key).trips.push(t);
  });
  const sel = document.getElementById('waveSelect');
  sel.innerHTML = `<option value="ALL">全部波次 (${(state.planData.trips || []).length}趟)</option>` +
    state.waveGroups.map(w => `<option value="${w.key}">${w.label} (${w.trips.length}车)</option>`).join('');
}

/**
 * 切换动画回放范围（全部波次 'ALL' 或某个具体波次键），重算时间轴起止边界 [tMin, tMax] 并复位。
 * @param {string} scopeKey 波次筛选键值
 */
export function setScope(scopeKey) {
  if (!state.planData) return;
  if (scopeKey === 'ALL') {
    state.activeTrips = state.planData.trips || [];
  } else {
    const g = state.waveGroups.find(w => w.key === scopeKey);
    state.activeTrips = g ? g.trips : (state.planData.trips || []);
  }
  if (state.activeTrips.length) {
    state.tMin = Math.min(...state.activeTrips.map(t => t.start_time_sec));
    state.tMax = Math.max(...state.activeTrips.map(t => t.end_time_sec));
    if (state.tMax <= state.tMin) state.tMax = state.tMin + 60;
  } else {
    state.tMin = 9 * 3600;
    state.tMax = 9 * 3600 + 60;
  }
  state.curTime = state.tMin;
  syncSlider();
  drawFrame();
}

/**
 * 根据当前仿真时间 curTime 同步更新进度条滑块位置（0~1000）与数字时钟胶囊。
 */
export function syncSlider() {
  const ratio = (state.curTime - state.tMin) / Math.max(1, state.tMax - state.tMin);
  document.getElementById('timeSlider').value = Math.round(Math.max(0, Math.min(1, ratio)) * 1000);
  document.getElementById('clockLabel').textContent = fmtClock(state.curTime);
}

// ==================== 几何映射与物理插值 ====================

/**
 * 将路网节点 ID 转换为当前 Canvas 像素坐标 [x, y]，自动匹配手绘版 (ix, iy) 与极简版 (x, y)。
 */
function nodeXY(nid) {
  const n = state.mapData && state.mapData.nodes[String(nid)];
  if (!n) return [0, 0];
  const nx = (state.mapStyle === 'illustrated' && n.ix !== undefined) ? n.ix : n.x;
  const ny = (state.mapStyle === 'illustrated' && n.iy !== undefined) ? n.iy : n.y;
  return [nx * canvas.width, ny * canvas.height];
}

/**
 * 沿多段折线道路按欧氏弧长比例 frac ∈ [0, 1] 匀速插值，保证长直道与短弯道视觉车速一致。
 */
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

/**
 * 车辆实时状态求值器：区分“首趟前待命 / 始发装货 / 在途行驶 / 停站装卸 / 班次间平滑充电”全生命周期。
 */
function evalVehicle(vid, now) {
  const vTrips = state.activeTrips.filter(t => t.vehicle_id === vid).sort((a, b) => a.start_time_sec - b.start_time_sec);
  if (!vTrips.length) return null;

  const chargeRate = (state.planData && state.planData.config.charge_rate_per_min) || 1.0;

  // 阶段 1) 首趟发车之前：在起始快递中心待命，尚未装车
  if (now < vTrips[0].start_time_sec) {
    const firstStop = vTrips[0].stops[0];
    const [x, y] = nodeXY(firstStop.station_id);
    return {
      x, y, deliv: 0, pick: 0, bat: firstStop.bat_dep,
      status: `待命等待发车: ${firstStop.station_name} (${vTrips[0].slot_label})`,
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

  // 阶段 2) 始发快递中心装货发车
  if (now <= stops[0].depart_sec) {
    const [x, y] = nodeXY(stops[0].station_id);
    return {
      x, y, deliv: stops[0].on_deliv, pick: stops[0].on_pick, bat: stops[0].bat_dep,
      status: `发车装货: ${stops[0].station_name} (${chosen.slot_label} 第${chosen.wave_in_slot}趟)`,
    };
  }

  // 阶段 3) 在途行驶与站点装卸
  for (let i = 1; i < stops.length; i++) {
    const prev = stops[i - 1], cur = stops[i];
    if (now <= cur.arrive_sec) {
      const f = (now - prev.depart_sec) / Math.max(0.1, cur.arrive_sec - prev.depart_sec);
      const [x, y] = interpPolyline(cur.path, f);
      const bat = prev.bat_dep + (cur.bat_arr - prev.bat_dep) * f;
      return { x, y, deliv: prev.on_deliv, pick: prev.on_pick, bat, status: `行驶中: ${prev.station_name} → ${cur.station_name}` };
    }
    if (now <= cur.depart_sec) {
      const [x, y] = nodeXY(cur.station_id);
      const f = (now - cur.arrive_sec) / Math.max(0.1, cur.depart_sec - cur.arrive_sec);
      const bat = cur.bat_arr + (cur.bat_dep - cur.bat_arr) * f;
      const op = cur.role === 'visit' ? `停靠装卸: ${cur.station_name} (-${cur.deliv}/+${cur.pick})` : `返航入库卸件: ${cur.station_name}`;
      return { x, y, deliv: cur.on_deliv, pick: cur.on_pick, bat, status: op };
    }
  }

  // 阶段 4) 返航入库充电与班次间满电待命（按真实充电速率平滑插值）
  const last = stops[stops.length - 1];
  const [x, y] = nodeXY(last.station_id);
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
  return { x, y, deliv: 0, pick: 0, bat: idleBat, status };
}

// ==================== Canvas 辅助绘制与主渲染循环 ====================

/** 沿给定道路折线绘制前 frac 比例的“已驶过实线轨迹”。 */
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

/** 在折线总长 55% 处沿切线方向绘制实心三角方向箭头，清晰展示行驶流向。 */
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

/** 将单个车辆实时状态同步到双车 HUD 仪表盘。 */
function updateHud(prefix, st) {
  const maxCap = (state.planData && state.planData.config.max_capacity) || 100;
  document.getElementById(`hud${prefix}Clock`).textContent = fmtClock(state.curTime);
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
  const batEl = document.getElementById(`bar${prefix}B`);
  batEl.style.width = `${Math.max(0, Math.min(100, st.bat))}%`;
  batEl.classList.toggle('low', st.bat < 30 && st.bat >= 12);
  batEl.classList.toggle('critical', st.bat < 12);
  document.getElementById(`hud${prefix}Load`).textContent = `${tot}/${maxCap} (送${st.deliv}+取${st.pick})`;
  document.getElementById(`hud${prefix}Bat`).textContent = `${st.bat.toFixed(1)}%`;
}

/**
 * Canvas 五层主渲染器：底图 -> 路网/交通事件 -> 路线/轨迹高亮/箭头 -> 24 业务站点 -> 双车图标与 HUD。
 */
export function drawFrame() {
  if (!state.mapData) return;
  ctx.clearRect(0, 0, canvas.width, canvas.height);

  // 图层 0) 底图 + 昼夜自适应柔和氛围滤层及四周微柔暗角，使地图色温与时光塔背景自然融合
  const isDark = document.documentElement.getAttribute('data-theme') === 'dark';
  const curImg = mapImgs[state.mapStyle];
  if (imgReadyMap[state.mapStyle]) {
    ctx.drawImage(curImg, 0, 0, canvas.width, canvas.height);
    if (isDark) {
      ctx.fillStyle = state.mapStyle === 'illustrated' ? 'rgba(6, 13, 28, 0.34)' : 'rgba(6, 13, 28, 0.42)';
      ctx.fillRect(0, 0, canvas.width, canvas.height);
      const vg = ctx.createRadialGradient(
        canvas.width * 0.5, canvas.height * 0.5, canvas.width * 0.32,
        canvas.width * 0.5, canvas.height * 0.5, canvas.width * 0.62
      );
      vg.addColorStop(0, 'rgba(0, 0, 0, 0)');
      vg.addColorStop(1, 'rgba(5, 10, 22, 0.36)');
      ctx.fillStyle = vg;
      ctx.fillRect(0, 0, canvas.width, canvas.height);
    } else {
      ctx.fillStyle = state.mapStyle === 'illustrated' ? 'rgba(255, 250, 242, 0.07)' : 'rgba(255, 252, 246, 0.11)';
      ctx.fillRect(0, 0, canvas.width, canvas.height);
      const vg = ctx.createRadialGradient(
        canvas.width * 0.5, canvas.height * 0.5, canvas.width * 0.34,
        canvas.width * 0.5, canvas.height * 0.5, canvas.width * 0.64
      );
      vg.addColorStop(0, 'rgba(255, 255, 255, 0)');
      vg.addColorStop(1, 'rgba(244, 241, 234, 0.28)');
      ctx.fillStyle = vg;
      ctx.fillRect(0, 0, canvas.width, canvas.height);
    }
  } else {
    ctx.fillStyle = isDark ? '#0b1222' : '#f4f7f3';
    ctx.fillRect(0, 0, canvas.width, canvas.height);
  }

  const showRoads = document.getElementById('chkRoads').checked;
  const showRoutes = document.getElementById('chkRoutes').checked;
  const showLabels = document.getElementById('chkLabels').checked;

  // 图层 1) 双层路网骨架与动态封路/拥堵高亮
  if (showRoads) {
    state.mapData.edges.forEach(e => {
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

  // 独立统计已访问站点与活跃任务站点（不依赖路线勾选状态）
  const visitedNow = new Set();
  const activeStationIds = new Set();
  state.activeTrips.forEach(t => {
    t.stops.forEach((st, idx) => {
      if (idx === 0) return;
      if (st.role === 'visit') {
        activeStationIds.add(st.station_id);
        if (state.curTime >= st.arrive_sec) visitedNow.add(st.station_id);
      }
    });
  });

  // 图层 2) 规划路线：淡色预览全路径 + 实线高亮已驶过轨迹 + 方向箭头
  if (showRoutes) {
    state.activeTrips.forEach(t => {
      const isFocus = (t.trip_index === state.selectedTripIdx);
      const col = t.vehicle_id === 'xiaoshi' ? (isDark ? '#38bdf8' : '#2563eb') : (isDark ? '#fb923c' : '#ea580c');
      t.stops.forEach((st, idx) => {
        if (idx === 0 || !st.path || st.path.length < 2) return;
        const prev = t.stops[idx - 1];
        ctx.save();
        ctx.strokeStyle = col;
        ctx.lineCap = 'round'; ctx.lineJoin = 'round';

        ctx.beginPath();
        st.path.forEach((nid, k) => {
          const [px, py] = nodeXY(nid);
          if (k === 0) ctx.moveTo(px, py); else ctx.lineTo(px, py);
        });
        ctx.lineWidth = isFocus ? 3.8 : 2.4;
        ctx.globalAlpha = isFocus ? 0.34 : 0.22;
        ctx.stroke();

        if (state.curTime > prev.depart_sec) {
          const frac = (state.curTime >= st.arrive_sec)
            ? 1.0
            : (state.curTime - prev.depart_sec) / Math.max(0.1, st.arrive_sec - prev.depart_sec);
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

  // 图层 3) 24 个业务站点
  Object.values(state.mapData.nodes).forEach(n => {
    if (!n.is_station) return;
    const [x, y] = nodeXY(n.id);
    const done = visitedNow.has(n.id);
    const active = n.is_depot || activeStationIds.has(n.id);
    ctx.save();
    ctx.globalAlpha = active ? 1.0 : 0.48;
    ctx.beginPath();
    ctx.arc(x, y, n.is_depot ? 11 : (active ? 7.5 : 5.5), 0, Math.PI * 2);
    ctx.fillStyle = n.is_depot ? (n.id === 0 ? (isDark ? '#38bdf8' : '#2563eb') : (isDark ? '#fb923c' : '#ea580c')) : (done ? '#10b981' : '#ffffff');
    ctx.fill();
    ctx.lineWidth = n.is_depot ? 2.5 : 2;
    ctx.strokeStyle = n.is_depot ? '#ffffff' : (done ? '#ffffff' : (active ? '#0f172a' : '#64748b'));
    ctx.stroke();
    if (showLabels && (active || n.is_depot)) {
      ctx.font = n.is_depot ? 'bold 12px sans-serif' : '600 10.5px sans-serif';
      ctx.textAlign = 'center';
      const shortName = n.name.replace('(四方广场)', '');
      const lbl = n.is_depot ? `[${n.id}]${shortName}` : `${n.id}·${shortName}`;
      const tw = ctx.measureText(lbl).width + 10;
      const rx = x - tw / 2, ry = y - (n.is_depot ? 29 : 23), rh = 16;
      ctx.fillStyle = isDark
        ? (done ? 'rgba(6, 78, 59, 0.88)' : 'rgba(15, 23, 42, 0.82)')
        : (done ? 'rgba(236, 253, 245, 0.92)' : 'rgba(255, 255, 255, 0.88)');
      ctx.beginPath();
      if (ctx.roundRect) ctx.roundRect(rx, ry, tw, rh, 6);
      else ctx.rect(rx, ry, tw, rh);
      ctx.fill();
      ctx.lineWidth = 0.8;
      ctx.strokeStyle = isDark ? 'rgba(255,255,255,0.22)' : 'rgba(15,23,42,0.12)';
      ctx.stroke();
      ctx.fillStyle = isDark
        ? (done ? '#a7f3d0' : '#f8fafc')
        : (n.is_depot ? '#0f172a' : (done ? '#047857' : '#1e293b'));
      ctx.fillText(lbl, x, y - (n.is_depot ? 17 : 11.5));
    }
    ctx.restore();
  });

  // 图层 4) 小食 & 小饭车辆图标（同点停靠自动左右错开防遮挡）
  const stS = evalVehicle('xiaoshi', state.curTime);
  const stF = evalVehicle('xiaofan', state.curTime);
  updateHud('S', stS);
  updateHud('F', stF);
  updateTelemetryPlayhead();

  let offSX = 0, offFX = 0;
  if (stS && stF && Math.hypot(stS.x - stF.x, stS.y - stF.y) < 16) {
    offSX = -13;
    offFX = 13;
  }

  [[stS, '食', isDark ? '#38bdf8' : '#2563eb', offSX], [stF, '饭', isDark ? '#fb923c' : '#ea580c', offFX]].forEach(([st, ch, col, dx]) => {
    if (!st) return;
    const vx = st.x + dx, vy = st.y;
    ctx.save();
    ctx.beginPath(); ctx.arc(vx, vy, 20, 0, Math.PI * 2);
    ctx.fillStyle = col; ctx.globalAlpha = isDark ? 0.30 : 0.22; ctx.fill();
    ctx.globalAlpha = 1;
    ctx.shadowColor = col;
    ctx.shadowBlur = 12;
    ctx.beginPath(); ctx.arc(vx, vy, 12.5, 0, Math.PI * 2);
    ctx.fillStyle = col; ctx.fill();
    ctx.shadowBlur = 0;
    ctx.lineWidth = 2.4; ctx.strokeStyle = '#fff'; ctx.stroke();
    ctx.fillStyle = '#fff'; ctx.font = 'bold 10.5px sans-serif'; ctx.textAlign = 'center';
    ctx.fillText(ch, vx, vy + 3.5);
    ctx.restore();
  });
}

/** 启动浏览器 60fps requestAnimationFrame 动画推进主循环。 */
export function startAnimationLoop() {
  function tick(ts) {
    if (!lastTs) lastTs = ts;
    const dt = Math.min(0.08, (ts - lastTs) / 1000);
    lastTs = ts;
    if (state.playing && state.activeTrips.length) {
      const spd = Number(document.getElementById('speedSelect').value) || 40;
      state.curTime += dt * spd;
      if (state.curTime > state.tMax) state.curTime = state.tMin;
      syncSlider();
      drawFrame();
    }
    requestAnimationFrame(tick);
  }
  requestAnimationFrame(tick);
}

// ==================== 画布交互：点击道路封路/拥堵 + 站点悬停提示 ====================

/** 计算点 (px, py) 到线段 (x1, y1)-(x2, y2) 的最短欧氏距离（像素），用于道路拾取。 */
function pointToSegDist(px, py, x1, y1, x2, y2) {
  const dx = x2 - x1, dy = y2 - y1;
  const l2 = dx * dx + dy * dy;
  if (l2 < 1e-6) return Math.hypot(px - x1, py - y1);
  const t = Math.max(0, Math.min(1, ((px - x1) * dx + (py - y1) * dy) / l2));
  return Math.hypot(px - (x1 + t * dx), py - (y1 + t * dy));
}

/**
 * 绑定画布鼠标点击（动态切换封路/拥堵）与悬停（站点详情浮层）事件。
 * @param {() => Promise<void>} onRoadUpdated 路网变更后的回调（由主控制器刷新按钮、A* 表并重跑规划）
 */
export function bindMapInteractions(onRoadUpdated) {
  // 点击任意道路边动态切换封路或拥堵状态
  canvas.addEventListener('click', async e => {
    const mode = document.getElementById('roadClickMode').value;
    if (mode === 'view' || !state.mapData) return;

    const rect = canvas.getBoundingClientRect();
    const mx = (e.clientX - rect.left) * (canvas.width / rect.width);
    const my = (e.clientY - rect.top) * (canvas.height / rect.height);

    let hitEdge = null, bestD = 12;
    state.mapData.edges.forEach(edge => {
      const [x1, y1] = nodeXY(edge.u), [x2, y2] = nodeXY(edge.v);
      const d = pointToSegDist(mx, my, x1, y1, x2, y2);
      if (d < bestD) { bestD = d; hitEdge = edge; }
    });
    if (!hitEdge) return;

    const blocked = state.mapData.edges.filter(x => x.blocked).map(x => [x.u, x.v]);
    const congested = state.mapData.edges.filter(x => x.congested).map(x => [x.u, x.v]);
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
      state.mapData = res.map;
      if (state.mapData.rejected_blocks && state.mapData.rejected_blocks.length > 0) {
        showToast(`割边保护已拦截：路段「${hitEdge.road_name}」封闭会导致站点孤立，已拒绝封闭！`, 'warn');
      } else {
        showToast(`已更新路段「${hitEdge.road_name}」状态并重算路径！`, 'ok');
      }
      if (onRoadUpdated) await onRoadUpdated();
    } catch (err) {
      showToast(`更新道路失败: ${err.message}`, 'err');
    }
  });

  // 鼠标悬停业务站点展示编号、类别与送/揽件统计浮层
  const tooltip = document.getElementById('mapTooltip');
  canvas.addEventListener('mousemove', e => {
    if (!state.mapData) return;
    const rect = canvas.getBoundingClientRect();
    const mx = (e.clientX - rect.left) * (canvas.width / rect.width);
    const my = (e.clientY - rect.top) * (canvas.height / rect.height);
    let hit = null, bestD = 18;
    Object.values(state.mapData.nodes).forEach(n => {
      if (!n.is_station) return;
      const [nx, ny] = nodeXY(n.id);
      const d = Math.hypot(nx - mx, ny - my);
      if (d < bestD) { bestD = d; hit = n; }
    });
    if (hit) {
      let dSum = 0, pSum = 0;
      if (state.planData && state.planData.trips) {
        state.planData.trips.forEach(t => t.stops.forEach(st => {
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
}
