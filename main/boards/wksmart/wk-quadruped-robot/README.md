# WK ESP32-S3 四足机器人

这是一个在小智AI语音交互的基础上增加八舵机的四足机器人,机身采用激关切割木板方式拼接。小智服务端通过设备 MCP 工具下发动作，动作由独立 FreeRTOS 任务执行，不阻塞音频任务。

![本地路径](image.png "3D示意图")



## 产品链接

[维控智能四足机器人](https://item.taobao.com/item.htm?id=1110380472545&last_time=1797932583&mi_id=00001OOghBuT7rGVlG39WfovhjOOVzqrZi9iWpYRQSi0pvU&scm=1007.13982.82927.0&spm=tbpc.mytb_footmark.item.goods&upStreamPrice=25800&skuId=6334495450652)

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

八路舵机使用 ESP32-S3 全部 LEDC 通道，因此 LCD 背光只做 GPIO 开关，不支持亮度调节。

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

如果动作编号已存在，重新下载会覆盖原动作；下载中途关闭串口时重新发送完整动作即可。
[上位机下载](https://github.com/Father001/ESP32S3_Quadruped_Motion_Editor)


# 编译配置命令


**进入工程**

```bash
cd xiaozhi-esp32
```

**配置编译目标为 ESP32S3**

```bash
idf.py set-target esp32S3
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
