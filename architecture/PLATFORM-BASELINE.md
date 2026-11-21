# PLATFORM-BASELINE：Dopame 平台能力基线

**文档编号**：PLATFORM-BASELINE · **版本**：2.3.1 · **日期**：2026-11-21（上游 19:49 更新后；编辑器开发中新发现的平台缺陷；输入到上屏延迟的分段实测）
**用途**：ARCH-EDIT-001 与 SPEC-01–13 所依赖的平台事实只在本文件维护（规范性）。条款级的适配状态见 [PLATFORM-ADAPTATION](PLATFORM-ADAPTATION.md)。
**详细证据**（规格包之外）：`work_space/dopame/docs/platform/Dopame平台分析.md`（行号级引用、实测原始数据路径）。

## 1. 依据、版本与编号

| 项 | 内容 |
|---|---|
| 源码 [S] | 内网 main：libacde `666d8f0`、acdes `4292c9b`、acdev `ba6efaa`、dopame `0559a88b`、acde-RFC `3bbf237`（2026-11-21 19:49 拉取；相对 2.2.0 只有 acdes 改了构建政策，见工作区 `docs/platform/差分分析_2026-11-21_1949.md`）。与 2.1.0 所依据的 libacde `1cb32a6`、acdes `f951e32`、acdev `8729c3b` 的逐提交差分见工作区 `docs/platform/差分分析_2026-11-21_1817.md`（更早一轮见 `差分分析_2026-11-21.md`） |
| 实测 [M] | **本机从源码构建的 main**（libacde `666d8f0` + acdev `ba6efaa`，`--profile dist`，SHA256 `196bfe78…`；acdev 落后于 libacde，构建时补了一处不改变行为的兼容处理，见 §6），CLI 也来自 main；macOS 26.5 / Apple M4 宿主窗口。二进制相对 2.1.0 有变化，全部实测已重跑；只采用最新版本的实测，旧结果已删除 |
| 未验证 [U] | Dopame OS 会话真机（x86_64 + 真实 Vulkan GPU）、Windows 宿主 |
| 编号规则 | 能力 `PC-<域>-<nn>`；缺口 `G<n>`（**一经发布不重排，只追加**）；域：GFX 图形、CMP 计算、INP 输入、CLR 色彩显示、FS 文件、IPC 通信、PRC 进程、SEC 安全、SYS 系统与服务、STD 标准、DST 分发 |
| 形态与级别 | **S** = Dopame OS 会话（acdes，有管家）；**H** = 宿主窗口（acdev 单 App 启动器）；**3P** = 第三方应用（本编辑器）；**Sys** = 系统应用；**D** = 桌面页 |

## 2. 运行形态与级别（规范性结论）

1. 宿主窗口（H）是单 App 启动器：没有管家、服务、桌面、`launch`；`fs` 只有私有目录；有 App Backend。
2. 本编辑器是 **3P**。它可以使用：
   - 页面能力（WebGPU、WebGL2、Worker、WASM）；
   - 清单中声明的能力模块；
   - App Backend；
   - **当前桌面提供的服务**：在清单 `services` 中声明服务名即可，管家只检查名字是否在清单里，不区分级别。

   它**不能**：定义服务，使用 shell 模块、`acde:inspect`、`launch.embed`。
3. 桌面服务不校验调用方（G17）：管家转发时带上 `caller`，但 libacde 服务宿主把它丢掉，服务的接口对所有声明了它的应用一视同仁；经 dopame 的会话总管，这一缺口能一路通到系统总管的 root 操作（G17、G29）。
4. Dopame OS 会话里另有两个 systemd 单元：每个用户的**会话总管** `acdes-session-agent@UID`（dopame 后台，以该用户身份运行 Bun）和以 root 运行的**系统总管** `acdes-system-agent`（按规则 → 模型 → 人审查并执行风险操作）。3P 连不到二者：`backend.connect` 对应用返回 403。acdes 文档把主进程改称“会话进程”。

## 3. 能力目录（main）

| ID | 能力 | S | H | 限制与实测（[M] 均为 main / macOS） |
|---|---|---|---|---|
| PC-GFX-01 | WebGPU（compute、storage、原子操作、共享内存、`mapAsync`、timestamp） | ⚠️ `wgpu:vulkan` 完整；`gles` 降级（GLES 设备，计算能力未验证）；`detour` 不画 WebGPU 画布；`cpu` 没有 | ✅ macOS/Linux；❌ Windows | 计算 pass 2.9–4.6 ms；`mapAsync` 64 MB 3.2–6.9 ms（一次 16.4 ms）不阻塞；单维派发上限 65535；与渲染器共用一个设备 |
| PC-GFX-02 | 外部纹理导入 | ❌ | ❌ | `importExternalTexture` 抛 NotSupportedError |
| PC-GFX-03 | WebGL2 | ✅ | ✅ | 卷积 2.2 ms；没有 PBO、Transform Feedback、计时查询；`readPixels` 同步 |
| PC-GFX-04 | 2D canvas | ⚠️ | ⚠️ | 边长 >4096 无法回读；只导出 PNG；回读同步 |
| PC-GFX-05 | 绘制模式 | `wgpu:vulkan` / `detour`（点名）/ `gles` / `cpu` | Metal/Vulkan/DX12 | `gles` 与 `cpu` 下页面本身由 CPU 画；WebGPU：`gles` 降级、`detour` 不画 WebGPU 画布、`cpu` 没有。会话 GPU 路径（`666d8f0`/`d017ea7` 起）：页面挂 fence 提交、合成器在 GPU 上等、一帧一次 vello、按绘制区域切块（上游压力页 24 → 123 fps，[U]） |
| PC-CMP-01 | Web Worker | ✅ | ✅ | 只在 main（尚未发布）；MessagePort 一端关闭时另一端收到 `close`（libacde `666d8f0` 起）；转移 64 MB 0.7–0.8 ms；8 个 Worker 4.9–5.4 倍；Worker 内没有 WebGPU、OffscreenCanvas、IndexedDB |
| PC-CMP-02 | SAB 跨 Worker | ❌ | ❌ | 不能克隆 |
| PC-CMP-03 | WASM | ⚠️ | ⚠️ | SIMD 17.5–20.0 GB/s、memory64、4 GiB；没有 pthreads |
| PC-CMP-05 | 原生多线程（Backend 拉起的 Worker） | ✅ | ✅ | 4096² 模糊：10 线程 199–221 ms，1 线程 795–868 ms，页面 JS 单线程 742–777 ms |
| PC-CMP-06 | `hardwareConcurrency` | 4 | 4 | 写死 |
| PC-INP-01 | 页面指针事件 | ⚠️ 只有鼠标 | ⚠️ | `pressure` 按下时 0.5、否则 0（鼠标的标准值；2.2.1 及以前写成“固定 0.5”是错的）；合并事件是空壳；每帧只留最后一个 move，排队的 move 被覆盖时 `movementX/Y` 丢失（G33）。工作区 `os/` 的 `ps/os-perf` 已在宿主上修好样本与时间戳（未进上游） |
| PC-INP-02 | 合成器输入 | ⚠️ | — | 读 evdev；没有 tablet-v2、触摸；键盘布局只有 US |
| PC-INP-04 | CSS 光标 | ❌ | ❌ | `cursor` 被忽略（包括 `none`）；只有系统默认箭头。工作区 `ps/os-perf` 已在 macOS 宿主上实现（未进上游；会话侧还需 acdes 的 `crates/window` 跟进） |
| PC-CLR-01 | 页面色彩 | ❌ 广色域 | ❌ | 只有 sRGB 8 bit |
| PC-CLR-02 | 合成与扫描输出 | ⚠️ | — | legacy KMS；XRGB8888；没有色彩管理和 HDR；没有 overlay 平面；GPU 合成用最近邻缩放 |
| PC-CLR-03 | 呈现时序 | ❌ | — | 没有 presentation-time、tearing-control |
| PC-FS-01 | `acde:fs` | ✅ 全部根 | ⚠️ 只有私有目录 | 整文件 64 MiB、范围读写每次 16 MiB（EFBIG/413）；写 0.83–1.72 GB/s，读 3.1–5.5 GB/s（256 MB 分块） |
| PC-FS-04 | 把授权交给 Backend/原生进程 | ❌ | ❌ | — |
| PC-FS-06 | 大文件在页面内传递 | ⚠️ | ⚠️ | 超过 64 MiB 的 File/Blob 不能 postMessage、fetch、存 IndexedDB、经 WebSocket 发送，只能 `stream()` 每次读 4 MiB；句柄不能持久化；没有文件监听 |
| PC-IPC-01 | 页面→Backend HTTP | ✅ | ✅ | Bun：RTT p50 0.10–0.11 ms，流式 1.07–1.20 GB/s，**请求体上限 128 MiB**；Node：RTT 0.16 ms，流式 1.22 GB/s，256 MB POST 正常 |
| PC-IPC-02 | 页面↔Backend WebSocket | ✅ 只在 Bun | ⚠️ | Bun：1 KB RTT p50 0.045–0.057 ms；**消息 ≤4 MiB**（8 MiB 起失败）；Node：没有 WebSocket |
| PC-IPC-04 | Backend↔原生 Worker（stdio） | ✅ | ✅ | 5.7–8.7 GB/s；页面→Backend→Worker 往返 64 MB 768–899 MB/s |
| PC-IPC-06 | 4K 视口瓦片刷新（40 块 512²） | ✅ | ✅ | 34–46 ms（约 22–29 fps 当量） |
| PC-IPC-07 | 页面↔原生共享内存 | ❌ | ❌ | — |
| PC-IPC-09 | 启动时交给页面的端口（`linePort`） | ❌ 运行时支持，acdes main 不发 | ❌ 没有管家 | 管家在欢迎消息带 `port` 时，页面在 `load` 后收到一个 `MessagePort`，另一端由管家决定（`connectBackend`，应用调用 403）；只走 JSON，单行 ≤262144 字节；不是数据通道，不改变 G2、G3、G7 |
| PC-PRC-01 | Backend 生命周期 | ✅ | ✅ | **在 Dopame OS 上跑在 Bun 上**（PATH 中有 Bun 时优先用 Bun，否则 Node ≥22.3）；崩溃 0.5 秒后重启，每分钟最多 3 次；向进程组 SIGTERM，3 秒后 SIGKILL；Linux 另加 PDEATHSIG |
| PC-PRC-03 | 应用崩溃 | 不重启 | 不重启 | 向桌面发 `windowcrash` |
| PC-PRC-04 | 内存 | ⚠️ | ⚠️ | `heapMb` 256：JS 到 240 MB 时页面被终止；ArrayBuffer 4 GiB 不受限；没有内存压力事件；每个画过的 vello 渲染器常驻 165 MiB 中间缓冲（G35），编辑器空闲时进程 footprint 728–734 MB，其中 GPU 557 MB |
| PC-PRC-05 | `suspend`/`resume` | ❌ 不发送 | ❌ | — |
| PC-PRC-07 | 窗口 | ⚠️ | ⚠️ | 没有全屏；每个窗口一个进程（窗口之间不共享堆和 GPU 设备）；渲染线程 panic 结束整个应用；rAF 节奏不跟显示器：出帧定时器周期 0.9 个刷新周期、合成队列 3 个 drawable，队列一直满，每帧在 WindowServer 前多排一个刷新周期；macOS 宿主窗口最新输入 → 上屏 p50 61 ms / p95 72 ms（约 3.7 帧，其中 WindowServer 固有约 32 ms），5 秒内 14–27 帧画了未上屏。工作区 `ps/os-perf` 改为跟 `CVDisplayLink` 出帧 + 2 个 drawable 后 p50 44.5 ms / p95 51.6 ms（未进上游，Linux 会话未改） |
| PC-PRC-08 | 桌面服务进程 | 退避重启（1→30 秒，永不放弃） | — | 拉起本身失败时不再排程；用户真实输入后 3 秒内，服务的 `inspect` 操作回 409 |
| PC-SEC-01 | 应用沙箱 | ❌ | ❌ | 页面 realm 能拿到 `sys`（读写文件、spawn） |
| PC-SEC-03 | 服务调用方校验 | ❌ | — | G17：管家带 `caller`，libacde 服务宿主丢掉它；会话总管只按连接角色分级 |
| PC-SEC-06 | 系统总管与会话总管 | ⚠️ | — | 系统总管（root）按规则 → 模型 → 人审查风险操作，官方仓库的安装和整体更新直接放行；会话总管由 systemd 启动；3P 连不到，但能经服务间接触达（G17、G29） |
| PC-SYS-01 | Linux 系统模块 | ✅ | ❌ macOS | — |
| PC-SYS-02 | `launch.start` | ⚠️ 只能启动已安装的 `.desktop`，没有 stdio | ❌ 501 | — |
| PC-SYS-03 | 原生 Wayland 应用 | ✅ | — | linux-dmabuf v5、fractional-scale、text-input-v3；没有 tablet、色彩管理、presentation-time；没有 Xwayland |
| PC-SYS-04 | NPU | ⚠️ 只有 dopame 私有服务 `acde:npu` | ❌ | Calculet 卡 + vLLM；没有标准接口 |
| PC-SYS-06 | CPU 基线 | x86-64-v3（AVX2/BMI2） | — | 内核按 v3 构建 |
| PC-DST-01 | 运行时分发 | — | — | npm 0.1.1 过旧；0.1.2 只发了一半；main 可以本机从源码构建（官方流程需要内网注册表令牌）；acdes（会话包）自 `4292c9b` 起不留锁文件、每次构建取最新依赖，构建不可复现 |
| PC-DST-02 | 第三方包 | ⚠️ | ⚠️ | 没有签名、仓库、更新；用户级用 `acdev install`；系统级用 pacman |

## 4. 接口标准与一致性（acde-RFC 0.1）

- 标准：`AC/acde-RFC` 的 RFC 0.1（api-level 1），判断运行时是否合规以它的 runner 为准。
- main 实测（H，app 范围）：**fail**。
  - 表面检查：6 通过、1 失败、11 跳过。
  - 测试：1 通过、5 失败、25 跳过。
  - 失败原因：`acde:capabilities` 缺失（3 项）；`minsize` 事件已被删除（`launch_list`）；`apps.list` 返回 501。
  - 跳过：17 项因 `acde:capabilities` 缺失而被连带跳过。
- 结构性偏离（源码）：
  - `acde:capabilities` 在 **S 和 H 都不安装**（G15）；
  - 删除了 RFC 0.1 要求的 `minsize`、`animated` 事件，并有 RFC 之外的成员（G16）。
- 会话（S）中的一致性：[U]。

## 5. 缺口登记

| # | 域 | 级 | 形态 | 缺口 | 解决后可放开的规范条款 |
|---|---|---|---|---|---|
| G1 | CMP | P0 | S/H | 不能把 SAB 传给 Worker，所以没有 WASM pthreads；Worker 只在 main | ADR-008 的多线程 WASM |
| G2 | IPC | P0 | S/H | 页面↔原生没有共享内存或零拷贝 | SPEC-07 M1 的共享内存选项 |
| G3 | GFX | P0 | S/H | GPU 纹理无法导入页面；slots/embed 返回 501 | ADR-004 零拷贝；原生 GPU 参与显示 |
| G4 | INP | P0 | S/H | 没有数位板：页面只有鼠标；合成器没有 tablet-v2 和触摸；宿主的 winit 0.30 在 macOS 不报笔的压力、倾斜（合并事件与时间戳已在工作区 `ps/os-perf` 修好，压感仍缺） | P07 压感与倾角 |
| G5 | DST | P0 | S/H | 第三方原生组件没有清单字段、签名、按架构分发，会被当作网页资源公开 | SPEC-13 M2/M4 |
| G6 | SEC | P0 | S/H | 没有沙箱；页面 realm 能拿到 `sys` | SPEC-08 M4、SPEC-11 M5 的平台强制 |
| G7 | FS | P0 | S/H | 文件授权无法交给 Backend/原生进程 | SPEC-07 M3、SPEC-08 M1 |
| G8 | DST | P0 | S/H | 运行时没有可用的发布（npm 0.1.1、0.1.2 只发了一半）；源码构建依赖内网注册表令牌；上游 acdev main 可能落后于 libacde main 而无法一起编译（2026-11-21：`render::Layer.areas`、`acss_taffy`）；acdes 不锁依赖版本（只写第一位、不带 `--locked`），同一提交的会话包随构建日期变化，`ash = "0"` 与 libacde wgpu-hal 的 `"0.38"` 在 ash 0.39 发布后会分叉；没有 qcow2/aarch64 镜像，`acdev vm` 不认 ISO | G0 验收 |
| G9 | GFX | P1 | S/H | Worker 里没有 WebGPU；没有计算队列和优先级；Windows 没有 WebGPU | SPEC-05 M6 |
| G10 | CLR | P1 | S/H | 画布没有 P3/HDR/16F；合成器只有 XRGB8888，没有色彩管理 | SPEC-04 M5 的广色域预览 |
| G11 | PRC | P1 | S/H | 超过 `heapMb` 直接终止，没有内存压力事件；`suspend/resume` 不发送；应用崩溃不重启 | SPEC-03 M4、SPEC-10 M3/M5 |
| G12 | CMP | P1 | S/H | `hardwareConcurrency` 固定 4；没有 ImageDecoder、CompressionStream、`crypto.subtle` | SPEC-05、SPEC-07 |
| G13 | GFX | P1 | S | detour 不画 WebGPU；默认 CPU 合成；没有 overlay 和直接扫描输出；最近邻缩放；CPU 模式下整页重绘 | SPEC-05、SPEC-12 |
| G14 | GFX | P2 | S/H | WebGL2：同时用 `gl_VertexID` 和 `gl_PointSize` 时编译失败 | — |
| G15 | STD | P1 | S/H | `acde:capabilities` 在会话和宿主都不安装 | ARCH §1.1 的能力探测、SPEC-08 |
| G16 | STD | P1 | S/H | 实现与 RFC 0.1 不一致 | ARCH T14 |
| G17 | SEC | P0 | S | 桌面服务不校验调用方：管家转发时带 `caller`，libacde 服务宿主丢掉它（根因）；dopame 的服务和会话总管不区分调用方。第三方声明 `assistant` 就能调用 `waiting.answer`（包括批准系统总管只要点击确认的 root 操作）、`secrets`、`setModelProvider`；声明 `desk` 能用 `desk.serve()` 劫持设置窗口发来的机密和 API key | SPEC-08 M3/M5、SPEC-09 |
| G18 | IPC | P1 | S/H | Backend 的传输上限取决于 JS 运行时：Bun 请求体 128 MiB、WebSocket 消息 ≤4 MiB；Node 没有 WebSocket；CLI 不传 `ACDE_RUNTIME` | SPEC-06 M5、SPEC-07 M1 |
| G19 | DST | P1 | S | 第三方包没有签名、仓库、更新；`packages.install` 只给桌面和系统应用 | SPEC-13 |
| G20 | SYS | P1 | S | NPU 和 agent 运行时没有标准接口（只有 dopame 私有服务） | SPEC-09 M5、P16 |
| G21 | DST | P2 | — | 文档与代码不一致（列表见详细证据文件附录 A） | — |
| G22 | INP | P1 | S/H | CSS `cursor` 被忽略（包括 `none`），自绘画笔轮廓时系统箭头始终可见 | P07、S7 的画笔光标 |
| G23 | GFX | P1 | S/H | 2D canvas 边长 >4096 无法回读；`toBlob`/`toDataURL` 只出 PNG；回读同步 | SPEC-03、SPEC-05（文档像素不进 2D canvas） |
| G24 | FS | P1 | S/H | 超过 64 MiB 的 File/Blob 不能经 postMessage、fetch、IndexedDB、WebSocket 传递；fetch 请求体整体缓冲；句柄不能持久化；没有文件监听 | SPEC-07 M1/M3、SPEC-10 |
| G25 | PRC | P1 | S/H | 没有全屏；每个窗口一个进程；渲染线程 panic 结束整个应用；rAF 节奏不跟显示器：出帧定时器周期 0.9 个刷新周期、合成队列 3 个 drawable，队列一直满，每帧在 WindowServer 前多排一个刷新周期；macOS 宿主窗口最新输入 → 上屏 p50 61 ms / p95 72 ms（约 3.7 帧，其中 WindowServer 固有约 32 ms），5 秒内 14–27 帧画了未上屏。工作区 `ps/os-perf` 改为跟 `CVDisplayLink` 出帧 + 2 个 drawable 后 p50 44.5 ms / p95 51.6 ms（未进上游，Linux 会话未改） | S7 多窗口面板、SPEC-10、SPEC-12 |
| G26 | DST | P1 | S/H | 契约升级后已安装的包立即失效：libacde 运行时与 SDK 已改为接受 `MIN_API_LEVEL..=API_LEVEL`，但两者目前都是 1；acdes 管家仍要求 `apiLevel` 完全相等。SDK 不在 npm 上；uikit 私有 | SPEC-13 |
| G27 | WEB | P2 | S/H | UI 兼容：没有 top layer、`@container`；shadow root 样式泄漏；FontFace(ArrayBuffer) 不注册；没有 `<input type=color>` 和 EyeDropper；应用不能截屏 | S7 |
| G28 | DST | P2 | — | 工具：CDP 没有 Tracing/GPU；Worker 和 Backend 不是调试目标；没有 HMR；不能合成笔输入；e2e 不在 CI | SPEC-12 |
| G29 | SEC | P0 | S | 声明 `store` 的应用能让系统总管以 root 静默安装官方仓库的包或整体更新系统（用户是管理员时策略直接放行）；请求的 purpose 写死为“用户在商店里点了…”，审计中看起来是用户本人的操作 | SPEC-08、SPEC-13 |
| G30 | SEC | P2 | S（开发机） | 开发机上（acdev 客户机或有 `/etc/acde/dev-packages`），同一用户的任何进程都能经管家控制套接字拿到会话总管的 `debug` 连接（不能调敏感方法） | — |
| G31 | SEC | P1 | S | 会话总管按文件名顺序使用 `$XDG_RUNTIME_DIR/*.acde-manager` 登记，不核对对端；同一用户的进程可以冒充管家（源码推断，待实机验证） | SPEC-08 |
| G32 | SEC | P2 | S | 系统总管经抽象名找会话总管；抽象名被抢先绑定时连不上（只能拒绝服务，不能冒充） | — |
| G33 | INP | P1 | S/H | 排队的 `pointermove` 被新的覆盖（libacde `src/model/event.rs` `Inbox::push`），指针锁定时 `movementX/Y` 丢失（实测 500 次 1 px 只收到 387）。工作区 `ps/os-perf` 已修（未进上游） | P07、视图拖动 |
| G34 | DST | P1 | H（macOS） | `acdev dev` 在 `public/` 有文件时无限重建：构建以 APFS 克隆复制 `public/`，FSEvents 给源文件报事件（acdev `npm/src/app.ts:249`、`watch.ts`）；带原生 Worker 的应用（SPEC-13 M4）每 ~200 ms 重载一次。工作区 `ps/os-perf` 已修（acdev `c6fd6e9`，未进上游） | SPEC-13、G0 验收 |
| G35 | PRC | P1 | S/H | vello 0.12 每个画过一次的渲染器常驻 165 MiB、大小写死的中间缓冲池（`vello_encoding` `config.rs:398-408`，从不缩小）；页面渲染器与离屏渲染器各一份。工作区 `ps/os-perf` 在空闲 2 秒后重建渲染器释放（编辑器空闲 footprint 728–734 → 317–321 MB，未进上游） | SPEC-03 M4、G25 |

## 6. 运行时版本与构建

| 版本 | 状态 | 用途 |
|---|---|---|
| npm 0.1.1 | 已发布，过旧 | 不使用 |
| 0.1.2 | 只发了一半 | 不再使用（已被 main 取代） |
| **main（源码构建）** | 本机可复现构建：工作区 `build/build-main.sh`（taffy/acss 从源码替换，不需要注册表令牌；acdev 落后于 libacde 时先离线补锁，并在 `hostwin` 补上 `Layer.areas` 的空值，行为与之前相同）；当前 libacde `666d8f0` + acdev `ba6efaa`，SHA256 `196bfe78…` | **当前所有实测的依据**；上游更新后重新构建，二进制变了才重测，旧结果删除 |
