# PLATFORM-BASELINE：Dopame 平台能力基线

**文档编号**：PLATFORM-BASELINE · **版本**：1.1.0 · **日期**：2026-11-21（只保留 0.1.2 实测，加入 RFC 一致性）
**用途**：ARCH-EDIT-001 v1.1 及 SPEC-01–13 所依赖的平台事实，只在本文件维护。平台升级时先更新本文件，再按“影响”列修改各规范。

## 1. 依据与证据等级

| 等级 | 含义 |
|---|---|
| **[S]** | 内网源码 `main`：libacde `1cb32a6`、acdes `adb92bf`、acdev `7b27e09`、dopame `c0a12ab`、acde-RFC `3bbf237`（均为 2026-11-21）。文档与代码冲突时以代码为准 |
| **[M]** | 实测：macOS 26.5 / Apple M4，**只用当前可得的最新运行时 acdev 0.1.2**（`pkgs.dopame.ai/acdev/0.1.2/`，sha256 已校验）。旧版本测试已删除，不作为依据。实验工程 `work_space/dopame/experiments/{platform-probe,gpu-webgl2,rfc-conformance}` |
| **[U]** | 未验证：Dopame OS 真机（x86_64 + 真实 Vulkan GPU）、Windows 宿主 |

详细报告（在规格包之外，`work_space/dopame/docs/`）：`platform/平台组件盘点与SPEC修正.md`、`gpu/GPU能力测试_acdev0.1.2.md`。上游源码克隆在 `work_space/dopame/upstream/`。

## 2. 两种运行形态

| | **会话**（Dopame OS，acdes） | **宿主窗口**（acdev，macOS/Windows/Linux 开发机） |
|---|---|---|
| 管家 `ACDE_MANAGER_FD` | 有 | **没有**（单 App 启动器，Broker 已于 11-17 移除）[S] |
| 桌面、服务、`launch.start`、借出文件夹 | 有 | 没有 |
| `acde:fs` | 全部根 | 只有私有目录 `~/.local/share/acde/files/<id>/` [M 0.1.2] |
| App Backend | 由应用进程启动 | 由启动器启动 [S][M 0.1.2] |
| `acde:capabilities` | ✅ | ❌ **不安装**：libacde `js/launcher/src/main.ts:119`（`tier: null`）与 `js/page/src/remote.ts:391-395` [S][M] |
| Linux 系统模块（system/display/input/power/devices/audio/bluetooth、network、office） | 有 | macOS 没有 |
| 页面 GPU | `ACDE_RENDER` 选择：`wgpu:vulkan`（需要真实 GPU，不接受 lavapipe）/`detour`（只在点名时）/`gles`/`cpu` | Metal（macOS）、DX12（Windows）、Vulkan（Linux） |
| CPU 架构 | 镜像只有 x86_64；包同时有 x86_64 和 aarch64 [S] | macOS arm64/x64、Windows x64、Linux x64 |

## 3. 能力矩阵

✅ 可用 · ⚠️ 受限 · ❌ 没有 · S/H = 会话 / 宿主窗口

| 能力 | S | H | 限制与数据 | 影响的规范 |
|---|---|---|---|---|
| WebGPU（compute、storage、原子操作、workgroup 共享内存、`mapAsync`、timestamp-query） | ✅ 只在 `wgpu:vulkan` | ✅ macOS/Linux；❌ Windows | 页面、渲染器、WebGL、canvas **共用一个 GPU 设备**；单维派发上限 65535；不支持 `importExternalTexture`；Worker 里没有 WebGPU。实测 4096² f32 的 pass（共享内存 + 原子直方图）4.66 ms，`mapAsync` 64 MB 3.8 ms 且不阻塞 [M 0.1.2] | ADR-001，SPEC-05/12 |
| WebGL2 | ✅ | ✅ | 在 wgpu 上实现；**没有 PBO、Transform Feedback、计时查询**；`readPixels` 同步阻塞；512² 上传 RGBA8 0.21 ms、RGBA16F 0.36 ms [M] | SPEC-03/05 |
| 色彩输出 | ❌ | ❌ | 2D、WebGL、WebGPU 三种画布都只有 sRGB 8 bit；P3、HDR、float16 设置无效 [S][M] | SPEC-04 |
| Web Worker | ✅ main | ✅ main；❌ 0.1.2 | 转移 ArrayBuffer 零拷贝；**不能传 SharedArrayBuffer**、MessagePort、`WebAssembly.Module`；每页最多 64 个 [S][M] | ADR-008，SPEC-05 |
| WASM | ⚠️ | ⚠️ | 有 SIMD（19.8 GB/s）、memory64、4 GB 线性内存；**没有 pthreads** [M] | ADR-008 |
| `hardwareConcurrency` | 固定 4 | 固定 4 | [S][M] | SPEC-05 |
| 指针输入 | ❌ 数位板 | ❌ | `pointerType` 固定 `'mouse'`、`pressure` 固定 0.5；合并事件是空壳；每帧只留最后一个 move [S] | SPEC-05、P07 |
| JS 堆 `heapMb` | ⚠️ | ⚠️ | 默认 256，可调高；超限时页面被**直接终止**；ArrayBuffer、WASM、GPU 内存不计入 [S][M] | SPEC-03/10 |
| `acde:fs` | ✅ | ⚠️ 只有私有目录 | 整文件 64 MiB；`readRange`/`writeChunk` 每次 16 MiB（返回 EFBIG/413）；写 1.3–1.7 GB/s，读 6.2 GB/s [M 0.1.2] | SPEC-07 |
| 文件交给 Backend 或原生进程 | ❌ | ❌ | 页面看不到路径；借出文件夹只在管家→应用进程内有效 [S] | SPEC-07/08 |
| App Backend（Node/bun） | ✅ | ✅ 0.1.2 | 崩溃 0.5 秒后重启，每分钟最多 3 次；停止时向进程组发 SIGTERM，3 秒后 SIGKILL；Linux 上加 `setsid` + PDEATHSIG [S]；macOS 上自己 `setsid` 的孙进程会残留 [M] | SPEC-10/13 |
| 页面↔Backend | ⚠️ | ⚠️ | 经运行时转发到 unix socket，有拷贝；RTT p50 0.15 ms；流式下载 1.23 GB/s；POST 0.47–0.73 GB/s；WS 单帧 16 MiB、单条消息 64 MiB；Node 不支持 WS [M][S] | SPEC-06/07 |
| Backend↔原生 Worker（stdio） | ✅ | ✅ | 64 MB 回显 6.0 GB/s；页面→Backend→Worker 往返 64 MB 约 755 MB/s；512² 瓦片 4K 视口（40 块）41 ms [M] | SPEC-06/07 |
| 原生二进制随包分发 | ⚠️ | ⚠️ | 没有清单字段；只能放在 `public/`，会被当作网页资源公开；构建保留可执行位 [S][M] | SPEC-13 |
| `launch.start` | ✅（argv 要匹配已安装的 `.desktop`，结果是窗口，没有 stdio） | ❌ 501 | [S] | SPEC-13 |
| `launch.embed` / slots | ❌ 501 | ❌ | 合成器的嵌入槽位只是占位 [S] | ADR-004 |
| 服务 `ctx.spawn`、`acde:inspect` | ✅ 只给桌面包 | ❌ | 第三方应用属于 third-party 级别 [S] | SPEC-09 |
| 沙箱 | ❌ | ❌ | 没有 Landlock/seccomp；**页面 realm 能拿到 `sys`（读写文件、spawn）**；Backend 能读整个 home [S][M] | SPEC-08/11 |
| 生命周期事件 | ⚠️ | ⚠️ | 有 `beforeclose`（3 秒）、`windowcrash`、`windowhang`；`suspend/resume` 已声明但不发送；**应用崩溃不重启** [S] | SPEC-10 |
| 解码与压缩 | ⚠️ | ⚠️ | 有 `createImageBitmap`、`VideoFrame`、`ClipboardItem`（PNG）；没有 ImageDecoder、CompressionStream、`crypto.subtle` [S][M] | SPEC-07/12 |

## 4. 运行时版本

| 版本 | 状态 | 关键差异 |
|---|---|---|
| 0.1.1（npm `@dopame/acdev`） | 已发布 | 早于启动 Backend（libacde `5355e51`）与 macOS WebGPU（`bfb2223`）的提交 [S]；**不用于测试** |
| 0.1.2（`pkgs.dopame.ai/acdev/0.1.2/`） | 只发了一半（没有 `latest` 和 npm） | 启动 Backend；`fs` 私有目录；macOS WebGPU；进程组回收；**没有 Worker** |
| main（libacde `1cb32a6`） | 未发布；从源码构建需要内网 cargo 注册表令牌与 rusty_v8 镜像 | 0.1.2 的全部能力 + Web Worker；宿主窗口仍不安装 `acde:capabilities` |

开发验证的最低版本：**0.1.2**。依赖 Worker 的功能（ADR-008）需要包含 libacde `31760f6` 的版本。

## 5. 平台缺口（向 Dopame 提出）

| # | 优先级 | 缺口 | 解决后可放开的规范条款 |
|---|---|---|---|
| G1 | P0 | SharedArrayBuffer 跨 Worker（WASM pthreads） | ADR-008 的多线程 WASM |
| G2 | P0 | 页面↔原生之间的共享内存或二进制通道 | SPEC-07 的共享内存传输 |
| G3 | P0 | GPU 纹理导入（dma-buf/IOSurface + fence），或可用的 slots 嵌入 | ADR-004 的零拷贝；原生 GPU 后端参与显示 |
| G4 | P0 | 数位板：pen、pressure、tilt、合并事件、tablet-v2 | P07 笔迹引擎的压感 |
| G5 | P0 | 清单 `natives`：按 os-arch 区分、签名、生命周期，不作为网页资源公开 | SPEC-13 |
| G6 | P0 | 沙箱：Landlock/seccomp，把 `sys` 从页面拿走 | SPEC-08/11 的平台强制 |
| G7 | P0 | 把文件授权交给 Backend/原生进程（fd 或令牌） | SPEC-07/08 |
| G8 | P0 | 发布运行时（0.1.2+、npm）；公开 qcow2 镜像（含 aarch64）；`acdev vm` 支持 ISO；**宿主窗口安装 `acde:capabilities`**（否则官方 RFC 一致性无法评估，见 §6） | G0 验收、T14 |
| G9 | P1 | Worker 里的 WebGPU；计算队列和优先级；Windows WebGPU | SPEC-05 |
| G10 | P1 | P3/HDR/rgba16float 画布 | SPEC-04 |
| G11 | P1 | 内存压力事件，超限时抛出可捕获的错误；`suspend/resume`；应用崩溃自动重启 | SPEC-03/10 |
| G12 | P1 | `hardwareConcurrency` 报告真实核数；ImageDecoder、CompressionStream | SPEC-05/07 |
| G13 | P1 | detour 补齐 WebGPU；默认 GPU 合成；画布单独成层 | SPEC-05/12 |
| G14 | P1 | WebGL2：同时用 `gl_VertexID` 和 `gl_PointSize` 时着色器编译失败；RGBA8 回读比浮点慢 [M] | SPEC-05 |

## 6. 官方一致性（acde-RFC 0.1）

`AC/acde-RFC` 是 `acde:` 模块接口的版本化标准；判断运行时是否符合某个版本，以它的 runner 结果为准 [S libacde `AGENTS.md:31-33`]。

| 运行时 / 形态 | 范围 | 结果 |
|---|---|---|
| 0.1.2 / macOS 宿主窗口 [M] | app（不含有副作用的测试） | **fail**。表面检查 6 通过、1 失败（capabilities）、11 跳过；测试 2 通过、4 失败（3 个因 `acde:capabilities` 缺失，1 个因 `apps.list` 在单 App 启动器中不支持）、25 跳过（17 个因可用性由 `acde:capabilities` 判断而被连带跳过） |
| Dopame OS 会话 | app + shell | [U] 待测 |

结果文件：`experiments/rfc-conformance/results/rfc-0.1-app-acdev0.1.2-macos.json`。
