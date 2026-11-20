# SPEC-09 — Agent-Native Runtime / 原生 Agent 接口

> 状态：Draft for Implementation · 版本：1.0.0 · 语言：C++17 + TypeScript · 责任层：A0–A3

## 1. 目标与边界

本规范定义 **Agent-Native Runtime / 原生 Agent 接口** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-01, SPEC-02, SPEC-06, SPEC-08。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 系统 UI 观察与编辑器 DocumentSemanticAPI 是两个独立命名空间。
2. **MUST** Agent 通过 query/resolve/propose/validate/preview/commit/undo/subscribe 操作文档。
3. **MUST** 所有 Agent 提议都编译为与人类 UI 同一种 Typed EditTransaction。
4. **MUST** 语义定位结果必须绑定稳定对象 ID、置信度与 documentRevision；失效后须重新 resolve。
5. **MUST** 运行时必须限制 token、模型推理、GPU 时间、外部上传与最大编辑 ROI；保留审计轨迹。

## 4. 接口与数据模型

- `AgentEditingGateway.ts`
- `SemanticTarget{objectId,roi,revision,confidence}`
- `CapabilityRegistry{operation,schema,permission,costEstimate}`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] 无 UI 自动点击时 Agent 可完成创建图层、修改遮罩、预览、提交、撤销。
- [ ] 使用过期 revision 的 resolve 结果无法静默写入。
- [ ] 未授权网络模型调用被拒，且可查到 trace/audit。
- [ ] 文档化接口版本、跨平台差异、性能观测和仍未验证的假设。
- [ ] 对应代码、测试及示例由 CI 执行，不以“设计完成”代替“功能完成”。

## 7. 落地交付物

- 头文件/Schema/实现代码与单元测试。
- 最小端到端调用样例及失败路径样例。
- 维护人员、版本变更记录、已知平台限制。

## 8. 官方平台边界

Dopame 公开 API 与本规范的自研接口严格分开。有关 `acde:inspect`、ServiceContext、Backend 和原生启动能力，以官方最新文档及本地 SDK 实测为准：https://docs.dopame.ai/zh/reference/service/ 。
