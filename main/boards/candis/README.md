# Candis

Candis 使用 ESP32-S31、16 MiB Flash、480 × 480 ST7801N AMOLED、CST9220、ES8389 和 TG28。实测样机的启动日志报告 16 MiB PSRAM。固件标识及 OTA 名称均为 `candis`，Dock 为可选附件。板级驱动使用乐鑫组件仓库发布的 JLCLAB Candis、Candis Dock 和 TG28-ESP。[Candis BSP 与硬件资料](https://github.com/jlclab-io/candis-bsp)

## 构建

在已激活的 ESP-IDF 6.1 环境中运行以下命令。

```sh
python3 scripts/build.py --list-boards
python3 scripts/build.py candis --name candis
```

中文提示、提示音及中文唤醒模型使用官方语言选项。

```sh
python3 scripts/build.py candis --name candis --language zh-CN
```

不同板型宜使用独立的构建目录或源码副本，以便 IDF Component Manager 按板型重新求解组件。固件、资源分区以及分段写入清单位于 `build/`。更新现有设备前核对板上分区表，按 `flasher_args.json` 分段写入可保留 NVS。合并镜像覆盖各镜像之间的空隙。

现有小智 Candis 固件可从应用 CDC 自动进入 ROM 并分段更新。关闭串口监视器，将下例中的 PORT 换为实际端口。脚本会校验芯片、容量和现有分区表，核对 NVS 回读，并等待应用 CDC 重新出现。已进入 ROM 时也可传入该端口。加 `--check-only` 可只做交接与分区检查。若脚本从已核验的应用进入 ROM，写入前检查失败会复位并等待原应用返回，仍向调用方报告检查错误。手动选入 ROM 且检查失败时保留下载模式。

```sh
python3 main/boards/candis/flash.py --port PORT --build-dir build
```

需要交付分段镜像时，在同一次构建完成后生成独立烧录包。工具会核对合并镜像中的五个分段，并保留分区清单引用的原始路径。

```sh
python3 main/boards/candis/flash.py --build-dir build --package releases/candis-flash.zip
```

在烧录主机上激活 ESP-IDF 6.1 的 Python 环境，关闭串口监视器，进入解压目录。脚本使用 esptool 和 pyserial，Linux 实测版本分别为 5.5.0 和 3.5。已有相同分区布局的小智固件可用以下命令更新并保留 NVS。

```sh
sha256sum -c SHA256SUMS
python3 flash.py --port PORT --build-dir .
```

首次安装到空白 Flash，或确认要从其他分区布局迁移时，使用下面的命令。`--full` 会擦除整片 16 MiB Flash，包括 NVS 中的 Wi-Fi 配置，然后写入并校验五个分段。MicroPixel Candis 可从应用 CDC 自动进入 ROM，空白板或其他固件请先进入 ROM 下载模式。

```sh
sha256sum -c SHA256SUMS
python3 flash.py --port PORT --build-dir . --full
```

## 硬件所有权

| 资源 | 初始化入口与连接 |
| --- | --- |
| 电源和 I²C0 | BSP 管理 SCL GPIO6、SDA GPIO7 和 TG28 电源轨。板级电池任务通过 `candis_power_read_supply` 读取 VBUS、电池在位和充电状态，直接读取 TG28 电量计寄存器取得电量百分比。VBUS 和电池同时在位时，任务调用 `candis_power_ensure_default_charge`。BSP 检查充电状态、保护条件和寄存器设定，满足条件时可使用 200 mA 充电设定值。TG28 与 RX8130CE 的开漏中断经缓冲器接到 GPIO0。 |
| 电源键 PWRON | `CandisPowerKey` 独占 GPIO0 中断与 TG28 的按键中断位（按下沿、松开沿、长按）。按键不在 SoC 上，只能靠 PMU 上报；按键任务只清除自己处理的三个位，供充电策略读取的故障标志保持锁存。若其他中断源持续拉低共享线，任务每约 50 ms 读取一次按键位。长按阈值沿用 PMU 的 OTP 时序，只读不改。按下即唤醒屏幕，短按与 BOOT 等效，长按请求 PMU 关机；6 秒长按仍由 PMU 自行断电，不经过固件。 |
| 空闲省电 | `PowerSaveTimer` 以 `cpu_max_freq = -1` 运行，只做调光与关机请求，不配置 light sleep。配网页的 `sleep_mode`、`sleep_dim_min`、`sleep_off_min` 生效；供电轮询确认电池放电后才启用，USB 供电与未知状态下停用，与电量百分比是否可读无关。关机到期会再次读取 PMU，确认电池独立供电后才请求关机。调光期间唤醒词继续运行。 |
| 显示 | `bsp_display_new` 持有 ALDO1、QSPI、TE、面板及传输缓冲。GPIO12 为 CLK，11/13/14/9 为 D0–D3，10/2/8 为 CS/RST/TE。小智 LVGL 负责界面、直绘缓冲及圆角留白；BSP 负责 RGB565 字节序，并把每次传输切成 32 行条带后按 TE 同步发出。 |
| 触摸 | 一块 CST9220，地址 0x5A，GPIO1 中断、GPIO3 复位，与面板共用 ALDO1。控制器通过 BSP 建立，小智板级适配将事件交给同一 LVGL 显示。 |
| 音频 | BSP 管理 I²S0、ES8389、ALDO2 和 GPIO4 功放使能。48 kHz 全双工下，LRCK 的每半帧使用 32 个位时钟，依次传输 16 位 ADCL、DACL、ADCR、DACR。Candis 将硬件同帧的麦克风和 DACR 重采样至 16 kHz，按 `MR` 送入小智 AFE。播放向两个 DAC 发送相同的样本。 |
| USB | 核心板 USB-C 接专用 OTG D+/D−。板级 TinyUSB 服务拥有 CDC、控制线下载切换及日志缓冲。GPIO58/59 留给扩展总线。 |
| Dock | `CandisDock` 通过 BSP 管理 DC1SW、扩展 I²C1 和 Dock 会话。描述符位于 0x50，两个模块地址为 0x51/0x52。地址应答可用于检测在位，模块型号须读取并校验对应描述符。两个模块槽共用同一组扩展总线，硬件无法区分左右。 |

## 硬件版本与引脚约束

- 已比对主板 v1.2_CB 与 v1.4 的原理图逐脚网络。两版网络一致，v1.4 将绿灯支路 R14、R15 标为不纳入 BOM。R2、R38、R40 在这两个版本都不贴装。
- 板载蓝色状态灯的阴极接 GPIO37，该脚同时接到 Dock 的 CN1；把它当作扩展脚使用前必须先关灯。
- GPIO39 同时是 Dock 的 TF 卡检测和模块座 U6 的第 10 脚。
- 板上没有 32.768 kHz 晶振，GPIO0 只作为 PMIC 与 RTC 的中断输入。
- Dock v1.1 的 CN3 接左扬声器差分输出，CN4 接电池；马达经 BLDO2 由 GPIO5 驱动低边开关，BMI270 挂在主 I²C0 的 0x68。

默认固件仅探测 Dock 和模块地址，TF、IMU、摄像头和马达均按扩展能力预留。

## 操作与验证

- Candis 构建关闭 `CONFIG_ESP_SYSTEM_ALLOW_RTC_FAST_MEM_AS_HEAP`，让普通音频堆分配避开 RTC RAM。麦克风和 DACR 每 10 ms 各需完成一次 48 → 16 kHz 转换。在同一块板、同一份 PCM 上，重采样工作区位于 RTC RAM 时单路耗时约 7.6 ms，位于高速 SRAM 时约 0.55 ms。两路能否按时送入 AFE 会直接影响空闲唤醒和播报打断。
- v1.2_CB 和 v1.4 的两颗 ZTS6216 贴片中心距均为 24 mm。空闲双麦模式在 48 kHz 原始采样上搜索 ±4 个采样点，比较正、负极性的相关峰，仅在连续三个能区分两种极性的窗口后采用双麦融合。后续出现相反证据时先回到 MIC1，再重新判断。CDC 的 `lag` 字段记录双麦对齐量。
- BOOT 使用 GPIO61。配网阶段按 BOOT 可进入离线录放，再按一次退出并回放。建议试麦结束后再提交 Wi-Fi 配置，配网与录放状态沿用小智的处理流程。离线录放与在线对话使用同一条板级拾音链。
- CDC 的 `CandisVoiceInput` 日志报告板级降噪状态。`AfeAudioEngine` 的 `NS: off` 描述下游 AFE 的配置。关闭 `CONFIG_CANDIS_MIC_WEBRTC_NS` 可在相同双麦融合和重采样设置下做收音对照。
- ES8389 的内部参考在每个 ADC 字之后追加对应 DAC 的数字输入。实板关功放的独立左右标签各 120,000 点逐样本匹配，静音返回零。自动输入在空闲时依据有符号相关对齐双麦，在播报期间用 MIC1，AEC 前增益上限为 2×。硬件同步模式通过延迟麦克风给参考提供提前量，手动模式可以延迟参考。该参考用于估计从 DAC 经功放和扬声器到麦克风的回声。
- 正式固件从 `candis_voice_defaults.h` 读取本板的唤醒门限、拾音方式、数字增益和回声参考设置。实测配置采用 75% 播报数字幅度、常规 NLP、150% DACR 参考和 3 ms 提前量。0.55 门限只应用于 `wn9_hiesp` 所在的 WakeNet 槽位，其他模型使用各自默认门限。设为 0 可让全部模型使用默认值。修改这些常量后重新构建 Candis。
- 应用 CDC 使用 115200 波特率监视日志。发送一行 `ping` 可检查 `pong` 回应。1200 波特率可请求进入 ROM 下载模式。主机应等待同一 USB 路径上的 ROM 设备重新枚举，再运行 esptool。BOOT 配合 PWRON 是应用固件异常时的硬件下载入口。
- 单板中文实测使用 ESP-IDF 6.1.1，应用 SHA-256 前缀为 `6c11dd5f5e6d`。连续三次分段重写后 NVS 均回读一致，首启分别在 4.27、4.65、4.51 秒进入空闲。每轮在播报时说「你好小智」，共记录六次唤醒触发中止播报并转入聆听。操作者逐轮确认后续回答和触摸正常。
- 英文调参固件的独立对照中，操作者用正常音量说「Hi ESP」，两次均打断 75% 播报。两段纯播报录音中，启用硬件参考比输入零参考的语音段输出分别低 17.57 dB、12.86 dB。两种语言的现场测试均未标定距离和声压。
- 推荐用 `scripts/build.py` 构建。脚本按语言选择唤醒模型并生成 WakeNet 配置。直接运行 `idf.py` 会沿用当前 `sdkconfig`，新工作区应先选定板型和模型。
- 构建一次 Candis 后，在同一 IDF 环境中运行 `python -m unittest discover -s main/boards/candis/tests -v`，可执行板级主机回归。PWRON 手势、电池独立供电下的调光与关机，以及不同距离和噪声条件下的唤醒表现需单独验收。
