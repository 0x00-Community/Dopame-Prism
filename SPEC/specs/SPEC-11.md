# SPEC-11 — Plugin ABI / 插件边界

> 状态：Draft for Implementation · 版本：1.1.1（2026-11-22 平台修订 v1.2.6） · 语言：C++17 + TypeScript · 责任层：S1/S4

## 1. 目标与边界

本规范定义 **Plugin ABI / 插件边界** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-05, SPEC-06, SPEC-08。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 插件不得直接写 DocumentGraph 内存；修改必须经过事务边界。
2. **MUST** 插件对外使用带版本的 C ABI 或 RPC，不跨 ABI 暴露 std::string/vector/exception。
3. **MUST** 资源句柄与 BufferLease 生命周期可审计；插件不可私自长期持有 GPU 资源。
4. **MUST** 能力注册明确格式、输入模式、权限、取消语义和 UI 参数 Schema。
5. **MUST** 优先隔离进程承载不可信插件，崩溃不影响主编辑器。

## 4. 接口与数据模型

- `PluginManifest{abiVersion,operations,permissions,targets}`
- `extern "C" editor_plugin_entry_v1 或 RPC`
- `CapabilityRegistry::registerPlugin`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] 故意崩溃插件不损坏文档及主进程。
- [ ] 不兼容 ABI 版本在加载前被拒绝。
- [ ] 卸载插件后资源租约全部释放。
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

- 平台没有原生插件 ABI，也没有进程隔离或沙箱 [S]。不可信插件必须由产品自建隔离：独立进程 + Linux 上的 bwrap + JSON 行协议 + 心跳与进程组回收。第一方桌面 dopame 的第三方插件宿主就是这种做法（dopame `docs/plugins.md`），可以照搬。
- GPU 插件只能提交 WGSL 作业给页面调度器，不能直接持有 GPU 设备。
- 原生 Worker 和插件进程**不得 exec 系统程序**（v1.2.6，产品自律）[S]：系统总管只按 uid、logind 会话和程序路径（`/usr/lib/acdes/acdes`）接纳会话进程，同一用户的原生进程 exec 该程序并注入代码后可能冒充会话、自己批准系统操作（G36，源码推断，待实机验证）。编辑器的原生代码只运行随包的二进制，不调用 shell 和系统程序；插件宿主同样限制。

