# SPEC-04 — Color Pipeline / 色彩与 Alpha

> 状态：Draft for Implementation · 版本：1.3.0（2026-12-06 系统审查承接 v1.3.0，新增 §10；上一版 1.2.0：2026-11-21 平台修订 v1.2） · 语言：C++17 + TypeScript · 责任层：S4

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

## 10. 审查承接（v1.3.0）：导出的实际位深与颜色，印前原墨

本节承接审查报告 §3.3、§4.2、§5.3 与 T08、T14。MUST 编号不变，下列要求细化 MUST 4（各位深的舍入与转换策略）和 MUST 5（预览与导出同源）。

### 10.1 审查观测（419a77f3）

在受测组合中，原尺寸且保留配置的 16 位文档可以输出 16 位 PNG。缩放到 50%、铺白底、执行 Display P3 到 sRGB 转换这三种操作，分别都会得到 8 位 PNG，而导出降级列表为空（审查报告 §3.3、T08）。软打样在 Linux 上使用系统 CMYK 配置时，140,608 个点的最大通道差为 16、平均差 0.298，超过仓内阈值 10 和 0.15（8 位通道色阶，审查报告 §5.3）。

印前的观测只来自 PhotoCraft。在一张未嵌入 ICC 的 64 × 32 CMYK 色带上加入空白 Hue 图层后，2,048 个像素中有 1,536 个的墨值发生变化，单黑样本的四版值由（0，0，0，128）变为（97，66，63，52）（审查报告 §4.2）。Prism 在导入阶段拒绝 CMYK 文档（格式语料的 40 份拒绝中有 15 份按首个原因是 CMYK），目前只有显示软打样。

### 10.2 要求：导出的实际值

1. 导出回执写明实际输出的位深和 ICC 配置，并与用户申请的值并列。
2. 实际位深低于申请值或文档位深时，在写入前告知用户。这个告知与 SPEC-10 §10 的保存预检是同一个流程。
3. 默认测试的软打样使用可再分发的固定 ICC，系统配置文件的结果另行记录。每次记录渲染意图、黑点补偿和测量单位。

### 10.3 要求：印前原墨（有条件）

印前尚不是目标客群，所以本小节暂不生效；印前成为目标客群时，审查报告 T14 提到 P1，承诺支持之前须完成下列验证。空白层或零不透明度的效果应保住原墨。RGB 回退的警告只说明使用了哪条路径，不能证明印版正确。屏幕预览能力与分版输出能力分开报告，不支持的组合在打开或交付前明确告知。

### 10.4 补充验收

- [ ] 按模式、位深、操作和输出格式建表，对 Display P3 转 sRGB、缩放和铺底逐项独立读取 IHDR、ICC 和通道样本，比较申请值与实际值（审查报告 T08）。
- [ ] 发生降位时，用户在写入前看到告知，取消后零写入。
- [ ] （T14 启动后）固定设备 ICC、渲染意图和黑点补偿，逐版核对单黑、透明层、零强度样式与总墨量，再验证专色、叠印与实物样张。
