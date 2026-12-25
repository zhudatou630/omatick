# Omatick — 交互细节优化方案（定稿）

> **目标**：在不破坏 Omatick 极致轻量、单色极简与物理像素零糊边优势的前提下，对齐主流价格行为/技术分析软件的直觉交互，消除当前看图、画线与键盘操作中的顺手度短板。  
> **适用范围**：聚焦看图视口、十字光标与读数、高频画线与测距、键盘流与防误触；严格排除盘口深度、逐笔成交、下单、资讯与基本面。

---

## 1. 背景与竞品参考

本次方案基于通过 Agent Desk 对两款成熟产品的定向实测调研，并结合 Omatick 现有实现（`src/Main.qml`、`src/candlechartitem.cpp`、`src/backend.cpp`）做减法吸收：

- **TradingView（现代技术分析与价格行为标杆）**：
  - 亮点：价格轴拖拽缩放与双击恢复 Auto、默认右侧呼吸留白与按需“回到最新”、自由 Y 轴十字光标与双轴反色胶囊、顶部就地更新且可折叠的 OHLC 读数、`Shift` 临时测距尺、`Ctrl` 临时磁吸、整线平移与 `Ctrl+拖` 克隆、直接键入即命令。
  - 避坑：不引入右侧应用栏、几十种画线与复杂图层/周期可见性矩阵（左侧画图工具栏后来采用了精简版，见 6.7）。
- **富途牛牛桌面端（多市场 A/港/美实操参考）**：
  - 亮点：默认以光标为锚点的滚轮缩放、图表上直接敲代码/拼音搜股、选中画线后在价格轴与时间轴同步高亮区间、保留缩放级别的按需“回最新”。
  - 避坑：不引入双侧价格轴、全周期铺开栏、直接盖在 K 线上的浮动编辑工具条。

### 当前 Omatick 的 4 处核心摩擦
1. **十字光标与读数反直觉**：水平十字线被锁死在收盘价（`snapY`），无法自由测量影线与支撑阻力位；双轴无光标坐标胶囊；大号悬浮读数卡片左右跳动并遮挡 K 线。
2. **视口与坐标轴过僵硬**：最新 K 线紧贴右轴（零留白）；无价格轴拖拽缩放与手动纵轴自由平移；无保留缩放比例的“回最新”按钮，双击复位会破坏缩放密度。
3. **画线缺少价格行为刚需手感**：仅有水平线和强制无限右射的趋势线；缺少 `Ctrl` 临时磁吸、`Shift` 临时测距、矩形区间、整线平移/克隆、双轴区间高亮与 `Ctrl+Z` 撤销；水平线价签盖在左侧 K 线上而非右轴。
4. **快捷键冲突与高危误触**：单键 `Q` 无确认直接退出、`Delete` 未选中画线时静默删除当前自选股；且单键占用了字母/数字，无法直接敲字搜股或切周期。

---

## 2. 已定设计原则与取舍

1. **主流“直敲即命令”键盘流**：在主图上直接敲字母或数字即呼出统一搜索/切周期框（保留 `/`、`Ctrl+K`），并补充 `Alt+1…7` 一键直切周期；高频工具与危险操作改用修饰键（`Alt+*` / `Ctrl+*`）。
2. **滚轮缩放锚点保持现状**：默认以鼠标光标所在 K 线为锚点缩放；缩小绝不自动撑大右侧留白。
3. **压缩顶部 Chrome，把像素还给 K 线**：紧凑两行顶栏替代原三行 + 16px 边距；砍掉跳动悬浮读数框，改用图内左上角单行静默 OHLC（`Alt+O` 显隐并持久化）与点击直达参数的指标图例。
4. **严守零额外重绘红线**：光标双轴胶囊、十字线、临时测距框与画线交互均由 QML Overlay 承载，鼠标移动与拖拽预览保持 **0 次 `CandleChartItem::paint()`**。

---

## 3. 详细改造方案

### 模块 A：视口控制、坐标轴与十字光标/读数

1. **右侧呼吸留白（拆开留白与历史偏移，杜绝越界）**
   - 最新 K 线右侧默认留白为图宽的百分比（`rightMargin`，见 6.5），由 `usualRoom()` 折算成根数；初始化和复位进入 `m_resting` 状态，留白随缩放与窗口宽度重新折算；`m_rightOffset` 允许负值表示右侧留白。
   - `CandleChartItem::layout()` 明确拆算留白与隐藏数，确保小样本（如仅 10 根 K 线）永不越界：
     ```text
     maxBlank = fit / 2
     blank    = clamp(-offset, 0, maxBlank)
     hidden   = clamp(offset, 0, max(0, size - fit))
     count    = min(size - hidden, fit - blank)
     first    = size - hidden - count
     firstX   = plotWidth - (blank + count) * step
     ```
   - `viewChanged()` 将 `m_rightOffset` 限制在 `[-double(fit / 2), double(max(0, size - fit))]`；`setCandles()` 维持 `rightOffset() > 0` 才递增，确保默认留白态下来新 K 线自然跟随。
   - **防止缩小撑大留白**：`zoomAt()` 完成后执行 `m_rightOffset = std::max(m_rightOffset, std::min(beforeOffset, -double(usualRoom())))`，只有拖拽可增加留白，缩放不会。
   - 暴露 `Q_PROPERTY(bool awayFromLatest ...)`：当 `rightOffset() > 0 || rightOffset() < -(usualRoom() + 2)` 时为 `true`；暴露 `Q_INVOKABLE void jumpToLatest()`，仅回到 `m_resting`（**保留当前 `m_barStep` 缩放级别与手动纵轴状态**）。
2. **手动纵轴（价格轴缩放 + 自由平移 + 严格裁剪）**
   - `CandleChartItem` 内部仅存轴坐标空间的 `m_manualScale`、`m_manualLow`、`m_manualHigh`（对数模式下即对数值），线性与对数共用一套线性缩放/平移公式，设最小跨度防止除零。
   - 暴露 `Q_PROPERTY(bool autoScale READ autoScale ...)` 与方法：
     - `scalePriceAxis(qreal dy)`：按拖拽像素围绕当前视口中点缩放价格区间，并自动进入 `m_manualScale = true`；
     - `pan(qreal dx, qreal dy = 0)`：始终平移 X；当 `m_manualScale` 为 `true` 且 `dy != 0` 时同步按像素换算平移 `m_manualLow/High`；
     - `resetAutoScale()`：恢复 `m_manualScale = false`。
   - 分时模式忽略手动纵轴；在 `readData()` 切换标的/周期（`shown != m_shown`）或切换 `logScale` 时自动恢复 Auto。
   - **渲染裁剪**：`paintCandles()` 对蜡烛和影线按 `area.price` 设置 `setClipRect`（避免手动纵轴下 K 线溢出到时间轴）；K 线模式下绘制横贯绘图区的低对比度最新价水平虚线，**仅当最新价处于可见 `[area.low, area.high]` 区间内时绘制**；所有贴在右轴上的画线价格胶囊超出 `[plot.top, plot.bottom]` 时隐藏。
   - **事件防冲突**：价格轴区域的 `TapHandler`（双击恢复 Auto）与 `DragHandler`（纵轴缩放）独立覆盖右轴区域，且 `TapHandler` 使用 `gesturePolicy: TapHandler.ReleaseWithinBounds`，避免穿透触发画布的 `resetView()`。右下角按需显示极简 `Auto`（手动纵轴时）与 `»`（`awayFromLatest` 时）微按钮。
3. **自由 Y 轴十字光标、双轴胶囊与紧凑顶部布局**
   - `pointAt(qreal x, qreal y)` 放开分时模式支持（同时返回 `price`、`snapX`、`y`、`timeText`、`inPlot`），供 K 线和分时共用。
   - 鼠标悬停时：竖线吸附 `cursor.snapX`；**横线与右轴反色价格胶囊直接绑定 `hover.point.position.y`**（不经由按 K 线去重的 `cursor`），实现丝滑自由的 Y 轴测价；底轴显示反色时间胶囊。全程保持 0 次主图重绘。
   - **顶部两行紧凑布局**（外边距收敛至 10px，垂直间距 6px）：
     - **Row 1**：标的名称 + 代码 + 现价 + 涨跌额/幅 + 盘前盘后（统一字号与常规字重，靠深浅色区分层级）；右侧异常状态、“设置”。
     - **Row 2**：周期栏（分时 / 5m / 15m / 60m / 日 / 周 / 月）；右侧常态放复权 / `Log` / `fx`；画线的操作都在左侧工具栏（见 6.7）。
   - **砍掉悬浮读数卡片**：改为图内左上角单行静默 OHLC + 涨跌 + 成交量（绘图态时原地显示简短 `drawPrompt`；可通过 `Alt+O` 隐藏/显示并持久化至 `prefs.json`）；其下显示指标图例，**点击指标名直接打开 `IndicatorPopup` 并自动展开该指标参数**（同时使用 `TapHandler.ReleaseWithinBounds` 避免误点画布）。`RoomAbove` 从 `0.055` 调至 `0.08`。

### 模块 B：价格行为高频画线与临时测距

1. **`Shift + 单击` 临时测距尺（纯视图态，不落盘）**
   - `Shift + 单击` 定起点后即可松开键鼠，终点跟随指针，再次单击定终点；测量中右键或 `Esc` 取消。
   - 也可 `Shift + 拖拽`、松手定终点：在绘图区通过 `DragHandler { acceptedModifiers: Qt.ShiftModifier }` 触发（与无修饰键的平移 `DragHandler { acceptedModifiers: Qt.NoModifier }` 彻底互斥，中途松开 `Shift` 不中断）；支持**单根 K 线内测量**（量单根影线振幅）。
   - 展示半透明测距矩形、精简浮标（价差、涨跌幅、K 线根数、自然天数）及**右轴与底轴的起止区间高亮**；定终点后保持可见便于读数，下次点击画布或按 `Esc` 立即消失，不写盘、不进撤销栈。
2. **画线结构最小扩展与兼容**
   - `ChartDrawing` 保持 `period == 0` 表示水平线，在末尾新增 `bool rect = false` 与 `bool extendRight = false`：
     - `period == 0`：水平线（全周期可见，价格标签改贴至**右轴**，不再挡左侧 K 线）；
     - `period > 0 && !rect`：趋势线（新画默认 `extendRight = false` 线段，选中时可在样式面板切换延伸）；
     - `period > 0 && rect`：矩形区间（复用 `mapTrend()` 返回的两角坐标绘制，**命中检测仅认四条边框**以免大矩形挡住内部平移）。
   - 向后兼容旧 `drawings.json`：读取时若缺失 `rect` 按 `false`、缺失 `extendRight` 对 `period > 0` 按 `true` 解释；`updateDrawing()` 完整保留 `period`、`rect`、`extendRight`。
   - 端点可落在最新 K 线右侧的留白区（见 6.8），一直延伸到右缘由 `extendRight` 负责。
   - 绘图预览与选中态均在**右轴与底轴高亮对应端点价格与时间区间**。
3. **高频编辑手感与会话内撤销**
   - **按住 `Ctrl` 临时弱磁吸**：落点与拖动趋势线/矩形端点时，若按住 `Ctrl` 且距当前 K 线最近 O/H/L/C 在阈值像素内（如 16px），自动吸附至该 OHLC 价格并在落点显示小圆环提示；由 `CandleChartItem::pointAt(x, y, magnet)` 统一完成。
   - **整线/整框平移（不跨休市变形）**：在 `CandleChartItem` 提供 `translateDrawing(...)` C++ 辅助方法，时间按**K 线索引偏移**左侧止于已加载的最早一根，右侧可进入未来留白区，价格按**轴坐标像素偏移**换算（保证对数坐标平移依然平行，屏幕外端点不被压扁）。
   - **松手克隆（`Ctrl + 拖本体`）**：按住 `Ctrl` 拖拽已选中的水平线、趋势线或矩形本体时，原画线保持不动，实时绘制平移后的克隆预览，**松手时才调用后端新增**（避免拖拽中途触发 `onCountChanged` 打断手势）；按住 `Ctrl` 拖已有水平线明确只表示克隆，不与磁吸混淆。
   - **水平约束**：拖动趋势线端点时按住 `Shift`，锁定与另一端点同价。
   - **会话内撤销（`Ctrl+Z`）**：`Backend` 为当前标的 + 当前周期维护画线快照栈（上限 50 步，切换标的/周期时清空，拖拽中禁用撤销），增/改/删/克隆/切射线均可撤销并同步落盘。

### 模块 C：直敲即命令键盘流与防误触

1. **统一“直敲即命令”（不丢字、多市场零冲突）**
   - 主窗口根容器保持键盘焦点，通过单个 `Keys.onPressed` 在无弹窗且无 `Ctrl/Alt` 修饰键时捕获可打印字母与数字（`A-Z`、`a-z`、`0-9`），立即打开 `SearchPopup`；同时保留 `/` 与 `Ctrl+K`。
   - **防丢字**：`SearchPopup` 在 `onAboutToShow` 中立即写入首字符并 `field.forceActiveFocus()`，紧接着调用 `backend.openSearch()` 并主动触发 `backend.querySymbolInput(field.text)`（不等 230ms 的 `onOpened` 动画）。
   - **周期指令独立行**：在 `SearchPopup` 股票列表上方放一条独立周期快捷行（绝不混入后端 `searchCandidates`），精确匹配别名：`0`→分时、`5`/`5m`→5m、`15`/`15m`→15m、`60`/`60m`/`1h`→60m、`1d`→日、`1w`→周、`1M`→月（`1M` 区分大小写，`1m` 不误触发）。
   - 命中周期指令时默认选中该周期行，`accept()` 优先切周期并关窗；按 `↓` 落到股票第 0 项（再按 `↑` 回到周期行）；继续输入更多字符（如 `60` → `600519` 或 `00700`）周期行自动消失，直接按股票匹配。
2. **快捷键体系与防误触**
   - 取消单键 `Q`（改为 `Ctrl+Q`）；`Delete` / `Backspace` **仅删除选中的画线**，绝不删除自选股；移除自选股使用显式快捷键 `Alt+Backspace`（遵循 `architecture.md` 不在自选行内加 `×`）。
   - 保留 `Alt+1…7` 直切 7 个周期，兼顾高频单手切周期速度。
   - 完整快捷键表同步更新至 `?` 帮助弹窗及中英双语翻译（`src/i18n/zh-CN.json`、`en.json`）：

| 快捷键 | 行为 |
|---|---|
| 直接敲字母/数字、`/`、`Ctrl+K` | 搜股或切周期（`0`/`5`/`15`/`60`/`1d`/`1w`/`1M`） |
| `Alt+1` – `Alt+7` | 直接切换分时 / 5m / 15m / 60m / 日 / 周 / 月 |
| `↑` / `↓` | 上一只 / 下一只自选（侧栏折叠时生效） |
| `Alt+↑` / `Alt+↓` | 手动上移 / 下移当前自选 |
| `Space` | 分时与上次 K 线周期之间切换 |
| `[` | 显示 / 隐藏左侧自选栏 |
| `Alt+H` / `Alt+T` / `Alt+B` | 水平线 / 趋势线 / 矩形区间 |
| `Shift` + 单击画布 | 临时测距尺，再次单击定终点（用完即走） |
| 绘图/拖端点按住 `Ctrl` | 临时弱磁吸到 OHLC |
| 拖趋势线端点按住 `Shift` | 水平约束 |
| 拖已选画线本体按住 `Ctrl` | 松手克隆（快速平行通道/箱体） |
| `Delete` / `Backspace` | 删除选中画线（绝不删自选） |
| `Ctrl+Z` | 撤销当前标的和周期的画线改动 |
| `Alt+L` | 对数价格坐标开关 |
| `Alt+R` | 重置视图（默认步长 + 右留白 + Auto） |
| `Alt+I` / `Alt+M` / `Alt+O` | 指标弹窗 / 均线开关 / OHLC 读数显隐 |
| `Alt+D` / `Shift+Alt+D` | 切换明暗 / 恢复跟随系统 |
| `Alt+Backspace` | 从自选移除当前标的 |
| `Ctrl+R` / `Ctrl+Q` / `?` | 重连 / 退出 / 快捷键帮助 |

---

## 4. 明确的非目标（本轮不做）

- 不在 K 线画布上弹出遮挡式画线浮动工具条。
- 不加右侧应用栏或自选行内 `×` 按钮（原先也排除左侧画图工具栏，已由 6.7 取代）。
- 不做双侧价格轴、画线图层管理、样式模板与多周期可见性矩阵（原先也排除画线颜色与线型，已由 6.8 取代）。
- 本轮不新增数据源周期（如 `30m`/`4h`）、不做自选表头排序与折叠悬停预览、不做高低点标注与收线倒计时。

---

## 5. 验收标准

1. **自动化测试（`bin/test`）**：全部既有测试适配并绿灯，新增覆盖：
   - 负留白布局（含 10 根新股不越界）、缩小不撑大留白、`jumpToLatest()` 保缩放、`awayFromLatest` 状态；
   - 价格轴拖拽退出 Auto、手动纵轴 X/Y 平移、双击/重置恢复 Auto、切换标的/周期/Log 恢复 Auto、蜡烛裁剪；
   - 分时与 K 线 `pointAt()`、磁吸到 OHLC、`translateDrawing()` 索引与对数平移、单根测距与零额外 `paintCount`；
   - `ChartDrawing` 矩形/射线读写与旧版 `drawings.json` 兼容、`Ctrl+Z` 会话撤销；
   - 直敲搜股不丢首字与后续字、周期指令独立行与 `5`/`600519`/`00700` 共存、`Delete` 不误删自选、`Alt+Backspace` 移除自选、`Alt+1…7` 切周期。
2. **静态与实机检查**：
   - `qmllint` 零警告；
   - `omarchy agent look app` 实机检查深/浅双色、1.6× 分数缩放清晰度与 640px 窄窗排版。


---

## 6. 二期交互微调（实机体验反馈补充）

实机上手试用后，补充以下 4 项高频看图交互改进：

### 6.1 价格轴与时间轴鼠标缩放手感打磨
- **价格轴（右轴）防抢拖 + 滚轮/触控板纵轴缩放**：
  - 移除右轴 `DragHandler` 的 `xAxis.enabled: false`（仍只消费 `activeTranslation.y`），防止人手轻微斜向拖拽时被底层画布 `drag` 抢走手势；
  - 右轴增加 `Qt.SizeVerCursor`，明确可交互反馈（不加悬停底色）；
  - 右轴增加 `WheelHandler { acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad }`：指针悬停在价格轴上滚动直接调用 `scalePriceAxis(-angleDelta.y / 120 * 28)`（每格约 15%），不再穿透到底层变成横向时间缩放。
- **时间轴（底轴）拖拽缩放 + 双击复位**：
  - 在 `overlay` 之后补齐底轴交互区（`Qt.SizeHorCursor`，不加悬停底色）：左右拖拽以右边缘为锚点调用 `zoomAt(plot.right, -dx / 28)`（向左拖拉宽 K 线、向右拖压缩 K 线，与画面跟随手势同向）；双击（`ReleaseWithinBounds`）调用 `resetTimeAxis()` 仅恢复默认步长与默认右侧留白（保留手动纵轴）；
  - `chartArea.still` 同步排除底轴拖拽态。

### 6.2 成交量显隐开关（`showVolume`）
- `Backend` 新增持久化属性 `showVolume`（默认 `true`，写入 `prefs.json`）与 `toggleShowVolume()`；
- `CandleChartItem` 新增 `showVolume` 属性（变更时必发 `dataChanged()` 以刷新 `layoutRevision`）：关闭时跳过绘制分时与 K 线的成交量柱，且 Auto 模式下 下方不再另加成交量的 9%（与上方对称，`paintLabels()` 复用同一 `roomBelow()`）；
- 入口：设置面板“成交量”与快捷键 `Alt+V`。

### 6.3 富途式图例单项点击显隐（单根均线/子序列快速开关）
- `IndicatorPlot` 新增 `bool hidden = false`；`IndicatorEngine` 在每个指标的状态对象中持久化 `hiddenSeries`（被隐藏的 `label` 字符串数组，`resetParams()` 时一并清空），并提供 `toggleSeries(id, label)`；同指标下无标签 `band` 仅在该指标所有带标签折线全部隐藏时一并隐藏；
- `CandleChartItem` 在 `paintIndicators()` 跳过 `plot.hidden`，`inspectAt()` 保持索引对齐不跳位，`indicatorLegend` 透传 `hidden`；
- `Main.qml` 图例区外层改用 `Flow` 防窄窗裁切，并拆分点击行为：
  - 点击**指标名**（如 `MA` / `BOLL`）仍打开 `IndicatorPopup` 并展开参数；
  - 点击任意**子序列标签**（如 `5`、`10`、`E20`、`UP`）直接调用 `toggleSeries()` 即时隐藏/恢复该单根线，悬停显示手型光标；
  - 所有子序列始终占位不移位：显示有值→彩色标签+数值；显示无值（早期 K 线）→彩色标签+`—`；已隐藏→淡色删除线、无数值。

### 6.4 图表右键菜单与复权方式（前复权 / 不复权）
- **数据源能力边界**：Longbridge OpenAPI SDK 原生支持 `ForwardAdjust`（前复权，默认）与 `NoAdjust`（不复权），不含后复权；本软件仅提供这两种原生复权，不做本地伪造后复权。
- **架构与异步安全**：
  - 新增 `omatick::AdjustType { Forward = 0, None = 1 }`，贯通 `QuoteSource` / `LongbridgeQuoteSource` / `FakeQuoteSource` / `Backend`，且 `candlesReceived` / `historyCandlesReceived` 必须回传 `AdjustType`，杜绝快速切换复权时错写缓存；
  - `candlesContext` 采用 `candles:<symbol>:<period>:<adjust>:<count>`（保留末尾 `:2` 供静默校准识别），`historyContext` 采用 `history:<symbol>:<period>:<adjust>`（保留 `removeSymbol()` 前缀清理）；
  - `Backend` 新增持久化属性 `adjustType`（`prefs.json` 键名 `adjustType`）与 `setAdjustType(int)`，切换复权时依次 `updateCandleTail()`、`showChart()`、`requestChart()`；
  - `CandleChartItem` 单独检测复权变化：仅重置手动纵轴，**保留当前 `m_rightOffset` 浏览位置**；切换复权时清空 `win.measured` 与 `win.selectedDrawing`（不改动持久化画线）；当前复权口径常驻周期栏右侧，避免误读历史价格。
- **设置各归其位**（取代原先把 11 项都放进右键菜单的做法）：影响读数的放图表行，设一次就不动的放设置面板，当场对图表做的放右键菜单。
  - **周期栏右侧**：复权（“前复权 / 不复权”，点开二选一）、`Log`（`Alt+L`，默认开启）、`fx`，均只管本图，主图的 `Log` 与复权会记住（`prefs.json`）；对数轴下平行通道按比例定宽，看起来始终平行；画线的操作不混入此处；分时图下整组隐藏。
  - **设置面板**（`src/SettingsPopup.qml`，标题行“设置”或 `Ctrl+,`）：外观（浅色 / 深色 / 跟随系统）与图表显示项（成交量、OHLC 读数、最新价线、十字线、水印、画图工具栏）；即时生效，不压暗图表，对所有图表共用。
  - **右键菜单**：重置视图（`Alt+R`）、恢复自动纵轴（手动纵轴时可用）、指标…、设置…；绘图态右键仍为取消绘图。不适用项用 `enabled: false`（不用 `visible: false`，避开 48px 空白），快捷键仅作淡色文案展示。
  - `Pick` 在弹窗内须用 `TapHandler.DragThreshold`：弹窗会夺走独占的按下，点击会被取消。

### 6.5 十字线与水印
- 启动默认日线；分时图以涨跌幅为主：左轴为相对昨收的整齐涨跌幅刻度（最新值与光标用实底胶囊），右轴在同一位置给出价格（描边胶囊），读数也先写涨跌幅；没有昨收时只剩右侧价格轴；
- 十字线为 4:4 物理像素虚线，平移图表时保留并跟随指针；测距、拖画线、拖坐标轴时仍隐藏；
- `Backend` 新增持久化属性 `showCrosshair`（默认 `true`）：关闭后十字线与光标胶囊隐藏，OHLC 读数仍跟随指针，画图态照常显示；
- 设置面板有两个留白百分比，均持久化：`rightMargin`（默认 7，0–50）为最新 K 线右侧占图宽的比例，缩放和改变窗口大小时都保持，分时图不适用；`verticalMargin`（默认 8，0–30）为价格上、下各占图高的比例，显示成交量时下方另加 9%；手动拖过纵轴后以手动为准；
- `Backend` 新增持久化属性 `showWatermark`（默认 `false`）：绘图区居中显示「标的名称, 周期」，为独立 QML Label，不重绘图表、不拦截输入。

### 6.6 横轴时间标签（TradingView 式）
- 标签只写变化的那一级：新年 `2026`、新月按界面语言（`2月` / `Feb`）、新日 `9`、时刻 `10:30`；十字线胶囊仍写完整时间；
- 相邻标签中心距统一 ≥ `(labelPixelSize + 4) × 5`；年 > 月 > 日 > 时刻依次选取，同级从旧到新（年从新到旧），放不下的直接丢弃；
- 月份按 1 / 2 / 3 / 6 的步长整体稀疏，都放不下时只剩年；日线的“日”与分钟线的时刻都是放得下才整体出现；
- 比全部已选标签中最细一级更高的加粗；整点与半点同级，分时图不加粗。

### 6.7 左侧画图工具栏
- **定位**：看盘时的结构标注，不是绘图工作台。工具常驻、一击可达、位置固定；取代原先挤在右上角的 `─ ╱ □`，右上角只留图表状态（见 6.4），画线的一切操作都在工具栏。
- **编排**（`src/ToolRail.qml`，图表左侧，自周期栏下方开始；标题与周期横跨其上，图标与文字左缘对齐，隐藏时只有图表补位）：趋势线、射线、水平线、垂直线｜平行通道、矩形、斐波那契、盈亏比｜磁吸、连续画、隐藏｜选中画线的样式、删除（未选中时变灰，不增减位置）。“删除全部画线”低频且影响大，放在图表右键菜单。工具全部平铺，不做分组弹出；数量多到放不下时再分组。
- **气质**：18×18 细线图标，常态淡色，启用时以强调色下划线标示，与周期栏一致；无底色、无边框。
- **行为**：
  - 平行通道三次点击（两端 + 宽度），另一条线中点可拖动改宽；斐波那契以较晚一端为 0，首次默认延伸到右侧；射线即向右延伸的趋势线；垂直线只左右移动，在时间轴显示日期。
  - 磁吸持久化（`drawingMagnet`），`Ctrl` 临时反转；连续画同样持久化（`keepDrawingTool`）；隐藏仅本次运行有效，重新选工具时自动取消隐藏；清除是一步操作，可 `Ctrl+Z` 撤销，水平线因各周期共用会一并清除。
  - 分时图下工具栏变灰但不收起，避免图表左右跳动；`]` 或设置面板显隐并持久化（`showDrawingTools`）。
- **存储**：`drawings.json` 旧条目写法不变，新种类以 `kind`（`vline` / `channel` / `fib`）与 `offset` 表示。
- **后续**：锁定、文字标注。

### 6.8 画线样式、盈亏比与右侧空白作图
- **样式面板**（`src/DrawingPopup.qml`）：选中画线后点工具栏的样式图标或双击画线打开，固定在工具栏旁；即时生效、可 `Ctrl+Z`。标题行右侧的 ↺ 图标恢复默认；选中项一律用细框表示，不用下划线（会与线条样例混淆）。
  - 通用：颜色（默认色 + 指标同款 6 色 + 红，或直接输入 6 位颜色代码；与指标共用 `src/ColorPick.qml`，固定色随深浅主题切换，代码色不变；其下一排为“我的颜色”，最多 8 个，`+` 存入当前代码、右键删除，存于 `prefs.json` 的 `ownColors`，已用的画线与指标存的是代码，不随之改变；均线每条各有一个颜色位，随周期数量增减，每行 8 个）、粗细 3 档、虚线；矩形与通道另有边框、填充，至少保留一个；趋势线、通道、斐波那契可延伸。
  - 斐波那契 10 档，数字可改、可勾选，“档位”旁单独重置；标签的比例、百分比、价格各自可关，两点连线可关（档位全关时保留连线）。
- **记忆**：每种画线各记上次的样式（`prefs.json` 的 `drawingDefaults`），通道与斐波那契连同延伸；趋势线不记延伸（延伸的即射线）。已画好的不受影响，`Ctrl` 拖出的副本与原线一致。
- **盈亏比**（`Alt+P`）：依次点入场、止损、目标，止损在入场下方为做多、上方为做空；盈亏比直接显示数值（目标距离 ÷ 止损距离，如 `2.40`），另有两侧涨跌幅，不算仓位。**涨绿跌红**：入场上方为绿、下方为红，所以做多的目标区是绿、做空的是红；以后凡加涨跌颜色都照此。三个价格各有端点可拖，都不能越过入场。
- **右侧空白作图**：端点按时间锚定，最新 K 线之后按交易时段与工作日推算时间，新 K 线到来时落在对应位置；不识别节假日，跨假期的端点届时会左移相应根数。
- **存储**：`drawings.json` 仅在样式非默认时写 `style`，其中颜色为色板编号或 `"#rrggbb"`；盈亏比为 `kind: "ratio"`，`p1` 入场、`p2` 止损、`offset` 为目标减入场。
