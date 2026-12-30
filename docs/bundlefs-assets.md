# Modular Assets on BundleFS (Design Proposal)

[简体中文](bundlefs-assets_zh.md)

Status: **Approved**  
Scope: `xiaozhi-esp32` firmware, `78/bundlefs`, `scripts/build_default_assets.py`, `xiaozhi-assets-generator`, and browser-based Web Serial flashing/management tools.

---

## 1. Motivation & Goals

The current `assets` partition uses a flat, monolithic container (`assets.bin`) with a central `index.json` manifest (see [custom-assets.md](custom-assets.md)). While simple for whole-partition flashing, it creates four structural bottlenecks as XiaoZhi adds custom wake words (`xiaozhi-wake`), modular UI assets, and browser-based USB device management:

1. **All-or-nothing updates**: Changing a single wake-word phrase, swapping a font, or replacing an emoji pack requires regenerating and reflashing the entire `assets.bin` partition.
2. **Conflated `index.json` responsibilities**: `index.json` mixes static file indirection (`text_font`), tightly coupled binary metadata (`text_font_meta`), and mutable user configuration (`xiaozhi_wake` keywords, `hide_subtitle`). Replacing one file risks going out of sync with `index.json`.
3. **Weak integrity & alignment**: `assets.bin` uses a 16-bit additive checksum and prepends a 2-byte `'Z','Z'` magic before every file, breaking 4-byte and 16-byte alignment required for optimal SIMD/PIE XIP `mmap` access (`.xzwk` and `srmodels.bin`).
4. **Whole-partition MMU mapping**: Mapping the entire `assets.bin` payload consumes MMU data pages even for modules a board does not use—particularly tight on ESP32-C3.

### Goals

- **Unified two-layer vocabulary (`BundleFS` + `Bundle`)**: Store self-describing **Bundles** (`wake`, `font`, `emoji`, `skin`) inside a **BundleFS v3** volume on the existing `assets` partition, each with SHA-256 verification and zero-copy XIP `mmap`.
- **Generic reusable `78/bundlefs` component**: Elevate a SafeTensors-style generic **Bundle** format into `78/bundlefs` alongside `BundleFS`, keeping the existing specialized application reader (`bundle_reader.c`) as an optional backward-compatible profile (0 B linked when unused).
- **Eliminate `index.json` in the new format**: Replace file pointers with fixed Bundle names, embed resource metadata inside each Bundle's JSON header, and move mutable user settings (`xiaozhi_wake` keywords/tuning, `hide_subtitle`) into **NVS**.
- **True 16-byte alignment for XIP models**: Combine BundleFS's 64 KiB page-aligned mappings with space-padded JSON headers and 16-byte aligned binary entries.
- **No-PSRAM ESP32-C3 support**: Keep resident internal SRAM overhead under **~4 KB** on no-PSRAM chips, and map only the Bundles actually present/used.
- **Zero-breakage migration**: Auto-detect BundleFS vs legacy `assets.bin` at boot; keep existing partition tables (`partitions/v2/*.csv`), legacy OTA `assets.bin` downloads, and `EmoteStrategy` (`esp_emote_gfx`) working unchanged.
- **Enable Web Serial device management**: Allow browser-based Web Serial tools (`esptool-js`) to inspect a connected board and update Wi-Fi, wake words, individual Bundles, or firmware in seconds without recompiling.

### Non-Goals

- Changing any existing partition table offsets or sizes.
- Migrating `esp_emote_gfx` (`EmoteStrategy`) away from its internal `esp_mmap_assets` loader in this phase.
- Introducing a general-purpose POSIX filesystem (`LittleFS`/`FATFS`) for `assets` (they cannot XIP-`mmap` non-contiguous blocks into a single linear address range).

---

## 2. Architecture Overview: Only Two Concepts (`BundleFS` & `Bundle`)

Legacy `index.json` existed solely because `assets.bin` had neither independent file boundaries nor self-describing files. On **BundleFS**, the architecture simplifies to two concepts—**`BundleFS`** (the partition filesystem) storing self-describing **`Bundle`** files—while separating the three roles that legacy `index.json` conflated:

| Legacy `index.json` Content | Legacy Role | New Home |
| --- | --- | --- |
| File pointers (`srmodels`, `text_font`, `xiaozhi_wake.model`, `emoji_collection[].file`, `background_image`) | Indirection from role to flat filename | **Fixed BundleFS file names** (`wake`, `font`, `emoji`, `skin`) |
| Resource metadata (`text_font_meta`, emoji name mapping, light/dark skin colors) | Sidecar metadata detached from binary | **Embedded in each Bundle's JSON header** — updated atomically with its binary entries |
| Mutable user settings (`xiaozhi_wake` keywords/sensitivity, `hide_subtitle`) | Runtime preferences frozen inside static image | **NVS (`Settings`)** — millisecond partial updates without touching `assets` flash or burning a 64 KiB block |

Removing `index.json` saves an entire **64 KiB Flash data block** (6.7% of a 1 MiB ESP32-C3 `assets` partition) and eliminates cross-file desynchronization.

```mermaid
flowchart TD
    subgraph Flash["Device Flash (Existing v2 Partition Table)"]
        NVS["nvs partition (16 KB+)<br/>wifi / display / xiaozhi_wake"]
        ASSETS["assets partition (1–16 MB)<br/>BundleFS v3 (64 KiB blocks, SHA-256)"]
        ASSETS --> M1["wake (Bundle: model + defaults)"]
        ASSETS --> M2["font (Bundle: meta + cbin)"]
        ASSETS --> M3["emoji (Bundle: packed icons)"]
        ASSETS --> M4["skin (Bundle: colors + bg cbin)"]
    end

    subgraph Firmware["xiaozhi-esp32 Firmware"]
        AF["Assets Facade (auto-detect at boot)"]
        BFS["BundleFsStrategy (new)"]
        LEG["LvglStrategy (legacy assets.bin fallback)"]
        EMO["EmoteStrategy (unchanged)"]
        AF --> BFS
        AF --> LEG
        AF --> EMO
        BFS --> ASSETS
    end

    subgraph Consumers["Runtime Consumers"]
        AUD["AudioService / XiaozhiWake / EspWakeNet"]
        DSP["Display / LvglTheme / Glyph Push"]
    end

    NVS --> AUD
    NVS --> DSP
    BFS --> AUD
    BFS --> DSP
    LEG --> AUD
    LEG --> DSP

    WB["Web Serial Browser Tool / Future OTA"] -. "Patch NVS (0.5 s) or<br/>Replace 1 Bundle (2–5 s)" .-> Flash
```

---

## 3. Storage Layer: BundleFS v3 on the `assets` Partition

### 3.1 Partition Compatibility & Geometry

BundleFS mounts directly on the existing `assets` partition (`ESP_PARTITION_TYPE_DATA`, label `"assets"`). No partition table changes are needed.

- **Data block size**: `64 KiB` (`SPI_FLASH_MMU_PAGE_SIZE`, required for ESP32 XIP `spi_flash_mmap_pages()` on all 4 MB+ boards; BundleFS v3 records `data_block_size` self-describingly so future targets with different MMU page sizes adapt automatically).
- **Metadata area**: `64 KiB` at offset `0` (`4 × 16 KiB` rotating catalog banks, each with CRC-32 + trailing commit marker).
- **Entry capacity**: Configurable at `Format()` time via `BundleFs(storage, 0, entry_capacity)` and stored self-describingly in the v3 catalog header (`header.entry_capacity`). `Mount()` always adopts the on-flash capacity.

| Partition Table | `assets` Size | Usable Data Blocks (64 KiB) | Typical Layout Budget | Replacement Mode |
| --- | --- | --- | --- | --- |
| `partitions/v2/4m.csv` | 1 MiB (`0x100000`) | **15 blocks (960 KiB)** | `wake` tiny (3) + `font` (4–6) + `emoji` (2–3) = 9–12 blocks (3–6 free) | Copy-on-Write for small Bundles; **delete-first** when `free_blocks < new_blocks` |
| `partitions/v2/8m.csv` | 2 MiB | **31 blocks (1,984 KiB)** | `wake` small (8) + `font` (6) + `emoji` (4) + `skin` (2) = 20 blocks (11 free) | Copy-on-Write for all standard Bundles |
| `partitions/v2/16m_c3.csv` | 4,000 KiB | **61 blocks (3,904 KiB)** | Ample room for full fonts, emojis, skins, and Copy-on-Write headroom | Atomic Copy-on-Write |
| `partitions/v2/16m.csv` | 8 MiB | **127 blocks (8,128 KiB)** | Ample room for WakeNet/MultiNet/small `.xzwk`, large fonts, animated emojis | Atomic Copy-on-Write |
| `partitions/v2/32m.csv` | 16 MiB | **255 blocks (16,320 KiB)** | Ample room | Atomic Copy-on-Write |

### 3.2 Replacement Policy (Copy-on-Write vs Delete-First)

BundleFS's default `BeginReplace()` keeps the old committed file intact until `Commit()` succeeds (power-loss-safe Copy-on-Write), requiring `free_blocks >= new_file_blocks`.

- When `free_blocks >= new_blocks`: perform atomic **Copy-on-Write replacement** (`BeginReplace` → `Write` → `Commit`). Power loss at any point leaves the previous version intact.
- When `free_blocks < new_blocks` but `free_blocks + old_file_blocks >= new_blocks` (common on 1 MiB partitions when replacing a large font or wake model): unmount/release active references to that Bundle, call `Remove(name)`, then write the new Bundle (`BeginReplace` → `Write` → `Commit`). If power is lost mid-write, the rest of the volume remains valid and mountable; only the interrupted Bundle is missing and falls back to built-in defaults until retried.

### 3.3 Memory & Flash Budget (Compiler-Verified)

`78/bundlefs` has been adapted for no-PSRAM ESP32 targets (`!defined(CONFIG_SPIRAM)`): buffer allocations switch from `MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT` to `MALLOC_CAP_8BIT`, mapping-cache tables shrink from `64 windows / 256 leases` to `16 windows / 32 leases`, and `ScanLegacy()` peeks the 64-byte header before allocating legacy buffers (eliminating a 32 KiB mount spike on non-legacy partitions).

Measured with **ESP-IDF v6.0.2** (`-Werror=frame-larger-than=1536 -Werror=vla -Werror=alloca`):

| Metric | ESP32-C3 (No PSRAM, `entry_capacity=16`) | ESP32-S3 (`CONFIG_SPIRAM=y`, `entry_capacity=50`) |
| --- | --- | --- |
| Static `.data + .bss` (`libbundlefs.a`) | **4 B** | **4 B** |
| `sizeof(BundleFs)` | **736 B** (internal SRAM) | **5,216 B** (can live in PSRAM) |
| `sizeof(PartitionBlockStorage)` | **48 B** (internal SRAM) | **48 B** (internal SRAM) |
| `FlashPageMappingCache::State` (lazy on first `Map`) | **580 B** (internal SRAM) | **3,332 B** (PSRAM) |
| Resident `catalog_` (1–4 MiB partition) | **2,052 – 2,244 B** (internal SRAM) | **6,132 – 6,324 B** (PSRAM) |
| Per-mapped-block metadata (~12 blocks across 4 Bundles) | **~144 B** (internal SRAM) | **~144 B** (PSRAM) |
| **Total Resident Internal SRAM** | **~3.5 – 3.7 KB** | **~5.3 KB** (or **< 100 B** if `BundleFs` is PSRAM-allocated) |
| **Transient Peak During `Commit()`** | **+~8 KB** (freed on return) | **+~16 KB** (PSRAM) |
| **Transient Peak During `Apply()` JSON Parse** | **+~2 KB** (freed immediately; 0 B resident) | **+~2 KB** (freed immediately) |
| **Transient Peak During `Mount()` / Legacy Probe** | **+~2 KB** | **+~6 KB** (PSRAM) |
| Core Flash `.text` (`BundleFS` + Generic `Bundle`, excluding unused `bundle_reader.c`) | **~21 KB** | **~20.5 KB** |

For reference, an idle XMini-C3 running `xiaozhi-wake v0.2.0` has **~76.3 KB** free internal SRAM (~52.6 KB min watermark), and replacing legacy `LvglStrategy`'s `std::map<std::string, Asset>` saves ~1–2 KB, making the net resident SRAM delta on ESP32-C3 only **~2 KB**.

---

## 4. Generic `Bundle` Format (Inside `78/bundlefs`) & XiaoZhi Slots

### 4.1 Layering `78/bundlefs` as a Generic Component

`78/bundlefs` is organized into two reusable generic layers plus one backward-compatible specialized profile:

1. **Core Layer 1 — `BundleFS`**: Partition block storage, SHA-256 atomic commits, XIP MMU page mapping cache.
2. **Core Layer 2 — Generic `Bundle` (SafeTensors-style)**: Minimal, project-agnostic, self-describing, zero-copy container (~1 KB Flash parser, reuses `cJSON` already required by `78/bundlefs`). Shared by firmware, Python tools, and browser TypeScript tools.
3. **Optional Specialized Profile — Legacy `bundle_reader.c`**: Existing specialized application/font reader (`MPXBNDL`) preserved at its original header paths for full backward compatibility with existing consumers; linker garbage collection (`--gc-sections`) drops it to **0 bytes** in firmware that uses only the generic `Bundle` API.

### 4.2 Generic `Bundle` Binary Format (SafeTensors-Style v1)

Inspired by HuggingFace's **SafeTensors** (header length + UTF-8 JSON index + contiguous raw binary payload), with a **16-byte magic/version prefix** so embedded firmware can immediately distinguish a valid Bundle from raw models or corrupt flash—and without any rigid binary entry structs or filename length caps. Because **BundleFS already verifies full-file SHA-256 on commit**, no redundant inner checksum is needed.

```text
Offset 0 (64 KiB aligned via BundleFs::Map)
┌────────────────────────────────────────────────────────────────┐
│ Fixed Prefix (16 bytes, little-endian)                         │
│   magic[8]    = "BUNDLE\0\0"   (readable ASCII magic)          │
│   version     = 1              (uint16)                        │
│   flags       = 0              (uint16, reserved = 0)          │
│   header_size = N              (uint32, JSON bytes, N % 16 == 0)│
├────────────────────────────────────────────────────────────────┤
│ UTF-8 JSON Header (N bytes, right-padded with 0x20 spaces)     │
│   {                                                            │
│     "meta": { ... },                                           │
│     "entries": {                                               │
│       "font.cbin": { "offset": 0, "size": 245760 }             │
│     }                                                          │
│   }                                                            │
├────────────────────────────────────────────────────────────────┤
│ Raw Binary Data Region (starts at 16 + N, 16-byte aligned)     │
│   Each entry `offset` is relative to Data Region start         │
│   and 16-byte aligned:                                         │
│     entry_ptr = base + 16 + N + offset                         │
└────────────────────────────────────────────────────────────────┘
```

Key properties:

- **Guaranteed 16-byte alignment**: `BundleFs::Map()` returns a 64 KiB page-aligned pointer; the 16-byte prefix plus space-padded (`0x20`) JSON header ensures `16 + header_size` is 16-byte aligned; every entry `offset` is a multiple of 16. `.xzwk` and `srmodels.bin` payloads are directly SIMD/PIE-aligned in Flash.
- **Zero resident metadata RAM**: `cJSON_ParseWithLength` parses directly from the `mmap`'d Flash pointer (zero copy of the JSON text). For a 21-emoji Bundle (~1 KB JSON), temporary `cJSON` nodes peak at ~2 KB during `Apply()` and are freed immediately (`cJSON_Delete`), leaving **0 B** resident overhead.
- **Strict safety validation**: On open, the reader rejects `magic != "BUNDLE\0\0"`, `version != 1`, `header_size == 0 || header_size > 16384 || header_size % 16 != 0`, `16 + header_size > mapped_size`, or any entry with `offset % 16 != 0` or `offset + size > data_region_size` (overflow-safe).
- **Trivial inspection & tooling**: Any `.bundle` file can be inspected with `head` on desktop; encoding/decoding in Python or TypeScript takes ~30 lines (`struct` + `JSON.parse`).

### 4.3 Fixed BundleFS Slots in `xiaozhi-esp32`

XiaoZhi defines four uniform, extensionless singular slot names in BundleFS: **`wake`**, **`font`**, **`emoji`**, and **`skin`** (external files exported/imported by CLI or browser tools use the **`.bundle`** extension, e.g. `wake.bundle`, `font.bundle`, `emoji.bundle`, `skin.bundle`). Every slot is optional; absent Bundles consume **0 Flash blocks** and **0 MMU pages**.

#### 1. `wake`

Stores the speech wake-word model and optional factory default wake configuration.

- **Format**: Generic `Bundle` v1.
- **JSON Header (`xiaozhi_wake` example)**:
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
- **JSON Header (`esp_sr` WakeNet / MultiNet example)**:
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

Bundles the LVGL `.cbin` text font together with its server glyph-push metadata so the two can never drift apart.

- **JSON Header**:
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
- **Behavior**: `font.cbin` pointer goes directly to `LvglCBinFont(ptr)`. If `meta` is valid and `meta.bpp == text_font->bpp()`, populates `Assets::text_font_capability_` for server glyph push; otherwise disables glyph push safely.

#### 3. `emoji`

Packs all emoji graphics into a **single** Bundle so 20+ small icons share contiguous 64 KiB blocks and one MMU mapping instead of wasting >1.2 MiB of Flash.

- **JSON Header**:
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
- **Entries**: Keyed by emotion name (`neutral`, `happy`, `laughing`, ...) for LVGL `EmojiCollection`, OR by board-expected filename (`happy.eaf`, `sad.eaf`, ...) for boards such as `esp-hi` that call `Assets::GetAssetData("happy.eaf", ...)`.

#### 4. `skin`

Stores custom light/dark colors and optional background images (named `skin` to match existing `assets.cc` / generator terminology and avoid ambiguity with `LvglTheme`, which aggregates `font` + `emoji` + `skin`). Omitted completely when using built-in themes.

- **JSON Header**:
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
- **Entries** (both optional): `light_bg.cbin` / `dark_bg.cbin` → `LvglCBinImage(ptr)`.

#### Future Reserved Slots (Not Implemented in Phase 2)

- `extra`: Reserved if a board ever needs non-emoji board-specific files (`esp-hi`'s `.eaf` animations go directly in `emoji`). Zero code in Phase 2.
- `sound`: Reserved for future customizable OGG prompt/chime Bundles. Zero code in Phase 2.

---

## 5. NVS Configuration Schema & Precedence

Mutable user preferences move out of the `assets` partition into NVS. Because NVS keys are persistent API (`AGENTS.md`), schemas carry an explicit version field.

### 5.1 `xiaozhi_wake` Namespace

- **Namespace**: `"xiaozhi_wake"` (12 chars, within ESP-IDF's 15-char limit).
- **Key**: `"config"` (UTF-8 JSON string, typically 150–400 bytes; fits comfortably inside standard 16 KiB `nvs` partitions).
- **Schema (`v = 1`)**:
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
  - All fields except `"v"` and `"keywords"` are optional and fall back to calibrated defaults from `xz_wake_default_config()`.
  - Erasing `"config"` reverts cleanly to factory defaults in `wake`.

### 5.2 Configuration Precedence

When `XiaozhiWake::ParseAssetsConfig()` resolves wake-word parameters:

1. **Model weights**: Loaded from BundleFS `wake` (`model.xzwk`), or legacy `assets.bin` via `index.json` if running in legacy fallback mode.
2. **Keywords & tuning parameters**:
   1. **NVS `xiaozhi_wake/config`** (highest priority — user customization via USB tools, provisioning, or future MCP).
   2. **`wake` Bundle `meta.defaults`** (factory default bundled with the model; enables out-of-the-box wake without writing NVS).
   3. **Legacy `index.json` `xiaozhi_wake` section** (when mounted on a legacy `assets.bin` partition).
   4. **Compiled firmware fallback** (if any).

### 5.3 `display` Namespace

The `"display"` namespace already exists (used by backlight and light/dark theme selection).

- **Key**: `"hide_subtitle"` (`bool` / `u8`, default `false`).
- On `BundleFsStrategy`, `display->SetHideSubtitle()` reads `Settings("display").GetBool("hide_subtitle", false)` instead of `index.json`.

---

## 6. Firmware Integration & Lifecycle (`xiaozhi-esp32`)

### 6.1 Auto-Detection & Strategy Selection

`Assets` keeps its `AssetStrategy` abstraction in [main/assets.h](file:///Users/terrence/Downloads/workspace/xiaozhi-esp32/main/assets.h) / [main/assets.cc](file:///Users/terrence/Downloads/workspace/xiaozhi-esp32/main/assets.cc):

```mermaid
flowchart LR
    Start["Assets::InitializePartition()"] --> HaveLvgl{"HAVE_LVGL?"}
    HaveLvgl -- No --> Emote["EmoteStrategy<br/>(unchanged)"]
    HaveLvgl -- Yes --> Probe["Peek bank headers for MPBUNDLE, then Mount()"]
    Probe -- "BUNDLEFS_OK" --> BFS["BundleFsStrategy<br/>(no index.json)"]
    Probe -- "Not BundleFS / blank" --> Legacy["LvglStrategy<br/>(legacy assets.bin + index.json)"]
```

- **No-LVGL (`EmoteStrategy`)**: Unchanged; continues delegating to `EmoteDisplay::MountAssets()`.
- **LVGL / Headless boards**:
  1. Peek the 4 catalog bank headers (64 bytes each) for `"MPBUNDLE"` before calling `BundleFs::Mount()`.
  2. **Blank-partition safeguard**: `BundleFs::Mount()` auto-formats a completely erased (`0xFF`) partition to generation 1. Peeking for `"MPBUNDLE"` first guarantees a blank factory partition is never unexpectedly written at boot and cleanly reports `partition_valid_ = false` just like today.
  3. On legacy `assets.bin`, probing finishes in < 1 ms with minimal RAM and falls back immediately to `LvglStrategy`.

### 6.2 Per-Bundle Lazy MMU Mapping

Unlike `LvglStrategy` (which maps the entire packed image), `BundleFsStrategy` maps only the Bundles actually needed and holds their `bundlefs_mapping_t` handles until `UnApplyPartition()` or Bundle replacement:

| Board Profile | Bundles Mapped at Boot | Typical MMU Pages Used (64 KiB each) |
| --- | --- | --- |
| Headless ESP32-C3 (e.g. `xmini-c3` without screen) | `wake` only | **3 pages (192 KiB)** |
| ESP32-C3 with OLED/LCD | `wake` + `font` + `emoji` | **~9–11 pages (576–704 KiB)** |
| ESP32-S3 with LCD + custom skin | `wake` + `font` + `emoji` + `skin` | **~16–20 pages (1.0–1.25 MiB)** |

### 6.3 Compatibility Matrix

| Firmware | `assets` Partition | Behavior |
| --- | --- | --- |
| Old (`<= 2.7.0`) | Legacy `assets.bin` | Works (unchanged) |
| New | Legacy `assets.bin` | Auto-fallback to `LvglStrategy`; optional NVS override for `xiaozhi_wake` |
| New | BundleFS v3 | Uses `BundleFsStrategy` (no `index.json`, generic `Bundle` files + NVS) |
| New | Blank (`0xFF`) | `partition_valid_ = false`, runs with built-in font/emojis (no unexpected Flash write) |
| New + Legacy OTA (`self.assets.set_download_url`) | Either | Downloads whole `assets.bin` and re-initializes into `LvglStrategy` |
| New + Single-Bundle Update (USB or future OTA) | BundleFS v3 | Replaces single Bundle in-place (Copy-on-Write or delete-first), verifies SHA-256 |

### 6.4 Scope Boundary: Read-Only Firmware in Phase 2

In Phase 2, `BundleFsStrategy` is intentionally **read-only** (`Mount` + `Map` + `Apply`); single-Bundle updates are performed offline via browser Web Serial (`esptool-js`) in Phase 3, and existing `Assets::Download()` continues handling legacy full-image OTA unchanged.

When on-device single-Bundle OTA (`UpdateBundle()`, Phase 4) is added later, it must execute only in `kDeviceStateUpgrading` and stop audio/UI references before unmapping and replacing a Bundle (or reboot cleanly after `Commit()`).

---

## 7. Build Pipeline & Browser Web Serial Device Management

### 7.1 Build & Offline Image Generation

Provide a pure-Python generic `Bundle` + BundleFS v3 image packer (reusable in `78/bundlefs/tools/` and called by [scripts/build_default_assets.py](file:///Users/terrence/Downloads/workspace/xiaozhi-esp32/scripts/build_default_assets.py)):

- `--format legacy` (current `assets.bin` + `index.json`) and `--format bundlefs` (BundleFS v3 partition image with `wake`, `font`, `emoji`, `skin`, optional `extra`).
- Requires `--partition_size` (or reads from `--max_size` / partition CSV) because BundleFS v3 embeds `partition_size` in its catalog header and validates it on every mount.
- Generates **sparse / trimmed output** up to the last used data block (so flashing does not waste time writing trailing `0xFF` blocks), while encoding the full `partition_size` in the catalog header.
- Host unit tests in `scripts/tests/` verify that Python-generated Bundles and BundleFS images mount and parse cleanly in the real C++ `BundleFs` + `Bundle` implementation (with ASan/UBSan).

### 7.2 Browser Web Serial Device Management

With BundleFS + NVS, browser-based `esptool-js` Web Serial tools can act as a unified **USB Device Workbench** without requiring any custom runtime serial protocol:

1. **Connect & Inspect** (~1 s via `esptool-js` bootloader stub):
   - Read chip family (`ESP32-C3`/`S3`/`P4`), MAC, and Flash size.
   - Read partition table (`0x8000`, 3 KiB) to locate exact `nvs`, `otadata`, `ota_0`/`factory`, and `assets` offsets & sizes.
   - Read active app `esp_app_desc_t` (firmware version, compile time, IDF version).
   - Read `nvs` partition (16 KiB) to decode saved Wi-Fi SSIDs, `xiaozhi_wake` keywords/tuning, and `display` settings.
   - Read `assets` metadata banks (up to 64 KiB) to identify **BundleFS v3** vs **Legacy `assets.bin`** vs **Empty**, listing installed Bundles, sizes, SHA-256 digests, and free blocks.
2. **Fast Targeted Operations**:
   - **Edit wake words / sensitivity** (when `wake` already holds `.xzwk`): Patch `xiaozhi_wake/config` in `nvs` and flash 16 KiB (~0.5 s).
   - **Wi-Fi provisioning**: Patch `wifi` namespace in `nvs` (~0.5 s).
   - **Swap `wake` / `font` / `emoji` / `skin`**: Compute block allocation against the read BundleFS catalog in TypeScript, flash **only** the new Bundle's 64 KiB data blocks + the next 16 KiB catalog bank (2–5 s).
   - **Migrate legacy device**: One-click conversion from `assets.bin` to BundleFS v3 (repacking or writing selected Bundles).
   - **Flash firmware**: Write cached `xiaozhi.bin` to the app slot without erasing `nvs` or `assets`.

---

## 8. Phased Implementation Plan

| Phase | Scope | Verification |
| --- | --- | --- |
| **Phase 1: `78/bundlefs` Generic Release (`v0.3.0`)** | Add SafeTensors-style generic `Bundle` reader + Python packer to `78/bundlefs`; keep legacy `bundle_reader.c` as an optional specialized profile; commit and publish no-PSRAM + low-SRAM + `entry_capacity` + generic `Bundle` (`v0.3.0`) to GitHub and Espressif Component Registry. | ASan/UBSan 3-mode host tests + BundleFS & legacy reader regression suite + ESP-IDF v6.0.2 C3/S3 cross-compile. |
| **Phase 2: `xiaozhi-esp32` Firmware & Packer** | Add `BundleFsStrategy` (with safe blank/legacy auto-detect), `XiaozhiWake` NVS config precedence, `display/hide_subtitle`, and `build_default_assets.py --format bundlefs`. | Host unit tests (Python↔C++ `Bundle` & `BundleFS` interop); compile & hardware-test on connected **XMini-C3** (no PSRAM, 1 MB `assets`) and **AtomS3R** (PSRAM, 8 MB `assets`) covering legacy fallback, BundleFS boot, wake-word NVS override, and free SRAM watermarks. |
| **Phase 3: Web Tooling & USB Management** | Shared TypeScript `Bundle` + BundleFS v3 + NVS codec; browser Web Serial device management workflow; update `xiaozhi-assets-generator` to output individual `.bundle` files & BundleFS images. | End-to-end browser Web Serial tests against physical C3 and S3 boards (inspect, Wi-Fi provision, NVS wake-word edit, single-Bundle swap, firmware flash). |
| **Phase 4: Online Incremental Updates (Optional)** | Add single-Bundle HTTP update (`Assets::UpdateBundle`) and MCP tools for remote wake-word NVS updates and single-Bundle OTA. | OTA/MCP integration tests on both WebSocket and MQTT transports. |

---

## 9. Confirmed Decisions

1. **Uniform `entry_capacity = 16`**: XiaoZhi `assets` partitions standardize on `entry_capacity = 16` across all targets (supports up to 16 Bundles, keeps resident catalog at ~2.0–2.2 KB everywhere; `Mount()` remains compatible with any on-flash `entry_capacity`).
2. **NVS `xiaozhi_wake` override on legacy `assets.bin`**: Enabled on both BundleFS and legacy `assets.bin` partitions, allowing immediate NVS/USB wake-word customization without requiring prior partition migration.
3. **Default build format**: `main/CMakeLists.txt` defaults `CONFIG_FLASH_DEFAULT_ASSETS` (non-emote) builds with `>= 2 MB` `assets` partitions to `--format bundlefs`; tight 1 MB 4MB-flash maps (`partitions/v2/4m.csv`) and emote boards stay on legacy `assets.bin`, while `scripts/build_default_assets.py --format` remains explicitly selectable.
4. **PSRAM placement on `CONFIG_SPIRAM` targets**: Allocate the `BundleFs` + `PartitionBlockStorage` container in PSRAM on PSRAM-equipped boards so internal SRAM overhead stays near zero.
5. **Phase 2 minimalism**: Firmware `BundleFsStrategy` is read-only (`Mount`/`Map`/`Apply`); no `extra`/`sound` slot code; `wake` always uses Generic `Bundle` v1 (no raw `.xzwk` fallback branch).
