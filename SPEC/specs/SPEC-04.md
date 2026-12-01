# SPEC-04 — Color Pipeline / 色彩与 Alpha

> 状态：Draft for Implementation · 版本：1.2.0（2026-11-21 平台修订 v1.2） · 语言：C++17 + TypeScript · 责任层：S4

## 1. 目标与边界

本规范定义 **Color Pipeline / 色彩与 Alpha** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-03。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 指定内部工作色彩空间，ICC Profile 加载/转换及未知 Profile 的处理规则。
2. **MUST** 图像处理显式指定 alphaMode（Straight/PreMultiplied）、bitDepth、transferFunction。
3. **MUST** 线性光合成与显示变换分离；禁止在未声明的 gamma 空间执行混合。
4. **MUST** 定义 8-bit、16-bit、16F、32F 的舍入、NaN/Inf、clamp、dither 策略。
5. **MUST** 预览色彩管理与最终导出管线应使用同源转换核心。

## 4. 接口与数据模型

- `ColorDescriptor{primaries,transfer,iccHash,alphaMode,pixelFormat}`
- `IColorTransform::convert(src,dst,roi,options)`
- `GoldenImageFixture{profile,format,tolerance}`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] sRGB、Display P3、线性 RGB 的测试向量与参考实现比较。
- [ ] CPU/GPU 不同后端的像素误差在指定阈值内。
- [ ] 透明边缘和多次变换无可见黑边/色彩漂移回归。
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

- 显示输出只有 **sRGB 8 bit**：2D canvas 的 `colorSpace`、WebGL 的 `drawingBufferColorSpace`/`drawingBufferStorage`、WebGPU canvas 的 `colorSpace`/`toneMapping` 都不生效，WebGPU canvas 实际分配 RGBA8 [S][M]。
- 工作空间可以是线性 16F/32F（WebGPU 存储缓冲或纹理；`float32-filterable`、`shader-f16` 取决于适配器），但预览必须在着色器里转换到 sRGB 8 bit；Display P3 只用于工作空间和导出的测试向量，**不作为预览验收项**，直到缺口 G10 解决。
- 合成器同样只有 XRGB8888 扫描输出、没有色彩管理协议 [S]：即使改为原生 Wayland 应用也无法输出广色域（G10）。
- CPU（C++17 scalar）是色彩转换的 golden；WGSL 实现按 SPEC-05 的容差矩阵与之对比。

