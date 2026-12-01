# SPEC-12 — Observability & QA / 可观测与质量

> 状态：Draft for Implementation · 版本：1.2.0（2026-11-21 平台修订 v1.2） · 语言：C++17 + TypeScript · 责任层：全层

## 1. 目标与边界

本规范定义 **Observability & QA / 可观测与质量** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-01, SPEC-02, SPEC-03, SPEC-04, SPEC-05, SPEC-06, SPEC-07, SPEC-08, SPEC-09, SPEC-10。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 每次用户操作和 Agent 操作获得同一 traceId，贯穿 UI→Backend→Worker→GPU。
2. **MUST** 记录 P50/P95 交互延迟、FPS、tile miss/hit、内存/显存峰值、缓存重算、GPU 健康度。
3. **MUST** 标准化错误码与敏感数据脱敏；默认不上传用户图像。
4. **MUST** 构建确定性 golden images、并发压力、取消/崩溃注入和跨后端回归测试。
5. **MUST** 性能目标与实测结果必须分列，不得把设计预算宣称为测试指标。

## 4. 接口与数据模型

- `TraceContext{traceId,spanId,txId,documentRevision}`
- `QualityGate{testSuite,platform,threshold,measured}`
- `CI: C++17/TS schema/tests/golden regression`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] 一个 traceId 能串联调用链与 tile 操作。
- [ ] CI 检测 CPU/GPU golden-image 漂移。
- [ ] 敏感文件路径、图像和模型密钥不出现在默认日志。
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

- GPU 段计时：WebGPU timestamp-query（适配器支持时，M4 实测可用）；WebGL 没有计时查询 [S][M]。
- 每次性能或验收记录必须包含：运行时版本或源码提交（`acdev --version`、`ACDEV_RUNTIME`、工作区 `build/PROVENANCE.txt`）、运行形态（会话/宿主）、Backend 的 JS 运行时（Bun/Node）、会话的 `ACDE_RENDER` 模式（ARCH-EDIT-001 T13）。
- Worker 线程的 CPU 时间计入所属 web 的 `cpuMs`；没有 `performance.memory` [S]。

