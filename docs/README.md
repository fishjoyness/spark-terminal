# Spark 小台子文档入口

更新时间：2026-08-18

正式文档只看这四份：

1. `spark-terminal-system-design-spec-v2.md`：产品、交互、同步、语音与软件边界；
2. `hardware-reference.md`：已确认硬件尺寸、电气硬约束、当前构建证据和未锁定数据；
3. `hardware-execution-plan.md`：从当前状态到整机完成的全部硬件步骤；
4. `ui-visual-spec.md`：六张业务页和辅助页面的视觉验收规范。

UI 图片统一放在 `assets/`。5 科/16 活动与设备 API 的机器真源仍在后端仓库：

- `D:\DevSpace\spark_backend\docs\study-terminal-activity-catalog.json`
- `D:\DevSpace\spark_backend\docs\device-api-v1.openapi.yaml`
- `D:\DevSpace\spark_backend\docs\device-api\fixtures\`
- `D:\DevSpace\spark_backend\docs\study-terminal-ai-voice-software-handoff.md`

`D:\DevSpace\spark_terminal_firmware` 是旧的纯主机测试与历史代码目录，不是正式 ESP-IDF
工程，也不再维护第二套硬件说明。

`device-v1-ble-contract.md` 是尚未启用的 BLE 传输草案，不是第五份产品真源；当前
`DEVICE_API` 构建明确不链接该 BLE 实现。App 传输协议和统一 NVS 架构冻结前，不得把它
描述为已完成配网。

## 后续每轮如何更新

以后不再新增同类专题文件，也不保留已被替换的旧尺寸或已完成待办。

| 新信息类型 | 只更新这里 | 处理方式 |
|---|---|---|
| 实物尺寸、丝印、电压、照片结论、真机测试结果 | `hardware-reference.md` | 在原条目直接替换为最新结果，并更新证据等级 |
| 安装顺序、验收门槛、下一步操作 | `hardware-execution-plan.md` | 只保留尚未完成的步骤；完成后写入结果文件，不保留旧待办 |
| 产品边界、交互、同步、AI、App/后端契约 | `spark-terminal-system-design-spec-v2.md` | 原位更新正式结论 |
| 屏幕像素、颜色、页面和覆盖层 | `ui-visual-spec.md` 与 `assets/` | 原位更新规范和对应正式预览 |

每轮结束都执行：合并新旧实测数据、删除被替换的内容、检查链接和测试路径，并只更新
`D:\DevSpace\HANDOFF.md` 的当前起点。除非出现一种全新的交付物，否则不新建第六份说明文档。
