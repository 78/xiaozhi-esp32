# 产品链接

- [微雪电子 ESP32-S3-RLCD-4.2](https://www.waveshare.net/shop/ESP32-S3-RLCD-4.2.htm)
- [微雪电子 ESP32-S3-RLCD-4.2B](https://www.waveshare.net/shop/ESP32-S3-RLCD-4.2B.htm)

# 型号兼容说明

ESP32-S3-RLCD-4.2 和 ESP32-S3-RLCD-4.2B **均为不带触摸的型号**。ESP32-S3-RLCD-4.2B 仅增加屏幕保护盖板，两款产品共用本示例的引脚配置和固件。

编译时，两款产品均选择 **Waveshare ESP32-S3-RLCD-4.2** 板型，按下方步骤编译和烧录即可。

# 编译配置命令

**克隆工程**

```bash
git clone https://github.com/78/xiaozhi-esp32.git
```

**进入工程**

```bash
cd xiaozhi-esp32
```

**配置编译目标为 ESP32S3**

```bash
idf.py set-target esp32s3
```

**打开 menuconfig**

```bash
idf.py menuconfig
```

**选择板子**

```bash
Xiaozhi Assistant -> Board Type -> Waveshare ESP32-S3-RLCD-4.2
```

**编译**

```ba
idf.py build
```

**下载并打开串口终端**

```bash
idf.py build flash monitor
```

