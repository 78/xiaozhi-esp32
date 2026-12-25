# Contributing to XiaoZhi ESP32

(English | [中文](CONTRIBUTING_zh.md))

Thank you for your interest in contributing to `xiaozhi-esp32`. This guide outlines the engineering constraints and review criteria used by maintainers when evaluating pull requests.

## 1. Strict SRAM Budget on Shared Code

Several supported boards without PSRAM (such as ESP32-C3 and other memory-constrained targets) have only **~10–20 KB of free internal SRAM** left while the firmware is running. Even a modest memory increase in shared code can push these devices into OOM crashes or boot loops.

When modifying shared/core code (`main/application.*`, `main/audio/`, `main/display/`, `main/protocols/`, `main/boards/common/`, `main/mcp_server.*`, `main/mcp_tools.*`):

- **Keep shared code lean**: Avoid adding optional features, background tasks, or always-resident state to core paths unless broadly needed.
- **Watch static memory, task stacks, and peak heap**:
  - Avoid containers with non-trivial baseline heap overhead (for example, `std::deque` allocates a permanent 512-byte chunk in `libstdc++` even when empty; prefer a lazily reserved `std::vector` and release its buffer when cleared).
  - Avoid large heap allocations in audio, timer, or display hot paths (write in small fixed-size stack chunks when possible).
  - Avoid oversized stack frames (`-Werror=frame-larger-than`).
- **State the memory impact**: Note any expected static, stack, or peak heap increase in your PR description, and verify on a low-SRAM or representative board when possible.

## 2. Firmware Scope & Transport Policy

- **Firmware stays focused on the device**: Third-party commercial APIs (such as additional web search providers) and server-side processing (such as Python/ASR/KWS pipelines) belong on the cloud or MCP server side rather than inside device firmware.
- **Production transport**: Production deployments use **MQTT + UDP**. WebSocket is primarily intended for development and debugging; we do not accept changes that shift production defaults toward WebSocket.

## 3. New Board Support

Before adding a board or variant, follow [docs/custom-board.md](docs/custom-board.md).

- **Strictly board-scoped**: Keep changes inside `main/boards/<brand>/<board>/` plus the standard registration files (`main/Kconfig.projbuild`, `main/CMakeLists.txt`, and target/board-gated rules in `main/idf_component.yml`). Never alter an existing board's pins—add a uniquely named board or variant instead.
- **Do not mix core changes into board PRs**: If a board requires changes to shared core modules (`application`, `audio`, `display`, `protocols`), submit those separately so they can be reviewed independently for SRAM and cross-board impact.
- **Board bring-up only**: Avoid bundling app-specific UI dashboards, large embedded custom font `.c` files, personal notes, or temporary/backup files (`*.backup-*`).
- **Maintainership priority**: New boards from brands already maintained in this repository—or submitted by a vendor/maintainer committed to long-term support—are prioritized for review and merge.

## 4. Build, Style & Testing

- **ESP-IDF version**: Minimum supported SDK is **ESP-IDF v6.0.1** (`release/v6.1` recommended). ESP-IDF 5.x is not supported.
- **Formatting**: Format only touched C/C++ files with `.clang-format` (see [docs/code_style.md](docs/code_style.md)).
- **Verification**:
  - Run host tests: `python3 -m unittest discover -s scripts/tests -v`
  - Build affected board variants with `python3 scripts/build.py <board-directory> --name <variant-name>`
  - Clearly state what was tested on physical hardware and what still needs hardware validation.

## 5. Maintainer Merge Checklist

Before merging a PR, maintainers should verify:

1. **SRAM safety**: No unnecessary static/stack/peak-heap growth on shared paths; no regressions on no-PSRAM boards (~10–20 KB free SRAM margin).
2. **Scope & cleanliness**: Focused diff, no stray backup/generated files, and no firmware bloat that belongs on the server/MCP side.
3. **Board isolation**: Board PRs stay within `main/boards/...` + registration chain, keep existing board pins/OTA identities intact, and have clear maintainership.
4. **CI & tests**: Relevant CI builds and host unit tests pass.
5. **Hardware reality**: Non-trivial hardware, audio, or protocol changes have real hardware test results reported.
