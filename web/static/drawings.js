(() => {
  const TOOL_NAMES = new Set([
    "cursor",
    "trend",
    "hline",
    "hray",
    "path",
    "rect",
    "fib",
    "eq11",
    "measure",
  ]);

  const COLOR_SWATCHES = [
    { id: "accent", label: "主题蓝" },
    { id: "mono", label: "黑白墨色" },
    { id: "#d93848", label: "红" },
    { id: "#089981", label: "绿" },
    { id: "#d99018", label: "琥珀" },
    { id: "#8b5cf6", label: "紫" },
  ];

  const PERIOD_SHORT = {
    minute: "分时",
    "1m": "1m",
    "5m": "5m",
    "15m": "15m",
    "30m": "30m",
    "60m": "1h",
    day: "日线",
    week: "周线",
    month: "月线",
  };

  const FIB_COMPACT = [0, 0.382, 0.5, 0.618, 1];
  const FIB_FULL = [0, 0.236, 0.382, 0.5, 0.618, 0.786, 1];

  const FONT_FAMILY = '"Adwaita Sans", "Inter", "Sarasa UI SC", "Noto Sans CJK SC", sans-serif';
  const HIT_TOL = 7;
  const HANDLE_HIT_TOL = 10;
  const MAGNET_PX = 24;

  function genId() {
    return "d_" + Date.now().toString(36) + "_" + Math.random().toString(36).slice(2, 7);
  }

  function hexToRgba(hex, alpha) {
    const clean = String(hex || "").replace("#", "").trim();
    if (clean.length !== 6) return `rgba(128, 128, 128, ${alpha})`;
    const r = parseInt(clean.slice(0, 2), 16);
    const g = parseInt(clean.slice(2, 4), 16);
    const b = parseInt(clean.slice(4, 6), 16);
    return `rgba(${r}, ${g}, ${b}, ${alpha})`;
  }

  function timeToUnixSec(t) {
    if (typeof t === "number") return t;
    if (typeof t === "string") {
      const m = t.match(/^(\d{4})-(\d{2})-(\d{2})/);
      if (m) return Date.UTC(+m[1], +m[2] - 1, +m[3], 15, 0, 0) / 1000;
    }
    if (t && typeof t === "object" && "year" in t) {
      return Date.UTC(t.year, t.month - 1, t.day, 15, 0, 0) / 1000;
    }
    return 0;
  }

  function dayKeyFromSec(sec) {
    const d = new Date(sec * 1000);
    const y = d.getUTCFullYear();
    const m = String(d.getUTCMonth() + 1).padStart(2, "0");
    const day = String(d.getUTCDate()).padStart(2, "0");
    return `${y}-${m}-${day}`;
  }

  function isDailyOrAbove(period) {
    return period === "day" || period === "week" || period === "month";
  }

  function distToSegment(px, py, x1, y1, x2, y2) {
    const dx = x2 - x1;
    const dy = y2 - y1;
    const lenSq = dx * dx + dy * dy;
    if (lenSq < 1e-6) return Math.hypot(px - x1, py - y1);
    let t = ((px - x1) * dx + (py - y1) * dy) / lenSq;
    t = Math.max(0, Math.min(1, t));
    return Math.hypot(px - (x1 + t * dx), py - (y1 + t * dy));
  }

  function distToRay(px, py, x1, y1, x2, y2) {
    const dx = x2 - x1;
    const dy = y2 - y1;
    const lenSq = dx * dx + dy * dy;
    if (lenSq < 1e-6) return Math.hypot(px - x1, py - y1);
    let t = ((px - x1) * dx + (py - y1) * dy) / lenSq;
    t = Math.max(0, t);
    return Math.hypot(px - (x1 + t * dx), py - (y1 + t * dy));
  }

  function setLineDash(ctx, style, lw) {
    const s = Math.max(1, lw || 1.5);
    if (style === "dashed") ctx.setLineDash([5 * (s * 0.65), 4 * (s * 0.65)]);
    else if (style === "dotted") ctx.setLineDash([1.5, 3.2]);
    else ctx.setLineDash([]);
  }

  function drawArrowHead(ctx, x1, y1, x2, y2, size, color) {
    const angle = Math.atan2(y2 - y1, x2 - x1);
    ctx.save();
    ctx.beginPath();
    ctx.moveTo(x2, y2);
    ctx.lineTo(x2 - size * Math.cos(angle - Math.PI / 6), y2 - size * Math.sin(angle - Math.PI / 6));
    ctx.moveTo(x2, y2);
    ctx.lineTo(x2 - size * Math.cos(angle + Math.PI / 6), y2 - size * Math.sin(angle + Math.PI / 6));
    ctx.strokeStyle = color;
    ctx.lineCap = "round";
    ctx.stroke();
    ctx.restore();
  }

  function drawRoundedRect(ctx, x, y, w, h, r) {
    const rad = Math.min(r, w / 2, h / 2);
    ctx.beginPath();
    ctx.moveTo(x + rad, y);
    ctx.arcTo(x + w, y, x + w, y + h, rad);
    ctx.arcTo(x + w, y + h, x, y + h, rad);
    ctx.arcTo(x, y + h, x, y, rad);
    ctx.arcTo(x, y, x + w, y, rad);
    ctx.closePath();
  }

  function fmtPrice(v, dec) {
    if (v === null || v === undefined || !Number.isFinite(Number(v))) return "--";
    return Number(v).toFixed(dec);
  }

  function fmtSigned(v, dec, suffix = "") {
    if (v === null || v === undefined || !Number.isFinite(Number(v))) return "--";
    const n = Number(v);
    return `${n > 0 ? "+" : ""}${n.toFixed(dec)}${suffix}`;
  }

  function formatDuration(secDiff, isIntraday) {
    const absSec = Math.abs(secDiff);
    if (!isIntraday || absSec >= 86400 * 2) {
      const days = Math.round(absSec / 86400);
      return `${days} 天`;
    }
    const totalMin = Math.round(absSec / 60);
    if (totalMin < 60) return `${totalMin} 分钟`;
    const h = Math.floor(totalMin / 60);
    const m = totalMin % 60;
    return m > 0 ? `${h}小时${m}分` : `${h}小时`;
  }

  function cloneDrawings(list) {
    return JSON.parse(JSON.stringify(list));
  }

  function createDrawingManager(opts) {
    const {
      container,
      stageEl,
      getChart,
      getSeries,
      getContext, // () => { code, period, adjust, scale, decimal, bars, palette }
      apiJSON,
    } = opts;

    const $ = (id) => document.getElementById(id);

    const mgrState = {
      tool: "cursor",
      magnet: localStorage.getItem("omatick.drawMagnet") === "1",
      stayMode: localStorage.getItem("omatick.drawStay") === "1",
      syncAll: localStorage.getItem("omatick.drawSyncAll") !== "0", // default ON
      hideAll: localStorage.getItem("omatick.drawHideAll") === "1",
      defaultColor: localStorage.getItem("omatick.drawColor") || "accent",
      defaultWidth: Number(localStorage.getItem("omatick.drawWidth") || "1.5") || 1.5,
      defaultStyle: localStorage.getItem("omatick.drawStyle") || "solid",

      code: "",
      drawings: [],
      undoStack: [],
      selectedId: null,
      hoverId: null,
      hoverHandleIdx: -1,

      // Active placement draft
      draft: null, // { type, anchors, ... }
      draftDownPos: null,
      lastPathClickTime: 0,
      lastPathClickPos: null,

      // Active measure overlay (transient, not persisted)
      measure: null, // { anchors: [p1, p2], frozen: false }
      measureDownPos: null,

      // Magnet visual preview point
      magnetSnap: null, // { x, y, price, label }

      // Active drag editing
      drag: null,

      // Cached bar time indices for fast mapping
      barTimesSec: [],
      barDayIndex: new Map(),
      medianBarSec: 86400,

      // Floating toolbar custom dragged position
      floatBarPos: null,
      clearMenuOpen: false,

      saveTimer: null,
      loadReqId: 0,
    };

    let attachedSeries = null;
    let requestChartUpdate = null;

    // ---------- Palette & Color Resolution ----------
    function resolvePalette() {
      const ctx = getContext();
      return ctx.palette || {
        isLight: true,
        surface: "#ffffff",
        surfaceElevated: "#ffffff",
        fg: "#131722",
        fgStrong: "#000000",
        fgDim: "#787b86",
        accent: "#2962ff",
        up: "#d93848",
        down: "#089981",
      };
    }

    function resolveColor(token) {
      const p = resolvePalette();
      if (!token || token === "accent") return p.accent;
      if (token === "mono") return p.isLight ? "#131722" : "#e6e9f2";
      return token;
    }

    function contrastTextColor(hex) {
      const clean = String(hex || "").replace("#", "").trim();
      if (clean.length !== 6) return "#ffffff";
      const r = parseInt(clean.slice(0, 2), 16);
      const g = parseInt(clean.slice(2, 4), 16);
      const b = parseInt(clean.slice(4, 6), 16);
      const luma = 0.299 * r + 0.587 * g + 0.114 * b;
      return luma > 165 ? "#131722" : "#ffffff";
    }

    // ---------- Bar Index Cache ----------
    function rebuildBarCache() {
      const ctx = getContext();
      const bars = ctx.bars || [];
      const secs = new Array(bars.length);
      const dayMap = new Map();
      for (let i = 0; i < bars.length; i++) {
        const s = timeToUnixSec(bars[i].time);
        secs[i] = s;
        const dk = dayKeyFromSec(s);
        if (!dayMap.has(dk)) dayMap.set(dk, i);
      }
      mgrState.barTimesSec = secs;
      mgrState.barDayIndex = dayMap;

      if (secs.length >= 2) {
        const diffs = [];
        const step = Math.max(1, Math.floor(secs.length / 40));
        for (let i = step; i < secs.length; i += step) {
          const d = secs[i] - secs[i - 1];
          if (d > 0) diffs.push(d);
        }
        diffs.sort((a, b) => a - b);
        mgrState.medianBarSec = diffs.length ? diffs[Math.floor(diffs.length / 2)] : 86400;
      } else {
        mgrState.medianBarSec = isDailyOrAbove(ctx.period) ? 86400 : 300;
      }
    }

    // ---------- Geometry & Coordinate Conversion ----------
    function getPlotBounds() {
      const chart = getChart();
      if (!chart) return { width: 0, height: 0 };
      const panes = chart.panes ? chart.panes() : [];
      const pane0H = panes.length > 0 && panes[0].getHeight
        ? panes[0].getHeight()
        : container.clientHeight - 28;
      let rightW = 68;
      try {
        const ps = chart.priceScale("right", 0);
        if (ps && typeof ps.width === "function") {
          const w = ps.width();
          if (w > 20) rightW = w;
        }
      } catch {}
      return {
        width: Math.max(0, container.clientWidth - rightW),
        height: Math.max(0, pane0H),
      };
    }

    function getPointerXY(e) {
      const rect = container.getBoundingClientRect();
      return { x: e.clientX - rect.left, y: e.clientY - rect.top };
    }

    function isInsidePlot(x, y) {
      const b = getPlotBounds();
      return x >= 0 && x <= b.width && y >= 0 && y <= b.height;
    }

    function logicalToAnchor(logical, price) {
      const secs = mgrState.barTimesSec;
      const n = secs.length;
      if (n === 0) return null;
      const idx = Math.round(logical);
      if (idx >= 0 && idx < n) {
        return { ts: secs[idx], offset: 0, price };
      }
      if (idx >= n) {
        return { ts: secs[n - 1], offset: idx - (n - 1), price };
      }
      return { ts: secs[0], offset: idx, price };
    }

    function anchorToLogical(anchor) {
      const secs = mgrState.barTimesSec;
      const n = secs.length;
      if (n === 0 || !anchor) return null;
      const ts = Number(anchor.ts || 0);
      const offset = Number(anchor.offset || 0);
      const ctx = getContext();

      // Exact/fast bounds check
      if (ts < secs[0]) {
        // Check same calendar day (e.g. intraday anchor viewed on daily or vice versa)
        const dk = dayKeyFromSec(ts);
        if (mgrState.barDayIndex.has(dk)) {
          return mgrState.barDayIndex.get(dk) + offset;
        }
        const diffBars = (ts - secs[0]) / Math.max(60, mgrState.medianBarSec);
        return diffBars + offset;
      }
      if (ts > secs[n - 1]) {
        const dk = dayKeyFromSec(ts);
        if (mgrState.barDayIndex.has(dk)) {
          return mgrState.barDayIndex.get(dk) + offset;
        }
        const diffBars = (ts - secs[n - 1]) / Math.max(60, mgrState.medianBarSec);
        return (n - 1) + diffBars + offset;
      }

      // Binary search for closest bar
      let lo = 0;
      let hi = n - 1;
      while (lo < hi) {
        const mid = (lo + hi) >> 1;
        if (secs[mid] < ts) lo = mid + 1;
        else hi = mid;
      }
      let baseIdx = lo;
      if (baseIdx > 0 && Math.abs(secs[baseIdx - 1] - ts) < Math.abs(secs[baseIdx] - ts)) {
        baseIdx = baseIdx - 1;
      }

      // If current chart is daily/week/month and anchor came from intraday of same day,
      // prefer matching calendar day exactly.
      if (isDailyOrAbove(ctx.period)) {
        const dk = dayKeyFromSec(ts);
        if (mgrState.barDayIndex.has(dk)) {
          baseIdx = mgrState.barDayIndex.get(dk);
        }
      }
      return baseIdx + offset;
    }

    function anchorToPoint(anchor) {
      const chart = getChart();
      const series = getSeries();
      if (!chart || !series || !anchor) return null;
      const logical = anchorToLogical(anchor);
      if (logical === null || !Number.isFinite(logical)) return null;
      const x = chart.timeScale().logicalToCoordinate(logical);
      const y = series.priceToCoordinate(anchor.price);
      if (x === null || y === null || !Number.isFinite(x) || !Number.isFinite(y)) return null;
      return { x, y, logical, price: anchor.price };
    }

    function screenToAnchor(x, y, applyMagnet = true) {
      const chart = getChart();
      const series = getSeries();
      const ctx = getContext();
      if (!chart || !series) return null;
      const logical = chart.timeScale().coordinateToLogical(x);
      let price = series.coordinateToPrice(y);
      if (logical === null || price === null || !Number.isFinite(logical) || !Number.isFinite(price)) {
        return null;
      }

      let snapInfo = null;
      const useMagnet = applyMagnet && mgrState.magnet;
      if (useMagnet && ctx.bars && ctx.bars.length > 0) {
        const idx = Math.round(logical);
        if (idx >= 0 && idx < ctx.bars.length) {
          const bar = ctx.bars[idx];
          const candidates = ctx.period === "minute"
            ? [{ p: bar.price, label: "价" }]
            : [
                { p: bar.high, label: "高" },
                { p: bar.low, label: "低" },
                { p: bar.open, label: "开" },
                { p: bar.close, label: "收" },
              ];
          let best = null;
          let bestDist = MAGNET_PX;
          for (const c of candidates) {
            if (!Number.isFinite(c.p)) continue;
            const cy = series.priceToCoordinate(c.p);
            if (cy === null || !Number.isFinite(cy)) continue;
            const d = Math.abs(cy - y);
            if (d <= bestDist) {
              bestDist = d;
              best = { p: c.p, cy, label: c.label };
            }
          }
          if (best) {
            price = best.p;
            const cx = chart.timeScale().logicalToCoordinate(idx);
            if (cx !== null && Number.isFinite(cx)) {
              snapInfo = { x: cx, y: best.cy, price: best.p, label: best.label };
            }
          }
        }
      }

      const anchor = logicalToAnchor(logical, price);
      return { anchor, snapInfo };
    }

    // ---------- Eq 1:1 Target Math ----------
    function computeEq11PointD(d, pA, pB, pC) {
      const chart = getChart();
      const series = getSeries();
      if (!chart || !series || !pA || !pB || !pC) return null;
      const ctx = getContext();
      const useRatio = Boolean(d.ratioMode) || (d.ratioMode === undefined && ctx.scale === "log");

      const dLogical = pC.logical + (pB.logical - pA.logical);
      let dPrice;
      if (useRatio && pA.price > 0 && pB.price > 0 && pC.price > 0) {
        dPrice = pC.price * (pB.price / pA.price);
      } else {
        dPrice = pC.price + (pB.price - pA.price);
      }
      const x = chart.timeScale().logicalToCoordinate(dLogical);
      const y = series.priceToCoordinate(dPrice);
      if (x === null || y === null || !Number.isFinite(x) || !Number.isFinite(y)) return null;
      return { x, y, logical: dLogical, price: dPrice, useRatio };
    }

    function computeEq11LevelPrice(d, pA, pB, pC, ratio) {
      const ctx = getContext();
      const useRatio = Boolean(d.ratioMode) || (d.ratioMode === undefined && ctx.scale === "log");
      if (useRatio && pA.price > 0 && pB.price > 0 && pC.price > 0) {
        return pC.price * Math.pow(pB.price / pA.price, ratio);
      }
      return pC.price + (pB.price - pA.price) * ratio;
    }

    // ---------- Visibility Filtering ----------
    function isDrawingVisible(d) {
      if (mgrState.hideAll) return false;
      const ctx = getContext();

      // HFQ prices are dramatically shifted compared to QFQ/None/Intraday
      const curAdjust = isDailyOrAbove(ctx.period) ? ctx.adjust : "qfq";
      const dAdjust = d.adjust || "qfq";
      if ((curAdjust === "hfq") !== (dAdjust === "hfq")) return false;

      // On 1-day minute chart, only show minute drawings or horizontal lines (avoid cluttered old diagonal lines)
      if (ctx.period === "minute") {
        if (d.period !== "minute" && d.type !== "hline") return false;
      }

      if (!mgrState.syncAll) {
        return d.period === ctx.period;
      }
      if (d.scope === "period") {
        return d.period === ctx.period;
      }
      return true;
    }

    function getVisibleDrawings() {
      return mgrState.drawings.filter(isDrawingVisible);
    }

    // ---------- Handles & Hit Testing ----------
    function getHandles(d) {
      const bounds = getPlotBounds();
      if (d.type === "hline") {
        const pt = anchorToPoint(d.anchors[0]);
        if (!pt) return [];
        const hx = Math.max(24, Math.min(bounds.width - 24, pt.x));
        return [{ x: hx, y: pt.y, kind: "anchor", idx: 0 }];
      }
      if (d.type === "rect") {
        const p0 = anchorToPoint(d.anchors[0]);
        const p1 = anchorToPoint(d.anchors[1]);
        if (!p0 || !p1) return [];
        return [
          { x: p0.x, y: p0.y, kind: "rectCorner", corner: 0 },
          { x: p1.x, y: p0.y, kind: "rectCorner", corner: 1 },
          { x: p1.x, y: p1.y, kind: "rectCorner", corner: 2 },
          { x: p0.x, y: p1.y, kind: "rectCorner", corner: 3 },
        ];
      }
      const out = [];
      for (let i = 0; i < d.anchors.length; i++) {
        const pt = anchorToPoint(d.anchors[i]);
        if (pt) out.push({ x: pt.x, y: pt.y, kind: "anchor", idx: i });
      }
      return out;
    }

    function hitTestHandle(d, x, y) {
      if (!d || d.locked) return -1;
      const handles = getHandles(d);
      for (let i = 0; i < handles.length; i++) {
        if (Math.hypot(x - handles[i].x, y - handles[i].y) <= HANDLE_HIT_TOL) {
          return i;
        }
      }
      return -1;
    }

    function hitTestDrawing(d, x, y) {
      const bounds = getPlotBounds();
      const series = getSeries();
      if (!series) return false;

      if (d.type === "hline") {
        const py = series.priceToCoordinate(d.anchors[0].price);
        return py !== null && Math.abs(y - py) <= HIT_TOL;
      }

      if (d.type === "hray") {
        const pt = anchorToPoint(d.anchors[0]);
        if (!pt) return false;
        return x >= pt.x - HIT_TOL && Math.abs(y - pt.y) <= HIT_TOL;
      }

      if (d.type === "trend") {
        const p0 = anchorToPoint(d.anchors[0]);
        const p1 = anchorToPoint(d.anchors[1]);
        if (!p0 || !p1) return false;
        const dist = d.extendRight
          ? distToRay(x, y, p0.x, p0.y, p1.x, p1.y)
          : distToSegment(x, y, p0.x, p0.y, p1.x, p1.y);
        return dist <= HIT_TOL;
      }

      if (d.type === "path") {
        const pts = d.anchors.map(anchorToPoint).filter(Boolean);
        for (let i = 1; i < pts.length; i++) {
          if (distToSegment(x, y, pts[i - 1].x, pts[i - 1].y, pts[i].x, pts[i].y) <= HIT_TOL) {
            return true;
          }
        }
        return false;
      }

      if (d.type === "rect") {
        const p0 = anchorToPoint(d.anchors[0]);
        const p1 = anchorToPoint(d.anchors[1]);
        if (!p0 || !p1) return false;
        const left = Math.min(p0.x, p1.x);
        const right = Math.max(p0.x, p1.x);
        const top = Math.min(p0.y, p1.y);
        const bottom = Math.max(p0.y, p1.y);
        // Hit inside box or near border
        return x >= left - HIT_TOL && x <= right + HIT_TOL && y >= top - HIT_TOL && y <= bottom + HIT_TOL;
      }

      if (d.type === "fib") {
        const p0 = anchorToPoint(d.anchors[0]);
        const p1 = anchorToPoint(d.anchors[1]);
        if (!p0 || !p1) return false;
        const left = Math.min(p0.x, p1.x);
        const right = d.extendRight ? bounds.width : Math.max(p0.x, p1.x);
        if (distToSegment(x, y, p0.x, p0.y, p1.x, p1.y) <= HIT_TOL) return true;
        const levels = d.fullLevels ? FIB_FULL : FIB_COMPACT;
        for (const r of levels) {
          const lvPrice = p1.price + (p0.price - p1.price) * r;
          const ly = series.priceToCoordinate(lvPrice);
          if (ly !== null && x >= left - HIT_TOL && x <= right + HIT_TOL && Math.abs(y - ly) <= HIT_TOL) {
            return true;
          }
        }
        return false;
      }

      if (d.type === "eq11") {
        const pA = anchorToPoint(d.anchors[0]);
        const pB = anchorToPoint(d.anchors[1]);
        const pC = anchorToPoint(d.anchors[2]);
        if (!pA || !pB) return false;
        if (distToSegment(x, y, pA.x, pA.y, pB.x, pB.y) <= HIT_TOL) return true;
        if (!pC) return false;
        if (distToSegment(x, y, pB.x, pB.y, pC.x, pC.y) <= HIT_TOL) return true;
        const pD = computeEq11PointD(d, pA, pB, pC);
        if (!pD) return false;
        if (distToSegment(x, y, pC.x, pC.y, pD.x, pD.y) <= HIT_TOL) return true;
        const capL = Math.min(pC.x, pD.x) - 10;
        const capR = Math.max(pC.x, pD.x) + 32;
        if (x >= capL && x <= capR && Math.abs(y - pD.y) <= HIT_TOL) return true;
        return false;
      }

      return false;
    }

    function findTopHit(x, y) {
      const visible = getVisibleDrawings();
      for (let i = visible.length - 1; i >= 0; i--) {
        if (hitTestDrawing(visible[i], x, y)) return visible[i];
      }
      return null;
    }

    // ---------- Canvas Drawing Renderers ----------
    function renderHandle(ctx, hx, hy, color, isHovered) {
      const p = resolvePalette();
      ctx.save();
      if (isHovered) {
        ctx.beginPath();
        ctx.arc(hx, hy, 8, 0, Math.PI * 2);
        ctx.fillStyle = hexToRgba(color, 0.18);
        ctx.fill();
      }
      ctx.beginPath();
      ctx.arc(hx, hy, 4.3, 0, Math.PI * 2);
      ctx.fillStyle = p.surface;
      ctx.fill();
      ctx.lineWidth = 1.8;
      ctx.strokeStyle = color;
      ctx.stroke();
      ctx.restore();
    }

    function renderSingleDrawing(ctx, d, width, height, isDraft) {
      const series = getSeries();
      if (!series) return;
      const appCtx = getContext();
      const dec = appCtx.decimal || 2;
      const color = resolveColor(d.color);
      const lw = d.lineWidth || 1.5;
      const isSelected = !isDraft && d.id === mgrState.selectedId;
      const isHovered = !isDraft && d.id === mgrState.hoverId;

      ctx.save();
      ctx.strokeStyle = color;
      ctx.fillStyle = color;
      ctx.lineWidth = isHovered && !isSelected ? lw + 0.4 : lw;
      ctx.lineJoin = "round";
      ctx.lineCap = "round";
      setLineDash(ctx, d.lineStyle || "solid", lw);

      if (d.type === "hline") {
        const y = series.priceToCoordinate(d.anchors[0].price);
        if (y === null || !Number.isFinite(y)) { ctx.restore(); return; }
        const py = Math.round(y) + 0.5;
        ctx.beginPath();
        ctx.moveTo(0, py);
        ctx.lineTo(width, py);
        ctx.stroke();
      } else if (d.type === "hray") {
        const pt = anchorToPoint(d.anchors[0]);
        if (!pt) { ctx.restore(); return; }
        const py = Math.round(pt.y) + 0.5;
        ctx.beginPath();
        ctx.moveTo(pt.x, py);
        ctx.lineTo(width, py);
        ctx.stroke();
      } else if (d.type === "trend") {
        const p0 = anchorToPoint(d.anchors[0]);
        const p1 = anchorToPoint(d.anchors[1]);
        if (!p0 || !p1) { ctx.restore(); return; }
        let x2 = p1.x;
        let y2 = p1.y;
        if (d.extendRight) {
          const dx = p1.x - p0.x;
          const dy = p1.y - p0.y;
          const len = Math.hypot(dx, dy);
          if (len > 0.5) {
            const mult = Math.max(width, height) * 3 / len;
            x2 = p0.x + dx * mult;
            y2 = p0.y + dy * mult;
          }
        }
        ctx.beginPath();
        ctx.moveTo(p0.x, p0.y);
        ctx.lineTo(x2, y2);
        ctx.stroke();
      } else if (d.type === "path") {
        const pts = d.anchors.map(anchorToPoint).filter(Boolean);
        if (pts.length >= 2) {
          ctx.beginPath();
          ctx.moveTo(pts[0].x, pts[0].y);
          for (let i = 1; i < pts.length; i++) {
            ctx.lineTo(pts[i].x, pts[i].y);
          }
          ctx.stroke();
          if (d.arrowEnd) {
            const a = pts[pts.length - 2];
            const b = pts[pts.length - 1];
            if (Math.hypot(b.x - a.x, b.y - a.y) > 8) {
              ctx.setLineDash([]);
              drawArrowHead(ctx, a.x, a.y, b.x, b.y, 9 + lw, color);
            }
          }
        }
        if (isDraft) {
          ctx.setLineDash([]);
          for (let i = 0; i < pts.length - 1; i++) {
            renderHandle(ctx, pts[i].x, pts[i].y, color, false);
          }
        }
      } else if (d.type === "rect") {
        const p0 = anchorToPoint(d.anchors[0]);
        const p1 = anchorToPoint(d.anchors[1]);
        if (!p0 || !p1) { ctx.restore(); return; }
        const left = Math.min(p0.x, p1.x);
        const top = Math.min(p0.y, p1.y);
        const rw = Math.abs(p1.x - p0.x);
        const rh = Math.abs(p1.y - p0.y);
        ctx.fillStyle = hexToRgba(color, resolvePalette().isLight ? 0.09 : 0.13);
        ctx.fillRect(left, top, rw, rh);
        ctx.strokeRect(left, top, rw, rh);
      } else if (d.type === "fib") {
        const p0 = anchorToPoint(d.anchors[0]);
        const p1 = anchorToPoint(d.anchors[1]);
        if (!p0 || !p1) { ctx.restore(); return; }
        const left = Math.min(p0.x, p1.x);
        const right = d.extendRight ? width : Math.max(p0.x, p1.x);
        if (right < 0 || left > width) { ctx.restore(); return; }
        const levels = d.fullLevels ? FIB_FULL : FIB_COMPACT;

        // Subtle golden-pocket tint between 0.382 and 0.618
        const y382 = series.priceToCoordinate(p1.price + (p0.price - p1.price) * 0.382);
        const y618 = series.priceToCoordinate(p1.price + (p0.price - p1.price) * 0.618);
        if (y382 !== null && y618 !== null && Math.abs(right - left) > 2) {
          ctx.fillStyle = hexToRgba(color, resolvePalette().isLight ? 0.055 : 0.08);
          ctx.fillRect(left, Math.min(y382, y618), right - left, Math.abs(y618 - y382));
        }

        // Subtle dashed diagonal connecting p0 -> p1
        ctx.save();
        ctx.strokeStyle = hexToRgba(color, 0.42);
        ctx.lineWidth = 1;
        ctx.setLineDash([4, 4]);
        ctx.beginPath();
        ctx.moveTo(p0.x, p0.y);
        ctx.lineTo(p1.x, p1.y);
        ctx.stroke();
        ctx.restore();

        ctx.font = `500 11px ${FONT_FAMILY}`;
        ctx.textBaseline = "bottom";

        for (const r of levels) {
          const lvPrice = p1.price + (p0.price - p1.price) * r;
          const ly = series.priceToCoordinate(lvPrice);
          if (ly === null || !Number.isFinite(ly)) continue;
          const py = Math.round(ly) + 0.5;
          const isKey = r === 0 || r === 1 || r === 0.5 || r === 0.618;

          ctx.save();
          ctx.strokeStyle = isKey ? color : hexToRgba(color, 0.62);
          ctx.lineWidth = (r === 0 || r === 1) ? lw : Math.max(1, lw - 0.35);
          if (r === 0 || r === 1) ctx.setLineDash([]);
          else setLineDash(ctx, d.lineStyle === "solid" ? "solid" : d.lineStyle, 1);
          ctx.beginPath();
          ctx.moveTo(left, py);
          ctx.lineTo(right, py);
          ctx.stroke();

          const label = `${r}  ${fmtPrice(lvPrice, dec)}`;
          ctx.fillStyle = isKey ? color : hexToRgba(color, 0.78);
          const lx = Math.max(4, left + 4);
          ctx.fillText(label, lx, py - 3);
          ctx.restore();
        }
      } else if (d.type === "eq11") {
        const pA = anchorToPoint(d.anchors[0]);
        const pB = anchorToPoint(d.anchors[1]);
        if (!pA || !pB) { ctx.restore(); return; }

        // Leg A -> B
        ctx.beginPath();
        ctx.moveTo(pA.x, pA.y);
        ctx.lineTo(pB.x, pB.y);
        ctx.stroke();

        // While placing 2nd point (no C yet), show AB move preview badge
        if (d.anchors.length < 3) {
          const diff = pB.price - pA.price;
          const pct = pA.price ? (diff / pA.price) * 100 : 0;
          const txt = `${fmtSigned(diff, dec)} (${fmtSigned(pct, 2, "%")})`;
          ctx.save();
          ctx.font = `500 11px ${FONT_FAMILY}`;
          ctx.fillStyle = color;
          ctx.textBaseline = "bottom";
          ctx.fillText(txt, pB.x + 8, pB.y - 6);
          ctx.restore();
          ctx.setLineDash([]);
          renderHandle(ctx, pA.x, pA.y, color, false);
        } else {
          const pC = anchorToPoint(d.anchors[2]);
          if (pC) {
            // Pullback connector B -> C (subtle dashed)
            ctx.save();
            ctx.strokeStyle = hexToRgba(color, 0.5);
            ctx.lineWidth = 1;
            ctx.setLineDash([4, 4]);
            ctx.beginPath();
            ctx.moveTo(pB.x, pB.y);
            ctx.lineTo(pC.x, pC.y);
            ctx.stroke();
            ctx.restore();

            const pD = computeEq11PointD(d, pA, pB, pC);
            if (pD) {
              // Subtle shaded band between C and D
              const bandL = Math.min(pC.x, pD.x);
              const bandR = Math.max(pC.x, pD.x);
              if (bandR - bandL > 2) {
                ctx.save();
                ctx.fillStyle = hexToRgba(color, resolvePalette().isLight ? 0.045 : 0.065);
                ctx.fillRect(bandL, Math.min(pC.y, pD.y), bandR - bandL, Math.abs(pD.y - pC.y));
                ctx.restore();
              }

              // Baseline at C (0)
              const cy = Math.round(pC.y) + 0.5;
              const capL = Math.min(pC.x, pD.x) - 6;
              const capR = Math.max(pC.x, pD.x) + 28;
              ctx.save();
              ctx.strokeStyle = hexToRgba(color, 0.35);
              ctx.lineWidth = 1;
              ctx.setLineDash([3, 3]);
              ctx.beginPath();
              ctx.moveTo(capL, cy);
              ctx.lineTo(capR, cy);
              ctx.stroke();
              ctx.restore();

              // Optional extra levels 0.5 & 1.618
              if (d.showExtra) {
                ctx.save();
                ctx.font = `500 10.5px ${FONT_FAMILY}`;
                ctx.textBaseline = "bottom";
                for (const r of [0.5, 1.618]) {
                  const lp = computeEq11LevelPrice(d, pA, pB, pC, r);
                  const ly = series.priceToCoordinate(lp);
                  if (ly === null || !Number.isFinite(ly)) continue;
                  const py = Math.round(ly) + 0.5;
                  ctx.strokeStyle = hexToRgba(color, 0.5);
                  ctx.lineWidth = 1;
                  ctx.setLineDash([4, 4]);
                  ctx.beginPath();
                  ctx.moveTo(capL, py);
                  ctx.lineTo(capR, py);
                  ctx.stroke();
                  ctx.fillStyle = hexToRgba(color, 0.8);
                  ctx.fillText(`${r}  ${fmtPrice(lp, dec)}`, capL + 2, py - 2);
                }
                ctx.restore();
              }

              // Projected 1:1 leg C -> D
              ctx.beginPath();
              ctx.moveTo(pC.x, pC.y);
              ctx.lineTo(pD.x, pD.y);
              ctx.stroke();

              // Small arrow at D
              if (Math.hypot(pD.x - pC.x, pD.y - pC.y) > 10) {
                ctx.save();
                ctx.setLineDash([]);
                drawArrowHead(ctx, pC.x, pC.y, pD.x, pD.y, 8 + lw, color);
                ctx.restore();
              }

              // Crisp 1:1 target horizontal line & label at D
              const dy = Math.round(pD.y) + 0.5;
              ctx.save();
              ctx.setLineDash([]);
              ctx.strokeStyle = color;
              ctx.lineWidth = Math.max(1.25, lw);
              ctx.beginPath();
              ctx.moveTo(capL, dy);
              ctx.lineTo(capR, dy);
              ctx.stroke();

              const pctFromC = pC.price ? ((pD.price - pC.price) / pC.price) * 100 : 0;
              const modeTag = pD.useRatio ? "1:1等比" : "1:1";
              const label = `${modeTag}  ${fmtPrice(pD.price, dec)} (${fmtSigned(pctFromC, 1, "%")})`;
              ctx.font = `600 11px ${FONT_FAMILY}`;
              const tw = ctx.measureText(label).width;
              if (capR >= 0 && capL <= width) {
                const pillW = tw + 10;
                const pillH = 18;
                const pillX = Math.max(4, Math.min(width - pillW - 4, capL));
                const isUp = pD.price >= pC.price;
                const pillY = isUp ? dy - pillH - 4 : dy + 4;

                drawRoundedRect(ctx, pillX, pillY, pillW, pillH, 4);
                ctx.fillStyle = color;
                ctx.fill();
                ctx.fillStyle = contrastTextColor(color);
                ctx.textBaseline = "middle";
                ctx.fillText(label, pillX + 5, pillY + pillH / 2 + 0.5);
              }
              ctx.restore();
            }

            if (isDraft) {
              ctx.setLineDash([]);
              renderHandle(ctx, pA.x, pA.y, color, false);
              renderHandle(ctx, pB.x, pB.y, color, false);
            }
          }
        }
      }

      // Selection / Hover Anchor Handles
      if ((isSelected || isHovered) && !isDraft) {
        ctx.setLineDash([]);
        const handles = getHandles(d);
        for (let i = 0; i < handles.length; i++) {
          const isHovHandle = isSelected && i === mgrState.hoverHandleIdx;
          if (isSelected || d.type === "trend" || d.type === "hray" || d.type === "hline") {
            renderHandle(ctx, handles[i].x, handles[i].y, color, isHovHandle);
          }
        }
      }

      ctx.restore();
    }

    function renderMeasure(ctx, width, height) {
      if (!mgrState.measure || mgrState.measure.anchors.length < 2) return;
      const p0 = anchorToPoint(mgrState.measure.anchors[0]);
      const p1 = anchorToPoint(mgrState.measure.anchors[1]);
      if (!p0 || !p1) return;

      const appCtx = getContext();
      const p = resolvePalette();
      const dec = appCtx.decimal || 2;
      const diff = p1.price - p0.price;
      const pct = p0.price ? (diff / p0.price) * 100 : 0;
      const isUp = diff >= 0;
      const tint = isUp ? p.up : p.down;

      const left = Math.min(p0.x, p1.x);
      const right = Math.max(p0.x, p1.x);
      const top = Math.min(p0.y, p1.y);
      const bottom = Math.max(p0.y, p1.y);
      const rw = right - left;
      const rh = bottom - top;

      ctx.save();
      // Shaded box
      ctx.fillStyle = hexToRgba(tint, p.isLight ? 0.11 : 0.16);
      ctx.fillRect(left, top, rw, rh);
      ctx.strokeStyle = hexToRgba(tint, 0.55);
      ctx.lineWidth = 1;
      ctx.strokeRect(Math.round(left) + 0.5, Math.round(top) + 0.5, Math.round(rw), Math.round(rh));

      // Center vertical & horizontal directional arrows (classic TradingView Ruler)
      const midX = (left + right) / 2;
      const midY = (top + bottom) / 2;
      ctx.strokeStyle = tint;
      ctx.lineWidth = 1.25;
      if (rh > 14) {
        ctx.beginPath();
        ctx.moveTo(midX, p0.y);
        ctx.lineTo(midX, p1.y);
        ctx.stroke();
        drawArrowHead(ctx, midX, p0.y, midX, p1.y, 7, tint);
      }
      if (rw > 14) {
        ctx.beginPath();
        ctx.moveTo(p0.x, midY);
        ctx.lineTo(p1.x, midY);
        ctx.stroke();
        drawArrowHead(ctx, p0.x, midY, p1.x, midY, 7, tint);
      }

      // Info Pill
      const barsDiff = Math.abs(Math.round(p1.logical - p0.logical));
      const secDiff = (mgrState.measure.anchors[1].ts - mgrState.measure.anchors[0].ts)
        + (mgrState.measure.anchors[1].offset - mgrState.measure.anchors[0].offset) * mgrState.medianBarSec;
      const dur = formatDuration(secDiff, !isDailyOrAbove(appCtx.period));

      const line1 = `${fmtSigned(diff, dec)} (${fmtSigned(pct, 2, "%")})`;
      const line2 = `${barsDiff} 根K线 · ${dur}`;

      ctx.font = `600 11.5px ${FONT_FAMILY}`;
      const w1 = ctx.measureText(line1).width;
      ctx.font = `400 10.5px ${FONT_FAMILY}`;
      const w2 = ctx.measureText(line2).width;

      const boxW = Math.max(w1, w2) + 20;
      const boxH = 38;
      let bx = midX - boxW / 2;
      bx = Math.max(8, Math.min(width - boxW - 8, bx));
      let by = isUp ? top - boxH - 8 : bottom + 8;
      if (by < 8) by = bottom + 8;
      if (by + boxH > height - 8) by = Math.max(8, top - boxH - 8);

      drawRoundedRect(ctx, bx, by, boxW, boxH, 6);
      ctx.fillStyle = tint;
      ctx.fill();

      const textCol = contrastTextColor(tint);
      ctx.fillStyle = textCol;
      ctx.textAlign = "center";
      ctx.textBaseline = "middle";
      ctx.font = `600 11.5px ${FONT_FAMILY}`;
      ctx.fillText(line1, bx + boxW / 2, by + 13);
      ctx.font = `400 10.5px ${FONT_FAMILY}`;
      ctx.globalAlpha = 0.92;
      ctx.fillText(line2, bx + boxW / 2, by + 27);

      ctx.restore();
    }

    function renderMagnetIndicator(ctx) {
      const snap = mgrState.magnetSnap;
      if (!snap) return;
      const p = resolvePalette();
      ctx.save();
      ctx.beginPath();
      ctx.arc(snap.x, snap.y, 5.5, 0, Math.PI * 2);
      ctx.strokeStyle = p.accent;
      ctx.lineWidth = 1.6;
      ctx.stroke();
      ctx.beginPath();
      ctx.arc(snap.x, snap.y, 2, 0, Math.PI * 2);
      ctx.fillStyle = p.accent;
      ctx.fill();
      ctx.restore();
    }

    // ---------- Lightweight Charts v5 ISeriesPrimitive ----------
    const paneView = {
      zOrder() {
        return "top";
      },
      renderer() {
        return {
          draw(target) {
            target.useMediaCoordinateSpace(({ context, mediaSize }) => {
              const { width, height } = mediaSize;
              const visible = getVisibleDrawings();
              for (const d of visible) {
                renderSingleDrawing(context, d, width, height, false);
              }
              if (mgrState.draft) {
                renderSingleDrawing(context, mgrState.draft, width, height, true);
              }
              if (mgrState.measure) {
                renderMeasure(context, width, height);
              }
              if (mgrState.magnetSnap) {
                renderMagnetIndicator(context);
              }
            });
          },
        };
      },
    };

    function buildPriceAxisViews() {
      const series = getSeries();
      if (!series || mgrState.hideAll) return [];
      const dec = getContext().decimal || 2;
      const views = [];

      const pushBadge = (price, colorToken) => {
        if (!Number.isFinite(price)) return;
        const bg = resolveColor(colorToken);
        const fg = contrastTextColor(bg);
        const text = fmtPrice(price, dec);
        views.push({
          coordinate() {
            const c = series.priceToCoordinate(price);
            return c === null ? -10000 : c;
          },
          text() {
            return text;
          },
          textColor() {
            return fg;
          },
          backColor() {
            return bg;
          },
          visible() {
            return true;
          },
          tickVisible() {
            return true;
          },
        });
      };

      const visible = getVisibleDrawings();
      for (const d of visible) {
        if (d.type === "hline" || d.type === "hray") {
          pushBadge(d.anchors[0].price, d.color);
        } else if (d.type === "eq11" && d.id === mgrState.selectedId && d.anchors.length >= 3) {
          const pA = anchorToPoint(d.anchors[0]);
          const pB = anchorToPoint(d.anchors[1]);
          const pC = anchorToPoint(d.anchors[2]);
          const pD = computeEq11PointD(d, pA, pB, pC);
          if (pD) pushBadge(pD.price, d.color);
        }
      }
      if (mgrState.draft && (mgrState.draft.type === "hline" || mgrState.draft.type === "hray")) {
        pushBadge(mgrState.draft.anchors[0].price, mgrState.draft.color);
      }
      return views;
    }

    let cachedPriceAxisViews = [];

    const primitive = {
      attached(param) {
        requestChartUpdate = param.requestUpdate;
      },
      detached() {
        requestChartUpdate = null;
      },
      updateAllViews() {
        cachedPriceAxisViews = buildPriceAxisViews();
      },
      paneViews() {
        return [paneView];
      },
      priceAxisViews() {
        return cachedPriceAxisViews;
      },
    };

    function redraw() {
      if (requestChartUpdate) requestChartUpdate();
    }

    // ---------- Undo & Persistence ----------
    function pushUndo(snapshot) {
      mgrState.undoStack.push(snapshot);
      if (mgrState.undoStack.length > 40) mgrState.undoStack.shift();
      updateRailUI();
    }

    function undo() {
      if (mgrState.undoStack.length === 0) return;
      mgrState.drawings = mgrState.undoStack.pop();
      if (mgrState.selectedId && !mgrState.drawings.some((x) => x.id === mgrState.selectedId)) {
        mgrState.selectedId = null;
      }
      updateRailUI();
      updateFloatBarUI();
      redraw();
      scheduleSave();
    }

    function scheduleSave() {
      const code = mgrState.code;
      if (!code) return;
      clearTimeout(mgrState.saveTimer);
      mgrState.saveTimer = setTimeout(() => {
        saveNow(code, mgrState.drawings);
      }, 280);
    }

    async function saveNow(code, items) {
      if (!code) return;
      try {
        await apiJSON(`/api/drawings?code=${encodeURIComponent(code)}`, {
          method: "PUT",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ items }),
        });
      } catch (err) {
        console.error("save drawings error:", err);
      }
    }

    async function loadForSymbol(code) {
      code = String(code || "").toLowerCase();
      if (!code) return;
      const reqId = ++mgrState.loadReqId;
      mgrState.code = code;
      mgrState.selectedId = null;
      mgrState.hoverId = null;
      mgrState.draft = null;
      mgrState.measure = null;
      mgrState.undoStack = [];
      updateHintPill();
      updateFloatBarUI();
      updateRailUI();

      try {
        const res = await apiJSON(`/api/drawings?code=${encodeURIComponent(code)}`);
        if (reqId !== mgrState.loadReqId) return;
        mgrState.drawings = Array.isArray(res.items) ? res.items : [];
      } catch (err) {
        if (reqId !== mgrState.loadReqId) return;
        mgrState.drawings = [];
      }
      updateRailUI();
      redraw();
    }

    // ---------- Tool & Draft Management ----------
    function setTool(tool) {
      if (!TOOL_NAMES.has(tool)) tool = "cursor";
      mgrState.tool = tool;
      mgrState.draft = null;
      mgrState.draftDownPos = null;
      mgrState.magnetSnap = null;
      if (tool !== "measure") {
        mgrState.measure = null;
        mgrState.measureDownPos = null;
      }
      if (tool !== "cursor") {
        mgrState.selectedId = null;
        updateFloatBarUI();
      }
      closeClearMenu();
      updateRailUI();
      updateHintPill();
      redraw();
    }

    function newDrawingBase(type, anchors) {
      const ctx = getContext();
      return {
        id: genId(),
        type,
        anchors,
        period: ctx.period,
        adjust: isDailyOrAbove(ctx.period) ? ctx.adjust : "qfq",
        scope: "all",
        color: mgrState.defaultColor,
        lineWidth: mgrState.defaultWidth,
        lineStyle: mgrState.defaultStyle,
        locked: false,
        extendRight: false,
        arrowEnd: false,
        fullLevels: false,
        ratioMode: type === "eq11" ? (ctx.scale === "log") : false,
        showExtra: false,
      };
    }

    function commitDraft(d) {
      const snap = cloneDrawings(mgrState.drawings);
      pushUndo(snap);
      mgrState.drawings.push(d);
      mgrState.draft = null;
      mgrState.draftDownPos = null;
      mgrState.magnetSnap = null;
      mgrState.selectedId = d.id;
      if (!mgrState.stayMode) {
        mgrState.tool = "cursor";
      }
      updateRailUI();
      updateFloatBarUI();
      updateHintPill();
      redraw();
      scheduleSave();
    }

    function finishPathDraft() {
      const d = mgrState.draft;
      if (!d || d.type !== "path") return;
      // Drop trailing rubber-band preview anchor
      if (d.anchors.length > 2) {
        d.anchors.pop();
      }
      if (d.anchors.length >= 2) {
        commitDraft(d);
      } else {
        mgrState.draft = null;
        updateHintPill();
        redraw();
      }
    }

    function cancelDraft() {
      if (mgrState.draft) {
        if (mgrState.draft.type === "path" && mgrState.draft.anchors.length >= 3) {
          finishPathDraft();
          return true;
        }
        mgrState.draft = null;
        mgrState.draftDownPos = null;
        mgrState.magnetSnap = null;
        updateHintPill();
        redraw();
        return true;
      }
      if (mgrState.measure) {
        mgrState.measure = null;
        mgrState.measureDownPos = null;
        if (!mgrState.stayMode) mgrState.tool = "cursor";
        updateRailUI();
        updateHintPill();
        redraw();
        return true;
      }
      if (mgrState.tool !== "cursor") {
        setTool("cursor");
        return true;
      }
      if (mgrState.selectedId) {
        mgrState.selectedId = null;
        updateFloatBarUI();
        redraw();
        return true;
      }
      return false;
    }

    function deleteSelected() {
      if (!mgrState.selectedId) return;
      const idx = mgrState.drawings.findIndex((x) => x.id === mgrState.selectedId);
      if (idx < 0) return;
      pushUndo(cloneDrawings(mgrState.drawings));
      mgrState.drawings.splice(idx, 1);
      mgrState.selectedId = null;
      updateFloatBarUI();
      updateRailUI();
      redraw();
      scheduleSave();
    }

    function clearDrawings(onlyCurrentPeriod) {
      closeClearMenu();
      const ctx = getContext();
      if (mgrState.drawings.length === 0) return;
      pushUndo(cloneDrawings(mgrState.drawings));
      if (onlyCurrentPeriod) {
        mgrState.drawings = mgrState.drawings.filter((d) => d.period !== ctx.period);
      } else {
        mgrState.drawings = [];
      }
      mgrState.selectedId = null;
      mgrState.draft = null;
      updateFloatBarUI();
      updateRailUI();
      redraw();
      scheduleSave();
    }

    // ---------- Chart Pan Lock ----------
    function setChartPanEnabled(enabled) {
      const chart = getChart();
      if (!chart) return;
      chart.applyOptions({
        handleScroll: { pressedMouseMove: enabled },
      });
    }

    // ---------- Pointer Event Handlers (Capture Phase on Chart Container) ----------
    function onPointerDown(e) {
      if (e.button === 2) {
        // Right click finishes path or cancels active draft
        if (mgrState.draft) {
          e.preventDefault();
          e.stopPropagation();
          if (mgrState.draft.type === "path" && mgrState.draft.anchors.length >= 3) {
            finishPathDraft();
          } else {
            mgrState.draft = null;
            updateHintPill();
            redraw();
          }
        }
        return;
      }
      if (e.button !== 0) return;

      closeClearMenu();
      const { x, y } = getPointerXY(e);
      if (!isInsidePlot(x, y)) return;

      // Dismiss frozen measure on any click
      if (mgrState.measure && mgrState.measure.frozen) {
        mgrState.measure = null;
        if (mgrState.tool === "measure" && !mgrState.stayMode) {
          mgrState.tool = "cursor";
          updateRailUI();
        }
        updateHintPill();
        redraw();
        if (mgrState.tool === "cursor") {
          // Let click continue naturally to select or pan
        } else {
          e.stopPropagation();
          e.preventDefault();
          return;
        }
      }

      // ---- 1. Measure Tool ----
      if (mgrState.tool === "measure") {
        e.stopPropagation();
        e.preventDefault();
        const res = screenToAnchor(x, y, true);
        if (!res) return;
        if (!mgrState.measure) {
          mgrState.measure = { anchors: [res.anchor, { ...res.anchor }], frozen: false };
          mgrState.measureDownPos = { x, y };
          setChartPanEnabled(false);
        } else {
          mgrState.measure.anchors[1] = res.anchor;
          mgrState.measure.frozen = true;
          mgrState.measureDownPos = null;
          setChartPanEnabled(true);
        }
        updateHintPill();
        redraw();
        return;
      }

      // ---- 2. Active Drawing Tool ----
      if (mgrState.tool !== "cursor") {
        e.stopPropagation();
        e.preventDefault();
        const res = screenToAnchor(x, y, true);
        if (!res) return;
        const a = res.anchor;

        // Single-click tools: Horizontal Line & Horizontal Ray
        if (mgrState.tool === "hline" || mgrState.tool === "hray") {
          const d = newDrawingBase(mgrState.tool, [a]);
          commitDraft(d);
          return;
        }

        // Two-click (or drag) tools: Trend, Rect, Fib
        if (mgrState.tool === "trend" || mgrState.tool === "rect" || mgrState.tool === "fib") {
          if (!mgrState.draft) {
            mgrState.draft = newDrawingBase(mgrState.tool, [a, { ...a }]);
            mgrState.draftDownPos = { x, y };
            setChartPanEnabled(false);
            updateHintPill();
            redraw();
          } else {
            mgrState.draft.anchors[1] = a;
            setChartPanEnabled(true);
            commitDraft(mgrState.draft);
          }
          return;
        }

        // Three-click tool: 1:1 Equal Measure (A -> B -> C)
        if (mgrState.tool === "eq11") {
          if (!mgrState.draft) {
            mgrState.draft = newDrawingBase("eq11", [a, { ...a }]);
            setChartPanEnabled(false);
            updateHintPill();
            redraw();
          } else if (mgrState.draft.anchors.length === 2) {
            mgrState.draft.anchors[1] = a;
            mgrState.draft.anchors.push({ ...a });
            updateHintPill();
            redraw();
          } else {
            mgrState.draft.anchors[2] = a;
            setChartPanEnabled(true);
            commitDraft(mgrState.draft);
          }
          return;
        }

        // Multi-click tool: Polyline / Path
        if (mgrState.tool === "path") {
          const now = Date.now();
          if (!mgrState.draft) {
            mgrState.draft = newDrawingBase("path", [a, { ...a }]);
            mgrState.lastPathClickTime = now;
            mgrState.lastPathClickPos = { x, y };
            setChartPanEnabled(false);
            updateHintPill();
            redraw();
          } else {
            // If user double-clicked or clicked directly on the previous vertex -> finish!
            const prevPos = mgrState.lastPathClickPos;
            const isCloseToPrev = prevPos && Math.hypot(x - prevPos.x, y - prevPos.y) <= 7;
            if (isCloseToPrev && mgrState.draft.anchors.length >= 3) {
              setChartPanEnabled(true);
              finishPathDraft();
              return;
            }
            mgrState.draft.anchors[mgrState.draft.anchors.length - 1] = a;
            mgrState.draft.anchors.push({ ...a });
            mgrState.lastPathClickTime = now;
            mgrState.lastPathClickPos = { x, y };
            updateHintPill();
            redraw();
          }
          return;
        }
      }

      // ---- 3. Cursor Mode: Handle / Drawing Selection & Drag ----
      const selected = mgrState.drawings.find((d) => d.id === mgrState.selectedId && isDrawingVisible(d));
      if (selected && !selected.locked) {
        const hIdx = hitTestHandle(selected, x, y);
        if (hIdx >= 0) {
          e.stopPropagation();
          e.preventDefault();
          const handles = getHandles(selected);
          mgrState.drag = {
            kind: "handle",
            drawing: selected,
            handle: handles[hIdx],
            snapshot: cloneDrawings(mgrState.drawings),
            moved: false,
            startX: x,
            startY: y,
          };
          setChartPanEnabled(false);
          try { container.setPointerCapture(e.pointerId); } catch {}
          return;
        }
      }

      const hit = findTopHit(x, y);
      if (hit) {
        e.stopPropagation();
        e.preventDefault();
        mgrState.selectedId = hit.id;
        updateFloatBarUI();
        redraw();

        if (!hit.locked) {
          const chart = getChart();
          const series = getSeries();
          const startLogical = chart.timeScale().coordinateToLogical(x);
          const startPrice = series.coordinateToPrice(y);
          if (startLogical !== null && startPrice !== null) {
            mgrState.drag = {
              kind: "body",
              drawing: hit,
              startX: x,
              startY: y,
              startLogical,
              startPrice,
              origAnchors: hit.anchors.map((a) => ({
                ...a,
                _logical: anchorToLogical(a),
              })),
              snapshot: cloneDrawings(mgrState.drawings),
              moved: false,
            };
            setChartPanEnabled(false);
            try { container.setPointerCapture(e.pointerId); } catch {}
          }
        }
        return;
      }

      // Clicked empty canvas -> deselect
      if (mgrState.selectedId) {
        mgrState.selectedId = null;
        updateFloatBarUI();
        redraw();
      }
    }

    function onPointerMove(e) {
      const { x, y } = getPointerXY(e);

      // ---- Active Dragging ----
      if (mgrState.drag) {
        e.stopPropagation();
        const dr = mgrState.drag;
        if (!dr.moved && Math.hypot(x - dr.startX, y - dr.startY) > 2) {
          dr.moved = true;
        }
        if (!dr.moved) return;

        if (dr.kind === "handle") {
          const res = screenToAnchor(x, y, true);
          if (!res) return;
          mgrState.magnetSnap = res.snapInfo;
          const a = res.anchor;
          const d = dr.drawing;
          if (dr.handle.kind === "rectCorner") {
            const c = dr.handle.corner;
            if (c === 0) {
              d.anchors[0] = a;
            } else if (c === 1) {
              d.anchors[1] = { ts: a.ts, offset: a.offset, price: d.anchors[1].price };
              d.anchors[0] = { ts: d.anchors[0].ts, offset: d.anchors[0].offset, price: a.price };
            } else if (c === 2) {
              d.anchors[1] = a;
            } else if (c === 3) {
              d.anchors[0] = { ts: a.ts, offset: a.offset, price: d.anchors[0].price };
              d.anchors[1] = { ts: d.anchors[1].ts, offset: d.anchors[1].offset, price: a.price };
            }
          } else {
            d.anchors[dr.handle.idx] = a;
          }
          redraw();
          return;
        }

        if (dr.kind === "body") {
          const chart = getChart();
          const series = getSeries();
          const ctx = getContext();
          const curLogical = chart.timeScale().coordinateToLogical(x);
          const curPrice = series.coordinateToPrice(y);
          if (curLogical === null || curPrice === null) return;
          const dLogical = curLogical - dr.startLogical;
          const isLog = ctx.scale === "log" && dr.startPrice > 0 && curPrice > 0;
          const priceDelta = curPrice - dr.startPrice;
          const priceRatio = isLog ? curPrice / dr.startPrice : 1;

          dr.drawing.anchors = dr.origAnchors.map((orig) => {
            const nextPrice = isLog ? orig.price * priceRatio : orig.price + priceDelta;
            if (dr.drawing.type === "hline") {
              return { ts: orig.ts, offset: orig.offset, price: nextPrice };
            }
            const nextLogical = (orig._logical ?? 0) + dLogical;
            return logicalToAnchor(nextLogical, nextPrice) || { ...orig, price: nextPrice };
          });
          redraw();
          return;
        }
      }

      // ---- Active Measure Preview ----
      if (mgrState.measure && !mgrState.measure.frozen) {
        const res = screenToAnchor(x, y, true);
        if (res) {
          mgrState.measure.anchors[1] = res.anchor;
          mgrState.magnetSnap = res.snapInfo;
          redraw();
        }
        return;
      }

      // ---- Active Drawing Draft Preview ----
      if (mgrState.draft) {
        const res = screenToAnchor(x, y, true);
        if (res) {
          mgrState.draft.anchors[mgrState.draft.anchors.length - 1] = res.anchor;
          mgrState.magnetSnap = res.snapInfo;
          redraw();
        }
        return;
      }

      // ---- Hover Magnet Preview when Tool Active ----
      if (mgrState.tool !== "cursor") {
        if (isInsidePlot(x, y)) {
          const res = screenToAnchor(x, y, true);
          const nextSnap = res ? res.snapInfo : null;
          const changed = Boolean(nextSnap) !== Boolean(mgrState.magnetSnap)
            || (nextSnap && mgrState.magnetSnap && (nextSnap.x !== mgrState.magnetSnap.x || nextSnap.y !== mgrState.magnetSnap.y));
          mgrState.magnetSnap = nextSnap;
          if (changed) redraw();
        } else if (mgrState.magnetSnap) {
          mgrState.magnetSnap = null;
          redraw();
        }
        return;
      }

      // ---- Cursor Mode Hover Detection ----
      if (!isInsidePlot(x, y)) {
        if (mgrState.hoverId !== null || mgrState.hoverHandleIdx !== -1) {
          mgrState.hoverId = null;
          mgrState.hoverHandleIdx = -1;
          redraw();
        }
        return;
      }

      let nextHoverId = null;
      let nextHandleIdx = -1;

      const selected = mgrState.drawings.find((d) => d.id === mgrState.selectedId && isDrawingVisible(d));
      if (selected && !selected.locked) {
        nextHandleIdx = hitTestHandle(selected, x, y);
        if (nextHandleIdx >= 0) nextHoverId = selected.id;
      }
      if (!nextHoverId) {
        const hit = findTopHit(x, y);
        if (hit) nextHoverId = hit.id;
      }

      if (nextHoverId !== mgrState.hoverId || nextHandleIdx !== mgrState.hoverHandleIdx) {
        mgrState.hoverId = nextHoverId;
        mgrState.hoverHandleIdx = nextHandleIdx;
        redraw();
      }
    }

    function onPointerUp(e) {
      if (mgrState.drag) {
        const dr = mgrState.drag;
        mgrState.drag = null;
        mgrState.magnetSnap = null;
        setChartPanEnabled(true);
        try { container.releasePointerCapture(e.pointerId); } catch {}
        if (dr.moved) {
          pushUndo(dr.snapshot);
          scheduleSave();
        }
        redraw();
        return;
      }

      // Support Press-Drag-Release for 2-point tools & Measure
      const { x, y } = getPointerXY(e);
      if (mgrState.measure && !mgrState.measure.frozen && mgrState.measureDownPos) {
        const dist = Math.hypot(x - mgrState.measureDownPos.x, y - mgrState.measureDownPos.y);
        mgrState.measureDownPos = null;
        if (dist > 14) {
          mgrState.measure.frozen = true;
          mgrState.magnetSnap = null;
          setChartPanEnabled(true);
          updateHintPill();
          redraw();
        } else {
          setChartPanEnabled(true);
        }
        return;
      }

      if (mgrState.draft && mgrState.draftDownPos) {
        const dist = Math.hypot(x - mgrState.draftDownPos.x, y - mgrState.draftDownPos.y);
        mgrState.draftDownPos = null;
        setChartPanEnabled(true);
        if (dist > 14 && (mgrState.draft.type === "trend" || mgrState.draft.type === "rect" || mgrState.draft.type === "fib")) {
          const res = screenToAnchor(x, y, true);
          if (res) mgrState.draft.anchors[1] = res.anchor;
          commitDraft(mgrState.draft);
        }
      }
    }

    function onDblClick(e) {
      if (mgrState.draft && mgrState.draft.type === "path") {
        e.preventDefault();
        e.stopPropagation();
        setChartPanEnabled(true);
        finishPathDraft();
      }
    }

    function onContextMenu(e) {
      const { x, y } = getPointerXY(e);
      if (!isInsidePlot(x, y)) return;
      if (mgrState.draft || mgrState.measure) {
        e.preventDefault();
        return;
      }
      const hit = findTopHit(x, y);
      if (hit) {
        e.preventDefault();
        mgrState.selectedId = hit.id;
        updateFloatBarUI();
        redraw();
      }
    }

    // ---------- Cursor Hint for app.js ----------
    function getCursorOverride(x, y) {
      if (!isInsidePlot(x, y)) return null;
      if (mgrState.drag) return "grabbing";
      if (mgrState.tool !== "cursor") return "crosshair";
      if (mgrState.hoverHandleIdx >= 0) {
        const sel = mgrState.drawings.find((d) => d.id === mgrState.selectedId);
        if (sel && sel.type === "hline") return "ns-resize";
        return "grab";
      }
      if (mgrState.hoverId) return "pointer";
      return null;
    }

    // ---------- Rail UI & Floating Toolbar UI ----------
    function closeClearMenu() {
      mgrState.clearMenuOpen = false;
      const menu = $("drawClearMenu");
      if (menu) menu.classList.add("hidden");
    }

    function updateHintPill() {
      const pill = $("drawHintPill");
      if (!pill) return;
      let text = "";
      if (mgrState.draft) {
        if (mgrState.draft.type === "path") {
          text = "折线：单击继续添加拐点 · 双击或右键完成";
        } else if (mgrState.draft.type === "eq11") {
          text = mgrState.draft.anchors.length === 2
            ? "1:1 等距：请点击第 2 点（波段终点）"
            : "1:1 等距：请点击第 3 点（回调起点，自动投射 1:1 目标）";
        } else if (mgrState.draft.type === "trend") {
          text = "趋势线：点击第 2 点完成";
        } else if (mgrState.draft.type === "rect") {
          text = "矩形：点击对角点完成";
        } else if (mgrState.draft.type === "fib") {
          text = "斐波那契：点击终点完成";
        }
      } else if (mgrState.tool === "eq11") {
        text = "1:1 等距：请点击第 1 点（波段起点）";
      } else if (mgrState.tool === "path") {
        text = "折线：单击起点开始，双击或右键结束";
      } else if (mgrState.tool === "measure") {
        text = mgrState.measure && mgrState.measure.frozen
          ? "测距尺：点击图表任意处关闭"
          : "测距尺：点击起点并移动至终点";
      }
      if (text) {
        pill.textContent = text;
        pill.classList.remove("hidden");
      } else {
        pill.classList.add("hidden");
      }
    }

    function updateRailUI() {
      document.querySelectorAll("#drawRail [data-tool]").forEach((btn) => {
        btn.classList.toggle("active", btn.dataset.tool === mgrState.tool);
      });

      const magBtn = $("drawMagnetBtn");
      if (magBtn) {
        magBtn.classList.toggle("active", mgrState.magnet);
        magBtn.title = mgrState.magnet
          ? "磁铁吸附：已开启（自动吸附 K 线高低开收，点击关闭）"
          : "磁铁吸附：关闭（点击开启自动吸附 K 线高低开收）";
      }

      const stayBtn = $("drawStayBtn");
      if (stayBtn) {
        stayBtn.classList.toggle("active", mgrState.stayMode);
        stayBtn.title = mgrState.stayMode
          ? "连续画线模式：已开启（画完保持当前工具，点击关闭）"
          : "连续画线模式：关闭（开启后画完自动保持当前工具）";
      }

      const syncBtn = $("drawSyncBtn");
      if (syncBtn) {
        syncBtn.classList.toggle("active", mgrState.syncAll);
        syncBtn.title = mgrState.syncAll
          ? "跨周期显示：已开启（切周期自动同步画线，点击切为仅当前周期）"
          : "跨周期显示：仅当前周期（点击开启跨周期同步）";
      }

      const hideBtn = $("drawHideBtn");
      if (hideBtn) {
        hideBtn.classList.toggle("warn-on", mgrState.hideAll);
        hideBtn.title = mgrState.hideAll ? "已隐藏全部画线（点击恢复显示）" : "隐藏全部画线";
        hideBtn.innerHTML = mgrState.hideAll
          ? `<svg viewBox="0 0 20 20" fill="none" stroke="currentColor" stroke-width="1.35" stroke-linecap="round" stroke-linejoin="round">
               <path d="M2.5 10s2.8-4.8 7.5-4.8c1.6 0 3 .5 4.2 1.3"></path>
               <path d="M17.5 10s-2.8 4.8-7.5 4.8c-1.6 0-3-.5-4.2-1.3"></path>
               <line x1="3.5" y1="3.5" x2="16.5" y2="16.5"></line>
             </svg>`
          : `<svg viewBox="0 0 20 20" fill="none" stroke="currentColor" stroke-width="1.35" stroke-linecap="round" stroke-linejoin="round">
               <path d="M2.5 10s2.8-4.8 7.5-4.8S17.5 10 17.5 10s-2.8 4.8-7.5 4.8S2.5 10 2.5 10z"></path>
               <circle cx="10" cy="10" r="2.1"></circle>
             </svg>`;
      }

      const undoBtn = $("drawUndoBtn");
      if (undoBtn) {
        undoBtn.disabled = mgrState.undoStack.length === 0;
      }

      const clearBtn = $("drawClearBtn");
      if (clearBtn) {
        clearBtn.disabled = mgrState.drawings.length === 0;
      }
    }

    function updateFloatBarUI() {
      const bar = $("drawFloatBar");
      if (!bar) return;
      const d = mgrState.drawings.find((x) => x.id === mgrState.selectedId && isDrawingVisible(x));
      if (!d) {
        bar.classList.add("hidden");
        return;
      }
      bar.classList.remove("hidden");

      // Position
      if (mgrState.floatBarPos) {
        bar.style.left = `${mgrState.floatBarPos.left}px`;
        bar.style.top = `${mgrState.floatBarPos.top}px`;
        bar.style.transform = "none";
      }

      // Colors
      const colorsEl = $("drawFloatColors");
      colorsEl.innerHTML = COLOR_SWATCHES.map((sw) => {
        const hex = resolveColor(sw.id);
        const active = (d.color || "accent") === sw.id ? "active" : "";
        return `<button class="dfb-swatch ${active}" data-color="${sw.id}" title="${sw.label}">
          <span class="dfb-swatch-dot" style="background:${hex}"></span>
        </button>`;
      }).join("");

      // Width
      const lw = d.lineWidth || 1.5;
      const wLabel = lw >= 2.5 ? "3px" : lw >= 1.8 ? "2px" : "1px";
      $("drawFloatWidth").innerHTML = `<svg viewBox="0 0 18 14" fill="none" stroke="currentColor" stroke-linecap="round">
        <line x1="2" y1="7" x2="16" y2="7" stroke-width="${lw >= 2.5 ? 3 : lw >= 1.8 ? 2 : 1.2}"></line>
      </svg><span>${wLabel}</span>`;

      // Line Style
      const st = d.lineStyle || "solid";
      const dashAttr = st === "dashed" ? 'stroke-dasharray="4 3"' : st === "dotted" ? 'stroke-dasharray="1.3 2.6"' : "";
      $("drawFloatStyle").innerHTML = `<svg viewBox="0 0 18 14" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round">
        <line x1="2" y1="7" x2="16" y2="7" ${dashAttr}></line>
      </svg>`;

      // Tool-specific toggles
      const extraEl = $("drawFloatExtra");
      const extraBtns = [];
      if (d.type === "trend") {
        extraBtns.push(`<button class="dfb-text-btn ${d.extendRight ? "active" : ""}" data-extra="extendRight" title="向右无限延伸为射线">延长</button>`);
      } else if (d.type === "path") {
        extraBtns.push(`<button class="dfb-text-btn ${d.arrowEnd ? "active" : ""}" data-extra="arrowEnd" title="在末端显示方向箭头">箭头</button>`);
      } else if (d.type === "fib") {
        extraBtns.push(`<button class="dfb-text-btn ${d.fullLevels ? "active" : ""}" data-extra="fullLevels" title="切换 5 档简洁 / 7 档完整斐波那契">完整</button>`);
        extraBtns.push(`<button class="dfb-text-btn ${d.extendRight ? "active" : ""}" data-extra="extendRight" title="向右延伸水平位">延长</button>`);
      } else if (d.type === "eq11") {
        extraBtns.push(`<button class="dfb-text-btn ${d.ratioMode ? "active" : ""}" data-extra="ratioMode" title="切换等差（价差1:1）/ 等比（涨幅1:1）">等比</button>`);
        extraBtns.push(`<button class="dfb-text-btn ${d.showExtra ? "active" : ""}" data-extra="showExtra" title="显示 0.5 与 1.618 辅助位">0.5/1.618</button>`);
      }
      extraEl.innerHTML = extraBtns.join("");

      // Per-drawing timeframe scope button
      const scopeBtn = $("drawFloatScope");
      const originLabel = PERIOD_SHORT[d.period] || d.period || "当前";
      const isAll = d.scope !== "period";
      scopeBtn.textContent = isAll ? "全周期" : `仅${originLabel}`;
      scopeBtn.classList.toggle("active", isAll);
      scopeBtn.title = isAll
        ? `当前：所有周期可见（点击改为仅在${originLabel}显示）`
        : `当前：仅在${originLabel}显示（点击改为全周期可见）`;

      // Lock button
      const lockBtn = $("drawFloatLock");
      lockBtn.classList.toggle("active", Boolean(d.locked));
      lockBtn.title = d.locked ? "已锁定（点击解锁）" : "锁定防误拖";
      lockBtn.innerHTML = d.locked
        ? `<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.35" stroke-linecap="round" stroke-linejoin="round">
             <rect x="3.5" y="7" width="9" height="6.5" rx="1.2"></rect>
             <path d="M5.5 7V5a2.5 2.5 0 0 1 5 0v2"></path>
           </svg>`
        : `<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.35" stroke-linecap="round" stroke-linejoin="round">
             <rect x="3.5" y="7" width="9" height="6.5" rx="1.2"></rect>
             <path d="M5.5 7V5a2.5 2.5 0 0 1 4.8-1"></path>
           </svg>`;
    }

    function mutateSelected(fn) {
      const d = mgrState.drawings.find((x) => x.id === mgrState.selectedId);
      if (!d) return;
      pushUndo(cloneDrawings(mgrState.drawings));
      fn(d);
      updateFloatBarUI();
      redraw();
      scheduleSave();
    }

    // ---------- Bind Rail & FloatBar DOM Events ----------
    function bindUI() {
      const rail = $("drawRail");
      if (rail) {
        rail.addEventListener("click", (e) => {
          const toolBtn = e.target.closest("[data-tool]");
          if (toolBtn) {
            setTool(toolBtn.dataset.tool);
            return;
          }
          if (e.target.closest("#drawMagnetBtn")) {
            mgrState.magnet = !mgrState.magnet;
            localStorage.setItem("omatick.drawMagnet", mgrState.magnet ? "1" : "0");
            if (!mgrState.magnet) mgrState.magnetSnap = null;
            updateRailUI();
            redraw();
            return;
          }
          if (e.target.closest("#drawStayBtn")) {
            mgrState.stayMode = !mgrState.stayMode;
            localStorage.setItem("omatick.drawStay", mgrState.stayMode ? "1" : "0");
            updateRailUI();
            return;
          }
          if (e.target.closest("#drawSyncBtn")) {
            mgrState.syncAll = !mgrState.syncAll;
            localStorage.setItem("omatick.drawSyncAll", mgrState.syncAll ? "1" : "0");
            updateRailUI();
            updateFloatBarUI();
            redraw();
            return;
          }
          if (e.target.closest("#drawHideBtn")) {
            mgrState.hideAll = !mgrState.hideAll;
            localStorage.setItem("omatick.drawHideAll", mgrState.hideAll ? "1" : "0");
            if (mgrState.hideAll) mgrState.selectedId = null;
            updateRailUI();
            updateFloatBarUI();
            redraw();
            return;
          }
          if (e.target.closest("#drawUndoBtn")) {
            undo();
            return;
          }
          if (e.target.closest("#drawClearBtn")) {
            e.stopPropagation();
            if (mgrState.drawings.length === 0) return;
            mgrState.clearMenuOpen = !mgrState.clearMenuOpen;
            const menu = $("drawClearMenu");
            if (mgrState.clearMenuOpen) {
              const btnRect = $("drawClearBtn").getBoundingClientRect();
              menu.style.position = "fixed";
              menu.style.left = `${Math.round(btnRect.right + 8)}px`;
              menu.style.bottom = `${Math.round(window.innerHeight - btnRect.bottom)}px`;
              menu.style.top = "auto";
            }
            menu.classList.toggle("hidden", !mgrState.clearMenuOpen);
            return;
          }
        });
      }

      $("drawClearPeriod")?.addEventListener("click", (e) => {
        e.stopPropagation();
        clearDrawings(true);
      });
      $("drawClearAll")?.addEventListener("click", (e) => {
        e.stopPropagation();
        clearDrawings(false);
      });

      document.addEventListener("click", (e) => {
        if (mgrState.clearMenuOpen && !e.target.closest(".dr-menu-anchor")) {
          closeClearMenu();
        }
      });

      // Floating bar interactions
      const bar = $("drawFloatBar");
      if (bar) {
        bar.addEventListener("pointerdown", (e) => e.stopPropagation());
        bar.addEventListener("click", (e) => {
          e.stopPropagation();
          const sw = e.target.closest("[data-color]");
          if (sw) {
            const col = sw.dataset.color;
            mgrState.defaultColor = col;
            localStorage.setItem("omatick.drawColor", col);
            mutateSelected((d) => { d.color = col; });
            return;
          }
          if (e.target.closest("#drawFloatWidth")) {
            mutateSelected((d) => {
              const cur = d.lineWidth || 1.5;
              const next = cur < 1.8 ? 2 : cur < 2.5 ? 3 : 1.25;
              d.lineWidth = next;
              mgrState.defaultWidth = next;
              localStorage.setItem("omatick.drawWidth", String(next));
            });
            return;
          }
          if (e.target.closest("#drawFloatStyle")) {
            mutateSelected((d) => {
              const order = ["solid", "dashed", "dotted"];
              const idx = order.indexOf(d.lineStyle || "solid");
              const next = order[(idx + 1) % order.length];
              d.lineStyle = next;
              mgrState.defaultStyle = next;
              localStorage.setItem("omatick.drawStyle", next);
            });
            return;
          }
          const extraBtn = e.target.closest("[data-extra]");
          if (extraBtn) {
            const key = extraBtn.dataset.extra;
            mutateSelected((d) => { d[key] = !d[key]; });
            return;
          }
          if (e.target.closest("#drawFloatScope")) {
            mutateSelected((d) => {
              d.scope = d.scope === "period" ? "all" : "period";
            });
            return;
          }
          if (e.target.closest("#drawFloatLock")) {
            mutateSelected((d) => { d.locked = !d.locked; });
            return;
          }
          if (e.target.closest("#drawFloatDelete")) {
            deleteSelected();
          }
        });

        // Draggable floating toolbar via grip
        const grip = $("drawFloatGrip");
        if (grip) {
          let gripDrag = null;
          grip.addEventListener("pointerdown", (e) => {
            if (e.button !== 0) return;
            e.preventDefault();
            e.stopPropagation();
            const stageRect = stageEl.getBoundingClientRect();
            const barRect = bar.getBoundingClientRect();
            gripDrag = {
              offsetX: e.clientX - barRect.left,
              offsetY: e.clientY - barRect.top,
              stageRect,
              barW: barRect.width,
              barH: barRect.height,
            };
            try { grip.setPointerCapture(e.pointerId); } catch {}
          });
          grip.addEventListener("pointermove", (e) => {
            if (!gripDrag) return;
            const { offsetX, offsetY, stageRect, barW, barH } = gripDrag;
            const left = Math.max(8, Math.min(stageRect.width - barW - 8, e.clientX - stageRect.left - offsetX));
            const top = Math.max(8, Math.min(stageRect.height - barH - 8, e.clientY - stageRect.top - offsetY));
            mgrState.floatBarPos = { left, top };
            bar.style.left = `${left}px`;
            bar.style.top = `${top}px`;
            bar.style.transform = "none";
          });
          grip.addEventListener("pointerup", (e) => {
            if (!gripDrag) return;
            gripDrag = null;
            try { grip.releasePointerCapture(e.pointerId); } catch {}
          });
        }
      }

      // Attach pointer listeners in capture phase to chartContainer
      container.addEventListener("pointerdown", onPointerDown, true);
      container.addEventListener("pointermove", onPointerMove, true);
      window.addEventListener("pointerup", onPointerUp, true);
      container.addEventListener("dblclick", onDblClick, true);
      container.addEventListener("contextmenu", onContextMenu, true);

      updateRailUI();
    }

    // ---------- Public Lifecycle Hooks ----------
    function attachToSeries(series) {
      if (attachedSeries && attachedSeries !== series) {
        try { attachedSeries.detachPrimitive(primitive); } catch {}
      }
      attachedSeries = series;
      if (series && typeof series.attachPrimitive === "function") {
        series.attachPrimitive(primitive);
      }
      rebuildBarCache();
      updateFloatBarUI();
      redraw();
    }

    function onDataUpdated() {
      rebuildBarCache();
      updateFloatBarUI();
      redraw();
    }

    function onThemeChanged() {
      updateFloatBarUI();
      redraw();
    }

    // Minimal universal editing keys only (no complex tool hotkeys as requested)
    function handleKeyDown(e) {
      if (e.key === "Escape") {
        if (cancelDraft()) {
          e.preventDefault();
          return true;
        }
      }
      if ((e.key === "Delete" || e.key === "Backspace") && mgrState.selectedId) {
        e.preventDefault();
        deleteSelected();
        return true;
      }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "z" && !e.shiftKey) {
        if (mgrState.undoStack.length > 0) {
          e.preventDefault();
          undo();
          return true;
        }
      }
      return false;
    }

    bindUI();

    return {
      attachToSeries,
      loadForSymbol,
      onDataUpdated,
      onThemeChanged,
      getCursorOverride,
      handleKeyDown,
      setTool,
      redraw,
    };
  }

  window.OmatickDrawings = { createDrawingManager };
})();
