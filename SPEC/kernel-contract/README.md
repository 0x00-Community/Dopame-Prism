# 接口契约与验证边界

本目录保存 C++17 基线的两个类型文件和三个 JSON Schema 原件。它们为开发与评审提供边界。此处的 smoke 只构造事务、校验类型及默认值。

| 文件 | 使用方与职责 | 对应规范 |
|---|---|---|
| [EditorKernelContracts.hpp](contracts/EditorKernelContracts.hpp) | C++17 内核接口。定义稳定 ID、事务、六类 EditOp、预览句柄、提交回执与错误码 | SPEC-01 / 02，瓦片引用关联 03 |
| [AgentEditingGateway.ts](contracts/AgentEditingGateway.ts) | 产品自研应用网关。查询、解析、校验、预览、提交、撤销、取消、订阅和能力发现 | SPEC-02 / 08 / 09 |
| [document-ir.schema.json](contracts/document-ir.schema.json) | 持久文档的 wire 形态、节点结构与版本 | SPEC-01 |
| [edit-transaction.schema.json](contracts/edit-transaction.schema.json) | 事务信封、预期修订、操作与主体策略 | SPEC-02 / 08 |
| [native-rpc.schema.json](contracts/native-rpc.schema.json) | Worker 控制消息、方法名与载荷信封 | SPEC-06。二进制资产和瓦片另由 SPEC-07 规定 |

## 跨语言对接仍需明确的字段

| 边界 | 当前草案差异 | 联调前应固定的行为 |
|---|---|---|
| 事务与权限 | TS 使用 `transactionId`、`expectedRevision`、`principal`；wire 要求 `transaction_id`、`expected_revision`、`origin`、`policy`；C++ 保存 `id`、`expected_revision`、`PolicyContext` | 显式编码转换，明确授权凭据的验证及批准结果的来源；用同一事务做双向测试 |
| 操作参数 | C++ 的 `ApplyMaskStroke` 带 ROI，TS 的 `mask.stroke.apply` 仅声明 `strokeAssetId`，wire 将 `args` 约束为一般对象 | 明确 ROI 来源、坐标域及缺失参数行为，按操作验证参数 |
| 修订号范围 | C++ 为 `uint64_t`，TS 为 `number`，现行 Schema 只设非负整数 | 固定跨语言可精确表示的区间或编码，覆盖边界值的往返 |
| 控制面幂等与超时 | SPEC-06 要求 session、trace、deadline 和幂等键；当前信封必须字段仅 `protocol_version/request_id/method/payload`，trace/deadline 是可选字段 | 定义会话与副作用调用的幂等字段位置、重放行为及兼容策略 |
| Agent 能力范围 | 设计包含 propose、订阅与能力发现。TS 暴露 subscribe，当前 RPC 方法枚举没有对应订阅或 propose 方法 | 明确应用内操作和需要新增的 wire 方法；旧版本明确返回支持范围 |
| 预览、撤销与扩展格式 | C++、TS、wire 分别描述不同详细程度的快照、对象和操作。旧 STD-003 涉及 Redo，当前类型声明只给 Undo | 固定消息示例、联合变体与测试向量，约定可选字段、版本迁移和 Redo 的能力状态 |

SPEC-03/04/05/07/10/11/12/13 中还有仅以规范表达的模型，例如 BufferLease、Job、Journal、插件入口和 WorkerManifest。稳定插件 C ABI 在 SPEC-11 有要求，当前这五份文件中没有可发布的 C ABI。历史 C++20 导出的示例声明未收入当前构建。

## 运行原版类型示例

在规格包根目录（本仓库的 `SPEC/`）执行以下命令。

```bash
cmake -S kernel-contract -B build-contract
cmake --build build-contract --config Release
ctest --test-dir build-contract -C Release --output-on-failure
```

在已有 C++17 编译器的 Linux 或 macOS 环境，也可直接执行。

```bash
c++ -std=c++17 -Ikernel-contract/contracts kernel-contract/tests/contracts_smoke.cpp -o /tmp/dopame-prism-contract-smoke
/tmp/dopame-prism-contract-smoke
```

这次整理在 Linux 上运行了 C++17 类型示例，并按 Draft 2020-12 检查三份 Schema。宿主启动、GPU、消息互通、格式往返和 Agent 端到端编辑需要单独的运行时与样本。
