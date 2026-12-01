# SPEC-02 — Typed Edit Transaction / 编辑事务

> 状态：Draft for Implementation · 版本：1.0.1（2026-11-21 平台修订） · 语言：C++17 + TypeScript · 责任层：S3

## 1. 目标与边界

本规范定义 **Typed Edit Transaction / 编辑事务** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-01。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 所有写入必须通过 validate → optional preview → commit 路径；Preview 禁止修改正式 Revision。
2. **MUST** Transaction 提交必须校验 expectedRevision 与 principal 权限，支持原子性、幂等 TxId、冲突拒绝。
3. **MUST** 一组 EditOp 要么全部成功，要么全部不生效；Undo 保留语义操作或可恢复差分。
4. **MUST** 读操作不要求独占写锁；写锁粒度与多文档并发策略必须文档化。
5. **MUST** 成功提交返回 revision、影响对象、影响瓦片、journalId。

## 4. 接口与数据模型

- `EditTransaction{txId,documentId,expectedRevision,ops,policy,traceId}`
- `IEditorKernel::validate/preview/commit/undo`
- `edit-transaction.schema.json`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] 两名客户端基于相同 Revision 同时提交时只能有一个成功。
- [ ] 相同 TxId 重试不可重复应用操作。
- [ ] 故意在第 N 个 op 失败时检查整个事务回滚。
- [ ] 文档化接口版本、跨平台差异、性能观测和仍未验证的假设。
- [ ] 对应代码、测试及示例由 CI 执行，不以“设计完成”代替“功能完成”。

## 7. 落地交付物

- 头文件/Schema/实现代码与单元测试。
- 最小端到端调用样例及失败路径样例。
- 维护人员、版本变更记录、已知平台限制。

## 8. 官方平台边界

Dopame 公开 API 与本规范的自研接口严格分开。平台能力、限制与实测数据以 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md) 为准（v1.1 起取代官方网页文档作为依据），并注明会话 / 宿主与运行时版本。
