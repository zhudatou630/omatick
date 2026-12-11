(() => {
  const LWC = window.LightweightCharts;

  const PRIMARY_PERIODS = new Set(["minute", "5m", "15m", "60m", "day", "week"]);
  const PERIOD_SHORT = {
    minute: "分时",
    "1m": "1m",
    "5m": "5m",
    "15m": "15m",
    "30m": "30m",
    "60m": "1h",
    day: "日",
    week: "周",
    month: "月",
  };
  const PERIOD_LABELS = {
    minute: "分时",
    "1m": "1m",
    "5m": "5m",
    "15m": "15m",
    "30m": "30m",
    "60m": "1h",
    day: "日K",
    week: "周K",
    month: "月K",
  };
  const PERIOD_KEYS = {
    "1": "minute",
    "2": "1m",
    "3": "5m",
    "4": "15m",
    "5": "30m",
    "6": "60m",
    "7": "day",
    "8": "week",
    "9": "month",
  };

  const CHART_FONT = '"Adwaita Sans", "Inter", "Sarasa UI SC", "Noto Sans CJK SC", sans-serif';

  const initialPeriod = localStorage.getItem("omatick.period") || "day";
  const state = {
    code: localStorage.getItem("omatick.code") || "sh600519",
    period: initialPeriod,
    lastKlinePeriod: initialPeriod !== "minute"
      ? initialPeriod
      : (localStorage.getItem("omatick.lastKlinePeriod") || "day"),
    adjust: localStorage.getItem("omatick.adjust") || "qfq",
    scale: localStorage.getItem("omatick.scale") || "normal", // normal | log | percent
    candleStyle: localStorage.getItem("omatick.candleStyle") || "mono", // mono | color
    maMode: localStorage.getItem("omatick.maMode") || "ma20", // ma20 | multi | off
    showVolume: localStorage.getItem("omatick.showVolume") !== "0",
    indExpanded: localStorage.getItem("omatick.indExpanded") === "1",
    themeMode: localStorage.getItem("omatick.themeMode") || "auto", // auto | light | dark
    hideLeft: localStorage.getItem("omatick.hideLeft") === "1",
    watchlist: [],
    quote: null,
    klineData: null,
    minuteData: null,
    renderedBars: [],
    barsByTime: new Map(),
    maByTime: { 5: new Map(), 10: new Map(), 20: new Map(), 60: new Map() },
    omarchyTheme: null,
    palette: null,
    trading: false,
    searchOpen: false,
    searchResults: [],
    searchIdx: -1,
    openPopover: null, // "period" | "indicator" | null
    refreshTimer: null,
    chartRequestId: 0,
    quoteRequestId: 0,
    chartLoading: false,
    hasMoreHistory: false,
    loadingMoreHistory: false,
    historyLoadFailedAt: 0,
    paneStretch: [4.2, 1.0],
    lastHoverTime: null,
  };

  let chart = null;
  let mainSeries = null;
  let volumeSeries = null;
  let avgSeries = null;
  let minuteAnchorSeries = null;
  let prevCloseLine = null;
  let lastPriceLine = null;
  let maSeries = {};
  let drawingMgr = null;

  const $ = (id) => document.getElementById(id);

  // ---------- Formatters ----------
  function stripExchange(code) {
    return String(code || "").replace(/^[a-z]+/i, "");
  }

  function fmtPrice(v, dec = 2) {
    if (v === null || v === undefined || Number.isNaN(Number(v))) return "--";
    return Number(v).toFixed(dec);
  }

  function fmtSigned(v, dec = 2, suffix = "") {
    if (v === null || v === undefined || Number.isNaN(Number(v))) return "--";
    const n = Number(v);
    const sign = n > 0 ? "+" : "";
    return `${sign}${n.toFixed(dec)}${suffix}`;
  }

  function fmtVol(lots) {
    if (!lots && lots !== 0) return "--";
    const n = Number(lots);
    if (n >= 1e8) return (n / 1e8).toFixed(2) + "亿手";
    if (n >= 1e4) return (n / 1e4).toFixed(2) + "万手";
    return Math.round(n) + "手";
  }

  function fmtAmount(yuan) {
    if (!yuan && yuan !== 0) return "--";
    const n = Number(yuan);
    if (n >= 1e8) return (n / 1e8).toFixed(2) + "亿";
    if (n >= 1e4) return (n / 1e4).toFixed(1) + "万";
    return n.toFixed(0);
  }

  function fmtAxisCompact(val) {
    if (val === null || val === undefined || Number.isNaN(Number(val))) return "";
    const n = Number(val);
    if (n === 0) return "0";
    const abs = Math.abs(n);
    if (abs >= 1e8) return (n / 1e8).toFixed(abs >= 1e9 ? 1 : 2) + "亿";
    if (abs >= 1e4) return (n / 1e4).toFixed(abs >= 1e6 ? 0 : 1) + "万";
    return Math.round(n).toString();
  }

  function useAmountForVolumePane(kind, period) {
    return kind === "index" && !["day", "week", "month"].includes(period);
  }

  function dirClass(val) {
    if (val > 0) return "up";
    if (val < 0) return "down";
    return "flat";
  }

  function hexToRgba(hex, alpha) {
    const clean = (hex || "").replace("#", "").trim();
    if (clean.length !== 6) return `rgba(128, 128, 128, ${alpha})`;
    const r = parseInt(clean.slice(0, 2), 16);
    const g = parseInt(clean.slice(2, 4), 16);
    const b = parseInt(clean.slice(4, 6), 16);
    return `rgba(${r}, ${g}, ${b}, ${alpha})`;
  }

  function escapeHtml(str) {
    return String(str || "")
      .replaceAll("&", "&amp;")
      .replaceAll("<", "&lt;")
      .replaceAll(">", "&gt;")
      .replaceAll('"', "&quot;");
  }

  function pad2(n) {
    return String(n).padStart(2, "0");
  }

  function formatCrosshairTime(time) {
    if (typeof time === "object" && time !== null && "year" in time) {
      return `${time.year}-${pad2(time.month)}-${pad2(time.day)}`;
    }
    if (typeof time === "string") return time;
    if (typeof time === "number") {
      const d = new Date(time * 1000);
      if (state.period === "minute") {
        if (state.minuteData?.auction) {
          return `${pad2(d.getUTCHours())}:${pad2(d.getUTCMinutes())}:${pad2(d.getUTCSeconds())}`;
        }
        return `${pad2(d.getUTCHours())}:${pad2(d.getUTCMinutes())}`;
      }
      return `${d.getUTCFullYear()}-${pad2(d.getUTCMonth() + 1)}-${pad2(d.getUTCDate())} ${pad2(d.getUTCHours())}:${pad2(d.getUTCMinutes())}`;
    }
    return "";
  }

  function parseDateParts(time) {
    if (typeof time === "object" && time !== null && "year" in time) {
      return { year: time.year, month: time.month, day: time.day, hour: 0, minute: 0, second: 0, isIntraday: false };
    }
    if (typeof time === "string") {
      const m = time.match(/^(\d{4})-(\d{2})-(\d{2})/);
      if (m) return { year: +m[1], month: +m[2], day: +m[3], hour: 0, minute: 0, second: 0, isIntraday: false };
    }
    if (typeof time === "number") {
      const d = new Date(time * 1000);
      return {
        year: d.getUTCFullYear(),
        month: d.getUTCMonth() + 1,
        day: d.getUTCDate(),
        hour: d.getUTCHours(),
        minute: d.getUTCMinutes(),
        second: d.getUTCSeconds(),
        isIntraday: true,
      };
    }
    return null;
  }

  function formatTimeTick(time, tickMarkType) {
    const p = parseDateParts(time);
    if (!p) return "";
    const T = LWC.TickMarkType;
    if (tickMarkType === T.Year) return `${p.year}`;
    if (tickMarkType === T.Month) return `${p.month}月`;
    if (tickMarkType === T.DayOfMonth) return p.isIntraday ? `${p.month}/${p.day}` : `${p.day}`;
    if (tickMarkType === T.TimeWithSeconds || (state.period === "minute" && state.minuteData?.auction)) {
      return `${pad2(p.hour)}:${pad2(p.minute)}:${pad2(p.second)}`;
    }
    return `${pad2(p.hour)}:${pad2(p.minute)}`;
  }

  // ---------- API ----------
  async function apiJSON(url, opts) {
    const res = await fetch(url, opts);
    if (!res.ok) {
      let msg = `HTTP ${res.status}`;
      try {
        const j = await res.json();
        if (j.error) msg = j.error;
      } catch {}
      throw new Error(msg);
    }
    return res.json();
  }

  // ---------- Theme & Palette ----------
  function buildPalette() {
    const t = state.omarchyTheme;
    const isLight = state.themeMode === "light"
      ? true
      : state.themeMode === "dark"
        ? false
        : Boolean(t?.isLight);

    if (state.themeMode === "light" || (state.themeMode === "auto" && isLight)) {
      const surface = (state.themeMode === "auto" && t?.background) ? t.background : "#ffffff";
      const gutter = (state.themeMode === "auto" && t?.darkBackground && t.darkBackground !== surface)
        ? t.darkBackground
        : "#ebebeb";
      const fg = (state.themeMode === "auto" && t?.foreground) ? t.foreground : "#131722";
      const accent = (state.themeMode === "auto" && t?.blue) ? t.blue : "#2962ff";
      return {
        isLight: true,
        gutter,
        surface,
        surfaceSubtle: "#f5f6f8",
        surfaceElevated: "#ffffff",
        pillBg: "#f0f1f4",
        pillHover: "#e5e7ec",
        fg,
        fgStrong: "#000000",
        fgSecondary: "#434651",
        fgDim: "#787b86",
        fgMuted: "#9598a1",
        axisText: "#8a8e99",
        accent,
        hover: "rgba(19, 23, 34, 0.05)",
        activeRow: "#f0f3fa",
        hairline: "rgba(19, 23, 34, 0.08)",
        hairlineStrong: "rgba(19, 23, 34, 0.14)",
        up: "#d93848",
        down: "#089981",
        live: "#089981",
        star: "#c98a12",
        warn: "#b8730e",
        crosshair: "rgba(19, 23, 34, 0.26)",
        crosshairLabelBg: "#131722",
        priceLineMono: "rgba(19, 23, 34, 0.30)",
        pricePillBg: "#636363",
        pricePillText: "#ffffff",
        monoUpFill: surface,
        monoUpBorder: "#131722",
        monoDownFill: "#131722",
        monoDownBorder: "#131722",
        monoVolUp: "rgba(19, 23, 34, 0.17)",
        monoVolDown: "rgba(19, 23, 34, 0.36)",
        monoMa: "rgba(120, 123, 134, 0.45)",
        shadowPopover: "0 8px 28px rgba(19, 23, 34, 0.12), 0 0 0 1px rgba(19, 23, 34, 0.07)",
        shadowModal: "0 18px 48px rgba(19, 23, 34, 0.14), 0 0 0 1px rgba(19, 23, 34, 0.08)",
      };
    }

    const surface = (state.themeMode === "auto" && t?.background) ? t.background : "#181a20";
    const gutter = (state.themeMode === "auto" && t?.darkerBackground && t.darkerBackground !== surface)
      ? t.darkerBackground
      : "#0e1015";
    const surfaceSubtle = "rgba(255, 255, 255, 0.045)";
    const surfaceElevated = (state.themeMode === "auto" && t?.lighterBackground)
      ? t.lighterBackground
      : "#22252e";
    const fg = (state.themeMode === "auto" && t?.foreground) ? t.foreground : "#d5d8e0";
    const fgStrong = (state.themeMode === "auto" && t?.brightForeground) ? t.brightForeground : "#f2f4f8";
    const accent = (state.themeMode === "auto" && t?.blue) ? t.blue : "#4c8dff";

    return {
      isLight: false,
      gutter,
      surface,
      surfaceSubtle,
      surfaceElevated,
      pillBg: "rgba(255, 255, 255, 0.07)",
      pillHover: "rgba(255, 255, 255, 0.11)",
      fg,
      fgStrong,
      fgSecondary: "#a2a7b4",
      fgDim: "#787d8b",
      fgMuted: "#5e6370",
      axisText: "#727785",
      accent,
      hover: "rgba(255, 255, 255, 0.055)",
      activeRow: "rgba(255, 255, 255, 0.068)",
      hairline: "rgba(255, 255, 255, 0.075)",
      hairlineStrong: "rgba(255, 255, 255, 0.14)",
      up: "#e84250",
      down: "#089981",
      live: "#089981",
      star: "#d99b16",
      warn: "#d4951a",
      crosshair: "rgba(255, 255, 255, 0.24)",
      crosshairLabelBg: "#363a45",
      priceLineMono: "rgba(255, 255, 255, 0.24)",
      pricePillBg: "#3a3f4b",
      pricePillText: "#eef0f4",
      monoUpFill: surface,
      monoUpBorder: "#cfd4df",
      monoDownFill: "#7c8292",
      monoDownBorder: "#7c8292",
      monoVolUp: "rgba(207, 212, 223, 0.17)",
      monoVolDown: "rgba(124, 130, 146, 0.36)",
      monoMa: "rgba(155, 160, 174, 0.42)",
      shadowPopover: "0 12px 32px rgba(0, 0, 0, 0.44), 0 0 0 1px rgba(255, 255, 255, 0.09)",
      shadowModal: "0 22px 58px rgba(0, 0, 0, 0.50), 0 0 0 1px rgba(255, 255, 255, 0.10)",
    };
  }

  function applyResolvedTheme() {
    const p = buildPalette();
    state.palette = p;
    const root = document.documentElement.style;

    root.setProperty("--gutter", p.gutter);
    root.setProperty("--surface", p.surface);
    root.setProperty("--surface-subtle", p.surfaceSubtle);
    root.setProperty("--surface-elevated", p.surfaceElevated);
    root.setProperty("--pill-bg", p.pillBg);
    root.setProperty("--pill-hover", p.pillHover);

    root.setProperty("--fg", p.fg);
    root.setProperty("--fg-strong", p.fgStrong);
    root.setProperty("--fg-secondary", p.fgSecondary);
    root.setProperty("--fg-dim", p.fgDim);
    root.setProperty("--fg-muted", p.fgMuted);

    root.setProperty("--accent", p.accent);
    root.setProperty("--hover", p.hover);
    root.setProperty("--active-row", p.activeRow);
    root.setProperty("--hairline", p.hairline);
    root.setProperty("--hairline-strong", p.hairlineStrong);

    root.setProperty("--up", p.up);
    root.setProperty("--down", p.down);
    root.setProperty("--live", p.live);
    root.setProperty("--star", p.star);
    root.setProperty("--warn", p.warn);
    root.setProperty("--shadow-popover", p.shadowPopover);
    root.setProperty("--shadow-modal", p.shadowModal);

    document.documentElement.dataset.theme = p.isLight ? "light" : "dark";
    updateThemeIcon();
    applyChartTheme();
    if (state.period !== "minute" && state.klineData) {
      recolorKlineSeries();
    } else if (state.period === "minute" && state.minuteData) {
      recolorMinuteSeries();
    }
    if (drawingMgr) drawingMgr.onThemeChanged();
  }

  function updateThemeIcon() {
    const btn = $("themeModeBtn");
    const svg = $("themeModeIcon");
    if (state.themeMode === "light") {
      btn.title = "外观：浅色（点击切深色）";
      svg.innerHTML = `
        <circle cx="9" cy="9" r="3.2"></circle>
        <path d="M9 2.4v1.5M9 14.1v1.5M2.4 9h1.5M14.1 9h1.5M4.3 4.3l1.1 1.1M12.6 12.6l1.1 1.1M13.7 4.3l-1.1 1.1M5.4 12.6l-1.1 1.1"></path>
      `;
    } else if (state.themeMode === "dark") {
      btn.title = "外观：深色（点击跟随 Omarchy）";
      svg.innerHTML = `
        <path d="M13.6 11.2A5.2 5.2 0 0 1 6.8 4.4a5.3 5.3 0 1 0 6.8 6.8z"></path>
      `;
    } else {
      btn.title = "外观：跟随 Omarchy（点击切浅色）";
      svg.innerHTML = `
        <circle cx="9" cy="9" r="5.2"></circle>
        <path d="M9 3.8v10.4a5.2 5.2 0 0 0 0-10.4z" fill="currentColor"></path>
      `;
    }
  }

  function cycleThemeMode() {
    const order = ["auto", "light", "dark"];
    const idx = order.indexOf(state.themeMode);
    state.themeMode = order[(idx + 1) % order.length];
    localStorage.setItem("omatick.themeMode", state.themeMode);
    applyResolvedTheme();
  }

  function initThemeStream() {
    apiJSON("/api/theme")
      .then((t) => {
        state.omarchyTheme = t;
        applyResolvedTheme();
      })
      .catch(() => {
        applyResolvedTheme();
      });
    const es = new EventSource("/api/theme/stream");
    es.addEventListener("theme", (ev) => {
      try {
        state.omarchyTheme = JSON.parse(ev.data);
        applyResolvedTheme();
      } catch {}
    });
  }

  function getMAColors() {
    const p = state.palette || buildPalette();
    if (state.candleStyle === "mono" && state.maMode === "ma20") {
      return { 20: p.monoMa };
    }
    if (state.candleStyle === "mono") {
      return p.isLight
        ? { 5: "#9ca0ab", 10: "#787c88", 20: "#585c68", 60: "#2b2f3a" }
        : { 5: "#6b7080", 10: "#898f9e", 20: "#aeb4c2", 60: "#d6dae4" };
    }
    return p.isLight
      ? { 5: "#c78b1b", 10: "#3b82b8", 20: "#7c65b8", 60: "#6b7280" }
      : { 5: "#d49d3a", 10: "#5499cf", 20: "#9c82d6", 60: "#828899" };
  }

  function activeMAPeriods() {
    if (state.maMode === "ma20") return [20];
    if (state.maMode === "multi") return [5, 10, 20, 60];
    return [];
  }

  function applyChartTheme() {
    if (!chart || !state.palette) return;
    const p = state.palette;

    chart.applyOptions({
      layout: {
        background: { type: LWC.ColorType.Solid, color: p.surface },
        textColor: p.axisText,
        fontFamily: CHART_FONT,
        fontSize: 11,
        attributionLogo: false,
        panes: {
          enableResize: true,
          separatorColor: p.hairline,
          separatorHoverColor: hexToRgba(p.accent, 0.35),
        },
      },
      grid: {
        vertLines: { visible: false },
        horzLines: { visible: false },
      },
      rightPriceScale: {
        borderVisible: false,
        ticksVisible: false,
        entireTextOnly: true,
        alignLabels: true,
        minimumWidth: 68,
      },
      timeScale: {
        borderVisible: false,
        ticksVisible: false,
        minimumHeight: 28,
      },
      crosshair: {
        vertLine: {
          color: p.crosshair,
          width: 1,
          style: LWC.LineStyle.Dashed,
          labelBackgroundColor: p.crosshairLabelBg,
        },
        horzLine: {
          color: p.crosshair,
          width: 1,
          style: LWC.LineStyle.Dashed,
          labelBackgroundColor: p.crosshairLabelBg,
        },
      },
    });

    if (chart.panes().length > 1) {
      try {
        chart.priceScale("right", 1).applyOptions({
          mode: LWC.PriceScaleMode.Normal,
          borderVisible: false,
          ticksVisible: false,
          entireTextOnly: true,
          minimumWidth: 68,
        });
      } catch {}
    }
  }

  // ---------- Popover Menus ----------
  function closePopovers() {
    state.openPopover = null;
    $("periodMenu").classList.add("hidden");
    $("indicatorMenu").classList.add("hidden");
    $("periodMenuBtn").classList.remove("open");
    $("indicatorMenuBtn").classList.remove("open");
  }

  function togglePopover(name) {
    const willOpen = state.openPopover !== name;
    closePopovers();
    if (!willOpen) return;
    state.openPopover = name;
    if (name === "period") {
      $("periodMenu").classList.remove("hidden");
      $("periodMenuBtn").classList.add("open");
    } else if (name === "indicator") {
      $("indicatorMenu").classList.remove("hidden");
      $("indicatorMenuBtn").classList.add("open");
    }
  }

  // ---------- Docks ----------
  function applyDockVisibility() {
    const ws = $("workspace");
    ws.classList.toggle("hide-left", state.hideLeft);
    $("toggleLeftBtn").classList.toggle("active", !state.hideLeft);
  }

  function toggleLeftDock() {
    state.hideLeft = !state.hideLeft;
    localStorage.setItem("omatick.hideLeft", state.hideLeft ? "1" : "0");
    applyDockVisibility();
  }

  // ---------- Chart Setup & TradingView Axis Fidelity ----------
  function syncAutoScaleButton() {
    if (!chart) return;
    try {
      const isAuto = chart.priceScale("right", 0).options().autoScale !== false;
      $("autoScaleBtn").classList.toggle("active", isAuto);
    } catch {}
  }

  function initChart() {
    const container = $("chartContainer");
    chart = LWC.createChart(container, {
      width: container.clientWidth,
      height: container.clientHeight,
      layout: {
        attributionLogo: false,
        fontFamily: CHART_FONT,
        fontSize: 11,
      },
      grid: {
        vertLines: { visible: false },
        horzLines: { visible: false },
      },
      crosshair: {
        mode: LWC.CrosshairMode.Normal,
      },
      rightPriceScale: {
        autoScale: true,
        borderVisible: false,
        ticksVisible: false,
        entireTextOnly: true,
        alignLabels: true,
        minimumWidth: 68,
        scaleMargins: { top: 0.10, bottom: 0.08 },
      },
      timeScale: {
        borderVisible: false,
        ticksVisible: false,
        minimumHeight: 28,
        rightOffset: 8,
        barSpacing: 7.5,
        minBarSpacing: 2,
        timeVisible: true,
        secondsVisible: false,
        tickMarkFormatter: formatTimeTick,
      },
      handleScroll: {
        mouseWheel: true,
        pressedMouseMove: true,
        horzTouchDrag: true,
        vertTouchDrag: true,
      },
      handleScale: {
        axisPressedMouseMove: { time: true, price: true },
        axisDoubleClickReset: { time: true, price: true },
        mouseWheel: true,
        pinch: true,
      },
      kineticScroll: {
        mouse: false,
        touch: true,
      },
      localization: {
        locale: "zh-CN",
        timeFormatter: formatCrosshairTime,
      },
    });

    applyResolvedTheme();

    const ro = new ResizeObserver((entries) => {
      for (const entry of entries) {
        const { width, height } = entry.contentRect;
        if (width > 0 && height > 0) {
          chart.resize(Math.floor(width), Math.floor(height));
        }
      }
    });
    ro.observe(container);

    // TradingView-style dynamic axis cursors (ns-resize on price axis, ew-resize on time axis)
    container.addEventListener("mousemove", (e) => {
      const rect = container.getBoundingClientRect();
      const x = e.clientX - rect.left;
      const y = e.clientY - rect.top;
      const fromRight = rect.right - e.clientX;
      const fromBottom = rect.bottom - e.clientY;
      if (fromRight <= 70 && fromBottom > 28) {
        container.style.cursor = "ns-resize";
      } else if (fromBottom <= 28 && fromRight > 70) {
        container.style.cursor = "ew-resize";
      } else {
        const drawCursor = drawingMgr ? drawingMgr.getCursorOverride(x, y) : null;
        container.style.cursor = drawCursor || "crosshair";
      }
    });

    if (window.OmatickDrawings) {
      drawingMgr = window.OmatickDrawings.createDrawingManager({
        container,
        stageEl: $("chartStage"),
        getChart: () => chart,
        getSeries: () => mainSeries,
        getContext: () => ({
          code: state.code,
          period: state.period,
          adjust: state.adjust,
          scale: state.scale,
          decimal: (state.period === "minute" ? state.minuteData?.decimal : state.klineData?.decimal) || state.quote?.decimal || 2,
          bars: state.renderedBars,
          palette: state.palette,
        }),
        apiJSON,
      });
    }

    // Keep bottom-right `auto` button synced when user drags or double-clicks the price axis
    container.addEventListener("pointerup", () => setTimeout(syncAutoScaleButton, 0));
    container.addEventListener("dblclick", () => setTimeout(syncAutoScaleButton, 0));
    container.addEventListener("wheel", () => setTimeout(syncAutoScaleButton, 0), { passive: true });

    chart.subscribeCrosshairMove((param) => {
      if (!param || !param.time) {
        state.lastHoverTime = null;
        renderDefaultHud();
        return;
      }
      const key = typeof param.time === "object" && param.time !== null
        ? `${param.time.year}-${pad2(param.time.month)}-${pad2(param.time.day)}`
        : String(param.time);
      if (!state.barsByTime.has(key)) {
        state.lastHoverTime = null;
        renderDefaultHud();
        return;
      }
      state.lastHoverTime = param.time;
      renderHudAtTime(param.time);
    });

    chart.timeScale().subscribeVisibleLogicalRangeChange((logicalRange) => {
      if (!logicalRange || !mainSeries || avgSeries) return;
      if (!state.hasMoreHistory || state.loadingMoreHistory || state.chartLoading) return;
      if (state.period === "minute" || ["day", "week", "month"].includes(state.period)) return;
      if (Date.now() - state.historyLoadFailedAt < 5000) return;
      const info = mainSeries.barsInLogicalRange(logicalRange);
      if (info !== null && info.barsBefore < 60) {
        loadMoreHistory();
      }
    });
  }

  function clearLastPriceLine() {
    if (mainSeries && lastPriceLine) {
      try { mainSeries.removePriceLine(lastPriceLine); } catch {}
    }
    lastPriceLine = null;
  }

  function syncMonoLastPriceLine(lastPrice) {
    clearLastPriceLine();
    if (!mainSeries || state.candleStyle !== "mono" || !lastPrice || lastPrice <= 0) return;
    const p = state.palette || buildPalette();
    lastPriceLine = mainSeries.createPriceLine({
      price: lastPrice,
      color: p.priceLineMono,
      lineWidth: 1,
      lineStyle: LWC.LineStyle.Dotted,
      axisLabelVisible: true,
      axisLabelColor: p.pricePillBg,
      axisLabelTextColor: p.pricePillText,
      title: "",
    });
  }

  function clearChartSeries() {
    if (!chart) return;
    const panes = chart.panes();
    if (panes.length >= 2) {
      const f0 = panes[0].getStretchFactor();
      const f1 = panes[1].getStretchFactor();
      if (f0 > 0 && f1 > 0) {
        state.paneStretch = [f0, f1];
      }
    }

    if (mainSeries) {
      if (prevCloseLine) {
        try { mainSeries.removePriceLine(prevCloseLine); } catch {}
        prevCloseLine = null;
      }
      clearLastPriceLine();
      chart.removeSeries(mainSeries);
      mainSeries = null;
    }
    if (avgSeries) {
      chart.removeSeries(avgSeries);
      avgSeries = null;
    }
    if (minuteAnchorSeries) {
      chart.removeSeries(minuteAnchorSeries);
      minuteAnchorSeries = null;
    }
    if (volumeSeries) {
      chart.removeSeries(volumeSeries);
      volumeSeries = null;
    }
    for (const p of [5, 10, 20, 60]) {
      if (maSeries[p]) {
        chart.removeSeries(maSeries[p]);
        delete maSeries[p];
      }
    }
    while (chart.panes().length > 1) {
      chart.removePane(chart.panes().length - 1);
    }

    state.barsByTime.clear();
    for (const p of [5, 10, 20, 60]) state.maByTime[p].clear();
  }

  function enforceVolumeScaleLinear() {
    if (!chart || chart.panes().length < 2) return;
    try {
      chart.priceScale("right", 1).applyOptions({
        mode: LWC.PriceScaleMode.Normal,
        autoScale: true,
        ticksVisible: false,
        borderVisible: false,
        entireTextOnly: true,
        minimumWidth: 68,
        scaleMargins: { top: 0.22, bottom: 0.02 },
      });
    } catch {}
  }

  function createVolumePane() {
    if (!state.showVolume) return;
    volumeSeries = chart.addSeries(
      LWC.HistogramSeries,
      {
        priceFormat: {
          type: "custom",
          minMove: 1,
          formatter: fmtAxisCompact,
        },
        priceScaleId: "right",
        lastValueVisible: false,
        priceLineVisible: false,
      },
      1
    );
    enforceVolumeScaleLinear();
    const panes = chart.panes();
    if (panes.length >= 2) {
      panes[0].setStretchFactor(state.paneStretch[0] || 4.2);
      panes[1].setStretchFactor(state.paneStretch[1] || 1.0);
    }
  }

  function candleSeriesColors() {
    const p = state.palette || buildPalette();
    if (state.candleStyle === "mono") {
      return {
        upColor: p.monoUpFill,
        downColor: p.monoDownFill,
        borderUpColor: p.monoUpBorder,
        borderDownColor: p.monoDownBorder,
        wickUpColor: p.monoUpBorder,
        wickDownColor: p.monoDownBorder,
        lastValueVisible: false,
        priceLineVisible: false,
      };
    }
    return {
      upColor: p.up,
      downColor: p.down,
      borderUpColor: p.up,
      borderDownColor: p.down,
      wickUpColor: p.up,
      wickDownColor: p.down,
      lastValueVisible: true,
      priceLineVisible: true,
      priceLineColor: hexToRgba(p.fgDim, 0.45),
      priceLineStyle: LWC.LineStyle.Dotted,
      priceLineWidth: 1,
    };
  }

  function volumeBarColor(isUp) {
    const p = state.palette || buildPalette();
    if (state.candleStyle === "mono") {
      return isUp ? p.monoVolUp : p.monoVolDown;
    }
    return hexToRgba(isUp ? p.up : p.down, p.isLight ? 0.24 : 0.28);
  }

  function effectiveKlineLastPrice(bars) {
    const q = state.quote;
    if (
      q &&
      q.auction &&
      q.price > 0 &&
      String(q.code || "").toLowerCase() === state.code.toLowerCase() &&
      state.adjust !== "hfq"
    ) {
      return q.price;
    }
    const lastBar = bars && bars.length > 0 ? bars[bars.length - 1] : null;
    return lastBar ? lastBar.close : 0;
  }

  function recolorKlineSeries() {
    if (!mainSeries || !state.klineData) return;
    mainSeries.applyOptions(candleSeriesColors());

    const bars = state.klineData.bars || [];
    syncMonoLastPriceLine(effectiveKlineLastPrice(bars));

    if (volumeSeries) {
      const useAmt = useAmountForVolumePane(state.klineData.kind, state.period);
      const volData = [];
      for (const b of bars) {
        if (state.scale === "log" && !(b.low > 0 && b.open > 0 && b.high > 0 && b.close > 0)) continue;
        volData.push({
          time: b.time,
          value: useAmt ? b.amount : b.volume,
          color: volumeBarColor(b.close >= b.open),
        });
      }
      volumeSeries.setData(volData);
      enforceVolumeScaleLinear();
    }

    const maColors = getMAColors();
    const activeSet = new Set(activeMAPeriods());
    for (const per of [5, 10, 20, 60]) {
      if (maSeries[per]) {
        maSeries[per].applyOptions({
          color: maColors[per] || state.palette.monoMa,
          visible: activeSet.has(per),
        });
      }
    }
    renderCurrentHud();
  }

  function recolorMinuteSeries() {
    if (!mainSeries || !state.minuteData) return;
    const p = state.palette || buildPalette();
    const lineColor = state.candleStyle === "mono" ? p.fgStrong : p.accent;
    mainSeries.applyOptions({
      lineColor,
      topColor: hexToRgba(lineColor, p.isLight ? 0.08 : 0.14),
      bottomColor: hexToRgba(lineColor, 0.0),
      lastValueVisible: state.candleStyle !== "mono",
      priceLineVisible: state.candleStyle !== "mono",
    });
    const pts = state.minuteData.points || [];
    const lastPt = pts.length > 0 ? pts[pts.length - 1] : null;
    syncMonoLastPriceLine(lastPt ? lastPt.price : 0);

    if (avgSeries) {
      avgSeries.applyOptions({
        color: state.candleStyle === "mono" ? p.monoMa : p.star,
      });
    }
    if (volumeSeries) {
      const useAmt = !state.minuteData.auction && useAmountForVolumePane(state.minuteData.kind, "minute");
      let prev = state.minuteData.prevClose || 0;
      const volData = pts.map((pt) => {
        const isUp = pt.auction && pt.side
          ? pt.side === "buy"
          : pt.price >= prev;
        prev = pt.price;
        return { time: pt.time, value: useAmt ? pt.amount : pt.volume, color: volumeBarColor(isUp) };
      });
      volumeSeries.setData(volData);
      enforceVolumeScaleLinear();
    }
  }

  function lwcPriceScaleMode(scale) {
    if (scale === "log") return LWC.PriceScaleMode.Logarithmic;
    if (scale === "percent") return LWC.PriceScaleMode.Percentage;
    return LWC.PriceScaleMode.Normal;
  }

  function applyScaleMode() {
    if (!chart) return;
    const mode = state.period === "minute"
      ? (state.scale === "percent" ? LWC.PriceScaleMode.Percentage : LWC.PriceScaleMode.Normal)
      : lwcPriceScaleMode(state.scale);
    chart.priceScale("right", 0).applyOptions({
      mode,
      autoScale: true,
    });
    enforceVolumeScaleLinear();
    syncAutoScaleButton();
    updateToolbarUI();
    if (drawingMgr) drawingMgr.redraw();
  }

  function setScaleMode(nextScale) {
    const prevScale = state.scale;
    state.scale = prevScale === nextScale ? "normal" : nextScale;
    localStorage.setItem("omatick.scale", state.scale);
    if (state.period !== "minute" && state.klineData && (prevScale === "log" || state.scale === "log")) {
      renderKlineChart(state.klineData, true);
    } else {
      applyScaleMode();
    }
  }

  function computeMA(bars, period) {
    const out = [];
    let sum = 0;
    for (let i = 0; i < bars.length; i++) {
      sum += bars[i].close;
      if (i >= period) sum -= bars[i - period].close;
      if (i >= period - 1) {
        out.push({ time: bars[i].time, value: Number((sum / period).toFixed(3)) });
      }
    }
    return out;
  }

  function buildKlineSeriesData(rawBars, kind, period) {
    let bars = rawBars || [];
    let clippedCount = 0;
    if (state.scale === "log") {
      const positive = bars.filter((b) => b.low > 0 && b.open > 0 && b.high > 0 && b.close > 0);
      clippedCount = bars.length - positive.length;
      bars = positive;
    }

    if (clippedCount > 0) {
      $("chartNotice").textContent = `对数坐标已自动过滤 ${clippedCount} 根 ≤0 的早期前复权K线`;
      $("chartNotice").classList.remove("hidden");
    } else {
      $("chartNotice").classList.add("hidden");
    }

    state.barsByTime.clear();
    const candleData = [];
    const volData = [];
    const useAmt = useAmountForVolumePane(kind, period);
    for (const b of bars) {
      state.barsByTime.set(String(b.time), b);
      candleData.push({
        time: b.time,
        open: b.open,
        high: b.high,
        low: b.low,
        close: b.close,
      });
      if (volumeSeries) {
        volData.push({
          time: b.time,
          value: useAmt ? b.amount : b.volume,
          color: volumeBarColor(b.close >= b.open),
        });
      }
    }

    const maData = {};
    for (const per of [5, 10, 20, 60]) {
      state.maByTime[per].clear();
      const pts = computeMA(bars, per);
      for (const pt of pts) state.maByTime[per].set(String(pt.time), pt.value);
      maData[per] = pts;
    }

    return {
      bars: bars.slice(),
      candleData,
      volData,
      maData,
    };
  }

  function renderKlineChart(resp, preserveRange = false) {
    const prevLen = state.renderedBars.length;
    const prevLogicalRange = preserveRange && chart ? chart.timeScale().getVisibleLogicalRange() : null;
    clearChartSeries();

    const dec = resp.decimal || 2;
    const minMove = Number((1 / Math.pow(10, dec)).toFixed(dec));

    mainSeries = chart.addSeries(LWC.CandlestickSeries, {
      ...candleSeriesColors(),
      priceFormat: { type: "price", precision: dec, minMove },
    }, 0);

    createVolumePane();

    const built = buildKlineSeriesData(resp.bars || [], resp.kind, resp.period);
    const bars = built.bars;

    state.renderedBars = bars;
    mainSeries.setData(built.candleData);
    if (volumeSeries) volumeSeries.setData(built.volData);
    if (drawingMgr) drawingMgr.attachToSeries(mainSeries);

    syncMonoLastPriceLine(effectiveKlineLastPrice(bars));

    const maColors = getMAColors();
    const activeSet = new Set(activeMAPeriods());
    for (const per of [5, 10, 20, 60]) {
      maSeries[per] = chart.addSeries(LWC.LineSeries, {
        color: maColors[per] || state.palette.monoMa,
        lineWidth: per === 20 && state.maMode === "ma20" ? 1.2 : 1,
        crosshairMarkerVisible: false,
        lastValueVisible: false,
        priceLineVisible: false,
        visible: activeSet.has(per),
      }, 0);
      maSeries[per].setData(built.maData[per]);
    }

    const isIntraday = !["day", "week", "month"].includes(resp.period);
    chart.applyOptions({
      timeScale: {
        timeVisible: isIntraday,
        secondsVisible: false,
        rightOffset: 8,
        minBarSpacing: 2,
        fixLeftEdge: false,
        fixRightEdge: false,
      },
    });
    chart.priceScale("right", 0).applyOptions({
      mode: lwcPriceScaleMode(state.scale),
      autoScale: true,
      borderVisible: false,
      ticksVisible: false,
      entireTextOnly: true,
      minimumWidth: 68,
      scaleMargins: { top: 0.10, bottom: 0.08 },
    });
    enforceVolumeScaleLinear();

    if (prevLogicalRange && prevLen > 0 && bars.length > 0) {
      const delta = bars.length - prevLen;
      let from = prevLogicalRange.from + delta;
      let to = prevLogicalRange.to + delta;
      if (to <= 0) {
        const span = Math.max(20, prevLogicalRange.to - prevLogicalRange.from);
        from = 0;
        to = Math.min(bars.length + 4, span);
      }
      chart.timeScale().setVisibleLogicalRange({ from, to });
    } else if (bars.length > 130) {
      chart.timeScale().setVisibleLogicalRange({
        from: bars.length - 130,
        to: bars.length + 8,
      });
    } else {
      chart.timeScale().fitContent();
    }

    syncAutoScaleButton();
    updateToolbarUI();
    renderDefaultHud();
  }

  // Build full A-share 241-minute trading day slots (09:30-11:30, 13:01-15:00)
  // so the minute chart stays anchored to the full day instead of stretching early bars.
  function buildMinuteDayPriceData(resp) {
    const pts = resp.points || [];
    const priceData = [];
    for (const pt of pts) {
      priceData.push({ time: pt.time, value: pt.price });
    }
    if (resp.auction || !resp.date) return priceData;

    const m = String(resp.date).match(/^(\d{4})-(\d{2})-(\d{2})$/);
    if (!m) return priceData;
    const y = +m[1];
    const mo = +m[2] - 1;
    const d = +m[3];
    const lastRealTime = pts.length > 0 ? pts[pts.length - 1].time : 0;

    for (let mins = 9 * 60 + 30; mins <= 11 * 60 + 30; mins++) {
      const ts = Math.floor(Date.UTC(y, mo, d, Math.floor(mins / 60), mins % 60, 0) / 1000);
      if (ts > lastRealTime) priceData.push({ time: ts });
    }
    for (let mins = 13 * 60 + 1; mins <= 15 * 60; mins++) {
      const ts = Math.floor(Date.UTC(y, mo, d, Math.floor(mins / 60), mins % 60, 0) / 1000);
      if (ts > lastRealTime) priceData.push({ time: ts });
    }
    return priceData;
  }

  function minuteAutoscaleProvider() {
    const md = state.minuteData;
    if (!md || !(md.prevClose > 0)) return null;
    const pc = md.prevClose;
    const pts = md.points || [];
    let maxDev = 0;
    for (const pt of pts) {
      if (pt.price > 0) maxDev = Math.max(maxDev, Math.abs(pt.price - pc));
      if (pt.avgPrice > 0) maxDev = Math.max(maxDev, Math.abs(pt.avgPrice - pc));
    }
    const minFloor = pc * (md.kind === "index" ? 0.003 : 0.005);
    const span = Math.max(maxDev * 1.12, minFloor);
    const minVal = pc - span;
    if (minVal <= 0) return null;
    return {
      priceRange: {
        minValue: minVal,
        maxValue: pc + span,
      },
    };
  }

  function renderMinuteChart(resp, preserveRange = false) {
    const prevLogicalRange = preserveRange && chart ? chart.timeScale().getVisibleLogicalRange() : null;
    clearChartSeries();
    $("chartNotice").classList.add("hidden");

    const p = state.palette || buildPalette();
    const lineColor = state.candleStyle === "mono" ? p.fgStrong : p.accent;
    const dec = resp.decimal || 2;
    const minMove = Number((1 / Math.pow(10, dec)).toFixed(dec));

    mainSeries = chart.addSeries(LWC.AreaSeries, {
      lineColor,
      topColor: hexToRgba(lineColor, p.isLight ? 0.08 : 0.14),
      bottomColor: hexToRgba(lineColor, 0.0),
      lineWidth: 1.6,
      lastValueVisible: state.candleStyle !== "mono",
      priceLineVisible: state.candleStyle !== "mono",
      priceLineStyle: LWC.LineStyle.Dotted,
      priceLineWidth: 1,
      priceFormat: { type: "price", precision: dec, minMove },
      autoscaleInfoProvider: minuteAutoscaleProvider,
    }, 0);

    avgSeries = chart.addSeries(LWC.LineSeries, {
      color: state.candleStyle === "mono" ? p.monoMa : p.star,
      lineWidth: 1.15,
      crosshairMarkerVisible: false,
      lastValueVisible: false,
      priceLineVisible: false,
    }, 0);

    createVolumePane();

    const pts = resp.points || [];
    const priceData = buildMinuteDayPriceData(resp);
    const avgData = [];
    const volData = [];
    const useAmt = !resp.auction && useAmountForVolumePane(resp.kind, "minute");
    let prevPrice = resp.prevClose || 0;

    for (const pt of pts) {
      state.barsByTime.set(String(pt.time), pt);
      if (pt.avgPrice > 0) {
        avgData.push({ time: pt.time, value: pt.avgPrice });
      }
      if (volumeSeries) {
        const isUp = pt.auction && pt.side
          ? pt.side === "buy"
          : pt.price >= prevPrice;
        volData.push({
          time: pt.time,
          value: useAmt ? pt.amount : pt.volume,
          color: volumeBarColor(isUp),
        });
      }
      prevPrice = pt.price;
    }

    state.renderedBars = pts.slice();
    mainSeries.setData(priceData);
    avgSeries.setData(avgData);
    if (volumeSeries) volumeSeries.setData(volData);
    if (drawingMgr) drawingMgr.attachToSeries(mainSeries);

    const lastPt = pts.length > 0 ? pts[pts.length - 1] : null;
    syncMonoLastPriceLine(lastPt ? lastPt.price : 0);

    if (resp.prevClose > 0) {
      prevCloseLine = mainSeries.createPriceLine({
        price: resp.prevClose,
        color: hexToRgba(p.fgDim, 0.42),
        lineWidth: 1,
        lineStyle: LWC.LineStyle.Dashed,
        axisLabelVisible: true,
        axisLabelColor: p.crosshairLabelBg,
        axisLabelTextColor: "#ffffff",
        title: "昨收",
      });
    }

    const isFullDay = !resp.auction && priceData.length > 0;
    if (isFullDay) {
      // Transparent 2-point anchor locks LWC's baseIndex to 15:00 so 09:30 stays flush-left
      // while future whitespace slots occupy the right side of the trading day.
      minuteAnchorSeries = chart.addSeries(LWC.LineSeries, {
        color: "rgba(0, 0, 0, 0)",
        lineWidth: 1,
        crosshairMarkerVisible: false,
        lastValueVisible: false,
        priceLineVisible: false,
        priceScaleId: "minute-grid-anchor",
        autoscaleInfoProvider: () => null,
      }, 0);
      minuteAnchorSeries.setData([
        { time: priceData[0].time, value: 0 },
        { time: priceData[priceData.length - 1].time, value: 0 },
      ]);
    }

    chart.applyOptions({
      timeScale: {
        timeVisible: true,
        secondsVisible: Boolean(resp.auction),
        rightOffset: resp.auction ? 4 : 0,
        minBarSpacing: 0.5,
        fixLeftEdge: isFullDay,
        fixRightEdge: isFullDay,
      },
    });
    chart.priceScale("right", 0).applyOptions({
      mode: state.scale === "percent" ? LWC.PriceScaleMode.Percentage : LWC.PriceScaleMode.Normal,
      autoScale: true,
      borderVisible: false,
      ticksVisible: false,
      entireTextOnly: true,
      minimumWidth: 68,
      scaleMargins: { top: 0.08, bottom: 0.06 },
    });
    enforceVolumeScaleLinear();

    if (prevLogicalRange) {
      chart.timeScale().setVisibleLogicalRange(prevLogicalRange);
    } else {
      chart.timeScale().fitContent();
    }

    $("minuteDateLabel").textContent = resp.auction
      ? (resp.date ? `集合竞价 · ${resp.date}` : "集合竞价")
      : (resp.date ? `分时 · ${resp.date}` : "分时");
    syncAutoScaleButton();
    updateToolbarUI();
    renderDefaultHud();
  }

  // ---------- Borderless Chart Legend (complete quote + OHLCV) ----------
  function renderCurrentHud() {
    if (state.lastHoverTime) {
      renderHudAtTime(state.lastHoverTime);
    } else {
      renderDefaultHud();
    }
  }

  function renderDefaultHud() {
    if (state.period === "minute") {
      const pts = state.minuteData?.points || [];
      if (pts.length > 0) renderHudAtTime(pts[pts.length - 1].time);
      else {
        $("hudOhlcv").innerHTML = `<span class="hud-meta">暂无分时数据</span>`;
        $("hudIndToggle").classList.add("hidden");
        $("hudMa").innerHTML = "";
      }
      return;
    }
    const bars = state.klineData?.bars || [];
    if (bars.length > 0) renderHudAtTime(bars[bars.length - 1].time);
    else {
      $("hudOhlcv").innerHTML = `<span class="hud-meta">暂无K线数据</span>`;
      $("hudIndToggle").classList.add("hidden");
      $("hudMa").innerHTML = "";
    }
  }

  function statusBadgeHtml() {
    const isAuction = Boolean(
      (state.quote?.auction && String(state.quote.code || "").toLowerCase() === state.code.toLowerCase()) ||
      (state.period === "minute" && state.minuteData?.auction)
    );
    if (isAuction) {
      return `<span class="hud-status auction"><span class="hud-status-dot"></span>集合竞价</span>`;
    }
    const cls = state.trading ? "hud-status live" : "hud-status";
    const text = state.trading ? "交易中" : "已休市";
    return `<span class="${cls}"><span class="hud-status-dot"></span>${text}</span>`;
  }

  function auctionUnmatchedHtml(unmatched, side) {
    if (!unmatched || unmatched <= 0) return "";
    const label = side === "buy" ? "买未配" : side === "sell" ? "卖未配" : "未配";
    const cls = side === "buy" ? "up" : side === "sell" ? "down" : "";
    return `<span class="hud-kv"><span class="hud-k">${label}</span><span class="hud-v num ${cls}">${fmtVol(unmatched)}</span></span>`;
  }

  function renderHudAtTime(timeKey) {
    const key = typeof timeKey === "object" && timeKey !== null
      ? `${timeKey.year}-${pad2(timeKey.month)}-${pad2(timeKey.day)}`
      : String(timeKey);
    const item = state.barsByTime.get(key);
    if (!item) return;

    const pLabel = PERIOD_LABELS[state.period] || state.period;
    const shortCode = stripExchange(state.code);

    if (state.period === "minute") {
      const dec = state.minuteData?.decimal || 2;
      const cls = dirClass(item.changePct);
      const name = state.minuteData?.name || state.quote?.name || shortCode;
      if (item.auction) {
        $("hudOhlcv").innerHTML = `
          <span class="hud-title">${escapeHtml(name)}</span>
          <span class="hud-meta">集合竞价</span>
          ${statusBadgeHtml()}
          <span class="hud-ohlc-group">
            ${item.label ? `<span class="hud-kv"><span class="hud-k">时</span><span class="hud-v num">${escapeHtml(item.label)}</span></span>` : ""}
            <span class="hud-kv"><span class="hud-k">竞价</span><span class="hud-v num ${cls}">${fmtPrice(item.price, dec)}</span></span>
            <span class="hud-kv"><span class="hud-v num ${cls}">${fmtSigned(item.changePct, 2, "%")}</span></span>
            <span class="hud-kv"><span class="hud-k">匹配</span><span class="hud-v num">${fmtVol(item.volume)}</span></span>
            ${auctionUnmatchedHtml(item.unmatched, item.side)}
          </span>
        `;
      } else {
        const useAmt = useAmountForVolumePane(state.minuteData?.kind, "minute");
        const volHtml = useAmt
          ? `<span class="hud-kv"><span class="hud-k">额</span><span class="hud-v num">${fmtAmount(item.amount)}</span></span>`
          : `<span class="hud-kv"><span class="hud-k">量</span><span class="hud-v num">${fmtVol(item.volume)}</span></span>`;
        $("hudOhlcv").innerHTML = `
          <span class="hud-title">${escapeHtml(name)}</span>
          <span class="hud-meta">${pLabel}</span>
          ${statusBadgeHtml()}
          <span class="hud-ohlc-group">
            <span class="hud-kv"><span class="hud-k">价</span><span class="hud-v num">${fmtPrice(item.price, dec)}</span></span>
            <span class="hud-kv"><span class="hud-k">均</span><span class="hud-v num">${fmtPrice(item.avgPrice, dec)}</span></span>
            <span class="hud-kv"><span class="hud-v num ${cls}">${fmtSigned(item.changePct, 2, "%")}</span></span>
            ${volHtml}
          </span>
        `;
      }
      $("hudIndToggle").classList.add("hidden");
      $("hudMa").innerHTML = "";
      return;
    }

    const dec = state.klineData?.decimal || 2;
    const name = state.klineData?.name || state.quote?.name || shortCode;
    const liveAuctionQuote = !state.lastHoverTime &&
      state.quote?.auction &&
      String(state.quote.code || "").toLowerCase() === state.code.toLowerCase()
      ? state.quote
      : null;

    if (liveAuctionQuote) {
      const qCls = dirClass(liveAuctionQuote.changePct);
      $("hudOhlcv").innerHTML = `
        <span class="hud-title">${escapeHtml(name)}</span>
        <span class="hud-meta">${pLabel}</span>
        ${statusBadgeHtml()}
        <span class="hud-ohlc-group">
          <span class="hud-kv"><span class="hud-k">竞价</span><span class="hud-v num ${qCls}">${fmtPrice(liveAuctionQuote.price, dec)}</span></span>
          <span class="hud-kv"><span class="hud-v num ${qCls}">${fmtSigned(liveAuctionQuote.change, dec)} (${fmtSigned(liveAuctionQuote.changePct, 2, "%")})</span></span>
          <span class="hud-kv"><span class="hud-k">匹配</span><span class="hud-v num">${fmtVol(liveAuctionQuote.auctionMatch)}</span></span>
          ${auctionUnmatchedHtml(liveAuctionQuote.auctionUnmatched, liveAuctionQuote.auctionSide)}
        </span>
      `;
    } else {
      const cls = dirClass(item.changePct);
      const useAmt = useAmountForVolumePane(state.klineData?.kind, state.period);
      const volHtml = useAmt
        ? `<span class="hud-kv"><span class="hud-k">额</span><span class="hud-v num">${fmtAmount(item.amount)}</span></span>`
        : `<span class="hud-kv"><span class="hud-k">量</span><span class="hud-v num">${fmtVol(item.volume)}</span></span>`;

      $("hudOhlcv").innerHTML = `
        <span class="hud-title">${escapeHtml(name)}</span>
        <span class="hud-meta">${pLabel}</span>
        ${statusBadgeHtml()}
        <span class="hud-ohlc-group">
          <span class="hud-kv"><span class="hud-k">开</span><span class="hud-v num">${fmtPrice(item.open, dec)}</span></span>
          <span class="hud-kv"><span class="hud-k">高</span><span class="hud-v num">${fmtPrice(item.high, dec)}</span></span>
          <span class="hud-kv"><span class="hud-k">低</span><span class="hud-v num">${fmtPrice(item.low, dec)}</span></span>
          <span class="hud-kv"><span class="hud-k">收</span><span class="hud-v num">${fmtPrice(item.close, dec)}</span></span>
          <span class="hud-kv"><span class="hud-v num ${cls}">${fmtSigned(item.change, dec)} (${fmtSigned(item.changePct, 2, "%")})</span></span>
          ${volHtml}
        </span>
      `;
    }

    const periods = activeMAPeriods();
    const toggleBtn = $("hudIndToggle");
    if (periods.length === 0) {
      toggleBtn.classList.add("hidden");
      $("hudMa").innerHTML = "";
      return;
    }

    toggleBtn.classList.remove("hidden");
    const maColors = getMAColors();
    if (!state.indExpanded) {
      if (periods.length === 1) {
        const val = state.maByTime[periods[0]].get(key);
        toggleBtn.textContent = `MA ${periods[0]}  ${val !== undefined ? fmtPrice(val, dec) : "--"}`;
      } else {
        toggleBtn.textContent = `MA (${periods.length})`;
      }
      $("hudMa").innerHTML = "";
    } else {
      toggleBtn.textContent = `MA`;
      $("hudMa").innerHTML = periods.map((per) => {
        const val = state.maByTime[per].get(key);
        const col = maColors[per] || "var(--fg-dim)";
        return `<span style="color:${col}">MA${per} ${val !== undefined ? fmtPrice(val, dec) : "--"}</span>`;
      }).join("");
    }
  }

  function cmpBarTime(a, b) {
    if (a === b) return 0;
    return a < b ? -1 : 1;
  }

  function mergeTailBars(resp) {
    if (
      !mainSeries ||
      avgSeries ||
      !state.klineData ||
      !Array.isArray(state.klineData.bars) ||
      state.klineData.code !== resp?.code ||
      state.klineData.period !== resp?.period ||
      state.klineData.adjust !== resp?.adjust
    ) {
      return false;
    }
    const incoming = resp?.bars || [];
    if (incoming.length === 0) return true;

    const allBars = state.klineData.bars;
    if (allBars.length === 0) return false;

    const lastExisting = allBars[allBars.length - 1];
    // If incoming starts strictly after our last bar, there is a gap (e.g. after sleep) -> full reload
    if (cmpBarTime(incoming[0].time, lastExisting.time) > 0) return false;

    // Detect week/month bar timestamp replacement: tail spans across lastExisting.time without containing it
    if (
      cmpBarTime(incoming[0].time, lastExisting.time) < 0 &&
      cmpBarTime(incoming[incoming.length - 1].time, lastExisting.time) > 0 &&
      !incoming.some((b) => b.time === lastExisting.time)
    ) {
      return false;
    }

    // Verify continuity of overlapping prior bars (catches ex-dividend QFQ shifts & history edits)
    const tailScanStart = Math.max(0, allBars.length - incoming.length - 4);
    for (const inc of incoming) {
      if (cmpBarTime(inc.time, lastExisting.time) >= 0) break;
      let matched = null;
      for (let i = allBars.length - 1; i >= tailScanStart; i--) {
        if (allBars[i].time === inc.time) {
          matched = allBars[i];
          break;
        }
      }
      if (!matched) return false;
      if (
        matched.open !== inc.open ||
        matched.high !== inc.high ||
        matched.low !== inc.low ||
        matched.close !== inc.close
      ) {
        return false;
      }
    }

    const toApply = incoming.filter((b) => cmpBarTime(b.time, lastExisting.time) >= 0);
    if (toApply.length === 0) return true;

    const useAmt = useAmountForVolumePane(state.klineData.kind, state.period);
    let renderedStartIdx = state.renderedBars.length;
    let appended = false;
    let changed = false;

    for (const inc of toApply) {
      const curLast = allBars[allBars.length - 1];
      const validForLog = state.scale !== "log" || (inc.low > 0 && inc.open > 0 && inc.high > 0 && inc.close > 0);

      if (inc.time === curLast.time) {
        if (
          curLast.open === inc.open &&
          curLast.high === inc.high &&
          curLast.low === inc.low &&
          curLast.close === inc.close &&
          curLast.volume === inc.volume &&
          curLast.amount === inc.amount &&
          curLast.change === inc.change &&
          curLast.changePct === inc.changePct
        ) {
          continue;
        }
        allBars[allBars.length - 1] = inc;
        state.barsByTime.set(String(inc.time), inc);
        if (validForLog) {
          const rb = state.renderedBars;
          if (rb.length > 0 && rb[rb.length - 1].time === inc.time) {
            rb[rb.length - 1] = inc;
            renderedStartIdx = Math.min(renderedStartIdx, rb.length - 1);
          } else {
            rb.push(inc);
            renderedStartIdx = Math.min(renderedStartIdx, rb.length - 1);
            appended = true;
          }
          mainSeries.update({
            time: inc.time,
            open: inc.open,
            high: inc.high,
            low: inc.low,
            close: inc.close,
          });
          if (volumeSeries) {
            volumeSeries.update({
              time: inc.time,
              value: useAmt ? inc.amount : inc.volume,
              color: volumeBarColor(inc.close >= inc.open),
            });
          }
          changed = true;
        }
      } else {
        allBars.push(inc);
        state.klineData.count = allBars.length;
        state.barsByTime.set(String(inc.time), inc);
        if (validForLog) {
          const rb = state.renderedBars;
          rb.push(inc);
          renderedStartIdx = Math.min(renderedStartIdx, rb.length - 1);
          mainSeries.update({
            time: inc.time,
            open: inc.open,
            high: inc.high,
            low: inc.low,
            close: inc.close,
          });
          if (volumeSeries) {
            volumeSeries.update({
              time: inc.time,
              value: useAmt ? inc.amount : inc.volume,
              color: volumeBarColor(inc.close >= inc.open),
            });
          }
          appended = true;
          changed = true;
        }
      }
    }

    if (!changed) return true;

    const rb = state.renderedBars;
    for (const per of [5, 10, 20, 60]) {
      if (!maSeries[per]) continue;
      const from = Math.max(renderedStartIdx, per - 1);
      for (let i = from; i < rb.length; i++) {
        let sum = 0;
        for (let j = i - per + 1; j <= i; j++) sum += rb[j].close;
        const val = Number((sum / per).toFixed(3));
        state.maByTime[per].set(String(rb[i].time), val);
        maSeries[per].update({ time: rb[i].time, value: val });
      }
    }

    syncMonoLastPriceLine(effectiveKlineLastPrice(rb));
    if (appended && drawingMgr) drawingMgr.onDataUpdated();
    renderCurrentHud();
    return true;
  }

  function patchMinuteChart(resp) {
    const auctionChanged = !state.minuteData || Boolean(resp.auction) !== Boolean(state.minuteData.auction);
    const dateChanged = !state.minuteData || resp.date !== state.minuteData.date;
    if (
      !mainSeries ||
      !avgSeries ||
      !state.minuteData ||
      dateChanged ||
      resp.prevClose !== state.minuteData.prevClose ||
      auctionChanged
    ) {
      state.minuteData = resp;
      renderMinuteChart(resp, !auctionChanged && !dateChanged);
      return;
    }

    const prevLen = state.renderedBars.length;
    const pts = resp.points || [];
    const priceData = buildMinuteDayPriceData(resp);
    const avgData = [];
    const volData = [];
    const useAmt = !resp.auction && useAmountForVolumePane(resp.kind, "minute");
    let prevPrice = resp.prevClose || 0;

    state.barsByTime.clear();
    for (const pt of pts) {
      state.barsByTime.set(String(pt.time), pt);
      if (pt.avgPrice > 0) {
        avgData.push({ time: pt.time, value: pt.avgPrice });
      }
      if (volumeSeries) {
        const isUp = pt.auction && pt.side
          ? pt.side === "buy"
          : pt.price >= prevPrice;
        volData.push({
          time: pt.time,
          value: useAmt ? pt.amount : pt.volume,
          color: volumeBarColor(isUp),
        });
      }
      prevPrice = pt.price;
    }

    const prevRange = !resp.auction && chart ? chart.timeScale().getVisibleLogicalRange() : null;
    state.minuteData = resp;
    state.renderedBars = pts.slice();
    mainSeries.setData(priceData);
    avgSeries.setData(avgData);
    if (volumeSeries) volumeSeries.setData(volData);
    if (!resp.auction && priceData.length > 0 && chart) {
      chart.timeScale().setVisibleLogicalRange(
        prevRange || { from: 0, to: priceData.length - 1 }
      );
    }

    const lastPt = pts.length > 0 ? pts[pts.length - 1] : null;
    syncMonoLastPriceLine(lastPt ? lastPt.price : 0);
    if (pts.length !== prevLen && drawingMgr) drawingMgr.onDataUpdated();
    renderCurrentHud();
  }

  function prependHistoryBars(olderBars) {
    if (
      !mainSeries ||
      avgSeries ||
      !state.klineData ||
      !Array.isArray(state.klineData.bars) ||
      state.klineData.bars.length === 0
    ) {
      return 0;
    }
    const firstTime = state.klineData.bars[0].time;
    const older = (olderBars || []).filter((b) => cmpBarTime(b.time, firstTime) < 0);
    if (older.length === 0) return 0;

    const merged = older.concat(state.klineData.bars);
    state.klineData.bars = merged;
    state.klineData.count = merged.length;

    const built = buildKlineSeriesData(merged, state.klineData.kind, state.period);
    state.renderedBars = built.bars;

    // LWC preserves right-edge offset on setData() prepend, keeping visible bars pinned without jumping
    mainSeries.setData(built.candleData);
    if (volumeSeries) volumeSeries.setData(built.volData);
    for (const per of [5, 10, 20, 60]) {
      if (maSeries[per]) maSeries[per].setData(built.maData[per]);
    }

    syncMonoLastPriceLine(effectiveKlineLastPrice(built.bars));
    if (drawingMgr) drawingMgr.onDataUpdated();
    renderCurrentHud();
    return older.length;
  }

  // ---------- Data Loading ----------
  async function loadChart(preserveRange = false, forceRefresh = false) {
    const reqId = ++state.chartRequestId;
    state.chartLoading = true;
    state.hasMoreHistory = false;
    state.loadingMoreHistory = false;
    state.historyLoadFailedAt = 0;
    if (!preserveRange) $("chartLoading").classList.remove("hidden");
    updateToolbarUI();

    try {
      if (state.period === "minute") {
        const data = await apiJSON(`/api/minute?code=${encodeURIComponent(state.code)}`);
        if (reqId !== state.chartRequestId) return;
        state.minuteData = data;
        renderMinuteChart(data, preserveRange);
      } else {
        const refreshParam = forceRefresh ? "&refresh=1" : "";
        let limitParam = "";
        if (
          preserveRange &&
          !["day", "week", "month"].includes(state.period) &&
          state.klineData &&
          state.klineData.code === state.code &&
          state.klineData.period === state.period &&
          Array.isArray(state.klineData.bars) &&
          state.klineData.bars.length > 600
        ) {
          limitParam = `&limit=${Math.min(state.klineData.bars.length, 2400)}`;
        }
        const url = `/api/kline?code=${encodeURIComponent(state.code)}&period=${encodeURIComponent(state.period)}&adjust=${encodeURIComponent(state.adjust)}${limitParam}${refreshParam}`;
        const data = await apiJSON(url);
        if (reqId !== state.chartRequestId) return;
        state.klineData = data;
        state.hasMoreHistory = !!data.hasMore;
        renderKlineChart(data, preserveRange);
      }
    } catch (err) {
      if (reqId === state.chartRequestId) {
        $("hudOhlcv").innerHTML = `<span class="up">加载失败: ${escapeHtml(err.message)}</span>`;
      }
    } finally {
      if (reqId === state.chartRequestId) {
        state.chartLoading = false;
        $("chartLoading").classList.add("hidden");
      }
    }
  }

  async function loadMoreHistory() {
    if (state.loadingMoreHistory || state.chartLoading || !state.hasMoreHistory) return;
    if (
      !state.klineData ||
      !Array.isArray(state.klineData.bars) ||
      state.klineData.bars.length === 0 ||
      state.period === "minute" ||
      ["day", "week", "month"].includes(state.period)
    ) {
      return;
    }

    const reqId = state.chartRequestId;
    const reqCode = state.code;
    const reqPeriod = state.period;
    const reqAdjust = state.adjust;
    const before = state.klineData.bars[0].time;
    const offset = state.klineData.bars.length;

    state.loadingMoreHistory = true;
    try {
      const url = `/api/kline?code=${encodeURIComponent(reqCode)}&period=${encodeURIComponent(reqPeriod)}&adjust=${encodeURIComponent(reqAdjust)}&before=${encodeURIComponent(before)}&offset=${offset}`;
      const data = await apiJSON(url);
      if (
        reqId !== state.chartRequestId ||
        reqCode !== state.code ||
        reqPeriod !== state.period ||
        reqAdjust !== state.adjust
      ) {
        return;
      }
      const added = prependHistoryBars(data.bars || []);
      state.hasMoreHistory = added > 0 && !!data.hasMore;
    } catch (err) {
      if (reqId === state.chartRequestId) {
        state.historyLoadFailedAt = Date.now();
      }
      console.error("loadMoreHistory error:", err);
    } finally {
      if (reqId === state.chartRequestId) {
        state.loadingMoreHistory = false;
      }
    }
  }

  async function refreshLiveChart() {
    if (state.chartLoading) return;
    const reqId = state.chartRequestId;
    const reqCode = state.code;
    const reqPeriod = state.period;
    const reqAdjust = state.adjust;

    try {
      if (reqPeriod === "minute") {
        const data = await apiJSON(`/api/minute?code=${encodeURIComponent(reqCode)}`);
        if (
          reqId !== state.chartRequestId ||
          reqCode !== state.code ||
          reqPeriod !== state.period
        ) {
          return;
        }
        patchMinuteChart(data);
      } else {
        // Always request tail=3 so at least one bar strictly precedes lastExisting,
        // enabling detection of overnight/ex-dividend QFQ price shifts on daily/weekly/monthly charts.
        const tail = 3;
        const url = `/api/kline?code=${encodeURIComponent(reqCode)}&period=${encodeURIComponent(reqPeriod)}&adjust=${encodeURIComponent(reqAdjust)}&tail=${tail}`;
        const data = await apiJSON(url);
        if (
          reqId !== state.chartRequestId ||
          reqCode !== state.code ||
          reqPeriod !== state.period ||
          reqAdjust !== state.adjust
        ) {
          return;
        }
        if (!mergeTailBars(data)) {
          await loadChart(true);
        }
      }
    } catch (err) {
      console.error("live chart refresh error:", err);
    }
  }

  async function loadQuote() {
    const reqId = ++state.quoteRequestId;
    const reqCode = state.code;
    try {
      const q = await apiJSON(`/api/quote?code=${encodeURIComponent(reqCode)}`);
      if (reqId !== state.quoteRequestId || reqCode !== state.code) return;
      state.quote = q;
      state.trading = !!q.trading;
      renderQuoteHeader(q);
      updateToolbarUI();
      if (state.period !== "minute" && state.renderedBars.length > 0) {
        syncMonoLastPriceLine(effectiveKlineLastPrice(state.renderedBars));
      }
      renderCurrentHud();
    } catch (err) {
      console.error("quote error:", err);
    }
  }

  async function loadWatchlist() {
    try {
      const data = await apiJSON("/api/watchlist");
      state.watchlist = data.items || [];
      state.trading = !!data.trading;
      renderWatchlist();
      updateStarButton();
    } catch (err) {
      console.error("watchlist error:", err);
    }
  }

  // ---------- Renderers ----------
  function renderQuoteHeader(q) {
    const dec = q.decimal || 2;
    $("hdrName").textContent = q.name || stripExchange(q.code);
    $("hdrCode").textContent = stripExchange(q.code);
    $("serverTime").textContent = q.serverTime ? `${q.serverTime} UTC+8` : "--:--:--";
    document.title = `${q.name} ${fmtPrice(q.price, dec)} (${fmtSigned(q.changePct, 2, "%")}) — Omatick`;
  }

  function renderWatchlist() {
    const body = $("watchlistBody");
    body.innerHTML = state.watchlist.map((item) => {
      const dec = item.decimal || 2;
      const cls = dirClass(item.change);
      const active = item.code.toLowerCase() === state.code.toLowerCase() ? "active" : "";
      return `
        <div class="wl-row ${active}" data-code="${item.code}">
          <div class="wl-info">
            <span class="wl-name">${escapeHtml(item.name)}</span>
            <span class="wl-code num">${stripExchange(item.code)}</span>
          </div>
          <span class="wl-price num">${item.price > 0 ? fmtPrice(item.price, dec) : "--"}</span>
          <span class="wl-pct num ${cls}">${item.price > 0 ? fmtSigned(item.changePct, 2, "%") : "--"}</span>
          <button class="wl-del" data-del="${item.code}" title="移出自选">×</button>
        </div>
      `;
    }).join("");
  }

  function updateStarButton() {
    const starred = state.watchlist.some((x) => x.code.toLowerCase() === state.code.toLowerCase());
    const btn = $("starBtn");
    btn.classList.toggle("starred", starred);
    btn.title = starred ? "移出自选" : "加入自选";
  }

  function updateToolbarUI() {
    // Primary period buttons + overflow indicator
    const extraBtn = $("extraPeriodBtn");
    if (!PRIMARY_PERIODS.has(state.period)) {
      extraBtn.dataset.period = state.period;
      extraBtn.textContent = PERIOD_SHORT[state.period] || state.period;
      extraBtn.classList.remove("hidden");
    } else {
      extraBtn.classList.add("hidden");
    }

    document.querySelectorAll("#periodGroup .tb-btn").forEach((b) => {
      b.classList.toggle("active", b.dataset.period === state.period);
    });
    document.querySelectorAll("#periodMenu .pop-item[data-period]").forEach((b) => {
      b.classList.toggle("active", b.dataset.period === state.period);
    });

    // Candle style icon state
    const cBtn = $("candleStyleBtn");
    cBtn.classList.toggle("color-on", state.candleStyle === "color");
    cBtn.title = state.candleStyle === "mono"
      ? "当前：黑白蜡烛（点击切红绿，快捷键 C）"
      : "当前：红绿蜡烛（点击切黑白，快捷键 C）";

    // Indicator popover checkmarks
    document.querySelectorAll("#indicatorMenu [data-ma]").forEach((b) => {
      b.classList.toggle("active", b.dataset.ma === state.maMode);
    });
    $("popVolToggle").classList.toggle("active", state.showVolume);
    document.querySelectorAll("#indicatorMenu [data-adjust]").forEach((b) => {
      b.classList.toggle("active", b.dataset.adjust === state.adjust);
    });

    const isMinute = state.period === "minute";
    const isDailyOrAbove = ["day", "week", "month"].includes(state.period);
    const supportsAdjust = !state.quote || state.quote.kind === "stock" || state.quote.kind === "etf" || state.quote.kind === "";
    $("popAdjustWrap").classList.toggle("hidden", !(isDailyOrAbove && supportsAdjust));

    $("rangeGroup").classList.toggle("hidden", isMinute);
    $("minuteDateLabel").classList.toggle("hidden", !isMinute);

    $("pctScaleBtn").classList.toggle("active", state.scale === "percent");
    $("logScaleBtn").classList.toggle("active", state.scale === "log");
  }

  // ---------- Actions ----------
  function selectStock(code) {
    code = code.toLowerCase();
    state.code = code;
    localStorage.setItem("omatick.code", code);
    closeSearch();
    closePopovers();
    renderWatchlist();
    updateStarButton();

    const activeRow = $("watchlistBody").querySelector(".wl-row.active");
    if (activeRow) activeRow.scrollIntoView({ block: "nearest" });

    loadQuote();
    loadChart(false);
    if (drawingMgr) drawingMgr.loadForSymbol(code);
  }

  function switchPeriod(nextPeriod) {
    state.period = nextPeriod;
    localStorage.setItem("omatick.period", nextPeriod);
    if (nextPeriod !== "minute") {
      state.lastKlinePeriod = nextPeriod;
      localStorage.setItem("omatick.lastKlinePeriod", nextPeriod);
    }
    closePopovers();
    loadChart(false);
  }

  function toggleCandleStyle() {
    state.candleStyle = state.candleStyle === "mono" ? "color" : "mono";
    localStorage.setItem("omatick.candleStyle", state.candleStyle);
    updateToolbarUI();
    if (state.period === "minute") {
      recolorMinuteSeries();
    } else {
      recolorKlineSeries();
    }
  }

  function setMAMode(mode) {
    state.maMode = mode;
    localStorage.setItem("omatick.maMode", state.maMode);
    updateToolbarUI();
    recolorKlineSeries();
  }

  function cycleMAMode() {
    const order = ["ma20", "multi", "off"];
    const idx = order.indexOf(state.maMode);
    setMAMode(order[(idx + 1) % order.length]);
  }

  function toggleVolumePane() {
    state.showVolume = !state.showVolume;
    localStorage.setItem("omatick.showVolume", state.showVolume ? "1" : "0");
    updateToolbarUI();
    if (state.period === "minute" && state.minuteData) {
      renderMinuteChart(state.minuteData, true);
    } else if (state.klineData) {
      renderKlineChart(state.klineData, true);
    }
  }

  function cycleWatchlist(delta) {
    if (!state.watchlist.length) return;
    const idx = state.watchlist.findIndex((x) => x.code.toLowerCase() === state.code.toLowerCase());
    const nextIdx = idx < 0
      ? 0
      : (idx + delta + state.watchlist.length) % state.watchlist.length;
    selectStock(state.watchlist[nextIdx].code);
  }

  function applyQuickRange(rangeVal) {
    if (!chart || state.period === "minute") return;
    const bars = state.klineData?.bars || [];
    if (bars.length === 0) return;
    if (rangeVal === "all") {
      chart.timeScale().fitContent();
      return;
    }
    const n = Number(rangeVal);
    if (!n || Number.isNaN(n)) return;
    const from = Math.max(0, bars.length - n);
    chart.timeScale().setVisibleLogicalRange({ from, to: bars.length + 6 });
  }

  function toggleAutoScale() {
    if (!chart) return;
    const ps = chart.priceScale("right", 0);
    const currentlyAuto = ps.options().autoScale !== false;
    ps.applyOptions({ autoScale: !currentlyAuto });
    enforceVolumeScaleLinear();
    syncAutoScaleButton();
  }

  async function toggleWatchlist(code) {
    code = (code || state.code).toLowerCase();
    const exists = state.watchlist.some((x) => x.code.toLowerCase() === code);
    if (exists) {
      await apiJSON(`/api/watchlist?code=${encodeURIComponent(code)}`, { method: "DELETE" });
    } else {
      await apiJSON("/api/watchlist", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ code }),
      });
    }
    await loadWatchlist();
  }

  // ---------- Command-Palette Search ----------
  let searchDebounce = null;

  function openSearch() {
    closePopovers();
    state.searchOpen = true;
    $("searchOverlay").classList.remove("hidden");
    const input = $("searchInput");
    input.value = "";
    input.focus();
    runSearch("");
  }

  function closeSearch() {
    state.searchOpen = false;
    $("searchOverlay").classList.add("hidden");
    $("searchInput").blur();
    state.searchIdx = -1;
  }

  async function runSearch(q) {
    try {
      const data = await apiJSON(`/api/search?q=${encodeURIComponent(q)}&limit=18`);
      state.searchResults = data.results || [];
      state.searchIdx = state.searchResults.length > 0 ? 0 : -1;
      renderSearchDropdown();
    } catch {}
  }

  function renderSearchDropdown() {
    const dd = $("searchDropdown");
    if (state.searchResults.length === 0) {
      dd.innerHTML = `<div class="search-empty">未找到匹配标的</div>`;
      return;
    }
    const wlSet = new Set(state.watchlist.map((x) => x.code.toLowerCase()));
    dd.innerHTML = state.searchResults.map((r, i) => {
      const inWl = wlSet.has(r.code.toLowerCase());
      return `
        <div class="search-item ${i === state.searchIdx ? "active" : ""}" data-idx="${i}" data-code="${r.code}">
          <div class="search-item-main">
            <span class="ex-badge">${r.exchange}</span>
            <span class="search-name">${escapeHtml(r.name)}</span>
            <span class="search-code num">${r.number}</span>
          </div>
          <button class="search-add-btn ${inWl ? "added" : ""}" data-add="${r.code}">${inWl ? "★ 已自选" : "+ 自选"}</button>
        </div>
      `;
    }).join("");

    const active = dd.querySelector(".search-item.active");
    if (active) active.scrollIntoView({ block: "nearest" });
  }

  // ---------- Auto Refresh ----------
  function scheduleRefresh() {
    if (state.refreshTimer) clearTimeout(state.refreshTimer);
    const intervalMs = state.trading ? 3000 : 20000;
    state.refreshTimer = setTimeout(async () => {
      if (!document.hidden) {
        await Promise.all([loadQuote(), loadWatchlist()]);
        if (state.trading) {
          await refreshLiveChart();
        }
      }
      scheduleRefresh();
    }, intervalMs);
  }

  // ---------- Event Wiring ----------
  function bindEvents() {
    $("toggleLeftBtn").addEventListener("click", toggleLeftDock);
    $("symbolTrigger").addEventListener("click", openSearch);
    $("wlAddBtn").addEventListener("click", openSearch);
    $("themeModeBtn").addEventListener("click", cycleThemeMode);
    $("candleStyleBtn").addEventListener("click", toggleCandleStyle);
    $("starBtn").addEventListener("click", () => toggleWatchlist(state.code));

    $("periodGroup").addEventListener("click", (e) => {
      const btn = e.target.closest("[data-period]");
      if (!btn || !btn.dataset.period) return;
      switchPeriod(btn.dataset.period);
    });

    $("periodMenuBtn").addEventListener("click", (e) => {
      e.stopPropagation();
      togglePopover("period");
    });

    $("periodMenu").addEventListener("click", (e) => {
      const btn = e.target.closest("[data-period]");
      if (!btn) return;
      switchPeriod(btn.dataset.period);
    });

    $("indicatorMenuBtn").addEventListener("click", (e) => {
      e.stopPropagation();
      togglePopover("indicator");
    });

    $("indicatorMenu").addEventListener("click", (e) => {
      const maBtn = e.target.closest("[data-ma]");
      if (maBtn) {
        setMAMode(maBtn.dataset.ma);
        return;
      }
      if (e.target.closest("#popVolToggle")) {
        toggleVolumePane();
        return;
      }
      const adjBtn = e.target.closest("[data-adjust]");
      if (adjBtn) {
        state.adjust = adjBtn.dataset.adjust;
        localStorage.setItem("omatick.adjust", state.adjust);
        updateToolbarUI();
        loadChart(false);
      }
    });

    document.addEventListener("click", (e) => {
      if (!state.openPopover) return;
      if (!e.target.closest(".menu-anchor")) closePopovers();
    });

    $("hudIndToggle").addEventListener("click", () => {
      state.indExpanded = !state.indExpanded;
      localStorage.setItem("omatick.indExpanded", state.indExpanded ? "1" : "0");
      renderCurrentHud();
    });

    $("rangeGroup").addEventListener("click", (e) => {
      const btn = e.target.closest("[data-range]");
      if (!btn) return;
      applyQuickRange(btn.dataset.range);
    });
    $("pctScaleBtn").addEventListener("click", () => setScaleMode("percent"));
    $("logScaleBtn").addEventListener("click", () => setScaleMode("log"));
    $("autoScaleBtn").addEventListener("click", toggleAutoScale);

    $("watchlistBody").addEventListener("click", (e) => {
      const del = e.target.closest("[data-del]");
      if (del) {
        e.stopPropagation();
        toggleWatchlist(del.dataset.del);
        return;
      }
      const row = e.target.closest(".wl-row");
      if (row) selectStock(row.dataset.code);
    });

    const input = $("searchInput");
    input.addEventListener("input", () => {
      clearTimeout(searchDebounce);
      searchDebounce = setTimeout(() => runSearch(input.value), 100);
    });
    input.addEventListener("keydown", (e) => {
      if (e.key === "ArrowDown") {
        e.preventDefault();
        if (state.searchResults.length > 0) {
          state.searchIdx = (state.searchIdx + 1) % state.searchResults.length;
          renderSearchDropdown();
        }
      } else if (e.key === "ArrowUp") {
        e.preventDefault();
        if (state.searchResults.length > 0) {
          state.searchIdx = (state.searchIdx - 1 + state.searchResults.length) % state.searchResults.length;
          renderSearchDropdown();
        }
      } else if (e.key === "Enter") {
        e.preventDefault();
        const picked = state.searchResults[state.searchIdx >= 0 ? state.searchIdx : 0];
        if (picked) selectStock(picked.code);
      } else if (e.key === "Escape") {
        e.preventDefault();
        closeSearch();
      }
    });

    $("searchDropdown").addEventListener("click", async (e) => {
      const addBtn = e.target.closest("[data-add]");
      if (addBtn) {
        e.stopPropagation();
        await toggleWatchlist(addBtn.dataset.add);
        renderSearchDropdown();
        return;
      }
      const item = e.target.closest(".search-item");
      if (item) selectStock(item.dataset.code);
    });

    $("searchOverlay").addEventListener("click", (e) => {
      if (e.target === $("searchOverlay")) closeSearch();
    });

    document.addEventListener("keydown", (e) => {
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "k") {
        e.preventDefault();
        if (state.searchOpen) closeSearch();
        else openSearch();
        return;
      }

      if (e.key === "Escape") {
        if (state.searchOpen) {
          e.preventDefault();
          closeSearch();
          return;
        }
        if (state.openPopover) {
          e.preventDefault();
          closePopovers();
          return;
        }
      }

      if (state.searchOpen) return;

      const tag = document.activeElement?.tagName;
      if (tag === "INPUT" || tag === "TEXTAREA") return;
      if (drawingMgr && drawingMgr.handleKeyDown(e)) return;
      if (e.ctrlKey || e.metaKey || e.altKey) return;

      if (e.key === "/") {
        e.preventDefault();
        openSearch();
      } else if (e.key === "[") {
        e.preventDefault();
        toggleLeftDock();
      } else if (e.key === "ArrowDown") {
        e.preventDefault();
        cycleWatchlist(1);
      } else if (e.key === "ArrowUp") {
        e.preventDefault();
        cycleWatchlist(-1);
      } else if (e.key === " ") {
        e.preventDefault();
        if (state.period === "minute") {
          switchPeriod(state.lastKlinePeriod || "day");
        } else {
          switchPeriod("minute");
        }
      } else if (PERIOD_KEYS[e.key]) {
        e.preventDefault();
        switchPeriod(PERIOD_KEYS[e.key]);
      } else if (e.key.toLowerCase() === "c") {
        e.preventDefault();
        toggleCandleStyle();
      } else if (e.key.toLowerCase() === "m") {
        e.preventDefault();
        if (state.period !== "minute") cycleMAMode();
      } else if (e.key.toLowerCase() === "v") {
        e.preventDefault();
        toggleVolumePane();
      } else if (e.key.toLowerCase() === "l") {
        e.preventDefault();
        setScaleMode("log");
      } else if (e.key.toLowerCase() === "r") {
        e.preventDefault();
        loadQuote();
        loadWatchlist();
        loadChart(true, true);
      }
    });
  }

  // ---------- Boot ----------
  async function boot() {
    applyDockVisibility();
    initChart();
    bindEvents();
    initThemeStream();
    updateToolbarUI();
    await Promise.all([
      loadWatchlist(),
      loadQuote(),
      loadChart(false),
      drawingMgr ? drawingMgr.loadForSymbol(state.code) : Promise.resolve(),
    ]);
    scheduleRefresh();
  }

  boot();
})();
