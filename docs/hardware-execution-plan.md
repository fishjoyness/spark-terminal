# Spark 小台子完整硬件执行计划

更新时间：2026-08-18  
用途：从当前状态一直执行到整机装盒、语音、电池和压力测试全部完成。已确认尺寸不在这里重复，统一读取 `hardware-reference.md`。

总规则：严格按顺序推进；每次断电后只增加一个模块；前一阶段未通过，不进入下一阶段。

## 0. 当前起点

- LCD + UI_DEMO、EC11、红绿按钮已经分别 `BENCH TESTED`；
- GPIO4～18、GPIO21 已按 `config/pins.h` 验证，不得重新分配；GPIO19/20 保留给 Native USB；
- `LOCAL_INTERACTIVE` 本地录音骨架与三个音频诊断模式已用 ESP-IDF v5.5.5 构建成功；
- H4 本地交互整合尚待一次完整真机闭环，当前不能标为整合 `BENCH TESTED`；
- device-v1 真实只读固件仍为 `HOST BUILT`，尚未真机端到端验证；
- AUDIO_DIAG、MIC 有效采样和 AUDIO_LOOPBACK_DIAG 已分别取得 `BENCH TESTED` 证据；
- MIC timeout/DMA 修正版、BLE、持久化命令队列和电池尚未完成；
- 现在允许无电试拼，不允许把全部模块一次接到主板；
- 当前人声回放音量略小，留到供电/音量阶段统一优化，不在本地录音状态机阶段修改接线。

## 1. M0 无电试拼与剩余测量

### 1.1 准备

1. 取出并单独安全存放 18650；Battery Shield 保持空槽、关闭输出；
2. 所有模块不接线、不通电；
3. 在盒内铺绝缘纸板或塑料片；不撕保护膜、不钻孔、不打磨、不粘死；
4. 按实物制作 PCB 外形纸片，并标出插头、排针、天线和线束禁入区。

### 1.2 上盖摆放

```text
MIC 预留       LCD 320×240 横屏       EC11
                                      绿键  红键
                               SPEAKER 预留
```

1. LCD 偏左，长边横向；完整玻璃窗口不得被边框遮挡；
2. EC11 放右上，旋钮不遮屏；先保留约 30×30 mm 手指操作区；
3. 双按钮放 EC11 下方，绿左红右；按钮 PCB 藏在内侧；
4. 左上保留 INMP441 拾音孔和 PCB；右下保留喇叭与功放；
5. 检查 EC11、按钮按下时，PCB、排针和导线不会碰底层器件。

### 1.3 底盒摆放

1. Battery Shield 长边沿盒子长边，开关和充电 Type-C 朝侧壁，USB-A 朝内；
2. ESP32 与它双排并列、沿长边错开；将天线端放到电池板之外的开阔区；
3. 实物确认双排方案是否被角柱、斜壁和 17 mm 理论余量卡住；
4. 若双排不成立，再比较 L 形方案；禁止上下叠板；
5. 为右下喇叭、功放、喇叭线和 5 V 分支留区域；
6. 插入不供电的真实 USB 插头和杜邦母头，测插入长度、拔插行程、出线方向和弯曲空间。

### 1.4 本阶段必须产出

- 外壳内部净长、净宽、净高、盖厚、角柱和斜壁尺寸；
- EC11 螺纹柱相对 PCB 左边和上边的坐标；
- Battery Shield 开关参考边名称、沿板边坐标；
- LCD、Battery Shield、ESP32 实际插头净空；
- 上盖、底盒、四侧面和合盖试拼照片；
- 选定一个布局方向，但仍不打最终孔。

完成标准：所有模块纸样/实物可以合盖，天线和线束不被压住，所有需要的接口与开关可触达。

## 2. 已通过的独立硬件门禁

结果只在 `hardware-reference.md` 维护，后续不再把这些写成待办：

- H1：ST7789 320×240、全屏边界、颜色、旋转和 UI_DEMO 已 `BENCH TESTED`；
- H2：EC11 GPIO4/5/6 的 `CW / CCW / CLICK` 已 `BENCH TESTED`；
- H3：绿键 GPIO7、红键 GPIO8 的短按、长按和保护逻辑已 `BENCH TESTED`；
- V1：MAX98357A GPIO15～18 独立播放已 `BENCH TESTED`；
- V2：INMP441 GPIO15/16/21 有效采样与严格半双工录音回放已 `BENCH TESTED`；
- 所有诊断模式继续保留，只用于回归，不另写音频驱动、解码或消抖代码。

H0 的 Flash/PSRAM、RESET/BOOT 与右侧原生 USB 证据若尚未归档，后续只补证据，不回退或
推翻上述已通过模块。

## 3. H4A 本地交互闭环（待补真机整合验收）

1. 构建并人工烧录 `LOCAL_INTERACTIVE`；
2. 验证 Splash 约 1.2 秒后停在 Home，不再自动轮播；
3. 验证 EC11 在 Home/Schedule/Achievements 间切换，并完成 5 科/16 活动选择；
4. 验证 Ready 页只有绿键能够 START；
5. 验证 Running 使用单调时钟真实计时，每秒仅刷新计时区域；
6. 验证红键进入 COMPLETE_CONFIRM，红键取消后计时延续；
7. 验证确认页绿键 COMPLETE、反馈约 1.8 秒后回 Home；
8. 验证菜单红键逐级返回，长按只写未实现日志，不伪装 BLE 或关机；
9. 连续完成至少 20 次全流程，并观察串口的 INPUT/ACTION/STATE 日志。
10. H4 无网络/RTC 时核对构建时间回退时钟能逐分钟变化；记录它不具备断电后的权威时间，
    H5 必须用 NTP/后端 `serverTime` 校准日期、星期和时分。
11. 在 Home 短按绿键，确认立即进入 Listening、功放保持静音、计时每秒更新；
12. 再按绿键提交，核对 RECORDED、时长、KB、LOCAL ONLY 与 duration/bytes/rms/peak 日志；
13. 再次录音后按红键，确认快速取消、无后续采样、无回放并立即回 Home；
14. 完整等待 15 秒，确认 `VOICE_RECORD_MAX_DURATION`、自动提交和 `15 SEC LIMIT`；
15. 让录音处于各种退出/错误路径，确认 RX disable/delete、PSRAM 释放、GPIO18 始终 LOW；
16. 完成上述语音测试后再回归一次既有 START/COMPLETE，确认按键只按当前 state 路由。

完成标准：LCD + EC11 + Buttons 的整条本地闭环通过后，才标为整合
`LOCAL_INTERACTIVE / BENCH TESTED`。当前完成度只能写 `HOST BUILT`。

## 4. H4B 本地持久化与离线队列

H4A 真机通过后再做：

1. START/COMPLETE 先本地落盘再更新页面；
2. 实现 FIFO、稳定 `clientRequestId`、sequence 和重启恢复；
3. 反复断电/复位验证 RUNNING 与待同步队列恢复；
4. COMPLETE 不越过未确认 START；
5. 连续计时 4 小时，验证单调时钟、页面刷新和业务日边界；
6. 普通离线只显示黄色待同步，不显示冲突。

## 5. H5 Wi-Fi、BLE、NTP、HTTPS 与 fixture

已完成电脑侧构建：`DEVICE_API` 使用 HTTPS 与证书包读取 bootstrap/dashboard，支持最多
5 个 NVS 热点、Device Token、ETag/304、plansVersion、serverTime、当前/下一计划、日程、
currentFocus 和 todayStats。当前只算 `HOST BUILT`。

剩余步骤：

1. 冻结 App BLE 传输协议和唯一 NVS 架构；删除重复网络栈后再启用 BLE；
2. USB 供电下实现 BLE 安全配网；终端不显示或上传 Wi-Fi 密码；
3. 真机写入热点、API 地址和 Device Token，验证 TLS、设备认证、bootstrap/dashboard、
   ETag/304、plansVersion 和后端 serverTime；
4. 实现持久化 START/COMPLETE FIFO 后，才启用 device-v1 写操作；
5. 断网继续本地计时，恢复后按稳定 UUID/sequence 原样补传；
6. 只有两条逻辑不可能同时成立的 RUNNING 才进入真正冲突；
7. 网络反复断开/恢复至少 50 次，不丢会话、不重复 START/COMPLETE。

## 6. H6 Battery Shield 与 18650

### 6.1 电源板单独测试

1. ESP32 与电脑 USB 全部断开；
2. Battery Shield 关闭，取出电池，核对槽内正负极与电池两端；
3. 确认无外皮损伤、凹陷、异味和异常发热；
4. 按正确极性装入，首次操作全程有人看护；
5. 只用 Battery Shield Type-C 充电，记录指示灯、充电时间和温升；
6. 拔掉充电线后打开输出，用 USB 表/万用表测 USB-A 空载 5 V 与开关行为；
7. 如有条件使用受控负载测持续电流和瞬态压降。

### 6.2 主板电池供电

1. 确认电脑 USB 已拔；
2. 用短 USB-A 转 Type-C 线从 Shield 给 ESP32 供电；
3. 先只带主板启动，再依次恢复 LCD、EC11、按钮和网络；
4. 每增加一项记录 5 V、电池板温升、brownout、重启和屏幕闪烁；
5. 验证软件 Goodbye 后再拨物理开关；
6. 完成实际续航测试，不伪造电量百分比；
7. 未验证电源路径前不边充边用，不同时连接电脑 USB。

完成标准：USB 与电池供电分别稳定，电池板无异常温升，整机无 brownout。

## 7. V0 资源、分区和任务基线

1. 记录 `idf.py size`、`size-components`、`size-files` 和 app bin；
2. 后续记录 ESP-SR 模型、UI 资源和文件系统镜像大小；
3. I²S DMA 描述符和关键 DMA 缓冲留内部 DMA RAM；大缓冲放 PSRAM；
4. 根据实测冻结分区，不提前保证双 OTA；
5. 测 CPU、栈水位、PSRAM、丢帧后再决定双核亲和性。

## 8. V1 MAX98357A 与喇叭

`AUDIO_DIAG` 已 `BENCH TESTED`：新 I2S standard driver、16 kHz/16-bit/stereo Philips、
左右声道相同、无 MCLK、约 20% 振幅，SD 启动前和停止后拉低。用户已再次确认 440/880 Hz
声音很大且正常；GPIO15～18 和 3.3 V 候选接线不再在本阶段修改。

1. 回到电脑 USB 供电，暂不使用 Battery Shield，AUDIO_DIAG 不运行 LCD/网络/BLE/麦克风；
2. 断电复核 VIN=3V3、GND、BCLK=15、LRC=16、DIN=17、SD=18、GAIN 悬空和喇叭差分端子；
3. 功放靠近喇叭、远离麦克风；确认没有带电插拔；
4. 人工烧录 `AUDIO_DIAG`，听 440 Hz/500 ms、静音 700 ms、880 Hz/500 ms、静音
   1500 ms 的循环；
5. 检查高低音顺序、静音间隔、失真、爆音、异常发热、brownout 和重启；
6. 串口确认每轮 `AMP enabled`，结束时 `AMP muted`；
7. GPIO15～18 已是 `BENCH TESTED`，后续仅在电源阶段补充量化证据；
8. 后续若测试 5 V 或 Battery Shield，必须另起电源阶段，不在本轮带电改线。

## 9. V2 INMP441

有效采样与 `INMP441 -> I2S RX -> PSRAM -> I2S TX -> MAX98357A -> Speaker` 已
`BENCH TESTED`：用户声音能够按正常语速和内容回放。人声音量略小不在本阶段调整。

1. 重烧 MIC_DIAG timeout/DMA 修正版，确认 100 ms timeout 与 DMA 4×256 不再持续报错；
2. 继续检查安静、正常说话、近距离大声、按键噪声、削波、DC 和底噪；
3. 长时间验证半双工共享 BCLK/WS、播放后立即录音的残响、串扰和温升；
4. 功放/供电音量优化另立门禁，断电修改，不改变已验证 GPIO。

## 10. V3～V9 语音与 AI

1. V3：第一版本地骨架已 `HOST BUILT`；Home 绿键开启最长 15 秒录音，绿键提交、红键取消，
   15 秒自动提交，结果只显示在本机；当前不做 VAD、固定命令、回放、上传或 AI；
2. V4：PCM 上传 Spark 后端语音会话，验证 sequence、重试和转写；
3. V5：接入千问 Realtime 文本与 Function Calling，ESP32 不持有供应商 Key；
4. V6：有界流式音频队列，默认回答约 60 字以内；
5. V7：SPEAKING 时红键立即停 I²S、拉低 SD、清队列、取消 responseId；迟到帧不得复活；
6. V8：网络、余额、限流、STT/LLM/TTS 分别故障时自动降级到本地；
7. V9：Spark 只读/写工具、幂等、完成确认和 `search_web(query)` 安全边界全部验证。

## 11. 外壳冻结与试孔片

只有 M0～V2 的尺寸、插头、供电和声学位置全部稳定后执行：

1. 冻结外壳坐标系、壁厚、面板厚度、支柱和螺丝规格；
2. LCD 窗口按玻璃/有效显示范围试装，PCB 四孔承力，玻璃不受力；
3. EC11 按 Ø8 螺纹柱加打印补偿开孔，外侧螺母锁紧，内侧防转；
4. 双按钮按 Ø3、43.18 mm 支柱轴线固定，键帽孔另做试孔；
5. MIC 只开小拾音孔；喇叭开单个圆角矩形并预留防尘网；
6. ESP32 提供 Type-C、BOOT/RESET 调试访问并保留天线 KEEP-OUT；
7. Battery Shield 提供充电 Type-C 和拨动槽，USB-A 留在内部；
8. 先打印/制作前面板试孔片，实际插拔、旋转、按压和合盖；
9. 修正后才冻结最终 STEP/STL 或项目盒开孔图。

## 12. 最终机械安装顺序

全程不装电池、不通电：

1. 安装 LCD 支柱/压框，确认玻璃不受力；
2. 安装 EC11，外侧螺母锁紧，内侧防转支撑到位；
3. 安装双按钮 PCB，固定孔承力；
4. 安装 INMP441 与拾音孔软密封；
5. 安装喇叭和防尘网，振膜不接触面板；
6. 在底盒安装 ESP32，天线区不放金属和电池；
7. 安装空的 Battery Shield，开关和充电口可触达；
8. 安装 MAX98357A 靠近喇叭；
9. 信号线与功放/电源线分束，增加拉力缓冲，不从旋钮和按钮下穿过；
10. 用万用表检查短路、反接和公共地；
11. 合盖检查最高点、按压行程、插拔和线束；
12. 打开外壳，按 LCD→EC11→按钮→功放→麦克风顺序逐项恢复接线和上电复测；
13. 全部 USB 测试通过后，最后装入 18650 并做电池复测。

## 13. V10 装盒验收

1. 六张业务页、菜单、按钮和语音覆盖层全流程；
2. 4 小时计时、重启恢复、断网补传和业务日边界；
3. 15 秒录音质量、流式播放、红键打断和迟到帧丢弃；
4. USB 供电、电池供电、充电、低电压、功放瞬态和 brownout；
5. 30%、50% 音量下的压降、串扰、温升和机壳共振；
6. Wi-Fi/BLE、多个热点、TLS、后端故障和自动降级；
7. 连续整机压力运行，记录 CPU、栈、RAM、PSRAM、Flash 和丢帧；
8. 检查所有接口、开关、螺丝和电池均可维护；
9. 保存最终接线表、GPIO、照片、日志、固件尺寸和外壳版本。

完成标准：所有必需项目达到 `IN-ENCLOSURE`，才算硬件完成。
