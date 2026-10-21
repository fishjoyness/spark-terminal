# Spark 小台子 ESP-IDF 固件

正式工程：`D:\DevSpace\spark_terminal`  
目标：`YD-ESP32-23 / ESP32-S3-N16R8`  
工具链：ESP-IDF `v5.5.5`

当前默认固件是 `LOCAL_INTERACTIVE`：复用已经 BENCH TESTED 的 LCD、EC11、红绿按钮和
INMP441 输入层，形成不联网的 START/COMPLETE 与本地录音交互闭环。工程同时保留 `UI_DEMO`、
`EC11_DIAG`、`BUTTON_DIAG`，并新增带 BLE 配网/绑定的后端模式 `DEVICE_API` 和功放诊断模式
`AUDIO_DIAG`、麦克风诊断模式 `MIC_DIAG`，以及严格半双工录放的
`AUDIO_LOOPBACK_DIAG`。八种模式使用独立构建目录，互不覆盖源码。

## 当前文件

```text
spark_terminal/
├── CMakeLists.txt
├── sdkconfig.defaults
├── config/
│   ├── board_config.h
│   └── pins.h
├── main/
│   ├── app_main.cpp
│   ├── app/               # 本地状态机、PSRAM 录音控制和 LOCAL/FIXTURE 数据源
│   ├── data/              # catalogVersion=2 的 5 科/16 活动编译期镜像
│   ├── input/             # 可复用 EC11、红绿按钮输入层
│   ├── connectivity/      # BLE 配网、设备绑定、Wi-Fi 与真实同步状态
│   ├── network/           # device-v1 真实只读数据源
│   ├── audio/             # 复用的 INMP441 RX 与 MAX98357A TX 底层
│   ├── diagnostics/       # EC11、按钮和音频独立诊断入口
│   ├── lcd/               # 已验证 ST7789 链路
│   └── ui/                # 页面、字体和资源
├── tools/
│   └── generate_ui_assets.py
└── docs/
    ├── README.md
    ├── spark-terminal-system-design-spec-v2.md
    ├── hardware-reference.md
    ├── hardware-execution-plan.md
    ├── ui-visual-spec.md
    └── assets/
```

## 本地交互固件（默认）

```powershell
cd D:\DevSpace\spark_terminal
idf.py -B build-local -DSPARK_FIRMWARE_MODE=LOCAL_INTERACTIVE reconfigure build
idf.py -B build-local -p COM实际号码 flash monitor
```

启动页约 1.2 秒后停在主页；此后只有真实旋钮和按键输入才改变页面。此模式的计划、日程和
成就是 `LOCAL/FIXTURE`，完成记录只保存在 RAM。H4 没有网络或 RTC，Header 暂用
“固件重新配置时间 + 单调运行时间”近似走时；烧录前应重新执行上面的 build 命令，
重启或断电后仍可能产生偏差，H5 必须换成 NTP/后端 `serverTime`。

Home 短按绿键会进入本地 `LISTENING`：使用已验证 `AudioInput` 录制 16 kHz signed int16
mono PCM，最多 15 秒、每次只从 PSRAM 分配 480000 字节。Listening 中绿键提交、红键立即
取消，提交后只显示时长/字节数/RMS/peak 并返回 Home，不回放、不上传。该功能目前只完成
`HOST BUILT`；Wi-Fi voice、BLE voice、STT、TTS、AI 和掉电恢复均未接入。

## UI Demo 自动轮播

```powershell
cd D:\DevSpace\spark_terminal
idf.py -B build -DSPARK_FIRMWARE_MODE=UI_DEMO build
idf.py -B build -p COM实际号码 flash monitor
```

## EC11 独立测试

先完全断电，再按 `config/pins.h` 接入 EC11：VCC→3V3、GND→GND、
A→GPIO4、B→GPIO5、C→GPIO6。然后构建诊断固件：

```powershell
cd D:\DevSpace\spark_terminal
idf.py -B build-ec11 -DSPARK_FIRMWARE_MODE=EC11_DIAG build
idf.py -B build-ec11 -p COM实际号码 flash monitor
```

`build-ec11` 是独立构建目录。该接线和 `CW / CCW / CLICK` 已经 BENCH TESTED；诊断
模式保留用于回归。任何接线变更仍须完全断电，EC11 不得接 5 V。

## 红绿按钮独立测试

先完全断电。按钮模块 VCC→3V3、GND→GND、绿键 SW2→GPIO7、红键 SW1→GPIO8，
禁止接 5 V。GPIO7/8 的短按、3 秒长按、长按抑制短按和上电按住保护已经
BENCH TESTED。

```powershell
cd D:\DevSpace\spark_terminal
idf.py -B build-buttons -DSPARK_FIRMWARE_MODE=BUTTON_DIAG build
idf.py -B build-buttons -p COM实际号码 flash monitor
```

启动时会打印原始电平；短按在松开后输出 `GREEN_SHORT` 或 `RED_SHORT`，按住约
3 秒只输出一次 `GREEN_LONG` 或 `RED_LONG`，长按松开后不会补发短按。若上电时
按住按钮，必须先松开一次才开始识别。该模式保留用于回归。

## device-v1 设备连接模式

```powershell
cd D:\DevSpace\spark_terminal
idf.py -B build-device -DSPARK_FIRMWARE_MODE=DEVICE_API build
```

该模式由小台子长按绿键进入 BLE 配网，支持最多 5 个 Wi-Fi 的新增、更新、删除和排序；
Wi-Fi 密码只经加密 BLE 写入本机 NVS，不上传后端、不回显、不写日志。账号绑定码由已登录 App
生成并经 BLE 交给小台子，小台子再自行通过 HTTPS 调用 `/api/device/pair` 保存 Device Token。
绑定后通过 HTTPS 读取 `/api/device/bootstrap` 与 `/api/device/dashboard`，支持 ETag/304、
`plansVersion`、`serverTime`、当前/下一计划、12 段日程、`currentFocus` 和 `todayStats`。
正式 API 地址固定为 `https://api.spark.yelujoy.cn`，Device Token 只保存在小台子本机；固件和日志
不保存或输出账号密码、Wi-Fi 密码或 Token。当前证据仅为 `HOST BUILT`；在安全配网、烧录和
真实服务环境完成以前，不得称为
真机联调成功。该模式暂不提交 START/COMPLETE，避免绕过尚未实现的持久化命令 FIFO。

## MAX98357A 独立测试

当前接线为 BCLK→GPIO15、LRC→GPIO16、DIN→GPIO17、SD→GPIO18、VIN→3V3、
GND→GND、GAIN 悬空。独立听音已由用户真机验证，GPIO15～18 为 `BENCH TESTED`。

```powershell
cd D:\DevSpace\spark_terminal
idf.py -B build-audio -DSPARK_FIRMWARE_MODE=AUDIO_DIAG build
idf.py -B build-audio -p COM实际号码 flash monitor
```

该模式只运行新 I2S standard driver：16 kHz、16-bit、stereo、Philips，左右声道相同，
无 MCLK，约 20% 振幅。循环播放 440 Hz 500 ms、静音 700 ms、880 Hz 500 ms、静音
1500 ms；每轮停止时写静音、disable I2S 并拉低 AMP_SD。该独立播放链路已
`BENCH TESTED`。

## INMP441 构建诊断

```powershell
cd D:\DevSpace\spark_terminal
idf.py -B build-mic -DSPARK_FIRMWARE_MODE=MIC_DIAG build
```

`MIC_DIAG` 已实现 INMP441 的真实 I2S0 RX：GPIO15/16 与功放共享 BCLK/WS，GPIO21 为
MIC DATA，L/R 接地时读取 LEFT slot。2026-08-18 用户真机获得随声音变化的有效
RMS/peak 样本，GPIO21 RX 链路升级为 `BENCH TESTED`。首轮固件曾把新 I2S API 的毫秒
timeout 错误转换成 tick，产生大量 `MIC RX timeout`；现已改为直接传 100 ms，并显式使用
`dma_desc_num=4`、`dma_frame_num=256`。修正版已构建，等待重新烧录确认连续采样。

## 录音回放诊断

```powershell
cd D:\DevSpace\spark_terminal
idf.py -B build-loopback -DSPARK_FIRMWARE_MODE=AUDIO_LOOPBACK_DIAG build
```

`AUDIO_LOOPBACK_DIAG` 在 GPIO18 保持 LOW 时用 I2S0 RX 采集恰好 5 秒、16 kHz、
signed 16-bit mono PCM，并将 160000 字节完整录音只分配到 PSRAM。RX disable/delete
完成后才创建 I2S0 TX。TX 先用与 `AUDIO_DIAG` 相同的路径播放 440 Hz / 500 ms 自检音，
静音 300 ms 后再以 unity gain 回放录音；mono 样本仅做 int16 饱和保护并复制到左右 slot。
任何 RX timeout、DMA 错误、全零或削波都会阻止播放并保持功放静音。2026-08-18 用户已
真机确认能够录到自己的声音并按正常语速和内容从喇叭回放，组合链路为 `BENCH TESTED`；
当前人声音量略小留待后续供电/音量阶段处理。

## 八种模式

| 模式 | 构建目录 | 用途 |
|---|---|---|
| `LOCAL_INTERACTIVE` | `build-local` | LCD + EC11 + 按钮 + INMP441/PSRAM 本地录音状态机 |
| `DEVICE_API` | `build-device` | BLE 配网/绑定 + device-v1 计划/日程/成就 |
| `UI_DEMO` | `build` | 所有页面自动轮播，仅用于视觉检查 |
| `EC11_DIAG` | `build-ec11` | 仅输出 `CW / CCW / CLICK` |
| `BUTTON_DIAG` | `build-buttons` | 仅输出红绿键 SHORT/LONG |
| `AUDIO_DIAG` | `build-audio` | 仅测试 MAX98357A + 喇叭 |
| `MIC_DIAG` | `build-mic` | INMP441 I2S RX 声级诊断；有效采样已 BENCH TESTED，timeout 修正版待复测 |
| `AUDIO_LOOPBACK_DIAG` | `build-loopback` | BENCH TESTED：INMP441 录 5 秒后由 MAX98357A 单次安全回放；严格 half-duplex |
