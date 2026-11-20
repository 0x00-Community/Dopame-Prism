# SPEC-10 — Journal & Recovery / 持久化恢复

> 状态：Draft for Implementation · 版本：1.0.0 · 语言：C++17 + TypeScript · 责任层：S2/S3

## 1. 目标与边界

本规范定义 **Journal & Recovery / 持久化恢复** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-01, SPEC-02, SPEC-07。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 事务写入必须有 WAL/journal 或等价的原子持久化策略。
2. **MUST** Checkpoint 记录 schemaVersion、revision、asset manifest 与校验和。
3. **MUST** 崩溃后只恢复到完整旧版或完整新版，不得暴露半次提交。
4. **MUST** 迁移过程先做备份/临时构建，失败时恢复原文件。
5. **MUST** 自动保存与正式导出是两个不同状态机；不得覆盖用户原件。

## 4. 接口与数据模型

- `IJournal::append/flush/replay/checkpoint`
- `Checkpoint{revision,manifestHash,journalOffset}`
- `RecoveryReport{recoverable,missingAssets,restoredRevision}`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] 在 commit 每个 I/O 阶段强制杀死 Worker，重启后状态一致。
- [ ] 损坏 checkpoint 不覆盖最后一份可读备份。
- [ ] 异步保存中断后打开文档不会出现半写 PSD。
- [ ] 文档化接口版本、跨平台差异、性能观测和仍未验证的假设。
- [ ] 对应代码、测试及示例由 CI 执行，不以“设计完成”代替“功能完成”。

## 7. 落地交付物

- 头文件/Schema/实现代码与单元测试。
- 最小端到端调用样例及失败路径样例。
- 维护人员、版本变更记录、已知平台限制。

## 8. 官方平台边界

Dopame 公开 API 与本规范的自研接口严格分开。有关 `acde:inspect`、ServiceContext、Backend 和原生启动能力，以官方最新文档及本地 SDK 实测为准：https://docs.dopame.ai/zh/reference/service/ 。
