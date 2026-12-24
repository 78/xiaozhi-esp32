# WK ESP32-S3 四足机器人

这是一个在小智AI语音交互的基础上增加八舵机的四足机器人，机身采用激光切割木板方式拼接。小智服务端通过设备 MCP 工具下发动作，动作由独立 FreeRTOS 任务执行，不阻塞音频任务。

![本地路径](image.png "3D示意图")



## 产品链接

[维控智能四足机器人](https://item.taobao.com/item.htm?id=1110380472545)

## 引脚

| 功能 | GPIO |
| --- | --- |
| 前右髋关节 | 1 |
| 前左髋关节 | 3 |
| 前右腿关节 | 2 |
| 前左腿关节 | 4 |
| 后右髋关节 | 5 |
| 后左髋关节 | 14 |
| 后右腿关节 | 6 |
| 后左腿关节 | 15 |
| LCD 背光 | 10，固定常亮 |
| LCD MOSI / CLK / DC / RST / CS | 11 / 12 / 18 / 7 / 17 |
| 麦克风 WS / SCK / DIN | 40 / 42 / 41 |
| 扬声器 DOUT / BCLK / LRCK | 21 / 47 / 48 |

板卡固定使用 ST7789 240×320 屏幕。八路舵机占用 ESP32-S3 的全部 LEDC 通道，LCD 背光由 GPIO 控制开关。

## 语音动作

设备注册以下 MCP 工具：

- `self.spider.action`：前进、后退、跑动、左右转、坐下、站立、趴下、摇摆、打招呼、跳舞、俯卧撑、太空步、跳跃等动作。
- `self.spider.stop`：打断当前动作并恢复站姿。
- `self.spider.get_status`：返回 `moving` 或 `idle`。
- `self.spider.set_trim`：用户专用舵机校准工具，不向 AI 自动开放。
- `self.spider.list_custom_actions`：列出已经下载的自定义动作。
- `self.spider.play_custom_action`：按动作编号播放自定义动作，`repeat` 范围为 1～10。

可以直接说“向前走两步”“向左转”“坐下”“停止动作”等自然语言指令。新动作会覆盖队列中的旧动作，并在舵机约 10 ms 的刷新检查周期内请求中断旧动作。

### 自定义动作下载

上位机 `ESP32S3_Quadruped_Motion_Editor` 的“动作信息”中填写动作编号、名称和描述，
打开板卡串口后点击“下载自定义动作”。串口使用 115200 波特率，下载数据为 UTF-8 的
`@QACT` 行协议，板卡会逐行返回 `OK ...` 或 `ERR ...`；只有收到 `OK END` 才表示已经
写入 NVS。动作库与舵机 Trim 共用 `quadruped` NVS 命名空间，但使用独立键保存。

板卡最多保存 8 个动作，每个动作最多 64 帧，每帧时长 20～60000 ms，角度范围 0～180。
正在播放普通动作时不能开始上传；上传完成后可直接说“播放动作 bainian”，或者说“播放
拜年动作”，由小智先读取动作列表再调用 `self.spider.play_custom_action`。

下载中途断开时，等待串口空闲后重新连接，再从 `@QACT BEGIN` 发送完整动作。新的 `BEGIN` 会清除未完成的上传。如果动作编号已存在，收到 `OK END` 后才会替换原动作。
[上位机下载](https://github.com/Father001/ESP32S3_Quadruped_Motion_Editor)


# 编译配置命令


**进入工程**

```bash
cd xiaozhi-esp32
```

**配置编译目标为 ESP32S3**

```bash
idf.py set-target esp32s3
```

**打开 menuconfig：**

```bash
idf.py menuconfig
```

**选择板子：**

```
Xiaozhi Assistant -> Board Type -> WK Quadruped Robot (维控四足机器人)
```

**编译：**

```bash
idf.py build
```
