# SPEC-13 — Native Packaging & Lifecycle / 部署生命周期

> 状态：Draft for Implementation · 版本：1.0.0 · 语言：C++17 + TypeScript · 责任层：S1

## 1. 目标与边界

本规范定义 **Native Packaging & Lifecycle / 部署生命周期** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-06, SPEC-08。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 在安装开发之前先通过 Dopame Native Worker 启动可行性 Spike。
2. **MUST** 针对 macOS arm64、Windows x64、Linux x64 构建并签名/校验原生 worker。
3. **MUST** 定义 app/backend/service/worker 各自启动顺序、健康检查、升级与退出时资源释放。
4. **MUST** Dopame 未承诺 Native Sidecar 自动打包，必须实机确认后才能将该路径写为正式依赖。
5. **MUST** 需要独立应用 fallback，不依赖 Desktop Service 存在才能打开本地图像编辑器。

## 4. 接口与数据模型

- `WorkerManifest{platform,arch,sha256,signature,launchPolicy}`
- `WorkerLifecycle::start/health/restart/stop`
- `Dopame Host Adapter POC`

规范所列符号若与仓库示例源码不一致，先更新 Schema 和版本记录，再修改调用方；不得悄悄改变对外契约。

## 5. 异常、安全及回退

- MUST 定义明确的失败结果，不得隐式成功或静默吞错。
- MUST 支持取消或有限时等待；失败不可留下悬挂内存、半提交文档或越权资源。
- MUST 提供 CPU/本地/只读等合理降级路径；确实无法降级时返回 `Unsupported` 并附诊断。
- Agent 与人类操作均执行权限、对象 Revision 和预算约束。

## 6. 最小验收测试（Definition of Done）

- [ ] macOS arm64、Windows x64、Linux x64 均执行 native CPU 图片处理闭环。
- [ ] 无 Dopame Service 情况下 standalone host 可以启动核心功能。
- [ ] 强制退出 Worker 后前端显示明确错误并可安全恢复。
- [ ] 文档化接口版本、跨平台差异、性能观测和仍未验证的假设。
- [ ] 对应代码、测试及示例由 CI 执行，不以“设计完成”代替“功能完成”。

## 7. 落地交付物

- 头文件/Schema/实现代码与单元测试。
- 最小端到端调用样例及失败路径样例。
- 维护人员、版本变更记录、已知平台限制。

## 8. 官方平台边界

Dopame 公开 API 与本规范的自研接口严格分开。有关 `acde:inspect`、ServiceContext、Backend 和原生启动能力，以官方最新文档及本地 SDK 实测为准：https://docs.dopame.ai/zh/reference/service/ 。
