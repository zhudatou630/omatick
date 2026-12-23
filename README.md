# Omatick

Native, low-power, multi-market (A-share / HK / US) desktop market viewer built for [Omarchy](https://omarchy.org/) (Arch Linux + Hyprland / Wayland).

Written in **C++20 + Qt 6 / Qt Quick** with a custom pixel-aligned chart engine and direct **Longbridge OpenAPI** C++ SDK integration — single process, no Chromium/Electron, no polling loops, and ~0% CPU when hidden.

*(The legacy Go + Chromium + TDX v1 implementation is archived on branch `legacy-go-v1` / tag `v1-go-tdx`.)*

![Omatick dark mode](docs/screenshot-dark.png)

![Omatick light mode](docs/screenshot-light.png)

---

## Highlights

- **Single-process & low power**: Runs in one native Wayland process (~108 MB PSS with 18+ live subscriptions; ~0.17%–0.91% CPU visible, **0.00%–0.17% CPU / 0 repaints** when hidden on an inactive Hyprland workspace).
- **A / HK / US live coverage**: Direct Longbridge OpenAPI WebSocket push (with US pre-market, post-market, and overnight quotes; excludes BSE `.BJ`). Explicitly connects to the `.cn` endpoint to preserve mainland real-time quote entitlements without interfering with system proxies.
- **Pixel-aligned chart engine**:
  - 1 px hairline wicks and outlines aligned to integer device pixels (sharp across 1.0×–2.0× fractional scaling, including 1.6× and 1.875×);
  - 7 timeframes (`Intraday`, `5m`, `15m`, `60m`, `Day`, `Week`, `Month`), wheel zoom anchored at cursor, drag-to-pan with automatic on-demand 1,000-bar historical backfill, and logarithmic scale (`L`);
  - Natural calendar/hour time axis ticks, translucent bottom-overlay volume bars, independent zero-repaint crosshair HUD, and display-layer merging of A-share `15:00` / HK `16:00` closing auction ticks.
- **Scriptable indicators**: MA (SMA / EMA) and BOLL built in, each a short JavaScript file; parameters and timeframes are set in the app, and your own scripts reload as you save them.
- **Fast full-market search**: On-demand search across ~29k CN/HK/US securities by code, Chinese name, or pinyin initials (~2 ms scan; loaded only while search is open and released immediately on close).
- **Omarchy native**: Follows Omarchy theme, Hyprland rounding, desktop font size, and language (`en`, `zh-CN`, `da`, RTL-ready), plus an instant `Light / Dark` toggle (`T`) with persistent preference.

---

## Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `/` or `Ctrl+K` | Search full market (code, name, or pinyin initials) / add security |
| `↑` / `↓` | Switch watchlist security |
| `Alt+↑` / `Alt+↓` | Reorder current watchlist security |
| `Delete` | Remove current watchlist security (when no drawing is selected) |
| `[` | Toggle left watchlist sidebar |
| `1` – `7` | Switch timeframe (`Intraday`, `5m`, `15m`, `60m`, `Day`, `Week`, `Month`) |
| `Space` | Toggle between `Intraday` and the last candle timeframe |
| Scroll / Drag / `0` or double-click | Zoom / pan history / reset view to latest |
| `L` | Toggle logarithmic scale |
| `I` or `fx` | Indicators and their parameters (candle timeframes only) |
| `M` | Toggle moving averages |
| `H` / `D` | Draw a horizontal line / trendline (click to place; click a line to select it, then drag it or its ends) |
| `Esc` or right-click | `Esc` cancels drawing or deselects; right-click cancels drawing |
| `Delete` or `Backspace` | Delete the selected drawing |
| `T` / `Shift+T` | Toggle Light/Dark mode / follow system theme |
| `R` / `?` / `Q` | Refresh & reconnect / shortcuts & quote packages / quit |

Horizontal lines show on every candle timeframe of a security, trendlines only on the one they were drawn on. Both are saved in `~/.local/share/omatick/drawings.json` and kept when the security leaves the watchlist. Candles are forward-adjusted, so after a dividend or split older prices shift while existing drawings keep the prices they were drawn at; move or redraw them if needed.

### Indicators

The `fx` panel turns indicators on, limits them to some timeframes and sets their parameters, which are saved in `~/.local/share/omatick/indicators.json`. Scripts of your own go in `~/.config/omatick/indicators/*.js`: `+ New script` starts one from a template, `</>` opens one in your editor, and one named like a built-in script (`ma.js`, `boll.js`) replaces it until `↺` moves it to the trash.

```js
defineIndicator({
    name: "EMA",
    params: [{ key: "n", label: "Period", type: "number", min: 1, max: 500, step: 1, default: 20 }],
    compute(bars, p, ta) {
        return [{ type: "line", label: "E" + p.n, values: ta.ema(bars.close, p.n), color: 4 }]
    }
})
```

- `bars` has `open`, `high`, `low`, `close`, `volume` and `time` (Unix seconds), oldest first; `ta` has `sma`, `ema` and `stdev` (population), each taking `(values, period)`.
- A plot is `{ type: "line", label, values, color, width }` or `{ type: "band", values, values2, color }`, with exactly one value per bar and `NaN` where there is none. A `color` is `0`–`5` of the light or dark palette, or `"#RRGGBB"`.
- Parameter types are `number`, `string`, `enum` (with `options`), `color` and `colors`.
- Scripts run on the app's main thread without a time limit, so an endless loop freezes the window.

---

## Setup & Build

### Dependencies (Arch / Omarchy)

```bash
omarchy-pkg-add base-devel cmake qt6-base qt6-declarative qt6-svg qt6-wayland
```

### Longbridge OpenAPI Credentials

Create a user-only (`0600`) credentials file at `~/.config/omatick/longbridge.env` (or export `LONGBRIDGE_APP_KEY`, `LONGBRIDGE_APP_SECRET`, `LONGBRIDGE_ACCESS_TOKEN` in the environment):

```bash
mkdir -p ~/.config/omatick && chmod 700 ~/.config/omatick
cat > ~/.config/omatick/longbridge.env <<'EOF'
LONGBRIDGE_APP_KEY=your_app_key
LONGBRIDGE_APP_SECRET=your_app_secret
LONGBRIDGE_ACCESS_TOKEN=your_access_token
EOF
chmod 600 ~/.config/omatick/longbridge.env
```

*(Note: Omatick clears HTTP/SOCKS proxy environment variables at startup so it connects directly to Longbridge's `.cn` endpoints. System-wide TUN proxies cannot be bypassed from inside the process; exclude `*.longportapp.cn` if you use TUN mode.)*

### Build, Test & Install

CMake automatically fetches and caches the Longbridge C++ SDK (v5.8.0) under `~/.cache/omatick/` on first build:

```bash
./bin/build
./bin/test
cmake --install build --prefix ~/.local
```

This installs `~/.local/bin/omatick`, the bundled Longbridge shared libraries under `~/.local/lib/omatick/`, the `.desktop` launcher entry, and the app icon.

---

## Architecture & Docs

- [Architecture & Roadmap](docs/architecture.md)
- [Phase 0 Benchmark: Longbridge vs FutuOpenD](docs/phase0-longbridge-report.md)
- [Phase 0 Baseline: Qt Quick & FutuOpenD](docs/phase0-report.md)

## License

[MIT](LICENSE)
