# Omatick Development Guide

## Core Philosophy

Omatick is a **minimalist, local-first market terminal** designed for Omarchy (Arch Linux + Hyprland/Wayland).

Follow these non-negotiable constraints when making changes:

1. **Minimalism & Incremental "Lego Bricks" (精简、堆积木)**
   - Build one small, self-contained improvement at a time. Never do big-bang rewrites or speculatively add bloated broker-app features.
   - Keep the UI uncluttered: the chart is always the hero. Any secondary panel or widget should stay out of the way or be toggleable.
2. **Zero Frontend Build Chain & Single Binary**
   - Keep the stack **Go + vanilla HTML/CSS/JS + `go:embed`**. Do **not** introduce React/Vue/Svelte/Vite/webpack/npm build steps.
   - `make build` / `make install` must always produce one standalone binary (`~/.local/bin/omatick`) with offline-embedded `lightweight-charts`.
3. **Design Benchmark**
   - **Visual craft**: TradingView — clean spacing, crisp 1px structure, clear typography, native Omarchy dark/light theme via `colors.toml` + SSE hot-reload, Noto Sans CJK SC + JetBrainsMono tabular numerals.
   - **Operational speed**: Tongdaxin (通达信) — zero-bloat keyboard-first ergonomics (instant search / keyboard genie, watchlist arrow navigation, single-key timeframe/scale switching).
4. **Network & Proxy Discipline**
   - Respect per-provider network routing: China domestic feeds (TDX TCP, EastMoney) connect **directly** without HTTP proxy; international feeds (Yahoo Finance, Binance/OKX) may honor the system `http_proxy` / `https_proxy`.
5. **Local Persistence**
   - Store all runtime state under `~/.local/share/omatick/` (`watchlist.json`, `db/`, `chrome-profile/`). Never pollute the repo or `$HOME`.

## Project Layout

- `cmd/omatick/main.go` — CLI flags (`--port`, `--serve`), local HTTP server, isolated Chromium `--app=` window lifecycle, `FONTCONFIG_FILE` injection.
- `internal/config/paths.go` — XDG paths and data directories.
- `internal/tdxsvc/` — Current A-share TDX provider (direct TCP pool, SQLite code cache + pinyin index, QFQ/HFQ via `Gbbq`, quotes, minute/VWAP, trades).
- `internal/theme/theme.go` — Omarchy `colors.toml` + `light.mode` reader & SSE watcher.
- `internal/watchlist/store.go` — JSON watchlist store.
- `internal/server/` — HTTP JSON API, SSE `/api/theme/stream`, embedded static assets.
- `web/` — Embedded `index.html`, `static/style.css`, `static/app.js`, and offline `lightweight-charts.standalone.production.js`.

## Incremental Roadmap (Pick One Brick at a Time)

- **Brick 1 — Thin Multi-Source Abstraction**: Extract a small `Provider` interface (`Search`, `Quote`, `Kline`, `Minute`) and add one free global provider (e.g. Yahoo Finance for US/HK/gold/FX/indices or Binance for crypto) with per-provider proxy handling.
- **Brick 2 — UI/UX Polish (Subtraction First)**: Tighter hierarchy, native `lightweight-charts` v5 multi-pane volume separation, collapsible sidebars (`[` / `]`) for focus mode, refined Omarchy dark/light contrast.
- **Brick 3 — Keyboard-First Ergonomics (Zero UI Bloat)**: Global type-to-search (键盘精灵), `↑`/`↓` watchlist cycling, number keys for timeframes, `Space` minute/daily toggle.
- **Brick 4 — Optional Opt-In Widgets (Only When Needed)**: Simple horizontal/trend lines, 1–2 toggleable indicators (MACD/BOLL), 1×2 split view, price-line Omarchy desktop notifications, benchmark percentage compare.
