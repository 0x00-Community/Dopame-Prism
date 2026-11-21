# SPEC-09 — Agent-Native Runtime / 原生 Agent 接口

> 状态：Draft for Implementation · 版本：1.2.1（2026-11-21 平台修订 v1.2.1） · 语言：C++17 + TypeScript · 责任层：A0–A3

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

Dopame 公开 API 与本规范的自研接口严格分开。平台能力、限制与实测数据以 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md) 为准（v1.1 起取代官方网页文档作为依据），并注明会话 / 宿主与运行时版本。

## 9. 平台约束（v1.1）

以下事实来自 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md)（[S] 源码 / [M] 实测）。平台缺口编号 G1–G13 见该文件 §5。

- 第三方应用不能使用 `ctx.inspect` 和 shell 模块（`inspect` 只给桌面服务，页面上没有定义）[S]，所以 A0（System Observer）只有在编辑器作为第一方桌面组件发布时才实现；第三方发行版只实现 A1–A3。第三方应用**可以**在清单 `services` 中声明并使用当前桌面提供的服务（如 dopame 的 `agentrt`、`npu`、`assistant`），但它们不是 RFC 标准、只在 dopame 桌面中存在、且不校验调用方（G17、G20），只能作为可选增强。编辑器不声明 `desk`、`store`（G17、G29）；声明 `assistant` 时只用对话类方法，不调 `waiting.*`、`secrets.*`、`setModelProvider`、`settings.*`、`plugins.*`。
- 宿主窗口（开发机）没有管家，也没有服务，A0 只能在 Dopame OS 会话中开发和验收 [S]。
- 第一方桌面 dopame 的 agent 栈（assistant 服务、agentrt、pi + bwrap jail）可作为 A2 预算与隔离的参照（dopame `docs/harness.md`）。
- NPU：Dopame 硬件可配 Calculet NPU 卡（前面是 vLLM 服务），应用只能经 dopame 私有服务 `acde:npu` 访问 [S]。P16 ModelProvider 把它作为可选后端，默认走产品自己的模型接入（G20）。

