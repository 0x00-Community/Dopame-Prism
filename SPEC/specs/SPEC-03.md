# SPEC-03 — Tile & Buffer Ownership / 瓦片与内存

> 状态：Draft for Implementation · 版本：1.2.3（2026-11-22 平台修订 v1.2.6；实测数据换成 libacde `3515cfb` 的结果，补编辑器实测备注） · 语言：C++17 + TypeScript · 责任层：S2/S5

## 1. 目标与边界

本规范定义 **Tile & Buffer Ownership / 瓦片与内存** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-01。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 像素数据与控制消息分离；不允许通过 JSON 传完整图像。
2. **MUST** TileKey 包含 assetId、mip、xy、pixelFormat、colorEncoding 与 generation。
3. **MUST** 跨线程 CPU Buffer 用显式引用/移动语义；GPU 资源用 Fence 和生命周期管理。
4. **MUST** 设置 RAM/VRAM 预算、LRU/分级淘汰、pin/unpin、异步取消和安全释放。
5. **MUST** stride、endianness、alignment 与 ROI 必须明确；禁止越界写入和悬挂视图。

## 4. 接口与数据模型

- `TileDescriptor{key,w,h,stride,format,alphaMode,checksum}`
- `BufferLease{handle,owner,readOnly,expiresAt}`
- `ITileStore::acquire/release/prefetch/evict`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] 使用 ASan/TSan 在取消、并发写入和异常路径下无 UAF 与泄漏。
- [ ] 低内存预算运行触发受控淘汰而非进程 OOM。
- [ ] 4096² RGBA16F 多层场景仅传受影响的 ROI 瓦片。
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

- 页面中的像素必须放在 ArrayBuffer、WASM 内存或 GPU 缓冲里：它们不计入 `heapMb`（实测可分配 4 GB），而 JS 对象堆超过 `heapMb`（默认 256 MiB）时页面会被直接终止，没有可捕获的异常 [S][M]。S5 必须自行维护 RAM 与 GPU 预算；平台不提供显存预算查询和内存压力事件（缺口 G11）。
- 页面↔Worker 交接瓦片用**转移**（零拷贝，发送方随即分离；main 实测 64 MB 0.7–0.9 ms）；页面↔Backend↔原生 Worker 每一跳都有拷贝 [S]。`BufferLease` 的跨进程语义按“拷贝 + 版本号”实现，不按共享内存实现（缺口 G2）。
- 实测基线 [M]：512² 上传 RGBA8 0.25–0.34 ms、RGBA16F 0.39–0.43 ms、RGBA32F 0.80–0.91 ms（main）；原生 Worker→页面每块约 1–2 ms；WebGPU `maxStorageBufferBindingSize` 取决于适配器（M4 约 4 GiB），必须在运行时查询。
- 编辑器实测（工作区，不是平台事实）：GPU 驻留已改为跟随视口与 LOD，按页预算换入换出（编辑器提交 `831cd7a`）；打开 8K PNG 后运行时进程 376 MB，16K 文档加两个 8K 图层 442 MB（macOS 宿主，工作区 OS 修改分支的运行时；数字来自编辑器开发记录，规格修订时未复测）。

