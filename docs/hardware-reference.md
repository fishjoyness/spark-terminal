# Spark 小台子硬件真源

更新时间：2026-08-18  
用途：只记录已经确认的硬件事实、当前证据和仍未锁定的数据。安装步骤不写在这里。

本文件已合并三轮实物资料：主控、LCD、双按钮和 18650；Battery Shield 与 EC11；以及
喇叭、MAX98357A 和圆形 INMP441。所有尺寸单位均为 mm；本文件是唯一机械真源，旧测量单
和到货清单已删除，不再维护副本。

证据等级：

- `LOCKED`：实物身份或机械尺寸已确认；
- `REFERENCE`：可用于占位，不能直接生成最终孔位；
- `NOT LOCKED`：必须复核后才能接线、开孔或冻结 CAD；
- `HOST BUILT`：电脑构建通过，不代表真机烧录通过；
- `BENCH TESTED`：开放式真机测试通过；
- `IN-ENCLOSURE`：装盒后通过。

## 1. 当前硬件

| 部件 | 已确认结果 | 状态 |
|---|---|---|
| 主控 | YD-ESP32-23 / PCB 2022-V1.3 / ESP32-S3-N16R8；PCB 64×28 mm；含排针最高约 13 mm | 身份与包络 LOCKED；当前 GPIO4～14 分配 BENCH TESTED |
| LCD | 微雪 2inch、ST7789V、240×320 SPI；正式横屏 320×240 | 身份与机械 LOCKED；GPIO9～14 BENCH TESTED |
| EC11 | 25×19 mm 已焊模块，带按压、螺纹柱、螺母、旋钮帽 | 机械主体 LOCKED；GPIO4～6 BENCH TESTED；轴心绝对坐标未锁定 |
| 双按钮 | YwRobot 2Button；红 SW1、绿 SW2 | 身份与机械 LOCKED；GPIO7/8 BENCH TESTED |
| Battery Shield | 单节 18650 版本；USB-A、Type-C、侧拨开关 | 机械主体 LOCKED；电气行为未测 |
| 18650 | 品胜 INR18650 26N，平头，2600 mAh，3.7 V，充电限制 4.2 V | 身份 LOCKED；外形约 Ø18×65 REFERENCE |
| 麦克风 | 圆形 INMP441 breakout；PCB 中央声孔为外壳对准面 | 机械包络、排针和拾音方向 LOCKED；GPIO15/16/21 RX BENCH TESTED；timeout 修正版 HOST BUILT |
| 功放 | MAX98357A，已焊排针、绿色端子和固定孔 | 机械包络与固定孔 LOCKED；GPIO15～18 播放链路 BENCH TESTED |
| 喇叭 | 4Ω 3W，矩形外壳、四固定孔、红黑线 | 外形、固定孔与振膜区 LOCKED；线出口坐标 REFERENCE |
| 外壳 | F 型透明项目盒，商品外尺寸 200×120×75 mm | 内部净空间、角柱、斜壁、盖厚和合盖高度 NOT LOCKED |

## 2. 已锁定机械数据

### 2.1 主控

```text
PCB：64 × 28 mm
含排针最大高度：约 13 mm
朝向：正面朝观察者、天线朝上、两个 Type-C 朝下
左 Type-C：COM / 下载调试
右 Type-C：ESP32-S3 原生 USB
```

两个 Type-C 最终可使用一个共同长方形访问口，但开口尺寸必须以实际插头和试孔片确定。
天线区域不得紧贴电池、金属螺丝、大面积金属、屏幕背板或线束。

### 2.2 LCD

二维原点为 PCB 左上角：

```text
PCB：58 × 35 mm
最大总厚度：12 mm
玻璃外形：48 × 35 mm
玻璃左上角：X=5 mm，Y=0 mm
安装孔：Ø3 mm
孔中心距：53 × 30 mm
孔中心：(2.5,2.5)、(55.5,2.5)、(2.5,32.5)、(55.5,32.5)
铜柱高度：6 mm
8Pin：PCB 背面；最终横屏右侧出线
```

`48×35 mm` 是玻璃外形，不是有效显示区。插头、拆装行程和线束弯曲净空尚未锁定。

### 2.3 YwRobot 双按钮

```text
PCB：49 × 24 mm
红键：SW1
绿键：SW2
绿键 SW2 输出：GPIO7                    BENCH TESTED
红键 SW1 输出：GPIO8                    BENCH TESTED
模块供电：VCC→3V3，GND→GND
按钮中心距：18 mm
按钮帽最大直径：12 mm
按钮凸出：约 13 mm
固定孔：Ø3.00 mm
两固定孔中心距：43.18 mm（1700 mil）
排针伸出：约 8 mm，另加母头和弯线空间
```

旧数据 `Ø4 mm / 44 mm` 作废。PCB 藏在面板内，固定孔承力，焊点和排针不承受按压力。
`BUTTON_DIAG` 已验证原始电平、短按、3 秒长按、长按后不补 SHORT，以及上电按住时必须
先松开再识别。正式业务继续复用 `main/input/buttons.*`，不另写消抖器。

### 2.4 Battery Shield

```text
PCB：99 × 29 mm
装入 18650 后总包络：99 × 29 × 20 mm
18650 不超出 PCB 长宽外轮廓

固定孔：Ø4 mm
水平孔中心距：94 mm
垂直孔中心距：25 mm

USB-A 金属口：12 × 4 mm                 REFERENCE
Type-C 金属口：约 7 × 2 mm              REFERENCE

开关本体：约 3 × 1 mm
拨杆向外凸出：约 3 mm
指定参考边到拨杆近边：7 mm
指定参考边到拨杆远边：12 mm
```

USB-A 默认留在壳内连接 ESP32。Type-C 外孔、拨动槽、四孔绝对坐标、开关沿板边坐标和
实际插头净空仍为 `NOT LOCKED`。

### 2.5 EC11

```text
PCB：25 × 19 mm
细轴：Ø5 × 12 mm
螺纹安装柱：Ø8 × 10 mm
螺母：最大外宽 11 mm，厚 2 mm
旋钮帽：约 Ø14 × 17 mm
PCB 表面到旋钮顶部：约 30 mm

固定孔：Ø3 mm
水平孔中心距：21 mm
垂直孔中心距：15 mm

排针：PCB 下侧
PCB 边缘到排针最外端：约 6 mm
```

EC11 使用螺纹柱穿面板、壳外螺母锁紧，PCB 内侧另设防转支撑。螺纹柱相对 PCB 左边、
上边的绝对坐标仍为 `NOT LOCKED`。最终打印孔不能直接写死为 8.00 mm。

当前电气接线已经真机验证：

```text
VCC -> 3V3
GND -> GND
A（实物第 4 针）-> GPIO4
B（实物第 3 针）-> GPIO5
C（实物第 5 针，按压）-> GPIO6

GPIO4 / GPIO5 / GPIO6：BENCH TESTED
```

`EC11_DIAG` 的顺转、反转和按压已经通过；正式业务继续复用 `main/input/ec11.*`。

### 2.6 音频三件套

#### 4Ω 3W 喇叭

```text
整体外壳：70 × 30 × 16 mm
主要出声/振膜区域：37 × 28 mm
固定孔：Ø3 mm，四孔
水平孔中心距：64 mm
垂直孔中心距：25 mm
红黑线出口宽：约 4 mm（REFERENCE）
线出口：左右基本居中，距上边约 7 mm（REFERENCE）
```

以 `70 × 30 × 16 mm` 建立机械占位；面板出声口围绕 `37 × 28 mm` 振膜区布置，
不需要把整个外壳区域打穿。四个 Ø3 固定孔承力，振膜不能被胶、泡棉或面板压住。

#### MAX98357A 功放

```text
PCB：18 × 18 mm
绿色端子：板面到最高处约 10 mm，不超出 PCB 外轮廓
下侧排针：向外伸出约 10 mm
固定孔：Ø3 mm，左右中心距 13 mm
```

功放完全藏在壳内，不需要外部开孔。机械包络按 PCB、端子高度以及排针侧至少 `10 mm +`
母头和自然弯线空间预留；功放靠近喇叭，不靠近麦克风。

当前开放台架候选接线：

```text
BCLK -> GPIO15
LRC  -> GPIO16
DIN  -> GPIO17
SD   -> GPIO18
VIN  -> 3V3
GND  -> GND
GAIN -> unconnected
```

GPIO15～18 已写入 `config/pins.h`。用户已经完成独立 `AUDIO_DIAG` 真机听音，
MAX98357A 播放链路升级为 `BENCH TESTED`。用户随后完成 `AUDIO_LOOPBACK_DIAG` 真机验收：
自己的声音能够正常录制和回放，语速与内容正常，组合链路同样为 `BENCH TESTED`；当前
人声音量略小，留到后续音量/供电阶段处理。

#### 圆形 INMP441

```text
模块最大包络：14 × 13 × 11 mm
排针伸出：约 9 mm
外壳拾音对准面：带丝印、PCB 中央小圆孔的一面
```

该模块为 bottom-port MEMS 结构。外壳小拾音孔、PCB 中央声孔和 MEMS port 必须短距离
同轴对齐；不让胶、泡棉、电池或其他 PCB 遮住中央孔。拾音孔最终直径等外壳试装和 V2
录音测试后冻结。

当前开放台架接线：

```text
SCK -> GPIO15（与 MAX98357A BCLK 共享）
WS  -> GPIO16（与 MAX98357A LRC 共享）
SD  -> GPIO21
L/R -> GND（LEFT slot）
VDD -> 3V3
GND -> GND
```

`MIC_DIAG` 使用 ESP-IDF v5.5.5 新 I2S standard RX、I2S0、16 kHz、32-bit stereo slot、
Philips 格式并只分析 LEFT slot。2026-08-18 用户真机获得：

```text
MIC rms=215 peak=1201 dc=-571
MIC rms=533 peak=1279 dc=261
MIC rms=1628 peak=4041 dc=676
```

因此 GPIO15/16/21 的 RX 取样链路升级为 `BENCH TESTED`。首轮固件同时出现大量
`MIC RX timeout`，根因是把新 I2S API 的毫秒参数错误传成 `pdMS_TO_TICKS(timeout_ms)`。
修正版直接传 100 ms，并显式配置 `dma_desc_num=4`、`dma_frame_num=256`；已 HOST BUILT，
仍需用户重新烧录确认持续采样不再超时。最终音质、串扰和声学结构尚未验证。

## 3. 供电与电气硬约束

```text
18650
  -> Battery Shield
     -> USB-A 5 V
        -> ESP32-S3 Type-C
        -> MAX98357A 5 V 分支（真机验证后）

ESP32-S3 3V3
  -> INMP441
  -> EC11 / 按钮 / LCD（分别核对实物电路后）
```

- INMP441 只能接 3.3 V；
- MAX98357A 当前 AUDIO_DIAG 接线使用 3.3 V；未来若评估 5 V 供电，必须断电并作为独立
  电源测试处理，不能在现有接线带电时改动；I²S 控制信号始终为 3.3 V；
- 喇叭接功放差分输出，不能把任意一端接系统 GND；
- 所有信号模块共地；功放电源和回流远离麦克风支路；
- 不同时让电脑 USB 和 Battery Shield 向主板供电；
- 不带电插拔杜邦线；每次只增加一个模块；
- 不关闭 brownout 来掩盖功放或电池板压降；
- 供应商 Key、Wi-Fi 密码、设备 Token 和录音不得进入日志。

## 4. GPIO 与接线状态

`config/pins.h` 已存在。当前接线状态如下：

| 模块 | 接线 | 状态 |
|---|---|---|
| EC11 | A=GPIO4、B=GPIO5、CLICK=GPIO6 | BENCH TESTED |
| 双按钮 | GREEN/SW2=GPIO7、RED/SW1=GPIO8 | BENCH TESTED |
| LCD | DC=GPIO9、CS=GPIO10、DIN=GPIO11、CLK=GPIO12、RST=GPIO13、BL=GPIO14 | BENCH TESTED |
| MAX98357A | BCLK=GPIO15、LRC=GPIO16、DIN=GPIO17、SD=GPIO18 | 播放链路 BENCH TESTED |
| INMP441 | SCK/BCLK=GPIO15、WS=GPIO16、SD=GPIO21、L/R=GND | RX BENCH TESTED；timeout 修正版 HOST BUILT、待复测 |

INMP441 与 MAX98357A 半双工共享 GPIO15 BCLK、GPIO16 WS，分别使用 GPIO21 RX DATA、
GPIO17 TX DATA，并由 GPIO18 控制 AMP_SD。现有 GPIO4～18、GPIO21 不得擅自重新分配。

## 5. 当前布局结论

```text
上盖：MIC 左上；LCD 横屏偏左；EC11 右上；绿/红按钮在其下；喇叭右下
底盒：Battery Shield、ESP32、功放；Battery Shield 与 ESP32 不叠放
```

- Battery Shield 长边优先沿底盒长边，开关和 Type-C 朝可访问侧壁，USB-A 朝盒内；
- ESP32 与 Battery Shield 优先长边同向、双排错位，天线端伸向远离电池板的开阔区；
- 两板宽度合计 `29+28=57 mm`。相对商品图约 74 mm 底部净宽只余 17 mm，尚未扣除侧壁、
  角柱、支柱、板间距和线束，因此只证明“可以试拼”，不代表坐标已冻结；
- EC11 旋钮周围建议先保留约 30×30 mm 操作区；该值是试拼余量，不是最终孔位；
- 功放靠喇叭，麦克风远离功放、升压板、喇叭和喇叭线；
- 喇叭口使用一个圆角矩形，可加防尘网，不使用密集圆孔。

## 6. 当前构建与真机证据

```text
ESP-IDF：C:/esp/v5.5.5/esp-idf
目标：esp32s3
Flash 配置：16 MB
PSRAM 配置：Octal / 80 MHz / boot init
H0 app bin：200272 bytes
构建产物时间：2026-08-15 11:10
```

结论：H0 最小固件已经使用 ESP-IDF v5.5.5 完成电脑构建，证据等级为 `HOST BUILT`。
没有保存到串口/监视器日志的烧录证据，因此主板启动、实际 16 MB Flash、实际 8 MB PSRAM、
复位、BOOT 和原生 USB 仍不能标为 `BENCH TESTED`。

截至 2026-08-18，LCD/UI_DEMO、EC11 和红绿按钮已经分别 `BENCH TESTED`。H4
`LOCAL_INTERACTIVE` 以及三个保留模式均已完成 ESP-IDF v5.5.5 电脑构建：

| 模式 | app bin | 当前证据 |
|---|---:|---|
| LOCAL_INTERACTIVE | `0x6d220` | HOST BUILT；新增本地录音状态机，待整合真机验收 |
| UI_DEMO | 413360 bytes (`0x64eb0`) | HOST BUILT；2026-08-18 回归构建通过，既有 UI 真机验证保留 |
| EC11_DIAG | 208160 bytes | HOST BUILT；既有 EC11 真机验证保留 |
| BUTTON_DIAG | 205904 bytes | HOST BUILT；既有按钮真机验证保留 |

截至 2026-08-18，新增构建证据：

| 模式 | app bin | 当前证据 |
|---|---:|---|
| DEVICE_API | `0x123630` | HOST BUILT；只读真实 device-v1，未做安全配网/NVS 写入和真机 HTTP 闭环 |
| AUDIO_DIAG | `0x3f090` | 播放链路 BENCH TESTED；2026-08-18 回归构建通过 |
| MIC_DIAG | `0x3e150` | 有效样本 BENCH TESTED；100 ms timeout、DMA 4×256 修正版 HOST BUILT、待重烧复测 |
| AUDIO_LOOPBACK_DIAG | `0x3ff70` | BENCH TESTED；用户声音可正常录制并按正常语速/内容回放，人声音量略小留待后续优化 |

`DEVICE_API` 已实现真实 HTTPS bootstrap/dashboard 读取、ETag/304、`plansVersion`、后端
`serverTime`、当前/下一计划、12 段日程、currentFocus 和 todayStats 映射。它当前故意
不上传 START/COMPLETE，因为持久化 FIFO、稳定 UUID/sequence 和断电恢复尚未落地。

H4 不启用网络且硬件没有独立 RTC。`LOCAL_INTERACTIVE` 当前以固件重新配置时的 UTC 时间为
种子，转换到 `Asia/Shanghai` 后用 ESP32 单调时间继续走时，每分钟只刷新 Header。该时间
仅用于本地交互验收；断电、晚于构建时间烧录或长期重启都会产生偏差，H5 必须改用 NTP/
后端 `serverTime` 校准。

`LOCAL_INTERACTIVE` 的第一版本地语音骨架已 `HOST BUILT`：Home 绿键进入 Listening，
16 kHz signed int16 mono PCM 最长录制 15 秒；每次只从 PSRAM 分配 480000 字节，I2S DMA
仍由驱动放在内部 DMA-capable RAM。绿键提交、红键取消、15 秒自动提交，提交或错误后均
停止并删除 RX channel、释放录音 buffer，GPIO18 全程保持 LOW。此处没有回放、上传或 AI。

## 7. 仍需补齐的数据

- YD-ESP32-23 / 2022-V1.3 的准确引脚资料和禁用脚清单；
- EC11 螺纹柱相对 PCB 的绝对 X/Y；
- Battery Shield 开关基准边名称、沿板边坐标、Type-C/USB-A 实际插头净空；
- LCD 8Pin 插头和线束净空；
- 外壳内部净长宽高、角柱、斜壁、盖厚和合盖空间；
- Battery Shield 极性、充电、开关、5 V 持续/瞬时负载和温升；
- 组合回环的后续音量/供电优化，以及长时间失真、爆音、串扰、重启和温升测试；
- INMP441 timeout 修正版的持续采样复测，以及录音质量、半双工共享时钟、串扰和温升；
- H4 LOCAL_INTERACTIVE 的完整操作闭环与后续所有 IN-ENCLOSURE 结果。
