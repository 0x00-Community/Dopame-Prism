# SPEC-07 — Asset Data Plane / 分块数据通道

> 状态：Draft for Implementation · 版本：1.2.3（2026-11-22 平台修订 v1.2.6；实测数据换成 libacde `3515cfb` 的结果，补工作区修复与编辑器实测备注） · 语言：C++17 + TypeScript · 责任层：S2

## 1. 目标与边界

本规范定义 **Asset Data Plane / 分块数据通道** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-03, SPEC-06。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 大图、PSD、缓存与 GPU 结果只能通过分块 I/O 或受控文件句柄传输。平台目前**没有**页面↔原生的共享内存（缺口 G2），该选项在缺口解决前不可用。
2. **MUST** 控制消息仅承载 AssetRef/TileTicket/元数据，数据通道传像素块。
3. **MUST** AssetStore 提供哈希校验、流式读取、seek/range、写临时文件与原子 rename。
4. **MUST** 跨进程引用采用 owner/lease/expiry 协议；禁止无界增长。
5. **MUST** 不得假设 Dopame 页面 GPU 与原生 GPU 之间有零拷贝：平台不支持 `importExternalTexture`，`launch.embed` 返回 501（缺口 G3）。跨进程像素回传只用于视口刷新、提交同步和导入导出，**不用于每帧反馈**。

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

Dopame 公开 API 与本规范的自研接口严格分开。平台能力、限制与实测数据以 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md) 为准（v1.1 起取代官方网页文档作为依据），并注明会话 / 宿主与运行时版本。

## 9. 平台约束（v1.1）

以下事实来自 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md)（[S] 源码 / [M] 实测）。平台缺口编号 G1–G13 见该文件 §5。

- `acde:fs` 限制 [S][M]：整文件读写 64 MiB；`readRange`/`writeChunk` 每次 16 MiB（超限 `EFBIG`/413）；`getFile()` 超过 64 MiB 时按 4 MiB 流式读。main 实测写 0.92–1.69 GB/s、`readRange` 2.9–3.6 GB/s。
- 超过 64 MiB 的 File/Blob 不能经 postMessage、fetch、IndexedDB、WebSocket 传递（NotReadableError），fetch 请求体会整体缓冲（G24）[S]：读取一律用 `stream()`（每次 4 MiB）或 `slice()` 分块，每块单独发送。上游 main 没有 `crypto.subtle`（G12），按需读的 Blob 不能直接作请求体；工作区 `ps/m8-io`（libacde `d88cdb3` 的 `crypto.subtle.digest`、`46d8860` 的按需读 Blob 请求体，PR libacde #2）已补，**未进上游**，产品不得假定平台有这两项（工作区 `docs/os/web-crypto-blob-body.md`）。
- 用户文件交给原生 Worker 的唯一路径是“页面句柄流式读 → POST/流给 Backend → stdio 给 Worker”（缺口 G7）。不得依赖 `acde:fs` 私有目录在磁盘上的实际位置（`~/.local/share/acde/files/<id>/`）让 Backend 直接读取，这是未写进文档的实现细节。
- 传输实测（main）[M]：页面→Backend 流式下载 1.03–1.34 GB/s；POST 0.35–0.99 GB/s，Bun 下单个请求体超过 128 MiB 失败；WebSocket（只在 Bun）消息 ≤4 MiB；页面→Backend→Worker 往返 64 MB 576–829 MB/s（对机器负载敏感）；4K 视口 40 块 512² 瓦片 34–43 ms。分块建议：HTTP 单个请求 ≤64 MiB，WebSocket 消息 ≤4 MiB（G18）。
- 编辑器实测（工作区，不是平台事实）：编辑器已实现分块资产数据面（编辑器 `docs/protocol.md` §3.1）；193 MiB 的 PNG 按 25 块 × 8 MiB、逐块哈希上传，用时 326 ms（macOS 宿主，工作区运行时 `acdev-os-46d8860-9647c4f`，依赖上一条的工作区修复）。

