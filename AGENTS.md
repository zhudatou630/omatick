# AGENTS.md

本项目为面向 Omarchy（Arch Linux + Hyprland / Wayland）的原生轻量多市场（A / 美 / 港）行情软件，核心架构与阶段路线见 `docs/architecture.md`。

---

## 协作工作流

- **主模型**：主导整体产品交互思路、方案设计与最终把关。
- **方案 Check**：拟定最小方案后，交 `review` 子代理（`claude/claude-opus-5-6`，`thinking: high`）审视风险与盲区（禁止过度防御性设计），由主模型独立拍板。
- **执行与审稿**：
  - 方案定稿后交 `general-purpose` 子代理落地（`claude/claude-opus-5-6`，`thinking: medium`；独立任务可合理并行，最多 4 个；禁止用 `sleep` 傻等）。
  - 落地后由主模型把控质量，再交 `review` 子代理（`gpt/gpt-6.3-astra`，`thinking: medium`）独立复核。
- **复用与等待**：同一开发或审稿线优先 `resume` 已有子代理；派发后台任务后若无并行工作，直接静等回调通知，不轮询。

---

## 工程红线

- **遵循 Omarchy 原生规范**：基于 `omarchy-make-app` 标准骨架（C++20 + Qt 6 / Qt Quick + CMake 单二进制），主题/圆角/字号/语言实时联动，保持 `bin/test` 绿灯并通过 `qmllint` 与 `omarchy agent look app` 检查。
- **数据驱动决策**：性能优化（如升级 `QSGGeometryNode`、切 Protobuf、加本地落盘缓存）以实测数据为前提，不提前过度设计。
- **禁止泄露敏感信息**：不将账号、密码、Token、本地 OpenD 凭证或个人日志提交到仓库。
