/**
 * @file web/js/api.js
 * @brief 前端共享应用状态、通用格式化工具、悬浮 Toast 提示与 REST JSON 通信封装模块。
 *
 * 模块职责（零循环依赖底层基础模块）：
 * - 集中维护前端全局只读/读写状态对象 state（路网、测试集清单、规划结果、播放时钟等）；
 * - 提供统一的 apiGet / apiPost 异步接口封装与错误处理。
 */

// ==================== 全局共享应用状态 ====================
export const state = {
  mapData: null,        // 当前从 /api/init 或 /api/road_events 获取的双层校园路网数据
  tests: [],            // 15 组内置测试数据集元信息列表
  planData: null,       // 最近一次 /api/plan 返回的完整调度规划结果
  mapStyle: 'illustrated', // 当前底图风格：'illustrated'(手绘立体图) 或 'minimal'(极简平面图)
  activeTrips: [],      // 当前回放窗口内的有效行程列表（全部波次或选定单波次）
  waveGroups: [],       // 按“班次 + 波次”分组后的下拉菜单数据源
  tMin: 9 * 3600,       // 回放时间窗口起点（秒，默认 09:00:00）
  tMax: 9 * 3600 + 60,  // 回放时间窗口终点（秒）
  curTime: 9 * 3600,    // 动画播放器当前仿真时钟（秒）
  playing: !(window.matchMedia && window.matchMedia('(prefers-reduced-motion: reduce)').matches),
  selectedTripIdx: -1,  // 时刻表中聚焦高亮的行程编号（-1 表示未聚焦）
  telemetryBounds: null, // 当前遥测 SVG 图表的时间轴映射边界，供地图动画游标联动
};

/**
 * 读取根元素当前生效的 CSS 主题变量值（适配浅色/深色双主题 SVG 渲染）。
 */
export function cssVar(name, fallback) {
  const v = getComputedStyle(document.documentElement).getPropertyValue(name).trim();
  return v || fallback;
}

/**
 * 将两张遥测 SVG 图表上的垂直实时游标线同步至当前仿真时间 state.curTime。
 */
export function updateTelemetryPlayhead() {
  if (!state.telemetryBounds) return;
  const { minT, maxT, padL, iw } = state.telemetryBounds;
  const ratio = Math.max(0, Math.min(1, (state.curTime - minT) / Math.max(1, maxT - minT)));
  const x = (padL + ratio * iw).toFixed(1);
  ['loadPlayhead', 'batPlayhead'].forEach(id => {
    const line = document.getElementById(id);
    if (line) {
      line.setAttribute('x1', x);
      line.setAttribute('x2', x);
    }
  });
}

// ==================== 通用工具函数 ====================

/**
 * 将一天内的秒数格式化为 "HH:MM:SS" 24 小时制时钟字符串。
 * @param {number} sec 自 00:00:00 起的秒数
 * @returns {string} 例如 "09:05:30"
 */
export function fmtClock(sec) {
  // 对负数钳制为 0 并四舍五入取整秒，防止浮点误差出现 60 秒或负时刻
  const s = Math.max(0, Math.round(sec));
  // 分别拆出小时（对 24 取模防止跨午夜溢出）、分钟、秒，并补足两位前导零
  const hh = String(Math.floor(s / 3600) % 24).padStart(2, '0');
  const mm = String(Math.floor((s % 3600) / 60)).padStart(2, '0');
  const ss = String(s % 60).padStart(2, '0');
  return `${hh}:${mm}:${ss}`;
}

// 保存当前提示条自动隐藏定时器句柄，便于连续触发提示时重置倒计时
let toastTimer = null;

/**
 * 在右上角弹出固定悬浮 Toast 通知提示，3.6 秒后自动隐藏（不挤压页面布局）。
 * @param {string} msg 提示文本内容
 * @param {'ok'|'warn'|'err'} kind 样式类别（成功/警告/错误）
 */
export function showToast(msg, kind = 'ok') {
  const el = document.getElementById('toast');
  // 使用 textContent 写入纯文本，避免潜在 XSS 注入
  el.textContent = msg;
  // 切换对应语义颜色样式并移除 hidden 类使其显示
  el.className = `toast ${kind}`;
  // 若上一次定时器仍未到期则先取消，防止提前把新消息关掉
  if (toastTimer) clearTimeout(toastTimer);
  toastTimer = setTimeout(() => el.classList.add('hidden'), 3600);
}

// ==================== REST JSON 通信封装 ====================

/**
 * 封装异步 GET 请求：发送 fetch、解析 JSON 并统一校验 HTTP 状态与后端 ok 字段。
 * @param {string} url 请求路径（可含查询参数）
 * @returns {Promise<object>} 后端返回的 JSON 对象
 */
export async function apiGet(url) {
  const r = await fetch(url);
  const data = await r.json();
  // HTTP 非 2xx 或业务层显式返回 ok === false 时抛出统一异常供调用方捕获提示
  if (!r.ok || data.ok === false) throw new Error(data.error || `HTTP ${r.status}`);
  return data;
}

/**
 * 封装异步 POST 请求：以 JSON 格式提交请求体并统一解析校验响应。
 * @param {string} url 接口路径
 * @param {object} payload 待序列化的请求参数对象
 * @returns {Promise<object>} 后端返回的 JSON 对象
 */
export async function apiPost(url, payload) {
  const r = await fetch(url, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    // payload 为空时默认发送空对象 "{}"，保证后端 JSON 解析器始终收到合法对象
    body: JSON.stringify(payload || {}),
  });
  const data = await r.json();
  if (!r.ok || data.ok === false) throw new Error(data.error || `HTTP ${r.status}`);
  return data;
}
