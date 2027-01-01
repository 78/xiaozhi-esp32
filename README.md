# XiaoZhi AI · Real-Time Voice & Multimodal AI Interaction System

(English | [中文](README_zh.md) | [日本語](README_ja.md))

[![GitHub Stars](https://img.shields.io/github/stars/78/xiaozhi-esp32?style=social)](https://github.com/78/xiaozhi-esp32/stargazers)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

## Introduction

📖 [XiaoZhi AI Guides & Help](https://docs.xiaozhi.me/en/)

👉 [Human: Give AI a camera vs AI: Instantly finds out the owner hasn't washed hair for three days【bilibili】](https://www.bilibili.com/video/BV1bpjgzKEhd/)

👉 [Handcraft your AI girlfriend, beginner's guide【bilibili】](https://www.bilibili.com/video/BV1XnmFYLEJN/)

**XiaoZhi AI** is a real-time voice and multimodal AI interaction system for smart hardware, uniting hardware terminals, open communication protocols, the [xiaozhi.me](https://xiaozhi.me) cloud agent platform, and device/cloud MCP tooling. Through standardized open protocols ([MQTT + UDP](docs/mqtt-udp.md) encrypted audio streaming by default for production, and [WebSocket](docs/websocket.md) for development), devices connect to cloud real-time voice conversation, emotion-aware personas, speaker recognition, voice cloning, long-term memory, knowledge bases, and vision understanding—powering smart toys, desktop companion robots, smart home appliances, and wearables across ESP32 as well as SiFli, Quectel, Linux, and Android clients.

This repository ([78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)) is the system's **official open-source ESP32-family hardware reference implementation and communication protocol specification repository**: the device handles offline wake-word detection, audio capture and device-side AEC, Opus coding, on-screen expressions, on-demand photo capture, and local peripheral MCP control, while the cloud handles speech/vision understanding, LLM generation, and external tool orchestration. Devices connect to [xiaozhi.me](https://xiaozhi.me) over the internet by default, or to custom backend servers via the open protocols documented here.

**What you can build:**

- Desktop voice assistants and companion robots with on-screen expressions
- Talking plush toys, storytellers, and other interactive toys, with Wi-Fi hotspot and [BluFi](docs/blufi.md) provisioning
- Realtime full-duplex voice interaction on AEC-capable hardware; see [Audio Service Architecture](main/audio/README.md) and [Audio Processing & Echo Cancellation](https://docs.xiaozhi.me/en/development/audio-and-aec.html)
- Local device control (volume, LEDs, motors/servos, GPIO, etc.) via device-side MCP, plus smart home control and external capabilities via cloud-side MCP

**Quick start:**

- **Haven't chosen a board yet** → [Choose hardware for XiaoZhi](https://docs.xiaozhi.me/en/hardware/choosing-hardware.html)
- **Already have a board** → [Find firmware by board and display variant](https://docs.xiaozhi.me/en/firmware/downloads.html)
- **Connecting your own server** → View communication protocols ([MQTT + UDP](docs/mqtt-udp.md) production default · [WebSocket](docs/websocket.md) development & debugging · [OTA](docs/ota.md))

## Recent Updates

- The project now requires ESP-IDF v6.0.1 or later. [ESP-IDF `release/v6.1`](https://github.com/espressif/esp-idf/tree/release/v6.1) is the recommended SDK branch. ESP-IDF 5.x is no longer supported. See the [latest release page](https://github.com/78/xiaozhi-esp32/releases/latest) for the current prebuilt firmware download list; ESP32-S31 builds require IDF 6.1 or later.
- MQTT and BluFi cryptographic code has migrated to PSA Crypto. IDF 6 component splits and third-party dependency compatibility have also been addressed.
- Audio pipeline concurrency, MQTT/UDP packet validation, and release-matrix selection have been hardened.
- ESP32-P4 Rev1 and Rev3 are both supported on IDF 6 with ESP-SR 2.4.7.

### Features Implemented

- Wi-Fi, wired Ethernet, USB RNDIS, and ML307/EC801E or NT26 Cat.1 4G networking; supported boards can switch between Wi-Fi and 4G
- Offline voice wake-up with [ESP-SR](https://github.com/espressif/esp-sr), including customizable wake words
- Two communication transports: [MQTT + UDP](docs/mqtt-udp.md) (default for production deployments) and [WebSocket](docs/websocket.md) (primarily for development and debugging)
- Opus audio streaming with conventional streaming ASR + LLM + TTS pipelines and Realtime end-to-end voice models; AEC-capable hardware supports realtime full-duplex interaction
- Speaker recognition, identifies the current speaker [3D Speaker](https://github.com/modelscope/3D-Speaker)
- OLED / LCD displays with emoji and rich expression support, plus camera vision input on supported boards
- Battery display and power management
- 41 interface languages, with localized voice prompts where available and English fallback
- ESP32, ESP32-C3, ESP32-C5, ESP32-C6, ESP32-S3, ESP32-S31, and ESP32-P4 chip platforms
- Wi-Fi provisioning through hotspot or BluFi
- Device-side MCP for device control (Speaker, LED, Servo, GPIO, etc.)
- Cloud-side MCP to extend large model capabilities (smart home control, PC desktop operation, knowledge search, email, etc.)
- Customizable wake words, fonts, emojis, and chat backgrounds with online web-based editing ([Custom Assets Generator](https://github.com/78/xiaozhi-assets-generator))

<img src="docs/mcp-based-graph.jpg" alt="Control everything via MCP" width="320">

## Hardware

### Supported Development Boards (Partial List)

For the prebuilt firmware download list, see the [latest release page](https://github.com/78/xiaozhi-esp32/releases/latest) and [Find Supported Boards and Variants](https://docs.xiaozhi.me/en/hardware/supported-boards.html). To check the audio input format of each board, see [docs/audio-codec-input-audit.md](docs/audio-codec-input-audit.md).

- <a href="https://oshwhub.com/li-chuang-kai-fa-ban/li-chuang-shi-zhan-pai-esp32-s3-kai-fa-ban" target="_blank" title="LiChuang ESP32-S3 Development Board">LiChuang ESP32-S3 Development Board</a>
- <a href="https://github.com/espressif/esp-box" target="_blank" title="Espressif ESP32-S3-BOX-3">Espressif ESP32-S3-BOX-3</a>
- <a href="https://docs.m5stack.com/zh_CN/core/CoreS3" target="_blank" title="M5Stack CoreS3">M5Stack CoreS3</a>
- <a href="https://docs.m5stack.com/en/atom/Atomic%20Echo%20Base" target="_blank" title="AtomS3R + Echo Base">M5Stack AtomS3R + Echo Base</a>
- <a href="https://gf.bilibili.com/item/detail/1108782064" target="_blank" title="Magic Button 2.4">Magic Button 2.4</a>
- <a href="https://www.waveshare.net/shop/ESP32-S3-Touch-AMOLED-1.8.htm" target="_blank" title="Waveshare ESP32-S3-Touch-AMOLED-1.8">Waveshare ESP32-S3-Touch-AMOLED-1.8</a>
- <a href="https://github.com/Xinyuan-LilyGO/T-Circle-S3" target="_blank" title="LILYGO T-Circle-S3">LILYGO T-Circle-S3</a>
- <a href="https://oshwhub.com/tenclass01/xmini_c3" target="_blank" title="XiaGe Mini C3">XiaGe Mini C3</a>
- <a href="https://oshwhub.com/movecall/cuican-ai-pendant-lights-up-y" target="_blank" title="Movecall CuiCan ESP32S3">CuiCan AI Pendant</a>
- <a href="https://github.com/WMnologo/xingzhi-ai" target="_blank" title="WMnologo-Xingzhi-1.54">WMnologo-Xingzhi-1.54TFT</a>
- <a href="https://www.seeedstudio.com/SenseCAP-Watcher-W1-A-p-5979.html" target="_blank" title="SenseCAP Watcher">SenseCAP Watcher</a>
- <a href="https://www.bilibili.com/video/BV1BHJtz6E2S/" target="_blank" title="ESP-HI Low Cost Robot Dog">ESP-HI Low Cost Robot Dog</a>

<div style="display: flex; justify-content: space-between;">
  <a href="docs/v1/lichuang-s3.jpg" target="_blank" title="LiChuang ESP32-S3 Development Board">
    <img src="docs/v1/lichuang-s3.jpg" width="240" />
  </a>
  <a href="docs/v1/espbox3.jpg" target="_blank" title="Espressif ESP32-S3-BOX3">
    <img src="docs/v1/espbox3.jpg" width="240" />
  </a>
  <a href="docs/v1/m5cores3.jpg" target="_blank" title="M5Stack CoreS3">
    <img src="docs/v1/m5cores3.jpg" width="240" />
  </a>
  <a href="docs/v1/atoms3r.jpg" target="_blank" title="AtomS3R + Echo Base">
    <img src="docs/v1/atoms3r.jpg" width="240" />
  </a>
  <a href="docs/v1/magiclick.jpg" target="_blank" title="Magic Button 2.4">
    <img src="docs/v1/magiclick.jpg" width="240" />
  </a>
  <a href="docs/v1/waveshare.jpg" target="_blank" title="Waveshare ESP32-S3-Touch-AMOLED-1.8">
    <img src="docs/v1/waveshare.jpg" width="240" />
  </a>
  <a href="docs/v1/lilygo-t-circle-s3.jpg" target="_blank" title="LILYGO T-Circle-S3">
    <img src="docs/v1/lilygo-t-circle-s3.jpg" width="240" />
  </a>
  <a href="docs/v1/xmini-c3.jpg" target="_blank" title="XiaGe Mini C3">
    <img src="docs/v1/xmini-c3.jpg" width="240" />
  </a>
  <a href="docs/v1/movecall-cuican-esp32s3.jpg" target="_blank" title="CuiCan">
    <img src="docs/v1/movecall-cuican-esp32s3.jpg" width="240" />
  </a>
  <a href="docs/v1/wmnologo_xingzhi_1.54.jpg" target="_blank" title="WMnologo-Xingzhi-1.54">
    <img src="docs/v1/wmnologo_xingzhi_1.54.jpg" width="240" />
  </a>
  <a href="docs/v1/sensecap_watcher.jpg" target="_blank" title="SenseCAP Watcher">
    <img src="docs/v1/sensecap_watcher.jpg" width="240" />
  </a>
  <a href="docs/v1/esp-hi.jpg" target="_blank" title="ESP-HI Low Cost Robot Dog">
    <img src="docs/v1/esp-hi.jpg" width="240" />
  </a>
</div>

### Breadboard DIY Practice

Follow the step-by-step breadboard tutorial:

👉 [ESP32-S3 Breadboard Tutorial](https://docs.xiaozhi.me/en/hardware/breadboard-esp32-s3.html)

Breadboard demo:

![Breadboard Demo](docs/v1/wiring2.jpg)

## Software

### Firmware Flashing

For beginners, it is recommended to use the firmware that can be flashed without setting up a development environment.

The firmware connects to the official [xiaozhi.me](https://xiaozhi.me) server by default. Personal users can register an account to use the Qwen real-time model for free.

👉 [Beginner's Firmware Flashing Guide](https://docs.xiaozhi.me/en/firmware/flashing.html)

### Development Environment

- Cursor or VSCode
- Install the ESP-IDF plugin. The minimum SDK is [ESP-IDF v6.0.1](https://github.com/espressif/esp-idf/releases/tag/v6.0.1); [ESP-IDF `release/v6.1`](https://github.com/espressif/esp-idf/tree/release/v6.1) is recommended. ESP-IDF 5.x is not supported.
- Linux is better than Windows for faster compilation and fewer driver issues
- This project uses Google C++ code style, please ensure compliance when submitting code

Use the `release/v6.1` branch rather than the `v6.1` release tag: an ESP32-C3 Wi-Fi initialization failure with that tag is reported in [#2344](https://github.com/78/xiaozhi-esp32/issues/2344). After switching SDK revisions, run `git submodule update --init --recursive` in the ESP-IDF directory, source its `export.sh`, and run `idf.py fullclean` in this project before rebuilding.

### Developer Documentation

- [Custom Board Guide](docs/custom-board.md) - How to adapt and add custom development boards for XiaoZhi AI
- [Audio Service Architecture](main/audio/README.md) - Device-side audio pipeline, `AfeAudioEngine` / `LiteAudioEngine`, and input layouts
- [Board Audio Input Channel Audit](docs/audio-codec-input-audit.md) - Per-board microphone and playback reference (`M` / `MR`) codec configuration audit
- [OTA Configuration, Activation, and Firmware Updates](docs/ota.md) - Device bootstrap HTTP API and protocol capability reporting
- [MQTT + UDP Hybrid Communication Protocol](docs/mqtt-udp.md) - Default production control and encrypted audio streaming transport
- [MQTT + UDP Connectivity Probe Extension](docs/mqtt-udp-probe.md) - Client-initiated authenticated UDP reachability probing (`udp_probe`)
- [WebSocket Communication Protocol](docs/websocket.md) - Communication protocol specification primarily for development and debugging
- [MCP Protocol IoT Control Usage](docs/mcp-usage.md) - Controlling IoT peripherals and external tools via MCP
- [MCP Protocol Interaction Flow](docs/mcp-protocol.md) - Device-side MCP message flow and implementation details
- [Dynamic Text Glyph Push Extension](docs/glyph-push.md) - On-demand delivery of missing bitmap glyphs from server to device (`glyph_push`)
- [Asynchronous Voice Notifications](docs/notify.md) - One-way idle-state voice playback and timed subtitles (`notify`)
- [BluFi BLE Provisioning Guide](docs/blufi.md) - Enabling and using BLE-based Wi-Fi provisioning
- [Custom Assets Partition Guide](docs/custom-assets.md) - `assets` SPIFFS partition layout and flashing behavior

## Large Model Configuration

If you already have a XiaoZhi AI chatbot device and have connected to the official server, you can log in to the [xiaozhi.me](https://xiaozhi.me) console for configuration.

👉 [Backend Operation Video Tutorial (Old Interface)](https://www.bilibili.com/video/BV1jUCUY2EKM/)

## Related Open Source Projects

For server deployment on personal computers, refer to the following open-source projects:

The following projects are independently maintained by community developers for learning and exchange purposes only.

- [xinnan-tech/xiaozhi-esp32-server](https://github.com/xinnan-tech/xiaozhi-esp32-server) Python server
- [joey-zhou/xiaozhi-esp32-server-java](https://github.com/joey-zhou/xiaozhi-esp32-server-java) Java server
- [AnimeAIChat/xiaozhi-server-go](https://github.com/AnimeAIChat/xiaozhi-server-go) Golang server
- [hackers365/xiaozhi-esp32-server-golang](https://github.com/hackers365/xiaozhi-esp32-server-golang) Golang server

Other client projects using the XiaoZhi communication protocol:

- [huangjunsen0406/py-xiaozhi](https://github.com/huangjunsen0406/py-xiaozhi) Python client
- [TOM88812/xiaozhi-android-client](https://github.com/TOM88812/xiaozhi-android-client) Android client
- [100askTeam/xiaozhi-linux](https://github.com/100askTeam/xiaozhi-linux) Linux client by 100ask
- [78/xiaozhi-sf32](https://github.com/78/xiaozhi-sf32) Bluetooth chip firmware by SiFli
- [QuecPython/solution-xiaozhiAI](https://github.com/QuecPython/solution-xiaozhiAI) QuecPython firmware by Quectel
- [M5Stack ATOM Echo](https://github.com/qiaohaoforever/xiaozhi-esp32/tree/atom-echo-client) PlatformIO voice client for the original M5Stack ATOM Echo (ESP32-PICO-D4)

Official documentation & custom assets tools:

- [78/xiaozhi-docs](https://github.com/78/xiaozhi-docs) Official tutorials and documentation source repository ([docs.xiaozhi.me](https://docs.xiaozhi.me/en/))
- [78/xiaozhi-assets-generator](https://github.com/78/xiaozhi-assets-generator) Custom Assets Generator (wake words, fonts, emojis, backgrounds)

## About the Project

This is an open-source ESP32 project, released under the MIT license, allowing anyone to use it for free, including for commercial purposes.

We hope this project helps everyone understand AI hardware development and apply rapidly evolving large language models to real hardware devices.

If you have any ideas or suggestions, please feel free to raise Issues or join our [Discord](https://discord.gg/C759fGMBcZ) or QQ group: 1139262059

## Star History

If XiaoZhi is helpful to you, feel free to click Star at the top right of this page.

<a href="https://star-history.com/#78/xiaozhi-esp32&Date">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/svg?repos=78/xiaozhi-esp32&type=Date&theme=dark" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/svg?repos=78/xiaozhi-esp32&type=Date" />
   <img alt="Star History Chart" src="https://api.star-history.com/svg?repos=78/xiaozhi-esp32&type=Date" />
 </picture>
</a>
