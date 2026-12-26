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
  - 7 timeframes (`Intraday`, `5m`, `15m`, `60m`, `Day`, `Week`, `Month`), wheel zoom anchored at cursor, drag-to-pan with automatic on-demand 1,000-bar historical backfill, and logarithmic scale (`Alt+L`);
  - Natural calendar/hour time axis ticks, translucent bottom-overlay volume bars, independent zero-repaint crosshair HUD, and display-layer merging of A-share `15:00` / HK `16:00` closing auction ticks.
- **Scriptable indicators**: MA (SMA / EMA) and BOLL built in, each a short JavaScript file; parameters and timeframes are set in the app, and your own scripts reload as you save them.
- **Fast full-market search**: On-demand search across ~29k CN/HK/US securities by code, Chinese name, or pinyin initials (~2 ms scan; loaded only while search is open and released immediately on close).
- **Omarchy native**: Follows Omarchy theme, Hyprland rounding, desktop font size, and language (`en`, `zh-CN`), plus an instant `Light / Dark` toggle (`Alt+D`) with persistent preference.

---

## Shortcuts

| Shortcut | Action |
| :--- | :--- |
| Type a letter or digit, `/` or `Ctrl+K` | Search full market (code, name, or pinyin initials): `Enter` only opens a security, `Ctrl+Enter` also adds it to the current group; `0`, `5`, `15`, `60`, `1d`, `1w`, `1M` + `Enter` switch timeframe |
| `Alt+1` – `Alt+7` | Switch timeframe (`Intraday`, `5m`, `15m`, `60m`, `Day`, `Week`, `Month`) |
| `Space` | Toggle between `Intraday` and the last candle timeframe |
| `↑` / `↓` | Switch watchlist security |
| `Alt+↑` / `Alt+↓` | Reorder current watchlist security |
| `Alt+S` | Add the security to the current group, or remove it |
| `Alt+←` / `Alt+→` | Previous or next watchlist group |
| `Alt+Backspace` | Remove the security from the current group and go to the next |
| `Ctrl`+click / `Shift`+click in the watchlist | Select several to move, copy or remove; then `Ctrl+A` selects all, `Delete` removes them, `Esc` ends it |
| `[` | Toggle left watchlist sidebar |
| Scroll / drag | Zoom at the pointer / pan history |
| Drag or scroll / double-click the price axis | Scale prices by hand (the chart then pans vertically too) / back to automatic |
| Drag / double-click the time axis | Widen (left) or narrow (right) the candles / back to the usual width at the latest candle |
| Right-click the chart | Menu: reset the view, automatic price axis, delete all drawings, indicators, settings |
| `Alt+R` or double-click | Reset the view (`»` only returns to the latest candles) |
| `Shift`+click | Measure price, percent, candles and days up to the next click (or `Shift`+drag, up to the release); one more click or `Esc` clears it |
| `Alt+H` / `Alt+T` / `Alt+B` | Draw a horizontal line / trendline / rectangle (click to place; click one to select it, then drag it or its ends) |
| `Alt+C` / `Alt+F` | Draw a parallel channel / Fibonacci retracement |
| `Alt+P` | Weigh risk and reward: click the entry, the stop, then the target; the stop's side makes it long or short |
| Double-click a drawing | Its style: color (of the palette, or any `#RRGGBB`), line, border, fill, extension, and a retracement's levels and labels; the next one of its kind starts the same, except that a trendline never starts extended (that is the ray) |
| `Ctrl` while drawing or dragging an end | Snap to the candle's open, high, low or close |
| `Shift` while dragging a trendline's end | Keep it level |
| `Ctrl`+drag the selected drawing | Copy it |
| `Delete` or `Backspace` | Delete the selected drawing |
| `Ctrl+Z` | Undo drawing changes since the security and timeframe were picked |
| `Esc` or right-click | `Esc` clears the measurement, cancels drawing or deselects; right-click cancels drawing or a measurement under way |
| `Alt+L` | Toggle logarithmic scale (on at first, then as it was left) |
| `Alt+I` or `fx` | Indicators and their parameters (candle timeframes only); in the legend, a click on a name opens it, and on a line hides or shows that line |
| `Alt+M` / `Alt+V` / `Alt+O` | Toggle moving averages / volume / the candle's prices |
| `Alt+D` / `Shift+Alt+D` | Toggle Light/Dark mode / follow system theme |
| `Ctrl+R` / `?` / `Ctrl+Q` | Refresh & reconnect / shortcuts & quote packages / quit |

Horizontal lines show on every candle timeframe of a security, all others only on the one they were drawn on. They can reach past the newest candle, into the room beside it. All are saved in `~/.local/share/omatick/drawings.json` and kept when the security leaves the watchlist. Candles are forward-adjusted by default, so after a dividend or split older prices shift while existing drawings keep the prices they were drawn at; move or redraw them if needed.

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
- Parameter types are `number`, `string`, `enum` (with `options`), `color` and `colors`. With `of: "periods"`, `colors` offers one for each entry of that `string` parameter; a list that is shorter starts over, so read it as `p.colors[i % p.colors.length]`.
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
