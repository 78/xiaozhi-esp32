# 基于 BundleFS 的模块化资源架构（设计方案）

[English](bundlefs-assets.md)

状态：**已确认**  
涉及范围：`xiaozhi-esp32` 固件、`78/bundlefs`、`scripts/build_default_assets.py`、`xiaozhi-assets-generator`、基于 Web Serial 的浏览器烧录与设备管理工具。

---

## 1. 背景与目标

当前的 `assets` 分区采用整包扁平容器（`assets.bin`）+ 中心清单 `index.json`（参见 [custom-assets.md](custom-assets.md)）。这种结构在整包烧录时很简单，但随着自定义唤醒词（`xiaozhi-wake`）、模块化 UI 资源和浏览器 USB 设备管理的引入，暴露出四个结构性瓶颈：

1. **牵一发动全身**：修改一个唤醒词、更换字体或替换表情包，都必须重新打包并整块刷写整个 `assets.bin` 分区。
2. **`index.json` 职责混杂**：它同时塞进了文件指针（`text_font`）、强耦合的二进制元数据（`text_font_meta`）以及可变用户配置（`xiaozhi_wake` 唤醒词、`hide_subtitle`）。替换单个文件极易与 `index.json` 产生不一致。
3. **校验弱且破坏内存对齐**：`assets.bin` 仅使用 16 位累加校验和，并在每个文件前插入 2 字节 `'Z','Z'` 魔数，破坏了 4 字节和 16 字节对齐，不利于 `.xzwk` 和 `srmodels.bin` 在 XIP `mmap` 下的 SIMD/PIE 访存。
4. **整分区 MMU 映射**：把整个 `assets.bin` 载荷一次性映射会白白消耗宝贵的 MMU 数据页（尤其在 ESP32-C3 上非常吃紧）。

### 设计目标

- **统一为两层核心概念（`BundleFS` + `Bundle`）**：在现有 `assets` 分区上挂载 **BundleFS v3**，存放自描述的 **Bundle** 文件（`wake`、`font`、`emoji`、`skin`），每文件均带完整 SHA-256 校验与零拷贝 XIP `mmap`。
- **将 `78/bundlefs` 升级为通用组件**：在 `78/bundlefs` 中内置 SafeTensors 风格的通用 **Bundle** 格式；原专用的应用/字体读取器（`bundle_reader.c`）降级为可选兼容特例（不引用时链接 0 字节）。
- **新格式彻底移除 `index.json`**：用固定 Bundle 名称取代文件指针，用 Bundle 自身的 JSON 头承载资源元数据，把可变用户配置（`xiaozhi_wake` 唤醒词/参数、`hide_subtitle`）迁入 **NVS**。
- **XIP 模型真正 16 字节对齐**：结合 BundleFS 的 64 KiB 页对齐映射、空格对齐的 JSON 头与 16 字节对齐的二进制条目偏移。
- **支持无 PSRAM 的 ESP32-C3**：无 PSRAM 目标常驻内部 SRAM 控制在 **~4 KB** 以内，并只映射当前板子实际需要/存在的 Bundle。
- **零破坏平滑过渡**：启动自动识别 BundleFS 与旧 `assets.bin`；保持现有分区表（`partitions/v2/*.csv`）、旧版整包 OTA（`assets.bin`）和 `EmoteStrategy`（`esp_emote_gfx`）完全兼容。
- **打通浏览器 Web Serial 设备管理**：支持基于 `esptool-js` 的网页工具接入设备后直接识别设备信息，并在数秒内完成 Wi-Fi 配网、改唤醒词、单 Bundle 替换以及固件刷写，无需重新编译。

### 非目标

- 不修改任何现有分区表的偏移量或大小。
- 本阶段不迁移 `esp_emote_gfx`（`EmoteStrategy`）内部的 `esp_mmap_assets` 加载方式。
- 不将 `LittleFS`/`FATFS` 等通用 POSIX 文件系统用于 `assets`（无法将非连续块 XIP-`mmap` 成一段连续虚拟地址）。

---

## 2. 总体架构：只保留两层概念（`BundleFS` 与 `Bundle`）

旧 `index.json` 存在的唯一原因，是 `assets.bin` 既没有独立文件边界，也没有自描述文件格式。迁移后，整套架构收敛为极简的两层——**`BundleFS`**（分区文件系统）中存放自描述的 **`Bundle`** 文件，并将原 `index.json` 混杂的三种职责彻底解耦：

| 原 `index.json` 中的内容 | 旧格式中的作用 | 新架构中的归宿 |
| --- | --- | --- |
| 文件指针（`srmodels`、`text_font`、`xiaozhi_wake.model`、`emoji_collection[].file`、`background_image`） | 从逻辑角色转发到扁平文件名 | **固定 BundleFS 文件名**（`wake`、`font`、`emoji`、`skin`） |
| 资源元数据（`text_font_meta`、表情名映射、浅色/深色皮肤配色） | 脱离二进制外挂的描述信息 | **内嵌在各 Bundle 的 JSON 头中**，随二进制条目原子替换 |
| 可变用户配置（`xiaozhi_wake` 唤醒词/灵敏度、`hide_subtitle`） | 焊死在静态镜像里的运行时设置 | **NVS（`Settings`）**，毫秒级局部读写，不动 `assets` 分区也不浪费 64 KiB 块 |

去掉 `index.json` 还能直接省下整整 **1 块 64 KiB Flash 数据块**（占 1 MiB ESP32-C3 `assets` 分区可用空间的 6.7%），并根除跨文件不同步问题。

```mermaid
flowchart TD
    subgraph Flash["设备 Flash（沿用现有 v2 分区表）"]
        NVS["nvs 分区（16 KB+）<br/>wifi / display / xiaozhi_wake"]
        ASSETS["assets 分区（1–16 MB）<br/>BundleFS v3（64 KiB 块，SHA-256）"]
        ASSETS --> M1["wake（Bundle：模型 + 默认配置）"]
        ASSETS --> M2["font（Bundle：meta + cbin）"]
        ASSETS --> M3["emoji（Bundle：打包表情）"]
        ASSETS --> M4["skin（Bundle：配色 + 背景 cbin）"]
    end

    subgraph Firmware["xiaozhi-esp32 固件"]
        AF["Assets 门面（启动自动探测）"]
        BFS["BundleFsStrategy（新策略）"]
        LEG["LvglStrategy（旧 assets.bin 兼容回退）"]
        EMO["EmoteStrategy（保持不变）"]
        AF --> BFS
        AF --> LEG
        AF --> EMO
        BFS --> ASSETS
    end

    subgraph Consumers["运行时消费方"]
        AUD["AudioService / XiaozhiWake / EspWakeNet"]
        DSP["Display / LvglTheme / Glyph Push"]
    end

    NVS --> AUD
    NVS --> DSP
    BFS --> AUD
    BFS --> DSP
    LEG --> AUD
    LEG --> DSP

    WB["浏览器 Web Serial 工具 / 未来增量 OTA"] -. "局部写 NVS（0.5 s）或<br/>单 Bundle 块级替换（2–5 s）" .-> Flash
```

---

## 3. 存储层：在 `assets` 分区上运行 BundleFS v3

### 3.1 分区兼容与几何参数

BundleFS 直接挂载在现有的 `assets` 分区（`ESP_PARTITION_TYPE_DATA`，标签 `"assets"`），无需改动任何分区表。

- **数据块大小**：`64 KiB`（对应所有 ≥ 4 MB Flash 开发板的 `SPI_FLASH_MMU_PAGE_SIZE`，满足 `spi_flash_mmap_pages()`；BundleFS v3 自描述记录 `data_block_size`，未来不同页大小的芯片亦可自动适配）。
- **元数据区**：分区起始 `64 KiB`（`4 × 16 KiB` 轮转 Catalog Bank，自带 CRC-32 与尾部提交标记）。
- **条目容量（`entry_capacity`）**：`Format()` 时通过 `BundleFs(storage, 0, entry_capacity)` 指定，并自描述地写入 v3 Catalog 头（`header.entry_capacity`）；`Mount()` 时自动采用 Flash 上记录的容量。

| 分区表 | `assets` 大小 | 可用数据块（64 KiB） | 典型占用预算 | 替换策略 |
| --- | --- | --- | --- | --- |
| `partitions/v2/4m.csv` | 1 MiB（`0x100000`） | **15 块（960 KiB）** | `wake` tiny（3）+ `font`（4–6）+ `emoji`（2–3）= 9–12 块（剩 3–6 块） | 小 Bundle 写时复制；当 `free_blocks < new_blocks` 时走 **先删后写** |
| `partitions/v2/8m.csv` | 2 MiB | **31 块（1,984 KiB）** | `wake` small（8）+ `font`（6）+ `emoji`（4）+ `skin`（2）= 20 块（剩 11 块） | 常规 Bundle 均可原子写时复制 |
| `partitions/v2/16m_c3.csv` | 4,000 KiB | **61 块（3,904 KiB）** | 空间充足，可容纳完整字体、表情、皮肤及写时复制余量 | 原子写时复制 |
| `partitions/v2/16m.csv` | 8 MiB | **127 块（8,128 KiB）** | 空间充裕，支持 WakeNet/MultiNet/small `.xzwk` 与大表情包 | 原子写时复制 |
| `partitions/v2/32m.csv` | 16 MiB | **255 块（16,320 KiB）** | 空间充裕 | 原子写时复制 |

### 3.2 替换策略（写时复制与先删后写）

BundleFS 默认的 `BeginReplace()` 在 `Commit()` 成功前保留旧文件（掉电安全的写时复制，Copy-on-Write），需要满足 `free_blocks >= new_file_blocks`：

- **`free_blocks >= new_blocks`**：直接走原子 **写时复制替换**（`BeginReplace` → `Write` → `Commit`），任意时刻断电都回滚到旧版本。
- **`free_blocks < new_blocks` 且 `free_blocks + old_file_blocks >= new_blocks`**（常见于 1 MiB 小分区替换大字体或模型）：先解除该 Bundle 的活跃引用与映射，调用 `Remove(name)` 释放旧块，再写入新 Bundle（`BeginReplace` → `Write` → `Commit`）。即便写入中途断电，卷内其余 Bundle 依然完好可挂载，仅中断的目标 Bundle 回退到内置默认，重试即可恢复。

### 3.3 内存与 Flash 实测预算（编译器实测）

`78/bundlefs` 已完成无 PSRAM 适配（`!defined(CONFIG_SPIRAM)` 时使用 `MALLOC_CAP_8BIT`、映射缓存表缩为 `16 窗口 / 32 lease`，且 `ScanLegacy()` 先读 64 B 头匹配魔数再分配缓冲，消除了旧版 32 KiB 的挂载峰值）。

使用 **ESP-IDF v6.0.2** 交叉编译实测（开启 `-Werror=frame-larger-than=1536 -Werror=vla -Werror=alloca`）：

| 指标 | ESP32-C3（无 PSRAM，`entry_capacity=16`） | ESP32-S3（`CONFIG_SPIRAM=y`，`entry_capacity=50`） |
| --- | --- | --- |
| 静态 `.data + .bss`（`libbundlefs.a`） | **4 B** | **4 B** |
| `sizeof(BundleFs)` | **736 B**（内部 SRAM） | **5,216 B**（可分配在 PSRAM） |
| `sizeof(PartitionBlockStorage)` | **48 B**（内部 SRAM） | **48 B**（内部 SRAM） |
| `FlashPageMappingCache::State`（首次 `Map` 懒分配） | **580 B**（内部 SRAM） | **3,332 B**（PSRAM） |
| 常驻 `catalog_`（1–4 MiB 分区） | **2,052 – 2,244 B**（内部 SRAM） | **6,132 – 6,324 B**（PSRAM） |
| 已映射块元数据（4 个 Bundle 约 12 块） | **~144 B**（内部 SRAM） | **~144 B**（PSRAM） |
| **常驻内部 SRAM 总计** | **~3.5 – 3.7 KB** | **~5.3 KB**（`BundleFs` 放 PSRAM 则 **< 100 B**） |
| **`Commit()` 写盘瞬时峰值** | **+~8 KB**（返回即释放） | **+~16 KB**（PSRAM） |
| **`Apply()` 解析 JSON 头瞬时峰值** | **+~2 KB**（用完即释放，常驻 0 B） | **+~2 KB**（用完即释放） |
| **`Mount()` / 旧格式探测瞬时峰值** | **+~2 KB** | **+~6 KB**（PSRAM） |
| 核心 Flash `.text`（`BundleFS` + 通用 `Bundle`，不含未引用的 `bundle_reader.c`） | **~21 KB** | **~20.5 KB** |

对比参考：XMini-C3 在 `xiaozhi-wake v0.2.0` 下空闲内部 SRAM 约 **76.3 KB**（最低水位 ~52.6 KB），且替代旧 `LvglStrategy` 的 `std::map<std::string, Asset>` 还能省下 1–2 KB，因此 C3 上引入 BundleFS 的**净常驻 SRAM 增量仅约 2 KB**。

---

## 4. 通用 `Bundle` 格式（位于 `78/bundlefs`）与小智槽位规范

### 4.1 将 `78/bundlefs` 分层为通用组件

`78/bundlefs` 组件清晰划分为两个通用核心层 + 一个向后兼容特例层：

1. **核心层 1 — `BundleFS`**：分区块存储、SHA-256 原子提交、XIP MMU 页映射缓存。
2. **核心层 2 — 通用 `Bundle`（SafeTensors 风格）**：与业务无关的极简零拷贝自描述容器（解析代码 ~1 KB Flash，直接复用 `78/bundlefs` 已依赖的 `cJSON`），供固件、Python 工具及浏览器 TypeScript 工具共用。
3. **可选特例层 — 原 `bundle_reader.c`**：保留原有专用应用/字体读取器（`MPXBNDL`）的头文件与 API 路径，100% 兼容既有调用方；仅使用通用 `Bundle` 的固件在链接阶段（`--gc-sections`）自动裁剪，占 **0 字节**。

### 4.2 通用 `Bundle` 二进制布局（SafeTensors 风格 v1）

借鉴 HuggingFace **SafeTensors** 的「头长度 + UTF-8 JSON 索引 + 连续裸二进制区」设计，并在最前面增加 **16 字节魔数/版本前缀**，方便嵌入式固件一眼区分有效 Bundle、裸模型或损坏数据，同时免去固定二进制条目表与文件名长度上限。因为 **外层 BundleFS 提交时已经校验了全文件 SHA-256**，内部无需重复校验。

```text
Offset 0（由 BundleFs::Map 保证 64 KiB 页对齐）
┌────────────────────────────────────────────────────────────────┐
│ 定长前缀（16 字节，小端序）                                     │
│   magic[8]    = "BUNDLE\0\0"   （8 字节可读 ASCII 魔数）        │
│   version     = 1              （uint16）                       │
│   flags       = 0              （uint16，保留为 0）             │
│   header_size = N              （uint32，JSON 字节数，N%16==0） │
├────────────────────────────────────────────────────────────────┤
│ UTF-8 JSON 头（N 字节，末尾补空格 0x20 使 N % 16 == 0）         │
│   {                                                            │
│     "meta": { ... },                                           │
│     "entries": {                                               │
│       "font.cbin": { "offset": 0, "size": 245760 }             │
│     }                                                          │
│   }                                                            │
├────────────────────────────────────────────────────────────────┤
│ 连续裸二进制数据区（起点 = 16 + N，天然 16 字节对齐）            │
│   每个条目的 offset 相对数据区起点且为 16 的倍数：               │
│     entry_ptr = base + 16 + N + offset                         │
└────────────────────────────────────────────────────────────────┘
```

核心特性：

- **强制 16 字节对齐**：`BundleFs::Map()` 返回 64 KiB 页对齐地址；16 字节前缀加末尾补空格（`0x20`）的 JSON 头保证 `16 + header_size` 为 16 的倍数；每个条目 `offset` 同样为 16 的倍数，`.xzwk` 与 `srmodels.bin` 在 Flash 中直接满足 SIMD/PIE 对齐。
- **常驻元数据 0 字节 RAM**：`cJSON_ParseWithLength` 直接在 `mmap` 的 Flash 指针上解析，不拷贝 JSON 原文。以 21 张表情的 `emoji` Bundle（约 1 KB JSON）为例，启动 `Apply()` 瞬时峰值仅约 2 KB，提取完指针后立即 `cJSON_Delete` 释放，常驻增量 **0 B**。
- **严格安全边界校验**：打开时拒绝 `magic != "BUNDLE\0\0"`、`version != 1`、`header_size == 0 || header_size > 16384 || header_size % 16 != 0`、`16 + header_size > mapped_size`，以及任何 `offset % 16 != 0` 或 `offset + size > data_region_size`（防溢出）的条目。
- **调试与多端实现极简**：桌面端直接用 `head` 就能看到 `.bundle` 的完整 JSON 目录；Python / TypeScript 编解码仅需 ~30 行（`struct` + `JSON.parse`）。

### 4.3 `xiaozhi-esp32` 固定 BundleFS 槽位规范

核心槽位统一采用 4 个不带扩展名的英文单数名词：**`wake`**、**`font`**、**`emoji`**、**`skin`**（CLI 或浏览器工具导入/导出单个文件时使用 **`.bundle`** 扩展名，如 `wake.bundle`、`font.bundle`、`emoji.bundle`、`skin.bundle`）。所有槽位均为可选，缺失的 Bundle 占 **0 块 Flash**、**0 页 MMU**。

#### 1. `wake`

存放语音唤醒模型以及可选的出厂默认唤醒配置。

- **格式**：通用 `Bundle` v1。
- **JSON 头示例（`xiaozhi_wake`）**：
  ```json
  {
    "meta": {
      "engine": "xiaozhi_wake",
      "model_variant": "tiny",
      "defaults": {
        "language_mode": "zh",
        "sensitivity_offset": 0.0,
        "enable_fuzzy": true,
        "min_pcm_peak": 250,
        "keywords": [
          { "text": "你好小智", "tokens": [224, 134, 349, 396] }
        ]
      }
    },
    "entries": {
      "model.xzwk": { "offset": 0, "size": 163840 }
    }
  }
  ```
- **JSON 头示例（`esp_sr` WakeNet / MultiNet）**：
  ```json
  {
    "meta": {
      "engine": "esp_sr",
      "multinet": {
        "language": "cn",
        "duration": 3000,
        "threshold": 0.25,
        "commands": [
          { "command": "ni hao xiao zhi", "text": "你好小智", "action": "wake" }
        ]
      }
    },
    "entries": {
      "srmodels.bin": { "offset": 0, "size": 312000 }
    }
  }
  ```

#### 2. `font`

将 LVGL `.cbin` 字体与服务端缺字补发（glyph push）元数据打包在一起，从根本上消除两者不同步。

- **JSON 头示例**：
  ```json
  {
    "meta": {
      "bundle": "noto-sans-v1",
      "charset": "basic",
      "size": 16,
      "bpp": 4
    },
    "entries": {
      "font.cbin": { "offset": 0, "size": 245760 }
    }
  }
  ```
- **行为**：`font.cbin` 指针直接零拷贝传给 `LvglCBinFont(ptr)`；当 `meta` 合法且 `meta.bpp == text_font->bpp()` 时填充 `Assets::text_font_capability_`，否则安全关闭 glyph push。

#### 3. `emoji`

将整套表情资源打成 **1 个** Bundle，使 20+ 张小图共享连续的 64 KiB 块与单次 MMU 映射，避免每张图白白占掉一块 64 KiB（省下 >1.2 MiB）。

- **JSON 头示例**：
  ```json
  {
    "meta": {
      "collection": "twemoji_64"
    },
    "entries": {
      "neutral": { "offset": 0, "size": 4320 },
      "happy":   { "offset": 4320, "size": 4512 }
    }
  }
  ```
- **条目**：以情绪名（`neutral`、`happy`、`laughing`...）作为键供 LVGL `EmojiCollection` 使用，或以板级期望的文件名（`happy.eaf`、`sad.eaf`...）作为键，供 `esp-hi` 等调用 `Assets::GetAssetData("happy.eaf", ...)` 的板子透明查找。

#### 4. `skin`

存放自定义浅色/深色配色及可选背景图（命名为 `skin` 与现有 `assets.cc` / 资源生成器术语保持一致，避免与聚合了 `font` + `emoji` + `skin` 的 `LvglTheme` 产生歧义）。使用内置默认主题时不写入该 Bundle（占 0 块）。

- **JSON 头示例**：
  ```json
  {
    "meta": {
      "light": {
        "text_color": "#000000",
        "background_color": "#FFFFFF"
      },
      "dark": {
        "text_color": "#FFFFFF",
        "background_color": "#121212"
      }
    },
    "entries": {
      "light_bg.cbin": { "offset": 0, "size": 65536 },
      "dark_bg.cbin":  { "offset": 65536, "size": 65536 }
    }
  }
  ```
- **条目**（均可选）：`light_bg.cbin` / `dark_bg.cbin` → `LvglCBinImage(ptr)`。

#### 未来保留槽位（Phase 2 不实现）

- `extra`：为未来可能携带非表情类板级私有文件的板子预留（`esp-hi` 的 `.eaf` 动画直接归入 `emoji`），Phase 2 零代码。
- `sound`：为未来自定义 OGG 提示音 Bundle 预留，Phase 2 零代码。

---

## 5. NVS 配置 Schema 与优先级

可变用户配置从 `assets` 分区迁入 NVS。由于 NVS 键属于持久化 API（见 `AGENTS.md`），Schema 从第一版起即显式携带版本号。

### 5.1 `xiaozhi_wake` 命名空间

- **命名空间**：`"xiaozhi_wake"`（12 字符，符合 ESP-IDF 15 字符上限）。
- **键名**：`"config"`（UTF-8 JSON 字符串，通常 150–400 字节，在标准 16 KiB `nvs` 分区中占比极小）。
- **Schema（`v = 1`）**：
  ```json
  {
    "v": 1,
    "language_mode": "zh",
    "sensitivity_offset": 0.0,
    "enable_fuzzy": true,
    "min_pcm_peak": 250,
    "keywords": [
      { "text": "你好小智", "tokens": [224, 134, 349, 396] },
      { "text": "小美同学", "tokens": [349, 198, 319, 360], "threshold": 0.55 }
    ]
  }
  ```
  - 除 `"v"` 和 `"keywords"` 外其余字段均可选，缺省时沿用 `xz_wake_default_config()` 标定默认值。
  - 删除 `"config"` 键即可一键恢复 `wake` 中的出厂默认唤醒词。

### 5.2 配置解析优先级

`XiaozhiWake::ParseAssetsConfig()` 解析配置时遵循如下顺序：

1. **模型权重**：优先从 BundleFS `wake`（`model.xzwk`）加载；若运行在旧 `assets.bin` 回退模式下，则按旧逻辑从 `index.json` 指定文件名加载。
2. **唤醒词与灵敏度参数**：
   1. **NVS `xiaozhi_wake/config`**（最高优先级——用户通过 USB 工具、配网或未来 MCP 自定义）。
   2. **`wake` Bundle 自带 `meta.defaults`**（随模型打包的出厂默认词表，保证烧录后免写 NVS 即可唤醒）。
   3. **旧版 `index.json` 的 `xiaozhi_wake` 段**（当分区为旧 `assets.bin` 时）。
   4. **固件内置默认**（如有）。

### 5.3 `display` 命名空间

复用现有 `"display"` 命名空间（背光与浅色/深色主题已在其中）：

- **键名**：`"hide_subtitle"`（`bool` / `u8`，默认 `false`）。
- 在 `BundleFsStrategy` 下，`display->SetHideSubtitle()` 改从 `Settings("display").GetBool("hide_subtitle", false)` 读取。

---

## 6. 固件接入与生命周期（`xiaozhi-esp32`）

### 6.1 启动自动识别与策略选择

沿用 [main/assets.h](file:///Users/terrence/Downloads/workspace/xiaozhi-esp32/main/assets.h) / [main/assets.cc](file:///Users/terrence/Downloads/workspace/xiaozhi-esp32/main/assets.cc) 的 `AssetStrategy` 策略模式：

```mermaid
flowchart LR
    Start["Assets::InitializePartition()"] --> HaveLvgl{"HAVE_LVGL?"}
    HaveLvgl -- 否 --> Emote["EmoteStrategy<br/>（保持不变）"]
    HaveLvgl -- 是 --> Probe["探测 Bank 头 MPBUNDLE 后 Mount()"]
    Probe -- "BUNDLEFS_OK" --> BFS["BundleFsStrategy<br/>（无 index.json）"]
    Probe -- "非 BundleFS / 空白" --> Legacy["LvglStrategy<br/>（旧 assets.bin + index.json）"]
```

- **非 LVGL（`EmoteStrategy`）**：完全不变，继续由 `EmoteDisplay::MountAssets()` 处理。
- **LVGL / 无屏板子**：
  1. 先读取 4 个 Bank 起始的 64 字节头检查是否含 `"MPBUNDLE"` 魔数。
  2. **空白分区保护**：`BundleFs::Mount()` 对全 `0xFF` 的空白分区会自动格式化为 generation 1。通过先检查魔数再决定是否调用 `Mount()`，确保空白出厂分区不会在开机时被意外写入 Flash，并保持现有 `partition_valid_ = false` 行为。
  3. 对旧 `assets.bin`，探测耗时 < 1 ms 且不触发 32 KiB 内存分配，立即回退到 `LvglStrategy`。

### 6.2 按 Bundle 懒映射（对 C3 MMU 友好）

不同于 `LvglStrategy` 整包映射，`BundleFsStrategy` 只对实际存在且当前板子需要的 Bundle 调用 `BundleFs::Map()`，并托管其 `bundlefs_mapping_t` 句柄直至 `UnApplyPartition()` 或替换：

| 板子形态 | 启动映射的 Bundle | 典型 MMU 页占用（64 KiB/页） |
| --- | --- | --- |
| 无屏 ESP32-C3（如无屏 `xmini-c3`） | 仅 `wake` | **3 页（192 KiB）** |
| 带屏 ESP32-C3 | `wake` + `font` + `emoji` | **~9–11 页（576–704 KiB）** |
| 带屏 ESP32-S3 + 自定义皮肤 | `wake` + `font` + `emoji` + `skin` | **~16–20 页（1.0–1.25 MiB）** |

### 6.3 兼容性矩阵

| 固件版本 | `assets` 分区内容 | 行为 |
| --- | --- | --- |
| 旧固件（`<= 2.7.0`） | 旧 `assets.bin` | 正常（无改动） |
| 新固件 | 旧 `assets.bin` | 自动回退 `LvglStrategy`；可选支持 NVS 覆盖 `xiaozhi_wake` |
| 新固件 | BundleFS v3 | 走 `BundleFsStrategy`（无 `index.json`，通用 `Bundle` + NVS） |
| 新固件 | 全空白（`0xFF`） | `partition_valid_ = false`，使用内置字体/表情，不意外写 Flash |
| 新固件 + 旧 OTA（`self.assets.set_download_url`） | 任意 | 下载整包 `assets.bin` 并重新初始化为 `LvglStrategy` |
| 新固件 + 单 Bundle 更新（USB 或未来 OTA） | BundleFS v3 | 单 Bundle 就地替换（写时复制或先删后写）+ SHA-256 校验 |

### 6.4 范围边界：Phase 2 固件侧只读

Phase 2 中 `BundleFsStrategy` 刻意保持**只读**（`Mount` + `Map` + `Apply`）；单 Bundle 替换在 Phase 3 通过浏览器 Web Serial（`esptool-js`）离线完成，现有 `Assets::Download()` 继续原样兼容老整包 OTA。

后续 Phase 4 引入设备端单 Bundle 在线更新（`UpdateBundle()`）时，须限定在 `kDeviceStateUpgrading` 状态下执行，并在替换前停止唤醒检测 / 释放 UI 指针引用（或 `Commit()` 后直接重启生效）。

---

## 7. 构建链路与浏览器 Web Serial 设备管理

### 7.1 构建脚本与离线打包

提供纯 Python 实现的通用 `Bundle` + BundleFS v3 镜像打包工具（放在 `78/bundlefs/tools/` 复用，并接入 [scripts/build_default_assets.py](file:///Users/terrence/Downloads/workspace/xiaozhi-esp32/scripts/build_default_assets.py)）：

- 支持 `--format legacy`（现有 `assets.bin` + `index.json`）与 `--format bundlefs`（生成含 `wake` / `font` / `emoji` / `skin` 及可选 `extra` 的 BundleFS v3 镜像）。
- 传入 `--partition_size`（或从 `--max_size` / 分区表读取），因为 BundleFS v3 会在 Catalog 头记录并校验完整分区大小。
- **稀疏裁剪输出**：镜像文件截断到最后一个已用数据块末尾（烧录时无需刷写尾部全 `0xFF` 空间），同时 Catalog 头仍记录真实 `partition_size`。
- 在 `scripts/tests/` 中增加跨语言单元测试：用 Python 生成 Bundle 和 BundleFS 镜像，并由真实的 C++ `BundleFs` + 通用 `Bundle` 解析器（ASan/UBSan）挂载校验。

### 7.2 浏览器 Web Serial 设备管理

有了 BundleFS + NVS，基于 `esptool-js` 的浏览器 Web Serial 工具可直接作为统一的 **USB 设备工作台**，且**无需在固件中另造一套串口自定义协议**：

1. **连接并识别设备**（经 `esptool-js` Bootloader Stub，约 1 秒）：
   - 读取芯片型号（`ESP32-C3`/`S3`/`P4`）、MAC 地址与 Flash 容量；
   - 读取分区表（`0x8000`，3 KiB），定位 `nvs`、`otadata`、`ota_0`/`factory`、`assets` 的精确偏移与大小；
   - 读取当前 app 槽位的 `esp_app_desc_t`（固件版本、编译时间、IDF 版本）；
   - 读取 `nvs` 分区（16 KiB），解析已存 Wi-Fi、`xiaozhi_wake` 唤醒词配置及 `display` 设置；
   - 读取 `assets` 元数据区（最多 64 KiB），识别分区是 **BundleFS v3**、**旧 `assets.bin`** 还是 **空白**，列出已有 Bundle 名称、大小、SHA-256 及剩余块数。
2. **秒级精准写入**：
   - **改唤醒词 / 调灵敏度**（`wake` 已是 `.xzwk` 时）：仅改写 `nvs` 中 `xiaozhi_wake/config` 并回刷 16 KiB（**~0.5 秒**）；
   - **USB Wi-Fi 配网**：仅改写 `nvs` 的 `wifi` 命名空间（**~0.5 秒**）；
   - **换 `wake` / `font` / `emoji` / `skin`**：浏览器端 TypeScript 根据已读出的 BundleFS Catalog 分配空闲块，**只刷写该 Bundle 的新 64 KiB 数据块 + 下一个 16 KiB Catalog Bank**（**2–5 秒**）；
   - **旧设备一键升级分区格式**：可将旧 `assets.bin` 设备一键迁移为 BundleFS v3；
   - **刷写/升级固件**：将缓存的 `xiaozhi.bin` 写入 app 槽位，完全保留 `nvs` 与 `assets`。

---

## 8. 分阶段实施与验证计划

| 阶段 | 交付内容 | 验证方式 |
| --- | --- | --- |
| **Phase 1：`78/bundlefs` 通用化发布（`v0.3.0`）** | 在 `78/bundlefs` 中新增 SafeTensors 风格通用 `Bundle` 解析器与 Python 打包工具，原 `bundle_reader.c` 保留为兼容特例；连同无 PSRAM + 低 SRAM + `entry_capacity` 改动一起发布 `v0.3.0` 到 GitHub 与乐鑫组件仓库。 | 3 模式 ASan/UBSan 主机测试 + BundleFS 与旧读取器全量回归 + ESP-IDF v6.0.2 C3/S3 交叉编译。 |
| **Phase 2：`xiaozhi-esp32` 固件与打包脚本** | 实现 `BundleFsStrategy`（含空白/旧分区安全自动识别）、`XiaozhiWake` NVS 配置优先、`display/hide_subtitle`，以及 `build_default_assets.py --format bundlefs`。 | 主机单测（Python↔C++ `Bundle` 与 `BundleFS` 互通）；在已接入的 **XMini-C3**（无 PSRAM，1 MB `assets`）和 **AtomS3R**（PSRAM，8 MB `assets`）上实测旧包回退、BundleFS 启动、NVS 覆盖唤醒词与剩余 SRAM 水位。 |
| **Phase 3：Web 工具链与 USB 设备管理** | 共享 TypeScript 版 `Bundle` + BundleFS v3 + NVS 编解码；浏览器 Web Serial 设备管理流程；`xiaozhi-assets-generator` 支持输出单个 `.bundle` 文件与 BundleFS 镜像。 | 在真实 C3 和 S3 开发板上跑通浏览器 Web Serial 全流程（识别、配网、改唤醒词、单 Bundle 替换、刷固件）。 |
| **Phase 4：在线增量更新（可选）** | 增加单 Bundle HTTP 更新（`Assets::UpdateBundle`）以及通过 MCP 远程修改唤醒词 NVS 或单 Bundle OTA。 | WebSocket 与 MQTT 双通道 OTA/MCP 联调测试。 |

---

## 9. 已确认的设计决策

1. **全平台统一 `entry_capacity = 16`**：小智 `assets` 分区统一使用 `16`（最多容纳 16 个 Bundle，Catalog 常驻统一为 ~2.0–2.2 KB；`Mount()` 仍自动兼容 Flash 上任意 `entry_capacity`）。
2. **旧 `assets.bin` 同样支持 NVS 覆盖唤醒词**：NVS `xiaozhi_wake/config` 在 BundleFS 和旧 `assets.bin` 模式下均优先覆盖，无需先迁移分区即可通过 NVS/USB 改唤醒词。
3. **默认构建格式**：`main/CMakeLists.txt` 对 `assets` 分区 ≥ 2 MB 且非 emote 样式的 `CONFIG_FLASH_DEFAULT_ASSETS` 构建默认启用 `--format bundlefs`；紧凑的 1 MB 4MB-Flash 布局（`partitions/v2/4m.csv`）与 emote 板子保留旧版 `assets.bin`，同时 `scripts/build_default_assets.py --format` 仍支持显式指定。
4. **PSRAM 板子将 `BundleFs` 对象本体放入 PSRAM**：在 `CONFIG_SPIRAM` 目标上将 `BundleFs` + `PartitionBlockStorage` 分配在 PSRAM，内部 SRAM 增量接近 0。
5. **Phase 2 保持极简边界**：固件侧 `BundleFsStrategy` 仅做只读挂载；不实现 `extra` / `sound` 槽位代码；`wake` 统一使用通用 `Bundle` v1（去掉裸 `.xzwk` 特殊分支）。
