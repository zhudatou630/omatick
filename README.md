# Omatick

轻量级本地看盘桌面应用，为 [Omarchy](https://omarchy.org/)（Arch Linux + Hyprland / Wayland）原生体验打造，也可运行于任意 Linux 桌面环境。

后端采用 **Go**，前端内嵌离线版 [TradingView Lightweight Charts](https://github.com/tradingview/lightweight-charts)，通过 `go:embed` 编译为**单个独立二进制文件**（无 Docker、无外部运行时依赖），启动后以独立无边框 Chromium `--app=` 窗口运行并在关闭窗口时自动优雅退出。

## 核心特性

- **多周期 K 线与分时**：支持 `分时`（含 VWAP 均价线与昨收参考线）、`1m / 5m / 15m / 30m / 60m`、`日K / 周K / 月K`。
- **前复权 / 不复权 / 后复权**：基于通达信除权除息数据（`Gbbq`）计算精确仿射前复权，周/月前复权由前复权日线聚合生成。
- **坐标轴模式一键切换**：支持 **线性 / 对数（Logarithmic，快捷键 `L`）/ 百分比** 纵坐标即时切换；对数模式自动过滤早期 `≤ 0` 的前复权 K 线。
- **技术指标与交互 HUD**：主图叠加 MA5 / MA10 / MA20 / MA60 均线开关、附图红涨绿跌成交量、十字光标同步显示 OHLCV / 涨跌幅 / 成交额与各均线数值。
- **搜索与本地自选股**：支持沪深京 A 股、指数与 ETF 的代码 / 中文名 / 拼音首字母模糊搜索（快捷键 `/` 或 `Ctrl+K`），自选股持久化于 `~/.local/share/omatick/watchlist.json`。
- **实时盘口与逐笔**：右侧展示五档买卖盘口深度条、现价、涨跌幅、振幅、流通股本换手率、内外盘及最新分时逐笔成交；交易时段自动刷新行情。
- **Omarchy 原生主题热重载**：自动读取 `~/.local/state/omarchy/current/theme/colors.toml`（及 `light.mode` 深浅色判定），通过 SSE 实时同步界面与图表配色。
- **独立字体与直连网络**：通达信 TCP 直连不受 `http_proxy` 影响；支持加载 `~/.config/fontconfig/omatick-fonts.conf` 独立启用思源黑体（`Noto Sans CJK SC`）。

## 快捷键

| 快捷键 | 功能 |
| :--- | :--- |
| `/` 或 `Ctrl+K` | 聚焦证券搜索框（支持上下键选择、回车切换） |
| `L` | 快速切换 线性 / 对数坐标（Logarithmic） |
| `R` | 立即刷新当前行情与图表 |
| `Esc` | 关闭搜索下拉框 |

## 安装与运行

### 依赖
- Go 1.24+
- Chromium 系浏览器（Google Chrome / Chromium / Brave 等，用于独立 `--app=` 窗口模式；`--serve` 模式无浏览器依赖）

### 编译并安装到用户目录

```bash
git clone https://github.com/zhudatou630/omatick.git
cd omatick
make install
```

`make install` 会完成以下安装：
- 二进制文件：`~/.local/bin/omatick`
- 应用图标：`~/.local/share/icons/hicolor/scalable/apps/omatick.svg`
- 桌面启动器：`~/.local/share/applications/omatick.desktop`

### 启动方式

```bash
# 直接启动桌面独立窗口（或从应用启动器搜索 Omatick）
omatick

# 仅启动本地 HTTP 服务，不自动弹出应用窗口
omatick --serve --port 17709
```

## 项目结构

```text
omatick/
├── cmd/omatick/         # 程序入口、本地端口监听与独立 App 窗口生命周期管理
├── internal/
│   ├── config/          # XDG 路径与数据目录定义
│   ├── server/          # HTTP API、SSE 主题流与静态资源服务
│   ├── tdxsvc/          # 通达信 TCP 连接池、代码索引/拼音搜索、K线复权与实时盘口
│   ├── theme/           # Omarchy colors.toml 解析与热重载监控
│   └── watchlist/       # 自选股本地 JSON 持久化
├── web/                 # go:embed 内嵌前端页面与离线 lightweight-charts
└── assets/              # 应用矢量图标
```

## 设计原则与演进路线

Omatick 坚持 **精简、堆积木式演进**：保持纯 Go + 原生 HTML/CSS/JS + `go:embed` 单二进制，不引入重型前端构建链，也不堆砌传统券商全家桶。详细开发约定见 [AGENTS.md](./AGENTS.md)。

- [ ] **积木 1（数据源）**：抽薄 `Provider` 接口，按需接入免 Key 全球免费源（Yahoo Finance 港美股/黄金/外汇/全球指数，或 Binance/OKX 加密），按源区分直连与代理
- [ ] **积木 2（视觉减法）**：参照 TradingView 打磨排版与留白，原生多 Pane 分离主图与成交量，支持 `[` / `]` 折叠边栏专注看图
- [ ] **积木 3（键盘效率）**：参照通达信加入全局键盘精灵（任意时刻敲代码/拼音直搜）、`↑`/`↓` 翻自选股、数字键切周期、`Space` 分时/日K 互切
- [ ] **积木 4（按需轻组件）**：极简画线（水平/趋势线）、1~2 个可开关指标（MACD/BOLL）、`1×2` 双图同屏、触价 Omarchy 系统通知、百分比叠加对比

## License

[MIT](./LICENSE)
