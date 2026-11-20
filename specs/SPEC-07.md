# SPEC-07 — Asset Data Plane / 分块数据通道

> 状态：Draft for Implementation · 版本：1.0.0 · 语言：C++17 + TypeScript · 责任层：S2

## 1. 目标与边界

本规范定义 **Asset Data Plane / 分块数据通道** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-03, SPEC-06。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 大图、PSD、缓存与 GPU 结果只能通过分块 I/O、共享内存或受控文件句柄传输。
2. **MUST** 控制消息仅承载 AssetRef/TileTicket/元数据，数据通道传像素块。
3. **MUST** AssetStore 提供哈希校验、流式读取、seek/range、写临时文件与原子 rename。
4. **MUST** 跨进程引用采用 owner/lease/expiry 协议；禁止无界增长。
5. **MUST** 不得假设 Dopame WebGL 与 Native GPU 纹理支持零拷贝；先使用可靠的像素回传路径。

## 4. 接口与数据模型

- `AssetRef{assetId,uriScope,sha256,size,mime}`
- `TileTicket{tileKey,leaseId,byteCount,transport}`
- `IDataPlane::readRange/writeChunks/cancel`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] 超过 64MiB 的资产流式传输且峰值内存受控。
- [ ] 单块损坏可检测、重传且不污染正式文档。
- [ ] 取消/断连后 lease 可回收且未授权路径不可访问。
- [ ] 文档化接口版本、跨平台差异、性能观测和仍未验证的假设。
- [ ] 对应代码、测试及示例由 CI 执行，不以“设计完成”代替“功能完成”。

## 7. 落地交付物

- 头文件/Schema/实现代码与单元测试。
- 最小端到端调用样例及失败路径样例。
- 维护人员、版本变更记录、已知平台限制。

## 8. 官方平台边界

Dopame 公开 API 与本规范的自研接口严格分开。有关 `acde:inspect`、ServiceContext、Backend 和原生启动能力，以官方最新文档及本地 SDK 实测为准：https://docs.dopame.ai/zh/reference/service/ 。
