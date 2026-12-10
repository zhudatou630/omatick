(() => {
  const LWC = window.LightweightCharts;

  const state = {
    code: localStorage.getItem("omatick.code") || "sh600519",
    period: localStorage.getItem("omatick.period") || "day",
    adjust: localStorage.getItem("omatick.adjust") || "qfq",
    scale: localStorage.getItem("omatick.scale") || "normal", // normal | log | percent
    showMA: localStorage.getItem("omatick.showMA") !== "0",
    watchlist: [],
    quote: null,
    klineData: null,
    minuteData: null,
    barsByTime: new Map(),
    maByTime: { 5: new Map(), 10: new Map(), 20: new Map(), 60: new Map() },
    theme: null,
    trading: false,
    searchResults: [],
    searchIdx: -1,
    refreshTimer: null,
    chartRequestId: 0,
  };

  let chart = null;
  let mainSeries = null;
  let volumeSeries = null;
  let avgSeries = null;
  let prevCloseLine = null;
  let maSeries = {};

  const $ = (id) => document.getElementById(id);

  // ---------- Formatters ----------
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

  function dirClass(val) {
    if (val > 0) return "up";
    if (val < 0) return "down";
    return "flat";
  }

  function priceDirClass(price, prevClose) {
    if (!price || !prevClose) return "flat";
    if (price > prevClose) return "up";
    if (price < prevClose) return "down";
    return "flat";
  }

  function kindLabel(kind) {
    switch (kind) {
      case "stock": return "股票";
      case "index": return "指数";
      case "etf": return "ETF";
      case "bond": return "可转债";
      default: return "";
    }
  }

  function hexToRgba(hex, alpha) {
    const clean = (hex || "").replace("#", "").trim();
    if (clean.length !== 6) return `rgba(128,128,128,${alpha})`;
    const r = parseInt(clean.slice(0, 2), 16);
    const g = parseInt(clean.slice(2, 4), 16);
    const b = parseInt(clean.slice(4, 6), 16);
    return `rgba(${r}, ${g}, ${b}, ${alpha})`;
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

  // ---------- Omarchy Theme ----------
  function applyTheme(t) {
    state.theme = t;
    const root = document.documentElement.style;
    root.setProperty("--bg", t.background);
    root.setProperty("--bg-dark", t.darkBackground || t.background);
    root.setProperty("--bg-darker", t.darkerBackground || t.darkBackground || t.background);
    root.setProperty("--bg-light", t.lighterBackground || t.selection);
    root.setProperty("--fg", t.foreground);
    root.setProperty("--fg-dim", t.lightForeground || t.muted);
    root.setProperty("--fg-muted", t.darkForeground || t.muted);
    root.setProperty("--fg-bright", t.brightForeground || t.foreground);
    root.setProperty("--accent", t.accent || t.blue);
    root.setProperty("--selection", t.selection);
    root.setProperty("--border", t.border);
    root.setProperty("--up", t.red);
    root.setProperty("--down", t.green);
    root.setProperty("--yellow", t.yellow);
    root.setProperty("--orange", t.orange || t.yellow);
    root.setProperty("--blue", t.blue);
    root.setProperty("--cyan", t.cyan);
    root.setProperty("--magenta", t.magenta);
    root.setProperty("--up-bg", hexToRgba(t.red, t.isLight ? 0.14 : 0.16));
    root.setProperty("--down-bg", hexToRgba(t.green, t.isLight ? 0.14 : 0.16));

    document.documentElement.dataset.theme = t.isLight ? "light" : "dark";
    applyChartTheme();
  }

  function applyChartTheme() {
    if (!chart || !state.theme) return;
    const t = state.theme;
    const gridColor = hexToRgba(t.foreground, t.isLight ? 0.08 : 0.06);
    chart.applyOptions({
      layout: {
        background: { type: LWC.ColorType.Solid, color: t.background },
        textColor: t.lightForeground || t.foreground,
        fontFamily: '"JetBrainsMono Nerd Font", "Noto Sans CJK SC", monospace',
        fontSize: 11,
      },
      grid: {
        vertLines: { color: gridColor },
        horzLines: { color: gridColor },
      },
      rightPriceScale: {
        borderColor: t.border,
      },
      timeScale: {
        borderColor: t.border,
      },
      crosshair: {
        vertLine: {
          color: hexToRgba(t.foreground, 0.35),
          labelBackgroundColor: t.lighterBackground || t.selection,
        },
        horzLine: {
          color: hexToRgba(t.foreground, 0.35),
          labelBackgroundColor: t.lighterBackground || t.selection,
        },
      },
    });

    if (state.period === "minute") {
      if (mainSeries) {
        mainSeries.applyOptions({
          lineColor: t.blue || t.accent,
          topColor: hexToRgba(t.blue || t.accent, 0.24),
          bottomColor: hexToRgba(t.blue || t.accent, 0.01),
        });
      }
      if (avgSeries) {
        avgSeries.applyOptions({ color: t.yellow || t.orange });
      }
    } else if (mainSeries) {
      mainSeries.applyOptions({
        upColor: t.red,
        downColor: t.green,
        borderUpColor: t.red,
        borderDownColor: t.green,
        wickUpColor: t.red,
        wickDownColor: t.green,
      });
    }

    const maColors = getMAColors();
    for (const p of [5, 10, 20, 60]) {
      if (maSeries[p]) maSeries[p].applyOptions({ color: maColors[p] });
    }
  }

  function getMAColors() {
    const t = state.theme || {};
    return {
      5: t.yellow || "#FFD60A",
      10: t.cyan || "#64D2FF",
      20: t.magenta || "#BF5AF2",
      60: t.blue || "#0A84FF",
    };
  }

  function initThemeStream() {
    apiJSON("/api/theme").then(applyTheme).catch(() => {});
    const es = new EventSource("/api/theme/stream");
    es.addEventListener("theme", (ev) => {
      try {
        applyTheme(JSON.parse(ev.data));
      } catch {}
    });
  }

  // ---------- Chart Setup ----------
  function initChart() {
    const container = $("chartContainer");
    chart = LWC.createChart(container, {
      width: container.clientWidth,
      height: container.clientHeight,
      crosshair: {
        mode: LWC.CrosshairMode.Normal,
      },
      rightPriceScale: {
        autoScale: true,
        scaleMargins: { top: 0.08, bottom: 0.24 },
      },
      timeScale: {
        rightOffset: 6,
        barSpacing: 8,
        minBarSpacing: 2,
        timeVisible: true,
        secondsVisible: false,
      },
      localization: {
        locale: "zh-CN",
      },
    });

    applyChartTheme();

    const ro = new ResizeObserver((entries) => {
      for (const entry of entries) {
        const { width, height } = entry.contentRect;
        if (width > 0 && height > 0) {
          chart.resize(Math.floor(width), Math.floor(height));
        }
      }
    });
    ro.observe(container);

    chart.subscribeCrosshairMove((param) => {
      if (!param || !param.time) {
        renderDefaultHud();
        return;
      }
      renderHudAtTime(param.time);
    });
  }

  function clearChartSeries() {
    if (!chart) return;
    if (mainSeries) {
      if (prevCloseLine) {
        try { mainSeries.removePriceLine(prevCloseLine); } catch {}
        prevCloseLine = null;
      }
      chart.removeSeries(mainSeries);
      mainSeries = null;
    }
    if (avgSeries) {
      chart.removeSeries(avgSeries);
      avgSeries = null;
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
    state.barsByTime.clear();
    for (const p of [5, 10, 20, 60]) state.maByTime[p].clear();
  }

  function lwcPriceScaleMode(scale) {
    if (scale === "log") return LWC.PriceScaleMode.Logarithmic;
    if (scale === "percent") return LWC.PriceScaleMode.Percentage;
    return LWC.PriceScaleMode.Normal;
  }

  function applyScaleMode() {
    if (!chart) return;
    chart.priceScale("right").applyOptions({
      mode: lwcPriceScaleMode(state.scale),
      autoScale: true,
    });
    updateToolbarUI();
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

  function renderKlineChart(resp, preserveRange = false) {
    const prevLogicalRange = preserveRange && chart ? chart.timeScale().getVisibleLogicalRange() : null;
    clearChartSeries();

    const t = state.theme || {};
    const upColor = t.red || "#FF453A";
    const downColor = t.green || "#32D74B";
    const dec = resp.decimal || 2;
    const minMove = Number((1 / Math.pow(10, dec)).toFixed(dec));

    let bars = resp.bars || [];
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

    mainSeries = chart.addSeries(LWC.CandlestickSeries, {
      upColor,
      downColor,
      borderUpColor: upColor,
      borderDownColor: downColor,
      wickUpColor: upColor,
      wickDownColor: downColor,
      priceFormat: { type: "price", precision: dec, minMove },
    });

    volumeSeries = chart.addSeries(LWC.HistogramSeries, {
      priceFormat: { type: "volume" },
      priceScaleId: "volume",
      lastValueVisible: false,
      priceLineVisible: false,
    });
    chart.priceScale("volume").applyOptions({
      scaleMargins: { top: 0.80, bottom: 0 },
    });

    const candleData = [];
    const volData = [];
    for (const b of bars) {
      state.barsByTime.set(String(b.time), b);
      candleData.push({
        time: b.time,
        open: b.open,
        high: b.high,
        low: b.low,
        close: b.close,
      });
      const isUp = b.close >= b.open;
      volData.push({
        time: b.time,
        value: b.volume,
        color: hexToRgba(isUp ? upColor : downColor, 0.55),
      });
    }

    mainSeries.setData(candleData);
    volumeSeries.setData(volData);

    const maColors = getMAColors();
    for (const p of [5, 10, 20, 60]) {
      const pts = computeMA(bars, p);
      for (const pt of pts) state.maByTime[p].set(String(pt.time), pt.value);
      maSeries[p] = chart.addSeries(LWC.LineSeries, {
        color: maColors[p],
        lineWidth: 1,
        crosshairMarkerVisible: false,
        lastValueVisible: false,
        priceLineVisible: false,
        visible: state.showMA,
      });
      maSeries[p].setData(pts);
    }

    const isIntraday = !["day", "week", "month"].includes(resp.period);
    chart.applyOptions({
      timeScale: {
        timeVisible: isIntraday,
        secondsVisible: false,
      },
    });
    chart.priceScale("right").applyOptions({
      mode: lwcPriceScaleMode(state.scale),
      autoScale: true,
    });

    if (prevLogicalRange) {
      chart.timeScale().setVisibleLogicalRange(prevLogicalRange);
    } else if (bars.length > 120) {
      chart.timeScale().setVisibleLogicalRange({
        from: bars.length - 120,
        to: bars.length + 5,
      });
    } else {
      chart.timeScale().fitContent();
    }

    renderDefaultHud();
  }

  function renderMinuteChart(resp) {
    clearChartSeries();
    $("chartNotice").classList.add("hidden");

    const t = state.theme || {};
    const lineColor = t.blue || t.accent || "#0A84FF";
    const upColor = t.red || "#FF453A";
    const downColor = t.green || "#32D74B";
    const dec = resp.decimal || 2;
    const minMove = Number((1 / Math.pow(10, dec)).toFixed(dec));

    mainSeries = chart.addSeries(LWC.AreaSeries, {
      lineColor,
      topColor: hexToRgba(lineColor, 0.24),
      bottomColor: hexToRgba(lineColor, 0.01),
      lineWidth: 2,
      priceFormat: { type: "price", precision: dec, minMove },
    });

    avgSeries = chart.addSeries(LWC.LineSeries, {
      color: t.yellow || t.orange || "#FFD60A",
      lineWidth: 1.5,
      crosshairMarkerVisible: false,
      lastValueVisible: false,
      priceLineVisible: false,
    });

    volumeSeries = chart.addSeries(LWC.HistogramSeries, {
      priceFormat: { type: "volume" },
      priceScaleId: "volume",
      lastValueVisible: false,
      priceLineVisible: false,
    });
    chart.priceScale("volume").applyOptions({
      scaleMargins: { top: 0.80, bottom: 0 },
    });

    const pts = resp.points || [];
    const priceData = [];
    const avgData = [];
    const volData = [];
    let prevPrice = resp.prevClose || 0;

    for (const pt of pts) {
      state.barsByTime.set(String(pt.time), pt);
      priceData.push({ time: pt.time, value: pt.price });
      avgData.push({ time: pt.time, value: pt.avgPrice });
      const isUp = pt.price >= prevPrice;
      volData.push({
        time: pt.time,
        value: pt.volume,
        color: hexToRgba(isUp ? upColor : downColor, 0.55),
      });
      prevPrice = pt.price;
    }

    mainSeries.setData(priceData);
    avgSeries.setData(avgData);
    volumeSeries.setData(volData);

    if (resp.prevClose > 0) {
      prevCloseLine = mainSeries.createPriceLine({
        price: resp.prevClose,
        color: hexToRgba(t.foreground || "#888888", 0.45),
        lineWidth: 1,
        lineStyle: LWC.LineStyle.Dashed,
        axisLabelVisible: true,
        title: "昨收",
      });
    }

    chart.applyOptions({
      timeScale: {
        timeVisible: true,
        secondsVisible: false,
      },
    });
    chart.priceScale("right").applyOptions({
      mode: lwcPriceScaleMode(state.scale),
      autoScale: true,
    });
    chart.timeScale().fitContent();
    renderDefaultHud();
  }

  // ---------- Crosshair HUD ----------
  function renderDefaultHud() {
    if (state.period === "minute") {
      const pts = state.minuteData?.points || [];
      if (pts.length > 0) renderHudAtTime(pts[pts.length - 1].time);
      else {
        $("hudOhlcv").innerHTML = `<span class="hud-k">暂无分时数据</span>`;
        $("hudMa").innerHTML = "";
      }
      return;
    }
    const bars = state.klineData?.bars || [];
    if (bars.length > 0) renderHudAtTime(bars[bars.length - 1].time);
    else {
      $("hudOhlcv").innerHTML = `<span class="hud-k">暂无K线数据</span>`;
      $("hudMa").innerHTML = "";
    }
  }

  function renderHudAtTime(timeKey) {
    const key = typeof timeKey === "object" && timeKey !== null
      ? `${timeKey.year}-${String(timeKey.month).padStart(2, "0")}-${String(timeKey.day).padStart(2, "0")}`
      : String(timeKey);
    const item = state.barsByTime.get(key);
    if (!item) return;

    if (state.period === "minute") {
      const dec = state.minuteData?.decimal || 2;
      const cls = dirClass(item.changePct);
      $("hudOhlcv").innerHTML = `
        <span class="hud-kv"><span class="hud-k">${state.minuteData.date || ""}</span> <span class="hud-v">${item.label}</span></span>
        <span class="hud-kv"><span class="hud-k">价</span><span class="hud-v ${cls}">${fmtPrice(item.price, dec)}</span></span>
        <span class="hud-kv"><span class="hud-k">均</span><span class="hud-v" style="color:var(--yellow)">${fmtPrice(item.avgPrice, dec)}</span></span>
        <span class="hud-kv"><span class="hud-k">涨跌</span><span class="hud-v ${cls}">${fmtSigned(item.changePct, 2, "%")}</span></span>
        <span class="hud-kv"><span class="hud-k">量</span><span class="hud-v">${fmtVol(item.volume)}</span></span>
      `;
      $("hudMa").innerHTML = "";
      return;
    }

    const dec = state.klineData?.decimal || 2;
    const cls = dirClass(item.changePct);
    $("hudOhlcv").innerHTML = `
      <span class="hud-kv"><span class="hud-v">${item.label}</span></span>
      <span class="hud-kv"><span class="hud-k">开</span><span class="hud-v">${fmtPrice(item.open, dec)}</span></span>
      <span class="hud-kv"><span class="hud-k">高</span><span class="hud-v up">${fmtPrice(item.high, dec)}</span></span>
      <span class="hud-kv"><span class="hud-k">低</span><span class="hud-v down">${fmtPrice(item.low, dec)}</span></span>
      <span class="hud-kv"><span class="hud-k">收</span><span class="hud-v ${cls}">${fmtPrice(item.close, dec)}</span></span>
      <span class="hud-kv"><span class="hud-k">幅</span><span class="hud-v ${cls}">${fmtSigned(item.changePct, 2, "%")}</span></span>
      <span class="hud-kv"><span class="hud-k">量</span><span class="hud-v">${fmtVol(item.volume)}</span></span>
      <span class="hud-kv"><span class="hud-k">额</span><span class="hud-v">${fmtAmount(item.amount)}</span></span>
    `;

    if (state.showMA) {
      const maColors = getMAColors();
      const parts = [5, 10, 20, 60].map((p) => {
        const val = state.maByTime[p].get(key);
        return `<span style="color:${maColors[p]}">MA${p} ${val !== undefined ? fmtPrice(val, dec) : "--"}</span>`;
      });
      $("hudMa").innerHTML = parts.join("");
    } else {
      $("hudMa").innerHTML = "";
    }
  }

  // ---------- Data Loading ----------
  async function loadChart(preserveRange = false) {
    const reqId = ++state.chartRequestId;
    if (!preserveRange) $("chartLoading").classList.remove("hidden");
    updateToolbarUI();

    try {
      if (state.period === "minute") {
        const data = await apiJSON(`/api/minute?code=${encodeURIComponent(state.code)}`);
        if (reqId !== state.chartRequestId) return;
        state.minuteData = data;
        renderMinuteChart(data);
      } else {
        const url = `/api/kline?code=${encodeURIComponent(state.code)}&period=${encodeURIComponent(state.period)}&adjust=${encodeURIComponent(state.adjust)}`;
        const data = await apiJSON(url);
        if (reqId !== state.chartRequestId) return;
        state.klineData = data;
        renderKlineChart(data, preserveRange);
      }
    } catch (err) {
      if (reqId === state.chartRequestId) {
        $("hudOhlcv").innerHTML = `<span class="up">加载失败: ${err.message}</span>`;
      }
    } finally {
      if (reqId === state.chartRequestId) {
        $("chartLoading").classList.add("hidden");
      }
    }
  }

  async function loadQuoteAndTrades() {
    try {
      const [q, tr] = await Promise.all([
        apiJSON(`/api/quote?code=${encodeURIComponent(state.code)}`),
        apiJSON(`/api/trades?code=${encodeURIComponent(state.code)}&count=60`).catch(() => null),
      ]);
      state.quote = q;
      state.trading = !!q.trading;
      renderQuote(q);
      if (tr) renderTrades(tr, q.prevClose);
      updateMarketStatus(q.trading, q.serverTime);
      updateToolbarUI();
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
  function renderQuote(q) {
    const dec = q.decimal || 2;
    const cls = dirClass(q.change);

    $("hdrName").textContent = q.name || q.code;
    $("hdrCode").textContent = q.code.toUpperCase();
    $("hdrKind").textContent = kindLabel(q.kind);
    $("hdrKind").classList.toggle("hidden", !q.kind);

    $("hdrPrice").textContent = fmtPrice(q.price, dec);
    $("hdrPrice").className = `hdr-price num ${cls}`;
    $("hdrChange").textContent = fmtSigned(q.change, dec);
    $("hdrChange").className = `hdr-change num ${cls}`;
    $("hdrChangePct").textContent = fmtSigned(q.changePct, 2, "%");
    $("hdrChangePct").className = `hdr-changepct num ${cls}`;

    document.title = `${q.name} ${fmtPrice(q.price, dec)} (${fmtSigned(q.changePct, 2, "%")}) — Omatick`;

    $("quoteKindTag").textContent = `${q.exchange.toUpperCase()} · ${kindLabel(q.kind) || "证券"}`;
    $("stOpen").textContent = q.open ? fmtPrice(q.open, dec) : "--";
    $("stOpen").className = `stat-v num ${priceDirClass(q.open, q.prevClose)}`;
    $("stPrev").textContent = q.prevClose ? fmtPrice(q.prevClose, dec) : "--";
    $("stHigh").textContent = q.high ? fmtPrice(q.high, dec) : "--";
    $("stHigh").className = `stat-v num ${priceDirClass(q.high, q.prevClose)}`;
    $("stLow").textContent = q.low ? fmtPrice(q.low, dec) : "--";
    $("stLow").className = `stat-v num ${priceDirClass(q.low, q.prevClose)}`;
    $("stVol").textContent = fmtVol(q.volume);
    $("stAmt").textContent = fmtAmount(q.amount);
    $("stTurnover").textContent = q.turnover > 0 ? `${q.turnover.toFixed(2)}%` : "--";
    $("stAmp").textContent = q.amplitude > 0 ? `${q.amplitude.toFixed(2)}%` : "--";
    $("stOuter").textContent = q.outerDisc ? fmtVol(q.outerDisc) : "--";
    $("stInner").textContent = q.insideDish ? fmtVol(q.insideDish) : "--";

    $("intuitionTag").textContent = `现手 ${q.intuition || 0}`;
    $("obMidPrice").textContent = fmtPrice(q.price, dec);
    $("obMidPrice").className = `num ${cls}`;
    $("obMidPct").textContent = fmtSigned(q.changePct, 2, "%");
    $("obMidPct").className = `num ${cls}`;

    const asks = q.asks || [];
    const bids = q.bids || [];
    const hasLevels = [...asks, ...bids].some((l) => l.price > 0 || l.volume > 0);

    if (!hasLevels || q.kind === "index") {
      $("orderbookAsks").innerHTML = `<div class="ob-empty">${q.kind === "index" ? "指数无五档买卖盘口" : "暂无盘口数据"}</div>`;
      $("orderbookBids").innerHTML = "";
    } else {
      const maxVol = Math.max(1, ...asks.map((x) => x.volume || 0), ...bids.map((x) => x.volume || 0));
      const askLabels = ["卖一", "卖二", "卖三", "卖四", "卖五"];
      const bidLabels = ["买一", "买二", "买三", "买四", "买五"];

      // Asks: sell5 down to sell1
      const askHtml = [];
      for (let i = 4; i >= 0; i--) {
        const lv = asks[i] || { price: 0, volume: 0 };
        const w = Math.min(100, (lv.volume / maxVol) * 100);
        const pCls = priceDirClass(lv.price, q.prevClose);
        askHtml.push(`
          <div class="ob-row">
            <div class="ob-bar ask" style="width:${w.toFixed(1)}%"></div>
            <span class="ob-label">${askLabels[i]}</span>
            <span class="ob-price num ${pCls}">${lv.price > 0 ? fmtPrice(lv.price, dec) : "--"}</span>
            <span class="ob-vol num">${lv.volume > 0 ? lv.volume : "--"}</span>
          </div>
        `);
      }
      $("orderbookAsks").innerHTML = askHtml.join("");

      // Bids: buy1 down to buy5
      const bidHtml = [];
      for (let i = 0; i < 5; i++) {
        const lv = bids[i] || { price: 0, volume: 0 };
        const w = Math.min(100, (lv.volume / maxVol) * 100);
        const pCls = priceDirClass(lv.price, q.prevClose);
        bidHtml.push(`
          <div class="ob-row">
            <div class="ob-bar bid" style="width:${w.toFixed(1)}%"></div>
            <span class="ob-label">${bidLabels[i]}</span>
            <span class="ob-price num ${pCls}">${lv.price > 0 ? fmtPrice(lv.price, dec) : "--"}</span>
            <span class="ob-vol num">${lv.volume > 0 ? lv.volume : "--"}</span>
          </div>
        `);
      }
      $("orderbookBids").innerHTML = bidHtml.join("");
    }
  }

  function renderTrades(resp, prevClose) {
    const dec = resp.decimal || 2;
    const list = resp.trades || [];
    if (list.length === 0) {
      $("tradesBody").innerHTML = `<div class="ob-empty">暂无逐笔成交</div>`;
      return;
    }
    $("tradesBody").innerHTML = list.map((tr) => {
      const pCls = priceDirClass(tr.price, prevClose);
      const sideText = tr.side === "buy" ? "B" : tr.side === "sell" ? "S" : "·";
      const sideCls = tr.side === "buy" ? "up" : tr.side === "sell" ? "down" : "flat";
      return `
        <div class="trade-row">
          <span class="trade-time num">${tr.time}</span>
          <span class="trade-price num ${pCls}">${fmtPrice(tr.price, dec)}</span>
          <span class="trade-vol num">${tr.volume}</span>
          <span class="trade-side num ${sideCls}">${sideText}</span>
        </div>
      `;
    }).join("");
  }

  function renderWatchlist() {
    $("watchlistCount").textContent = String(state.watchlist.length);
    const body = $("watchlistBody");
    body.innerHTML = state.watchlist.map((item) => {
      const dec = item.decimal || 2;
      const cls = dirClass(item.change);
      const active = item.code.toLowerCase() === state.code.toLowerCase() ? "active" : "";
      return `
        <div class="wl-row ${active}" data-code="${item.code}">
          <div class="wl-info">
            <span class="wl-name">${escapeHtml(item.name)}</span>
            <span class="wl-code num">${item.code.toUpperCase()}</span>
          </div>
          <div class="wl-nums">
            <span class="wl-price num ${cls}">${item.price > 0 ? fmtPrice(item.price, dec) : "--"}</span>
            <span class="wl-pct num ${cls}">${item.price > 0 ? fmtSigned(item.changePct, 2, "%") : "--"}</span>
          </div>
          <button class="wl-del" data-del="${item.code}" title="移出自选">×</button>
        </div>
      `;
    }).join("");
  }

  function updateStarButton() {
    const starred = state.watchlist.some((x) => x.code.toLowerCase() === state.code.toLowerCase());
    const btn = $("starBtn");
    btn.classList.toggle("starred", starred);
    btn.textContent = starred ? "★" : "☆";
    btn.title = starred ? "移出自选股" : "加入自选股";
  }

  function updateMarketStatus(trading, serverTime) {
    const pill = $("marketStatus");
    pill.classList.toggle("live", !!trading);
    $("marketStatusText").textContent = trading ? "交易中" : "已休市";
    $("serverTime").textContent = serverTime || "";
  }

  function updateToolbarUI() {
    document.querySelectorAll("#periodGroup .seg-btn").forEach((b) => {
      b.classList.toggle("active", b.dataset.period === state.period);
    });
    document.querySelectorAll("#adjustGroup .seg-btn").forEach((b) => {
      b.classList.toggle("active", b.dataset.adjust === state.adjust);
    });
    document.querySelectorAll("#scaleGroup .seg-btn").forEach((b) => {
      b.classList.toggle("active", b.dataset.scale === state.scale);
    });
    $("maToggleBtn").classList.toggle("active", state.showMA);

    const isDailyOrAbove = ["day", "week", "month"].includes(state.period);
    const isStock = !state.quote || state.quote.kind === "stock" || state.quote.kind === "";
    $("adjustGroup").classList.toggle("disabled", !(isDailyOrAbove && isStock));
    $("maToggleBtn").classList.toggle("hidden", state.period === "minute");
  }

  // ---------- Actions ----------
  function selectStock(code) {
    code = code.toLowerCase();
    state.code = code;
    localStorage.setItem("omatick.code", code);
    closeSearch();
    renderWatchlist();
    updateStarButton();
    loadQuoteAndTrades();
    loadChart(false);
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

  // ---------- Search ----------
  let searchDebounce = null;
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
      dd.innerHTML = `<div class="search-empty">未找到匹配证券</div>`;
      dd.classList.remove("hidden");
      return;
    }
    const wlSet = new Set(state.watchlist.map((x) => x.code.toLowerCase()));
    dd.innerHTML = state.searchResults.map((r, i) => {
      const inWl = wlSet.has(r.code.toLowerCase());
      return `
        <div class="search-item ${i === state.searchIdx ? "active" : ""}" data-idx="${i}" data-code="${r.code}">
          <div class="search-item-main">
            <span class="ex-badge kind-${r.kind}">${r.exchange}</span>
            <span class="search-name">${escapeHtml(r.name)}</span>
            <span class="search-code num">${r.number}</span>
          </div>
          <button class="search-add-btn" data-add="${r.code}">${inWl ? "已自选" : "+自选"}</button>
        </div>
      `;
    }).join("");
    dd.classList.remove("hidden");
  }

  function closeSearch() {
    $("searchDropdown").classList.add("hidden");
    state.searchIdx = -1;
  }

  function escapeHtml(str) {
    return String(str || "")
      .replaceAll("&", "&amp;")
      .replaceAll("<", "&lt;")
      .replaceAll(">", "&gt;")
      .replaceAll('"', "&quot;");
  }

  // ---------- Auto Refresh ----------
  function scheduleRefresh() {
    if (state.refreshTimer) clearTimeout(state.refreshTimer);
    const intervalMs = state.trading ? 3000 : 20000;
    state.refreshTimer = setTimeout(async () => {
      if (!document.hidden) {
        await Promise.all([loadQuoteAndTrades(), loadWatchlist()]);
        if (state.trading) {
          await loadChart(true);
        }
      }
      scheduleRefresh();
    }, intervalMs);
  }

  // ---------- Event Wiring ----------
  function bindEvents() {
    // Period buttons
    $("periodGroup").addEventListener("click", (e) => {
      const btn = e.target.closest("[data-period]");
      if (!btn) return;
      state.period = btn.dataset.period;
      localStorage.setItem("omatick.period", state.period);
      loadChart(false);
    });

    // Adjust buttons
    $("adjustGroup").addEventListener("click", (e) => {
      const btn = e.target.closest("[data-adjust]");
      if (!btn) return;
      state.adjust = btn.dataset.adjust;
      localStorage.setItem("omatick.adjust", state.adjust);
      loadChart(false);
    });

    // Price scale mode buttons (Linear / Logarithmic / Percentage)
    $("scaleGroup").addEventListener("click", (e) => {
      const btn = e.target.closest("[data-scale]");
      if (!btn) return;
      const prevScale = state.scale;
      state.scale = btn.dataset.scale;
      localStorage.setItem("omatick.scale", state.scale);
      if (state.period !== "minute" && state.klineData && (prevScale === "log" || state.scale === "log")) {
        renderKlineChart(state.klineData, true);
      } else {
        applyScaleMode();
      }
    });

    // MA toggle
    $("maToggleBtn").addEventListener("click", () => {
      state.showMA = !state.showMA;
      localStorage.setItem("omatick.showMA", state.showMA ? "1" : "0");
      for (const p of [5, 10, 20, 60]) {
        if (maSeries[p]) maSeries[p].applyOptions({ visible: state.showMA });
      }
      updateToolbarUI();
      renderDefaultHud();
    });

    // Star & Refresh
    $("starBtn").addEventListener("click", () => toggleWatchlist(state.code));
    $("refreshBtn").addEventListener("click", () => {
      loadQuoteAndTrades();
      loadWatchlist();
      loadChart(true);
    });

    // Watchlist clicks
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

    // Search input
    const input = $("searchInput");
    input.addEventListener("focus", () => {
      runSearch(input.value);
    });
    input.addEventListener("input", () => {
      clearTimeout(searchDebounce);
      searchDebounce = setTimeout(() => runSearch(input.value), 120);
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
        if (picked) {
          input.value = "";
          input.blur();
          selectStock(picked.code);
        }
      } else if (e.key === "Escape") {
        input.blur();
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
      if (item) {
        input.value = "";
        selectStock(item.dataset.code);
      }
    });

    document.addEventListener("click", (e) => {
      if (!$("searchWrap").contains(e.target)) closeSearch();
    });

    // Global keyboard shortcuts
    document.addEventListener("keydown", (e) => {
      const tag = document.activeElement?.tagName;
      if (tag === "INPUT" || tag === "TEXTAREA") return;

      if (e.key === "/" || ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "k")) {
        e.preventDefault();
        input.focus();
        input.select();
      } else if (e.key.toLowerCase() === "l") {
        // Quick toggle Linear <-> Logarithmic
        state.scale = state.scale === "log" ? "normal" : "log";
        localStorage.setItem("omatick.scale", state.scale);
        if (state.period !== "minute" && state.klineData) {
          renderKlineChart(state.klineData, true);
        } else {
          applyScaleMode();
        }
      } else if (e.key.toLowerCase() === "r") {
        loadQuoteAndTrades();
        loadWatchlist();
        loadChart(true);
      }
    });
  }

  // ---------- Boot ----------
  async function boot() {
    initChart();
    bindEvents();
    initThemeStream();
    updateToolbarUI();
    await Promise.all([loadWatchlist(), loadQuoteAndTrades(), loadChart(false)]);
    scheduleRefresh();
  }

  boot();
})();
