# jiuchuan-s3 · 九川科技小智 AI 音箱

基于 ESP32-S3 的小智 AI 音箱板卡（`CONFIG_BOARD_TYPE_JIUCHUAN`），板载 TF 卡座、GC9301 显示屏、I2S 音频与电源管理。

---

## 🔌 TF 卡引脚（SDIO 1-bit 模式）

卡座共 9 个脚位，编号从右向左为 1–9，其中与 SDIO 相关的是 1–8 脚：

| 脚位 | 名称 | 连接 | 说明 |
| --- | --- | --- | --- |
| 1 | DAT2 | NC | 1-bit 模式未使用 |
| 2 | CD/DAT3 | NC | 卡检测与数据线 3 均未使用 |
| 3 | CMD | IO48 | 命令线。命令由控制器发往 TF 卡，应答由卡返回控制器 |
| 4 | VDD | 3.3 V | 供电 |
| 5 | CLK | IO47 | 时钟，由主机产生，用于同步数据通信，频率 0–25 MHz |
| 6 | VSS | GND | 地 |
| 7 | DAT0 | IO21 | 数据线，与主机双向通信 |
| 8 | DAT1 | NC | 1-bit 模式未使用 |

硬件要点：

- 工作于 **1 位 SDIO**，只用 CLK / CMD / DAT0 三根信号线，没有 SPI 的 MOSI / MISO / CS，因此**不能用 SDSPI 驱动**。
- CMD 与所有 DAT 数据线必须上拉（10–90 kΩ）至 3.3 V。板上若无外部上拉，驱动里已打开 `SDMMC_SLOT_FLAG_INTERNAL_PULLUP`，但内部上拉偏弱，仅作兜底。

---

## 🛠️ 编译指南

**开发环境**：ESP-IDF **v6.1**（项目最低要求 v6.0.1，5.x 已不再支持）

### 编译步骤

> ⚠️ 若编译时访问在线组件库失败，可切换加速器状态，或修改 `main/idf_component.yml` 换用国内镜像源。

1. 使用 VSCode 打开项目文件夹；
2. 清除工程（Clean Project）；
3. 设置 ESP-IDF 版本为 `v6.1`；
4. 点击 VSCode 右下角提示，生成 `compile_commands.json`；
5. 设置目标设备为 `esp32s3`；
6. 打开 **SDK Configuration Editor**，设置 **Board Type** 为 `Jiuchuan ESP32-S3 (九川智能)`；
7. **确认 FATFS 的字符编码配置**（见下方「文件系统编码配置」，缺了会导致中文文件名显示成 `____~1`）；
8. 保存配置并开始编译。

### 文件系统编码配置（中文文件名必需）

板卡的 TF 卡驱动依赖以下配置，已写入根目录的 `sdkconfig.defaults`：

```ini
CONFIG_FATFS_LFN_HEAP=y            # 开启长文件名，缓冲区从堆分配
CONFIG_FATFS_MAX_LFN=255           # 长文件名最大长度（默认值）
CONFIG_FATFS_API_ENCODING_UTF_8=y  # FATFS API 输入/输出使用 UTF-8
```

菜单路径：

```
Component config → FAT Filesystem support
  ├─ Long filename support          → Long filename buffer in heap
  ├─ Maximum long filename length   → 255
  └─ API character encoding         → API uses UTF-8 encoding
```

`OEM Code Page` 保持默认的 `437` 即可，UTF-8 模式下它只影响磁盘上 8.3 短名的生成，不影响长文件名显示。

**为什么必须改**：ESP-IDF 默认是 `API_ENCODING_ANSI_OEM` + `CODEPAGE 437`。cp437 里没有任何汉字，`get_fileinfo()` 把磁盘上的 UTF-16 长名转成 API 编码时，遇到第一个汉字就转换失败返回 0，于是**整条长文件名被丢弃**，回退到 8.3 短名。串口就会看到：

```
W (619) JiuchuanDevBoard: TF 卡目录：["____~1/","_____~1/","___~1/"]
```

`~1 / ~2 / ~3` 是短名去重后缀——只要看到这个后缀，就说明拿到的是短名而不是长名。改成 UTF-8 后同样一次列目录输出的是 `["音乐/","录音/"]`。

⚠️ 不要用 `CODEPAGE 936`（GBK）来"修"这个问题：它能让转换成功，但输出是 GBK 字节流，串口日志和 JSON 按 UTF-8 解析依然是乱码。

⚠️ 修改这三个选项会刷新 `build/config/sdkconfig.h`，导致**接近全量的重新编译**，属正常现象。

---

## 🔥 烧录步骤

1. 使用数据线连接电脑与音箱；
2. 关闭设备电源后，长按电源键不松手；
3. 在烧录工具中选择对应的串口（COM Port）；
4. 点击烧录按钮，选择 UART 模式；
5. 烧录完成前请勿松开电源键。

---

## 💾 TF 卡读写

驱动封装在 `sd_card.h` / `sd_card.cc`，走 **SDMMC 外设 + GPIO 矩阵（`SDMMC_HOST_SLOT_0`）** 的 1-bit 模式，不占用显示屏那组 SPI 总线。挂载点固定为 `/sdcard`，挂载后可直接用 `fopen / fread / fwrite` 或 POSIX 接口访问。

### 接口一览

| 接口 | 说明 |
| --- | --- |
| `Init()` | 初始化 SDMMC 并挂载 FAT；没插卡返回 `false`，不阻塞开机 |
| `DeInit()` | 卸载并释放外设，析构时自动调用 |
| `IsMounted()` | 是否已挂载 |
| `Open(path, mode)` | 打开文件，语义同 `fopen`；`w` / `a` 模式下父目录不存在会自动递归创建 |
| `Read(file, buf, cap, size)` | 流式读。返回 `false` 表示读错误；`size == 0` 表示已到文件末尾 |
| `Write(file, buf, size)` | 写入，返回是否写满 |
| `Close(file)` | 关闭文件 |
| `Mkdir(path)` | 递归创建目录，已存在不报错 |
| `Exists(path)` | 文件或目录是否存在 |
| `ListDir(path, json, cap, count, index)` | 分页列目录，返回 `true` 表示还有下一页；条目名以 `/` 结尾表示目录 |

### 使用示例

板卡构造函数里已经调用过 `Init()`，业务代码直接使用 `sd_card_` 成员：

```cpp
// 写（父目录 /log 会自动创建）
FILE* fp = sd_card_.Open("/log/boot.txt", "w");
if (fp != nullptr) {
    const char* text = "hello xiaozhi\n";
    sd_card_.Write(fp, text, strlen(text));
    sd_card_.Close(fp);
}

// 读（流式，注意 size == 0 才是读完）
fp = sd_card_.Open("/log/boot.txt", "r");
if (fp != nullptr) {
    char buf[128];
    size_t n = 0;
    while (sd_card_.Read(fp, buf, sizeof(buf), n) && n > 0) {
        ESP_LOGI(TAG, "read %u bytes", (unsigned)n);
    }
    sd_card_.Close(fp);
}

// 列目录（中文名需配合 UTF-8 编码配置）
std::string json;
size_t count = 0;
bool more = sd_card_.ListDir("/", json, 512, count, 0);
ESP_LOGI(TAG, "count=%u more=%d %s", (unsigned)count, more, json.c_str());
```

### 注意事项

- `sd_card.cc` 是新增文件，而 `main/CMakeLists.txt` 用 `file(GLOB)` 收集板卡源码，**新增文件后必须重新 configure**（`idf.py reconfigure`，或删掉 `build/` 重来），否则链接期报 `undefined reference to SdCard::...`。
- 卡座**没有 CD（插拔检测）脚**：只有 `Init()` 时插着卡才能挂载；开机后再插卡需先 `DeInit()` 再 `Init()`。
- 1-bit 模式理论带宽约 12.5 MB/s，实测受卡与走线影响通常 3–6 MB/s，不要在音频收发任务里做整文件读写。
- 传入的中文路径必须是 **UTF-8** 字节串（源文件按 UTF-8 保存即可），与上面的 `API_ENCODING_UTF_8` 配置对应。

### 排错

| 现象 | 处理 |
| --- | --- |
| 挂载报 `ESP_ERR_TIMEOUT` / 读写出错 | 先把 `host.max_freq_khz` 改成 `SDMMC_FREQ_PROBING`（400 kHz，`sd_card.cc` 内有注释行），能挂上即为信号完整性问题 |
| 降频后仍失败 | 检查 IO47 / IO48 / IO21 是否有 10 kΩ 外部上拉；确认卡是 FAT16 / FAT32。本项目未启用 exFAT，exFAT 卡会报 `FR_NO_FILESYSTEM`，需在电脑上重新格式化为 FAT32 |
| 目录名显示成 `____~1/` | FATFS 编码配置未生效，按「文件系统编码配置」检查并把 `CONFIG_FATFS_API_ENCODING_UTF_8=y` 写进 `sdkconfig.defaults` 后重新编译 |
| 中文名读写失败但英文正常 | 同上，编码未切到 UTF-8 |
