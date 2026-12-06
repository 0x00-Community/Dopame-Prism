# Dopame-Prism 规格包开发入口

使用 [README](README.md) 找到功能 ID、相关组件与规范原文。产品架构基线为 [ARCH-EDIT-001](architecture/ARCH-EDIT-001.md)，当前文件契约在 [kernel-contract](kernel-contract/README.md)。

- C++17 承担 S2–S5 的文档、资产、CPU 算子与调度。交互期 GPU 算子用 WGSL 在页面 WebGPU 上执行（ADR-001 v1.1），每个都有 C++17 CPU 参考实现。TypeScript 负责 UI、用例、GPU 调度与宿主侧适配。原生 Metal、D3D12、Vulkan 只作离线可选后端，与 CPU 后端遵循相同算子语义。
- 平台事实只引用 [PLATFORM-BASELINE](architecture/PLATFORM-BASELINE.md)，并注明会话 / 宿主、运行时版本或源码提交、Backend 的 JS 运行时；平台变化先改基线，再按 [PLATFORM-ADAPTATION](architecture/PLATFORM-ADAPTATION.md) 的“缺口”列复核受影响的条款。缺口编号 G* 一经发布不重排。
- 通过稳定对象 ID 与预期修订操作文档。人、Agent 和插件的写入统一走 S3 事务；A0 的 UI ref 仅用于界面观察。敏感能力由用户向宿主授权。
- 对接真实 SDK 时记录版本、能力、平台和失败行为。SPEC-13 的原生启动测试与 SPEC-06/08 的正式验收分开记录。
- 跨层改动同步规范、Schema 与调用方。协作时保留原 P、M、PS28、AN、SPEC、STD 编号及原始证据。领域默认复用与逐项签核分别记载。
- C++17 是发布基线；C++23 只用于验证构建，默认值切换之前源代码须同时能以 C++17 和 C++23 编译（ADR-010）。新增第三方库只替换一个有边界的调用点，对象身份、事务、缓存所有权和专有格式契约留在 Prism（ADR-011）。
- 可变状态属于具名上下文（Application、Workspace、Document、Tool Session、Render、Test），模块作用域与函数内 `static` 只放不可变数据，图层 id 不单独做跨文档的键（ADR-012）。
- 精度写进类型描述（ADR-013）：写像素、合成、颜色转换、导入导出的路径声明输入、计算、中间与输出精度，收窄要么在误差预算内，要么告知用户。L0–L4 是五个独立的能力维度，按维度与行声明能力，不说“达到某一级”（SPEC-12 §11）。
- 引用 2026-12-06 系统审查报告时写作“审查报告 §x.y / Tnn”，与 ARCH-EDIT-001 §7 的测试编号 T01–T15 区分；报告在 `419a77f3` 上的观测与它的建议分开记载。
- 变更提交应携带相应的失败路径、回归、平台记录或未验证范围。本包代码属于静态契约示例。
