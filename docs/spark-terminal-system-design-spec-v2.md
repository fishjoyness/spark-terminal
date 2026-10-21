# Spark AI 语音实体终端系统设计书 V2

更新时间：2026-08-17  
状态：正式产品与系统边界。硬件尺寸读取 `hardware-reference.md`，实施顺序读取 `hardware-execution-plan.md`，屏幕细节读取 `ui-visual-spec.md`。

## 1. 产品定义

Spark 小台子是一台桌面专注终端，并逐阶段加入有限本地语音和在线 AI 语音。

```text
正式主控：YD-ESP32-23 / PCB 2022-V1.3 / ESP32-S3-N16R8
正式工具链：ESP-IDF v5.5.5
标称资源：16 MB Flash + 8 MB PSRAM，仍以 H0 程序读取为准
```

基础业务永远只有：

```text
START
COMPLETE
```

V1 不包含暂停/继续、番茄钟、25 分钟自动倒计时、常驻唤醒词或恐龙游戏。

## 2. 正式功能

### 2.1 基础终端

- 时间、日期、星期；
- 当前计划、下一计划、今日日程；
- 5 科 / 16 活动选择；
- START / COMPLETE 本地计时；
- 完成反馈、今日成就、低亮氛围；
- 离线队列、断电恢复、幂等与真正冲突保护；
- BLE 手机配网，最多保存 5 个热点；
- USB 与单节 18650 Battery Shield 供电。

### 2.2 语音与 AI

- 短按并松开绿键后开始聆听，最长 15 秒；
- 再按绿键可提前提交；
- 少量固定命令离线执行；
- 在线自由问答和 Spark 日程/统计查询；
- 受控 START 与请求 COMPLETE；
- 简短流式语音回答；
- AI 讲话时红键立即物理打断；
- 服务不可用时自动降级本地模式。

## 3. 正式页面与输入

六张常驻业务页：

1. 空闲主页；
2. 正在专注；
3. 今日日程；
4. 完成反馈；
5. 今日成就；
6. 息屏/低亮氛围。

Welcome、Goodbye、BLE 配网、冷启动断网、菜单、完成确认和语音状态是辅助页或覆盖层，
不是第七张业务页。双蓝火焰 Logo 只能等比例缩放，不得重画或改变颜色、比例和渐变。

### 3.1 EC11

- A→GPIO4、B→GPIO5、按压 C→GPIO6 已完成顺转、反转和按压真机验证，状态为
  `BENCH TESTED`；
- 旋转：浏览主页/日程/成就或移动菜单；
- 短按：进入菜单、下一级和确认选择；
- 不使用长按、双击或快捷开始。

### 3.2 绿键

双按钮模块使用 3.3 V：绿键 SW2→GPIO7、红键 SW1→GPIO8。短按、3 秒长按、长按抑制
短按和上电按住保护均已 `BENCH TESTED`；后续业务必须复用现有输入层。

- `READY_TO_START`：START；
- `COMPLETE_CONFIRM`：确认 COMPLETE；
- 空闲或 Running：短按进入 LISTENING；
- LISTENING：再按立即提交；
- 空闲主页/冷启动断网页长按 3 秒：BLE 配网；
- 长按成立后必须抑制原短按；计时中长按不进入配网。

### 3.3 红键

- SPEAKING：立即停止音频、拉低功放 SD、清队列、取消 responseId、丢弃迟到帧，并进入新的限时 LISTENING；
- LISTENING/PROCESSING：取消本轮语音并返回原页面；
- Running：进入完成确认；
- 完成确认：取消；
- 菜单：返回；
- 空闲主页长按 3 秒：保存、Goodbye、低功耗；
- Running 中长按不关机。

详细像素、文字、颜色、刷新和页面状态只在 `ui-visual-spec.md` 维护。

## 4. 业务与同步

活动代码、顺序和标签唯一真源：

`D:\DevSpace\spark_backend\docs\study-terminal-activity-catalog.json`

计划链路：

```text
Spark App Today 计划
-> Local-first 上传
-> 后端当前 businessDate 的 plans / plansVersion
-> 终端轮询变化
-> 自动拉取 bootstrap
```

手机尚未上传的离线草稿不会出现在终端，这是正常现象。

同步显示规则：

```text
已同步       不显示
离线/待同步  黄色 ● 待同步 N 条
正在同步     超过约 800 ms 才短暂提示
真正冲突     状态需要确认 / 请打开 Spark App
```

网络故障不等于冲突。START/COMPLETE 使用 `sessionId`、`clientRequestId`、`sequence`、
时间戳和 FIFO 自动恢复。只有终端与服务器各自存在两条不同且逻辑上不可能同时成立的
RUNNING，才冻结新写操作并交给 App 确认。

## 5. 配网与供电

- Spark App 通过 BLE 安全握手把 Wi-Fi 凭据直接写入设备；密码不上服务器、不进日志；
- 最多 5 个热点；同名更新密码，满额时由用户明确删除；
- 校园网页认证网络不保证可用；
- 正常关机先长按红键显示 Goodbye，再拨 Battery Shield 物理开关；
- 充电头只接 Battery Shield Type-C；Shield USB-A 给 ESP32 供电；
- 不边充边用，除非实际电源路径已验证；
- 不同时从电脑 USB 和 Battery Shield 向主板供电；
- 不伪造电量百分比，续航只用整机实测结果。

全部机械、电压和安全细节统一在 `hardware-reference.md`。

## 6. 本地语音

```text
绿键短按释放
-> 最长 15 秒录音
-> VAD 判断结束
-> 高置信本地命令直接执行
-> 未命中且在线：交给 Spark 后端 AI
-> 未命中且离线：提示仅支持本地命令
```

第一批本地命令：

- 开始学习：已有确认活动才开始，否则进入活动选择；
- 结束学习：只进入完成确认；
- 打开今日日程；
- 打开今日成就；
- 返回主页；
- 关闭屏幕；
- 现在几点（时间可信时）。

低置信、无声、超时或状态不允许时不得猜测执行。

## 7. 在线 AI

V1 主模型：

```text
qwen3.5-omni-flash-realtime
Function Calling = ON
供应商内置 Web Search = OFF
```

```text
ESP32 PCM
-> Spark 后端语音会话
-> 千问 Realtime
-> 后端校验工具、限额、序号和取消
-> 有界文本/音频流
-> ESP32 / MAX98357A / 喇叭
```

ESP32 不持有供应商 Key。DeepSeek 继续服务现有 App 文本 AI，千问终端设置不得覆盖
DeepSeek 设置。Realtime 阶段性不可用时可以退回 STT + DeepSeek + TTS，但不能把文本
能力描述成语音完成。

默认约束：回答约 60 个汉字以内；动作反馈优先 4～15 字；5 轮或 3 分钟后新会话；设置
每日/月费用和并发限制；默认不长期保存原始录音；日志不记录完整录音或对话。

### 7.1 工具

首批只读：

```text
get_today_schedule()
get_next_task()
get_today_stats()
get_current_focus()
search_web(query)
```

后续写操作：

```text
start_focus(activityCode, clientRequestId)
request_complete_focus(focusId)
```

所有工具由后端白名单执行并校验设备归属、活动目录、幂等、会话和冲突。搜索只接收 query，
结果视为不可信资料，不能自动触发 Spark 写操作；来源标题和链接保留到 App。

## 8. 固件资源原则

- 录音环形缓冲、播放队列、UI 大资源和模型工作区放 PSRAM；
- I²S DMA 描述符和关键 DMA 缓冲留在内部 DMA-capable RAM；
- 16 kHz、16-bit、mono 约 32 KB/s，15 秒约 480 KB；
- 先测 app、模型和资源镜像大小，再冻结分区和 OTA；
- 不提前保证 16 MB 能容纳双 OTA 与全部模型；
- 音频、网络、UI 和存储使用有界队列解耦；先测性能，再决定双核亲和性。

## 9. 软件边界

现有 `device-v1` 继续只负责时间、businessDate、plans、plansVersion、currentFocus、todayStats、
START、COMPLETE、ETag、幂等和冲突。语音、流式音频、工具、费用和取消使用独立契约。

App 入口：

```text
我的 -> 设置与支持 -> 小台子设置
```

App 管理 BLE Wi-Fi、设备绑定、语音开关、音量、测试音、AI/本地状态、千问设置、费用、
上下文清除、隐私和 OTA。DeepSeek 与千问设置分开保存和验证。

已知 V42/V43 不得修改；终端语音设置使用 V44。权威迁移源码不完整时，不宣称 Flyway
全链路通过。

语音路由边界：

```text
GET  /api/device/voice/capabilities
POST /api/device/voice/sessions
POST /api/device/voice/sessions/{id}/audio
POST /api/device/voice/sessions/{id}/cancel
```

至少包含 conversationId、utteranceId、responseId、deviceId、sequence，以及写操作的
clientRequestId。取消后所有旧 responseId 的迟到数据必须丢弃。

## 10. 完成判定

实施严格读取 `hardware-execution-plan.md`。主机模型、商品参数、图片核对、供应商 API 或
电脑构建均不能替代真机证据。

```text
HOST BUILT     电脑构建/主机测试
BENCH TESTED   开放式实物测试
IN-ENCLOSURE   装盒后的整机测试
```

只有最终硬件、业务、网络、电池、音频、语音、压力和可维护性全部达到 `IN-ENCLOSURE`，
才算 Spark 小台子完成。
