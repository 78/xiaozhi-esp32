# jiuchuan-s3 · 九川科技小智 AI 音箱



##  TF 卡引脚（SDIO 1-bit 模式）

卡座共 9 个脚位，编号从右向左为 1–9，其中与 SDIO 相关的是 1–8 脚：

| 脚位 | 名称 | 连接 | 说明 |
| :-: | :-: | :-: | --- |
| 1 | DAT2 | NC | 1-bit 模式未使用 |
| 2 | CD/DAT3 | NC | 卡检测与数据线 3 均未使用 |
| 3 | **CMD** | IO48 | 命令线。命令由控制器发往 TF 卡，应答由卡返回控制器 |
| 4 | VDD | 3.3 V | 供电 |
| 5 | **CLK** | IO47 | 时钟，由主机产生，用于同步数据通信，频率 0–25 MHz |
| 6 | VSS | GND | 地 |
| 7 | **DAT0** | IO21 | 数据线，与主机双向通信 |
| 8 | DAT1 | NC | 1-bit 模式未使用 |

硬件要点：

- 工作于 **1 位 SDIO**，只用 CLK / CMD / DAT0 三根信号线，没有 SPI 的 MOSI / MISO / CS，因此**不能用 SDSPI 驱动**。
- CMD 与所有 DAT 数据线必须上拉（10–90 kΩ）至 3.3 V。JiuChuan-S3测试时不启用内部上拉可正常工具，**推测**应当是有外部上拉
- **适配注意**：如果代码移植到其他板，注意是否有外部上拉，无上拉则需将`sd_card.h`中`CONFIG_ENABLE_INTERNAL_PULLUP`配置为`y`。

---

## 文件系统编码配置（中文文件名必需）

- JiuChuan-S3 的 TF 卡驱动**默认启用 UTF-8 编码**，通过`config.json`中`sdkconfig_append`进行设置，若需取消，请删除。

---

##  TF 卡读写

驱动封装在 `sd_card.h` / `sd_card.cc`，走 **SDMMC 外设 + GPIO 矩阵（`SDMMC_HOST_SLOT_0`）** 的 1-bit 模式。挂载点固定为 `/sdcard`，挂载后建议通过API访问，也可直接用 `fopen / fread / fwrite` 或 POSIX 接口访问。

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
| `ListDir(path, json, cap, count, index)` | 分页列目录，返回 `true` 表示还有下一页；目录名以 `/` 结尾表示目录 |

### 使用示例

板卡构造函数里已经调用过 `Init()`，业务代码直接使用 `sd_card_` 成员：

```cpp
// 写（父目录 /log 会自动创建）
FILE* fp = sd_card_.Open("/log/boot.txt", "w");		// 内部自动转换为真实路径/sdcard/log/boot.txt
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

- 卡座**没有 CD（插拔检测）脚**：只有 `Init()` 时插着卡才能挂载；开机后再插卡需先 `DeInit()` 再 `Init()`。
- 传入的中文路径必须是 **UTF-8** 字节串（源文件按 UTF-8 保存即可）。
