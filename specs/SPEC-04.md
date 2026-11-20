# SPEC-04 — Color Pipeline / 色彩与 Alpha

> 状态：Draft for Implementation · 版本：1.0.0 · 语言：C++17 + TypeScript · 责任层：S4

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

Dopame 公开 API 与本规范的自研接口严格分开。有关 `acde:inspect`、ServiceContext、Backend 和原生启动能力，以官方最新文档及本地 SDK 实测为准：https://docs.dopame.ai/zh/reference/service/ 。
