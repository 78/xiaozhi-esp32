# 贡献指南（XiaoZhi ESP32）

([English](CONTRIBUTING.md) | 中文)

感谢你向 `xiaozhi-esp32` 贡献代码。本指南说明了维护者在审核和合并 PR 时的核心工程约束与评审标准，方便贡献者提前对齐，也供维护者作为统一参考。

## 1. 公共代码的 SRAM 红线（核心约束）

部分已支持的无 PSRAM 开发板（如 ESP32-C3 等资源受限型号）在固件正常运行后，**剩余可用内部 SRAM 仅剩 10–20 KB**。公共路径上看似很小的内存增量，都可能导致这些开发板 OOM 崩溃或反复重启。

凡涉及公共核心代码（`main/application.*`、`main/audio/`、`main/display/`、`main/protocols/`、`main/boards/common/`、`main/mcp_server.*`、`main/mcp_tools.*`）的改动：

- **公共路径保持克制**：非普遍必需的功能、常驻后台任务或全局状态，不要随意叠加进公共核心逻辑。
- **严控静态内存、任务栈与瞬时堆峰值**：
  - 避免基线内存开销偏大的容器（例如 `libstdc++` 中空的 `std::deque` 也会常驻分配 512 字节块；优先使用按需 `reserve` 的 `std::vector`，清空时释放底层缓冲）。
  - 避免在音频、定时器或显示热路径上做大块堆分配（优先用小块固定栈缓冲分批处理）。
  - 避免函数栈帧过大（触发 `-Werror=frame-larger-than`）。
- **说明内存影响**：修改公共代码时，请在 PR 中说明对静态内存、栈或堆峰值的影响，并尽量在低内存或代表性板型上实测验证。

## 2. 固件边界与传输协议定位

- **固件专注设备侧能力**：第三方商业 API（如更多商业搜索源）以及纯服务端处理流程（如 Python/ASR/KWS 脚本）应放在云端或 MCP 服务端，不直接堆进设备固件。
- **生产环境协议**：生产环境默认使用 **MQTT + UDP**。WebSocket 主要面向开发与调试阶段，不接受面向生产环境将默认传输切向 WebSocket 的方案。

## 3. 新板型接入规范

新增板型或变体前，请先阅读 [docs/custom-board_zh.md](docs/custom-board_zh.md)。

- **严格板级隔离**：改动应收敛在 `main/boards/<brand>/<board>/` 以及标准注册链（`main/Kconfig.projbuild`、`main/CMakeLists.txt` 及带芯片/板型门控的 `main/idf_component.yml`）中。严禁修改已有板型的引脚定义（会破坏 OTA 兼容性），不同硬件请新增独立板型或变体。
- **不要在板级 PR 中夹带公共核心改动**：如果确实需要修改公共模块（`application`、`audio`、`display`、`protocols`），请拆分为独立 PR，便于单独评估 SRAM 与跨板影响。
- **聚焦板级适配本身**：请勿夹带个人应用级定制看板、巨型内嵌私有字库 `.c` 文件、个人笔记或临时/备份文件（如 `*.backup-*`）。
- **维护优先原则**：仓库中已有合作品牌的新板型，或有明确厂商/维护人承诺长期跟进维护的板型，将优先审核与合并。

## 4. 构建、代码风格与验证

- **ESP-IDF 版本**：最低支持 **ESP-IDF v6.0.1**，推荐使用 `release/v6.1`，不支持 ESP-IDF 5.x。
- **代码格式**：仅使用仓库根目录 `.clang-format` 格式化你修改过的 C/C++ 文件（见 [docs/code_style_zh.md](docs/code_style_zh.md)）。
- **验证要求**：
  - 运行主机侧单测：`python3 -m unittest discover -s scripts/tests -v`
  - 构建受影响板型：`python3 scripts/build.py <board-directory> --name <variant-name>`
  - 在 PR 中明确说明已在哪些物理硬件上实测，以及还有哪些项需要硬件验证。

## 5. 维护者合并参考 Checklist

维护者在合并 PR 前可按以下 5 项快速核对：

1. **SRAM 安全**：公共路径无不必要的静态内存、任务栈或堆峰值增长，不挤压无 PSRAM 设备（仅剩 10–20 KB 空闲 SRAM）的运行余量。
2. **范围与整洁**：改动聚焦，无备份/临时/生成文件，未把本应放服务端或 MCP 侧的能力硬塞进固件。
3. **板级隔离**：新板型严格收敛在 `main/boards/...` 与标准注册链内，不改已有板型引脚和 OTA 标识，且有明确维护方。
4. **CI 与测试**：对应 CI 构建和主机侧单测全部通过。
5. **实机验证**：涉及硬件、音频、协议等关键改动已报告实机测试情况。
