# SPEC-05 — CPU/GPU Operator & Scheduler / 算子调度

> 状态：Draft for Implementation · 版本：1.0.0 · 语言：C++17 + TypeScript · 责任层：S4/S5

## 1. 目标与边界

本规范定义 **CPU/GPU Operator & Scheduler / 算子调度** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-03, SPEC-04。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 以 C++17 定义稳定的 IImageOp 语义层，不暴露平台 GPU 句柄给上层文档对象。
2. **MUST** 每个算子声明输入/输出格式、ROI 扩展、tile halo、确定性、并行性及缓存键。
3. **MUST** 优先 CPU reference 语义，然后实现 CPU SIMD 与 Metal/D3D12/Vulkan 后端。
4. **MUST** 运行时按设备能力、数据规模、传输成本和预算选择后端；CPU fallback 必须存在。
5. **MUST** 建立 Effect DAG 的脏区传播、任务取消、异步完成和调度优先级。

## 4. 接口与数据模型

- `IImageOp::describe/execute`
- `OpDescriptor{inputs,output,halo,determinism,requiredCapabilities}`
- `BackendRegistry::select/execute`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] 无 GPU、GPU 丢失、驱动报错后 CPU fallback 可完成基础编辑。
- [ ] 各后端与 CPU reference 进行 golden-image 对比。
- [ ] 只修改一个 tile 后没有不必要的整图重算。
- [ ] 文档化接口版本、跨平台差异、性能观测和仍未验证的假设。
- [ ] 对应代码、测试及示例由 CI 执行，不以“设计完成”代替“功能完成”。

## 7. 落地交付物

- 头文件/Schema/实现代码与单元测试。
- 最小端到端调用样例及失败路径样例。
- 维护人员、版本变更记录、已知平台限制。

## 8. 官方平台边界

Dopame 公开 API 与本规范的自研接口严格分开。有关 `acde:inspect`、ServiceContext、Backend 和原生启动能力，以官方最新文档及本地 SDK 实测为准：https://docs.dopame.ai/zh/reference/service/ 。
