# SPEC-06 — Native RPC / 控制面协议

> 状态：Draft for Implementation · 版本：1.3.0（2026-12-06 系统审查承接 v1.3.0，新增 §10；上一版 1.2.3：2026-11-22 平台修订 v1.2.6；实测数据换成 libacde `3515cfb` 的结果） · 语言：C++17 + TypeScript · 责任层：S1/S2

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

## 10. 审查承接（v1.3.0）：请求标识与重启后的回执

本节承接审查报告 §2.2、§4.5 与 T10、T21 中关于重试的部分。MUST 编号不变，下列要求细化 MUST 4（有副作用调用的幂等键）。对外 Agent 路由本身暂缓，见 SPEC-09 §10。

### 10.1 审查观测与代码核对（419a77f3）

审查报告指出，外部调用方需要能提交预期文档版本、能查询单笔请求的最终结果，而开放对外编辑路由还要解决断线重试时的重复执行问题（审查报告 §2.2）。D13 读代码补充了现状：页面以 `transaction_id` 作为提交的 `idempotency_key`，Worker 在 `Service::replay` 中按这个键返回已记录的回执（编辑器 `docs/protocol.md` §0.3）。但回执只存在 Worker 进程内的缓存里，最多 256 条（`kIdempotencyCapacity`，`native/include/editor/worker/service.hpp`）。日志虽然在每一步记录 `transaction_id`，重启后却不按它重建回执索引。因此同一 Worker 进程内的重复提交只生效一次；Worker 重启后的重试只受版本检查保护，得到的是版本冲突，而不是首次的回执。这是代码阅读的结论，没有实测。

### 10.2 要求

1. 有副作用的请求携带请求标识（现行字段为 `idempotency_key`，事务用 `transaction_id`）。同一标识的重试，无论发生在断线重连之后还是 Worker 重启之后，都返回首次记录的回执，不再执行，也不以版本冲突代替回执。
2. 回执索引随日志持久化。重启后可以按请求标识查询单笔请求的最终状态，状态区分已提交、已拒绝和未知。
3. 跨文档作业的每一步各自携带请求标识，作业回执按步骤汇总（SPEC-02 §10）。

### 10.3 补充验收

- [ ] 对已经确认的请求断线重试，再在 Worker 重启后查询，核对同一请求只执行一次，并且两次都拿到同一份回执（审查报告 §4.5 命令注册一项）。
- [ ] 回执缓存溢出（超过容量）之后，按请求标识查询仍能从日志得到最终状态。
