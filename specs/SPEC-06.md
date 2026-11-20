# SPEC-06 — Native RPC / 控制面协议

> 状态：Draft for Implementation · 版本：1.0.0 · 语言：C++17 + TypeScript · 责任层：S1/S2

## 1. 目标与边界

本规范定义 **Native RPC / 控制面协议** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-01, SPEC-02。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 控制面必须是带版本的、结构化、可验证消息协议；C++17 Worker 不能依赖前端框架。
2. **MUST** 请求包括 protocolVersion/requestId/sessionId/method/traceId/deadlineMs；响应必须有规范错误码。
3. **MUST** 建立 handshake 协商 schemaVersion、capabilities、limits、endianness；不兼容时明确拒绝。
4. **MUST** 所有有副作用调用支持 idempotencyKey；取消与过期请求不可形成隐式提交。
5. **MUST** 本机传输应具备身份验证、权限隔离和长度限制；不能开放无鉴权公网端口。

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

Dopame 公开 API 与本规范的自研接口严格分开。有关 `acde:inspect`、ServiceContext、Backend 和原生启动能力，以官方最新文档及本地 SDK 实测为准：https://docs.dopame.ai/zh/reference/service/ 。
