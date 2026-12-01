# SPEC-06 — Native RPC / 控制面协议

> 状态：Draft for Implementation · 版本：1.2.3（2026-11-22 平台修订 v1.2.6；实测数据换成 libacde `3515cfb` 的结果） · 语言：C++17 + TypeScript · 责任层：S1/S2

## 1. 目标与边界

本规范定义 **Native RPC / 控制面协议** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-01, SPEC-02。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 控制面必须是带版本的、结构化、可验证消息协议；C++17 Worker 不能依赖前端框架。
2. **MUST** 请求包括 protocolVersion/requestId/sessionId/method/traceId/deadlineMs；响应必须有规范错误码。
3. **MUST** 建立 handshake 协商 schemaVersion、capabilities、limits、endianness；不兼容时明确拒绝。
4. **MUST** 所有有副作用调用支持 idempotencyKey；取消与过期请求不可形成隐式提交。
5. **MUST** 本机传输应具备身份验证、权限隔离和长度限制；不能开放无鉴权公网端口。平台约束：Backend 的 `listen()` 被改写为运行时目录下的 unix socket（macOS 路径不超过 104 字节），只有本应用页面能经运行时访问；Backend↔原生 Worker 使用 stdio 帧协议（父子进程私有管道），不另开 socket。

## 4. 接口与数据模型

- `native-rpc.schema.json`
- `session.handshake/document.snapshot/edit.validate/edit.preview/edit.commit/job.cancel`
- `RpcError{code,details,retryable,traceId}`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] 重放同一个 commit request 只修改一次。
- [ ] 发送过大/无效字段/旧版协议均得到结构化错误。
- [ ] 重启 Worker 后客户端重新协商并恢复或拒绝挂起任务。
- [ ] 文档化接口版本、跨平台差异、性能观测和仍未验证的假设。
- [ ] 对应代码、测试及示例由 CI 执行，不以“设计完成”代替“功能完成”。

## 7. 落地交付物

- 头文件/Schema/实现代码与单元测试。
- 最小端到端调用样例及失败路径样例。
- 维护人员、版本变更记录、已知平台限制。

## 8. 官方平台边界

Dopame 公开 API 与本规范的自研接口严格分开。平台能力、限制与实测数据以 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md) 为准（v1.1 起取代官方网页文档作为依据），并注明会话 / 宿主与运行时版本。

## 9. 平台约束（v1.1）

以下事实来自 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md)（[S] 源码 / [M] 实测）。平台缺口编号 G1–G13 见该文件 §5。

- 页面↔Backend：fetch/XHR/SSE 经运行时转发到 unix socket。**Backend 的 JS 运行时决定上限**（G18）：PATH 中有 Bun 时用 Bun（Dopame OS 上总是如此），RTT p50 0.075–0.092 ms，请求体上限 128 MiB，WebSocket 可用但消息超过 4 MiB 失败（尽管文档写单帧 16 MiB）；用 Node 时 RTT p50 0.19 ms，没有 WebSocket [M]。控制面用 HTTP；事件订阅用 SSE 或 WebSocket（只在 Bun）；握手时报告 Backend 的运行时。
- Backend↔原生 Worker：`u8 cmd | u32 len | payload` 帧协议，实测 6.0–8.3 GB/s [M]；Worker 在 stdin EOF 时必须退出。
- Backend 崩溃后 0.5 秒重启（每分钟最多 3 次）[S]：handshake 必须在每次重启后重做，挂起的请求返回 `retryable`。

