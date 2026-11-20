# Dopame-PS 规格包开发入口

使用 [README](README.md) 找到功能 ID、相关组件与规范原文。产品架构基线为 [ARCH-EDIT-001](architecture/ARCH-EDIT-001.md)，当前文件契约在 [kernel-contract](kernel-contract/README.md)。

- C++17 承担 S2–S5 的文档、资产、算子与调度。TypeScript 负责 UI、用例和宿主侧适配。Metal、D3D12、Vulkan 和 CPU 后端遵循相同算子语义。
- 通过稳定对象 ID 与预期修订操作文档。人、Agent 和插件的写入统一走 S3 事务；A0 的 UI ref 仅用于界面观察。敏感能力由用户向宿主授权。
- 对接真实 SDK 时记录版本、能力、平台和失败行为。SPEC-13 的原生启动测试与 SPEC-06/08 的正式验收分开记录。
- 跨层改动同步规范、Schema 与调用方。协作时保留原 P、M、PS28、AN、SPEC、STD 编号及原始证据。领域默认复用与逐项签核分别记载。
- 变更提交应携带相应的失败路径、回归、平台记录或未验证范围。本包代码属于静态契约示例。
