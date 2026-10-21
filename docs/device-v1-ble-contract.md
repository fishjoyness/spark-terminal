# Spark 小台子 device-v1 BLE 契约

更新时间：2026-08-17（Asia/Shanghai）  
状态：App 与正式 ESP-IDF 固件共同使用的冻结协议；真机烧录验收前不得写成 BENCH TESTED。

## 1. 安全边界

- BLE GATT 的命令和响应特征都必须要求加密连接；未完成 LE Secure Connections 配对时拒绝读写。
- 小台子每次进入配网模式生成新的 6 位屏幕配对码，10 分钟后或退出配网模式立即失效。
- Wi-Fi 密码只存在于 App 当前输入框、加密 BLE 写入缓冲和小台子本机受保护存储；不得上传 Spark 后端、回显、埋点或写日志。
- App 只把后端生成的一次性账号配对码经 BLE 交给小台子；小台子自己通过正式 HTTPS 调用 `/api/device/pair` 并把返回的 Device Token 存入本机。
- App 和 ESP32 均不得保存或硬编码手机号、用户密码、JWT、数据库密码或云厂商密钥。
- 正式固件的 API 根地址固定为 `https://api.spark.yelujoy.cn`，TLS 使用 ESP-IDF 证书包校验；普通用户界面不提供地址或 CA 输入框。

## 2. GATT

| 项目 | UUID | 权限 |
|---|---|---|
| Spark terminal service | `7a310001-6b56-4f53-8f45-535041524b31` | 广播 |
| command | `7a310002-6b56-4f53-8f45-535041524b31` | 加密写 |
| response | `7a310003-6b56-4f53-8f45-535041524b31` | 加密 notify |

- 编码统一为 UTF-8 JSON，协议字段固定为 `"protocol":"device-v1"`。
- App 每次命令生成 UUID `requestId`；响应必须原样返回同一个 `requestId`。
- 双方协商 MTU 517，单条 JSON 上限 500 字节。超过上限直接拒绝，不拆包、不把密码写入临时文件。
- 响应统一为：`{"requestId":"...","ok":true,"data":{...}}`；失败为：`{"requestId":"...","ok":false,"error":"...","message":"..."}`。

## 3. 命令

所有命令都包含本次屏幕 `verificationCode`。密码字段只允许出现在 `wifi.upsert`。

| `op` | 请求额外字段 | 响应 `data` |
|---|---|---|
| `wifi.list` | 无 | `profiles:[{ssid,priority}]`，绝不含密码 |
| `wifi.upsert` | `ssid,password` | `profiles` |
| `wifi.delete` | `ssid` | `profiles` |
| `wifi.reorder` | `ssids` | `profiles` |
| `account.bind` | `pairingCode` | `state`；绝不返回 Device Token |
| `status` | 无 | 诊断 DTO |

Wi-Fi 规则：最多 5 个；同 SSID 更新密码；删除和排序只修改小台子本机；每个返回对象只有 SSID 和优先级。

## 4. 真实状态 DTO

```json
{
  "state": "SYNCED",
  "apiVersion": "device-v1",
  "catalogVersion": 2,
  "plansVersion": "server-value",
  "firmwareVersion": "0.1.0",
  "lastSyncedAt": "2026-08-17T23:45:00+08:00"
}
```

`state` 只允许以下值，并且必须来自本机存储、BLE 与真实 HTTP 结果：

- `LOCAL`：离线仍可本地运行，尚无可确认的云端状态。
- `PENDING_PROVISIONING`：没有可用 Wi-Fi。
- `PENDING_BINDING`：已联网但没有有效 Device Token。
- `SYNCING`：正在配对、拉取或补传。
- `SYNCED`：最近一次真实 device-v1 请求成功且无待传事件。
- `REVOKED`：后端明确返回设备已撤销/Device Token 无效。
- `NEEDS_CONFIRMATION`：真实业务冲突，需要用户在 App 确认。

fixture、编译期演示数据和单纯“发起过请求”均不得产生 `SYNCED`。

## 5. 后端和课程网址

- 设备绑定：`POST /api/device/pairing-codes`、`POST /api/device/pair`、`GET /api/device/connected`、`DELETE /api/device/connected/{id}`。
- 设备读取与专注：沿用现有 `/api/device/bootstrap`、`/dashboard`、`/focus/start`、`/focus/{id}/complete`，不新建平行 dashboard。
- 课程网址属于 App 用户配置：`GET/PUT /api/my/spark-terminal/activity-links`。最多 5 个 HTTPS `OPEN_URL`，复用 `user_study_activity_preset`，不保存 Wi-Fi 信息。
- 语音、千问和课程网址始终为三条分离的配置链路。
