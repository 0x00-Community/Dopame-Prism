# SPEC-05 — CPU/GPU Operator & Scheduler / 算子调度

> 状态：Draft for Implementation · 版本：1.3.0（2026-12-06 系统审查承接 v1.3.0，新增 §10；上一版 1.2.3：2026-11-22 平台修订 v1.2.6；实测数据换成 libacde `3515cfb` 的结果） · 语言：C++17 + TypeScript · 责任层：S4/S5

## 1. 目标与边界

本规范定义 **CPU/GPU Operator & Scheduler / 算子调度** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-03, SPEC-04。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 以 C++17 定义稳定的 IImageOp 语义层，不暴露平台 GPU 句柄给上层文档对象。
2. **MUST** 每个算子声明输入/输出格式、ROI 扩展、tile halo、确定性、并行性及缓存键。
3. **MUST** 优先 CPU reference 语义，然后实现 CPU SIMD 与 **WebGPU（WGSL，在页面执行）** 后端；C++17→WASM（模式 W）为第二 CPU 后端；Metal/D3D12/Vulkan 原生后端为可选的离线后端（ARCH-EDIT-001 ADR-001 v1.1）。
4. **MUST** 运行时按设备能力、数据规模、传输成本和预算选择后端；CPU fallback 必须存在：Dopame OS 会话的 `cpu` 绘制模式和 Windows 宿主上**没有 WebGPU**；`gles` 模式只有降级的 GLES 设备；`detour` 模式不画 WebGPU 画布。
5. **MUST** 建立 Effect DAG 的脏区传播、任务取消、异步完成和调度优先级。
6. **MUST** 页面 WebGPU 与显示渲染共用同一个 GPU 设备、没有独立计算队列：单次提交的 GPU 作业应切到不超过一帧预算（8–16 ms），长作业分块提交并可取消，避免推迟 UI 帧。

## 4. 接口与数据模型

- `IImageOp::describe/execute`
- `OpDescriptor{inputs,output,halo,determinism,requiredCapabilities}`
- `BackendRegistry::select/execute`
- `GpuKernel{wgsl, workgroupSize, dispatch(2D), bindings, cpuReference}`（页面侧，TS）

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

Dopame 公开 API 与本规范的自研接口严格分开。平台能力、限制与实测数据以 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md) 为准（v1.1 起取代官方网页文档作为依据），并注明会话 / 宿主与运行时版本。

## 9. 平台约束（v1.1）

以下事实来自 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md)（[S] 源码 / [M] 实测）。平台缺口编号 G1–G13 见该文件 §5。

- WebGPU 实测（macOS，main）[M]：4096² f32 的 pass（workgroup 共享内存 + 原子直方图）4.0–5.1 ms（timestamp-query），`mapAsync` 回读 64 MB 3.2–4.4 ms 且不阻塞主线程。WebGL2 散射法做同样的直方图需要 72–169 ms [M]，因此 WebGL2 只作显示回退，不作计算后端。
- 派发单维上限 65535（标准值）：像素数 ÷ workgroup 大小超过 65535 时（如 4096²、workgroup 256 得到 65536）必须用二维或三维派发 [M]。
- Worker 里没有 WebGPU [S]：所有 GPU 提交都在页面主线程，调度器必须是异步的。
- 2D canvas 边长超过 4096 无法回读，`toBlob`/`toDataURL` 只出 PNG（G23）[S]：文档像素和导出不经 2D canvas；编码器用 WASM/C++。
- `navigator.hardwareConcurrency` 固定报 4 [S]：模式 W 的 Worker 数不能据此确定；原生 Worker 用 `std::thread::hardware_concurrency()`（实测 10）。原生 4096² 盒式模糊：1 线程 792–872 ms，10 线程 200–206 ms [M]（main）。会话的目标 CPU 基线为 x86-64-v3（AVX2/BMI2，内核即按 v3 构建）[S]。
- 模式 W 已在 main 源码构建上实测：转移 64 MB 0.7–0.9 ms，8 个 Worker 4.8–5.3 倍加速 [M]；Worker 尚未进入正式发布。不能向 Worker 传 SharedArrayBuffer，所以 WASM 不能多线程（缺口 G1），并行按瓦片转移实现。

## 10. 审查承接（v1.3.0）：写入掩码、形状边缘与剪贴合成

本节承接审查报告 §3.2、§3.3、§4.5、§9.2 与 T02、T05、T06。MUST 编号不变，下列要求细化 MUST 2（算子声明 ROI）和 MUST 3（CPU 参考语义）。

### 10.1 审查观测（419a77f3）

形状边缘：审查选了 27 份 64 × 64 的三层椭圆，每份另做两个对照版，一个用相同读写器重写形状，一个改用文件中既有的图层像素，图层边界、顺序、混合模式和不透明度保持一致。普通混合的三层椭圆经 Prism 形状路径另存后最大通道差为 14，改用既有像素后降为 3；27 份中改用既有像素后只有 Dissolve 仍超差（审查报告 §3.2、T05）。这把排查范围缩小到形状覆盖率、栅格缓存和标志位，但还不能确定是哪一种抗锯齿公式。

剪贴调整：`adjustment_clipping.psd` 的 40,000 个像素在 Prism 另存后全部超差，最大通道差 95，PhotoCraft 为 1（审查报告 §3.2、T06）。Prism 在 `text.psd` 上的预览与参考图完全相同。

### 10.2 要求

1. 每个写像素的算子声明实际写入掩码，包括羽化和半透明边缘。存储层按这个掩码协调 16 位高低字节（SPEC-03 §10）。
2. 形状图层保留路径模型，边缘覆盖率从几何源数据计算，路径编辑后重算。用旧栅格替换可编辑路径会失去后续移动控制点的能力，因此不是可接受的修复。
3. 剪贴、调整、组透明和挖空合成时，CPU 参考、GPU 显示和保存到文件的合并预览三者分别与参考比对。改变可见内容时必须重算，不得沿用旧缓存。
4. SIMD 实现（例如 Highway，ARCH-EDIT-001 ADR-011）保留标量参照。尾部像素与舍入规则仍由 CPU 参考定义，SIMD 也不修复写入边界。

### 10.3 补充验收

- [ ] 逐层比较形状边缘 alpha，核对路径、标志位和控制点并验证能再次编辑；普通椭圆全图最大差不超过 3，已有 26 个非 Dissolve 像素对照继续通过；Dissolve 独立检查种子可重复性和局部密度（审查报告 T05）。
- [ ] 逐层启停蒙版、曲线与剪贴基底，找到首个发生偏差的阶段，并覆盖组透明和挖空；该夹具另存后全图最大差不超过 3，原有合格样本继续通过（审查报告 T06）。
- [ ] 在 x86 与 ARM 上对不齐宽度、半透明和跨瓦片输入逐样本复核 SIMD 与标量结果，再测整帧延迟。
