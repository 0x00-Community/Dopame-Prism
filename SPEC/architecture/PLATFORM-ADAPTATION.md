# PLATFORM-ADAPTATION：SPEC 与 Dopame 平台的条款级适配

**文档编号**：PLATFORM-ADAPTATION · **版本**：1.3.0 · **日期**：2026-11-22（上游 11-22 更新后；`acde:` 调用不传中间 `undefined`、编辑器窗口对 Agent 开放、G36）
**依据**：[PLATFORM-BASELINE](PLATFORM-BASELINE.md) 2.4.0（能力 `PC-*`、缺口 `G*`）。平台变化时先改基线，再按本表的“缺口”列复核受影响的条款。

## 1. 判定规则

| 状态 | 含义 |
|---|---|
| ✅ | 平台无关，或平台直接满足 |
| 🛠 | 需要产品侧适配后才能满足（做法见“适配”列） |
| ⛔ | 被平台缺口阻塞，只能降级 |
| ❓ | 当前无法验证 |

| 局限类别 | 含义 |
|---|---|
| L0 | 纯产品逻辑，与平台无关 |
| L1 | 能力缺失：平台没有，要绕行或等待 |
| L2 | 性能上限：可用但有上限 |
| L3 | 无法强制：平台不提供强制手段，只能靠产品自律 |
| L4 | 形态差异：会话（S）与宿主（H）、Bun 与 Node、有无 WebGPU 时不同 |
| L5 | 分发与工具 |
| L6 | 待验证 |

## 2. 汇总

| 范围 | 条款数 | ✅ | 🛠 | ⛔ | ❓ |
|---|---|---|---|---|---|
| SPEC-01–13 的 MUST（会话 S） | 66 | 40 | 25 | 0 | 1 |
| SPEC-01–13 的 MUST（宿主 H） | 66 | 41 | 25 | 0 | 0 |

条款层面没有 ⛔：v1.1 已把依赖缺失能力的条款改写为可满足的形式（如 SPEC-07 M1 删除了共享内存选项）。真正受平台阻塞的是**产品功能**，见 §4。

## 3. 条款矩阵

**SPEC-01 文档模型、SPEC-02 编辑事务**：M1–M5 全部为 L0 / ✅（纯 C++17 内核逻辑，不依赖平台）。

| 条款 | 平台依赖 | S | H | 类别 | 适配 | 缺口 |
|---|---|---|---|---|---|---|
| **SPEC-03 M1** 像素与控制分离 | PC-IPC-01/02/04 | 🛠 | 🛠 | L2 | 像素走 HTTP 流（Bun 下单个请求 ≤128 MiB，建议 ≤64 MiB）或 WebSocket（只在 Bun，消息 ≤4 MiB）；控制走小 JSON | G18 |
| SPEC-03 M2 TileKey | — | ✅ | ✅ | L0 | — | — |
| **SPEC-03 M3** 跨线程 Buffer 移动语义、GPU fence | PC-CMP-01、PC-GFX-01 | 🛠 | 🛠 | L4 | 页面↔Worker 用转移（只在 main）；跨进程按“拷贝 + 版本号”；GPU 用 `onSubmittedWorkDone` | G1、G2 |
| **SPEC-03 M4** RAM/VRAM 预算与淘汰 | PC-PRC-04 | 🛠 | 🛠 | L1 | 没有显存预算查询和内存压力事件：自设预算；像素放在 ArrayBuffer/GPU；JS 对象图远低于 `heapMb`；空闲时不要无条件重画（否则 G35 的修复不生效），少用会带出离屏渲染器的 2D canvas 读写 | G11、G35 |
| SPEC-03 M5 stride/ROI | — | ✅ | ✅ | L0 | — | — |
| **SPEC-04 M1** 工作空间与 ICC | PC-CLR-01/02 | 🛠 | 🛠 | L1 | 拿不到显示器 ICC：预览按 sRGB 显示设备处理 | G10 |
| SPEC-04 M2 alphaMode、位深 | PC-GFX-01 | ✅ | ✅ | L0 | WebGPU 存储可以用 16F/32F | — |
| SPEC-04 M3 线性合成与显示变换分离 | — | ✅ | ✅ | L0 | 在着色器中做显示变换 | — |
| SPEC-04 M4 舍入、NaN、dither | — | ✅ | ✅ | L0 | — | — |
| **SPEC-04 M5** 预览与导出同源 | PC-CLR-01/02 | 🛠 | 🛠 | L1 | 预览只能是 sRGB 8 bit；导出路径保留全精度和 P3 | G10 |
| SPEC-05 M1 IImageOp 不暴露 GPU 句柄 | — | ✅ | ✅ | L0 | — | — |
| SPEC-05 M2 算子声明 | — | ✅ | ✅ | L0 | — | — |
| **SPEC-05 M3** CPU 参考 → SIMD → WGSL → WASM | PC-GFX-01、PC-CMP-03 | 🛠 | 🛠 | L4 | WGSL 只在有 WebGPU 时用；WASM 不开线程；会话的目标 CPU 基线是 x86-64-v3 | G1、G9 |
| **SPEC-05 M4** 运行时选择后端、CPU 回退 | PC-GFX-05 | 🛠 | 🛠 | L4 | 会话 `cpu` 模式和 Windows 宿主没有 WebGPU，`gles` 只有降级的 GLES 设备，`detour` 不画 WebGPU 画布：CPU 回退是必需路径；用 `navigator.gpu` 和 `requestAdapter` 探测 | G9、G13 |
| SPEC-05 M5 Effect DAG | — | ✅ | ✅ | L0 | — | — |
| **SPEC-05 M6** GPU 作业切片 | PC-GFX-01 | 🛠 | 🛠 | L2 | 与显示共用设备：单次提交 ≤8–16 ms，可取消 | G9 |
| SPEC-06 M1–M4 协议、请求字段、握手、幂等 | — | ✅ | ✅ | L0 | 握手中加入 Backend 的运行时（bun/node）与传输上限 | — |
| **SPEC-06 M5** 本机传输鉴权与限长 | PC-IPC-01、PC-SEC-01 | 🛠 | 🛠 | L3 | socket 只能经运行时访问；Backend↔Worker 用私有 stdio；平台没有沙箱，按 Bun 和 Node 的上限分别设限 | G6、G18 |
| **SPEC-07 M1** 只走分块 I/O 或受控句柄 | PC-IPC-01/02/07 | 🛠 | 🛠 | L1 | 没有共享内存：用分块 HTTP 流或 WebSocket（≤4 MiB） | G2、G18 |
| SPEC-07 M2 控制与数据分离 | — | ✅ | ✅ | L0 | — | — |
| **SPEC-07 M3** AssetStore（哈希、流式、原子 rename） | PC-FS-01/04 | 🛠 | 🛠 | L1 | Worker 对自己的缓存目录有完整文件系统权限；用户文件只能由页面读句柄后流式送入：超过 64 MiB 的文件必须用 `stream()`（每次 4 MiB）或 `slice().arrayBuffer()` 分块，不能整块 postMessage/fetch；宿主上只有私有目录 | G7、G24 |
| SPEC-07 M4 租约协议 | — | ✅ | ✅ | L0 | — | — |
| SPEC-07 M5 不假设零拷贝 | PC-GFX-02 | ✅ | ✅ | L1 | 约束已被接受：跨进程回传不用于每帧反馈 | G3 |
| **SPEC-08 M1** 授权经 Host Adapter，不能无验证转发给 Worker | PC-FS-04 | 🛠 | 🛠 | L3 | 平台不能把授权交给原生进程：由 Backend 签发产品自己的令牌 | G7 |
| SPEC-08 M2 令牌绑定主体、资源、有效期 | — | ✅ | ✅ | L0 | — | — |
| **SPEC-08 M3** Agent 提议不等于用户授权 | PC-SEC-03、PC-SEC-06 | 🛠 | 🛠 | L3 | 不借用第一方服务的审批（任何声明 `assistant` 的应用都能调用 `waiting.answer` 批准 dopame 本地审批；系统总管的确认 2.4.0 起只能在 acdes 确认页上允许）；审批 UI 在编辑器内自建；清单不声明 `desk`、`store`；不调 `systemAgent.*`、`frontends.*`、`plugins.*`、`waiting.*` | G17、G29 |
| **SPEC-08 M4** 撤权传播，Worker 只访问允许的资源 | PC-SEC-01 | 🛠 | 🛠 | L3 | 平台没有沙箱：由产品代码自律和审计（Linux 可选 bwrap） | G6 |
| **SPEC-08 M5** 区分 App/Shell/System 级别 | PC-SEC-03/05 | 🛠 | 🛠 | L3 | 平台有 3P/Sys/D 级别，但服务不校验调用方；能力探测不能依赖 `acde:capabilities`；3P 不能自标 `sensitive`，编辑器窗口是 `normal` 档，Agent 可直接操作和查看，平台不提供保护（不在规范中声称）；`acde:` 调用参数不传中间 `undefined`（会话里抛 `TypeError`，宿主不报），可选参数省略或传 `null` | G15、G17 |
| SPEC-09 M1–M4 命名空间、操作、事务、稳定 ID | — | ✅ | ✅ | L0 | 3P 本来就拿不到 `inspect`，A0 不适用 | — |
| **SPEC-09 M5** 限制 token、推理、GPU 时间、上传 | PC-GFX-01、PC-SYS-04 | 🛠 | 🛠 | L1 | GPU 时间用 timestamp-query（适配器支持时）；NPU 只能经非标准的 `acde:npu`，作为可选 ModelProvider | G20 |
| SPEC-10 M1 WAL、M2 checkpoint、M4 迁移 | — | ✅ | ✅ | L0 | journal 归原生 Worker | — |
| **SPEC-10 M3** 崩溃后只有完整旧版或新版 | PC-PRC-01/03/04 | 🛠 | 🛠 | L1 | 退出只有 3 秒；应用崩溃不重启；页面会被直接终止：journal 由 Worker 落盘，下次打开时恢复 | G11 |
| **SPEC-10 M5** 自动保存与导出分离 | PC-PRC-05 | 🛠 | 🛠 | L1 | `suspend/resume` 不发送：按时间或操作次数自动保存 | G11 |
| SPEC-11 M1–M4 | — | ✅ | ✅ | L0 | GPU 插件只提交 WGSL 作业 | — |
| **SPEC-11 M5** 隔离不可信插件 | PC-SEC-01 | 🛠 | 🛠 | L3 | 平台没有隔离：插件放进独立进程，Linux 用 bwrap，macOS 用 sandbox-exec，配心跳和进程组回收；原生 Worker 与插件进程不得 exec 系统程序（G36 的利用前提） | G6、G36 |
| **SPEC-12 M1** traceId 贯穿到 GPU | PC-GFX-01 | 🛠 | 🛠 | L4 | GPU 段用 timestamp-query（适配器支持时）；WebGL 没有计时 | — |
| **SPEC-12 M2** 内存、显存、FPS 指标 | PC-PRC-04 | 🛠 | 🛠 | L1 | 没有 `performance.memory` 和显存查询：用自己的预算计数 | G11 |
| SPEC-12 M3 错误码与脱敏 | — | ✅ | ✅ | L0 | — | — |
| **SPEC-12 M4** golden、并发、崩溃注入测试 | PC-DST-05 | 🛠 | 🛠 | L5 | 宿主 headless 可以测；会话需要真机；`acdev test` 需要 Bun | G8 |
| SPEC-12 M5 目标与实测分列 | — | ✅ | ✅ | L0 | 实测须注明运行时版本、Backend 运行时、绘制模式 | — |
| **SPEC-13 M1** 原生 Worker 启动 Spike | PC-PRC-01 | ❓ | ✅ | L6 | 宿主（main）已通过；会话需要真机 | G8 |
| **SPEC-13 M2** 多平台构建与签名 | PC-SYS-06 | 🛠 | 🛠 | L5 | Dopame OS 按 x86-64-v3 编译；签名由产品自行校验 | G5 |
| **SPEC-13 M3** 启动顺序、健康检查、退出释放 | PC-PRC-01/02/03 | 🛠 | 🛠 | L1 | Backend 自动重启（每分钟 3 次）；Worker 在 stdin EOF 时退出且不自行 `setsid` | G11 |
| **SPEC-13 M4** 原生二进制的位置与拉起 | PC-DST-03 | 🛠 | 🛠 | L5 | 放在 `public/` 下按 os-arch 分目录，由 Backend 拉起；不放密钥 | G5、G19 |
| SPEC-13 M5 不依赖 Desktop Service | — | ✅ | ✅ | L4 | 3P 不声明服务也能完整运行 | — |

**ARCH 层面的决策**

| 决策 | S | H | 类别 | 说明 | 缺口 |
|---|---|---|---|---|---|
| ADR-001 GPU 算子用 WGSL 在页面执行 | 🛠 | 🛠 | L4 | 会话 `wgpu:vulkan` 完整；`gles` 降级（GLES 设备，计算能力未验证）；`detour` 不画 WebGPU 画布；`cpu` 没有；不可用时走 CPU | G9、G13 |
| ADR-002 Backend 拉起 Worker | ✅ | ✅ | L0 | main 实测通过 | — |
| ADR-004 不假设零拷贝 | ✅ | ✅ | L1 | 不存在升级路径，依赖 G2/G3 | G2、G3 |
| ADR-005 原生组件打包 | 🛠 | 🛠 | L5 | 产品自管 | G5、G19 |
| ADR-007 区分两种运行形态 | ✅ | ✅ | L4 | — | — |
| ADR-008 WASM-in-Worker | 🛠 | 🛠 | L4 | 只在 main；没有 pthreads | G1 |

## 4. 被平台缺口阻塞的产品功能（⛔）

| # | 功能 | 阻塞缺口 | 当前可交付的降级 |
|---|---|---|---|
| F1 | 压感与倾角笔刷、高频笔迹采样 | G4 | 按位置插值的鼠标笔刷；压感参数固定 |
| F2 | 广色域（P3）与 HDR 预览、10 bit 显示 | G10 | sRGB 8 bit 预览；导出保留全精度 |
| F3 | 原生 GPU 结果零拷贝显示、原生视口嵌入窗口 | G2、G3 | GPU 算子放在页面 WebGPU；原生结果分块回传 |
| F4 | WASM 共享内存多线程 | G1 | 按瓦片在多个 Worker 中并行（main） |
| F5 | 由平台强制的权限撤销和插件沙箱 | G6 | 产品自律 + 审计；Linux 上用 bwrap |
| F6 | 原生组件签名与按架构自动分发 | G5、G19 | Backend 自选架构；产品自校验 |
| F7 | 应用挂起前保存、崩溃后自动重启 | G11 | 定时自动保存；下次打开时恢复 |
| F8 | 用户文件不经拷贝交给原生内核 | G7 | 页面读句柄后流式传输 |
| F9 | NPU 加速的标准接入 | G20 | 抽象为 ModelProvider；dopame 的 `acde:npu` 只作可选后端（非标准，且受 G17 影响） |
| F10 | Windows 宿主上的 GPU 计算 | G9 | CPU 回退 |
| F11 | 在会话中按官方标准探测能力 | G15 | `try { await import('acde:x') }` |
| F12 | 自定义光标（画笔轮廓、十字、隐藏光标） | G22 | 在画布上自绘轮廓，但系统箭头仍然可见（工作区 `ps/os-perf` 已在 macOS 宿主修好，未进上游） |
| F13 | 用 2D canvas 处理或导出超过 4096 像素的图像；canvas 导出 JPEG/WebP | G23 | 用 WebGPU 与 `mapAsync`；编码用 WASM/C++ |
| F14 | 把超过 64 MiB 的文件整块交给 Worker 或 Backend；“最近文件”列表；外部修改自动重载 | G24 | 分块读取并发送；最近文件只记名字，重新选择 |
| F15 | 全屏编辑；独立的浮动面板窗口共享文档和 GPU | G25 | 单窗口内做面板；需要独立窗口时（会话）用 `apps.open(自己, null, {newWindow: true, size})`（清单 `multiple: true`），但每个窗口仍是独立进程（宿主未验证） |
| F16 | 屏幕任意位置取色 | G27 | 只在画布内取色 |
| F17 | 平台升级后旧包继续运行 | G26 | 跟随运行时契约级别重新发布（libacde 与 acdes 都已按 `MIN_API_LEVEL..=API_LEVEL` 收包，但两者现在都是 1，实际仍只收 1） |
