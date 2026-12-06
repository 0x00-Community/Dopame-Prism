# SPEC-13 — Native Packaging & Lifecycle / 部署生命周期

> 状态：Draft for Implementation · 版本：1.3.0（2026-12-06 系统审查承接 v1.3.0，新增 §10；上一版 1.2.1：2026-11-22 平台修订 v1.2.6） · 语言：C++17 + TypeScript · 责任层：S1

## 1. 目标与边界

本规范定义 **Native Packaging & Lifecycle / 部署生命周期** 的最小稳定契约。它是工程实现要求而非 Dopame 已提供的现成接口。所有含“必须”的条款为 MVP 准入条件；尚未实机验证的宿主能力须先通过 SPEC-13。

## 2. 依赖与实现顺序

前置：SPEC-06, SPEC-08。核心文档/算子由 C++17 实现；TS 仅承担 UI、应用编排和 Host Adapter，禁止绕过统一 DocumentGraph 事务写入。

## 3. 强制设计要求

1. **MUST** 在安装开发之前先通过 Dopame Native Worker 启动可行性 Spike。（v1.1：macOS 宿主首轮已完成，结论见 §9；Dopame OS 真机待复验。）
2. **MUST** 针对 macOS arm64、Windows x64、Linux x64（即 Dopame OS 目标，镜像目前只有 x86_64）构建并签名/校验原生 worker；签名由产品自行校验，平台不提供（缺口 G5）。
3. **MUST** 定义 app/backend/service/worker 各自启动顺序、健康检查、升级与退出时资源释放。
4. **MUST** Dopame 未承诺 Native Sidecar 自动打包（v1.1 已确认：清单没有原生组件字段）。正式路径为：二进制随包放在 `public/` 下按 `os-arch` 分目录，由 Backend 用 `child_process` 拉起；**不使用 `acde:launch.start`**（它只接受已安装 `.desktop`、没有 stdio、宿主上返回 501）。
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

Dopame 公开 API 与本规范的自研接口严格分开。平台能力、限制与实测数据以 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md) 为准（v1.1 起取代官方网页文档作为依据），并注明会话 / 宿主与运行时版本。

## 9. 平台约束（v1.1）

以下事实来自 [PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md)（[S] 源码 / [M] 实测）。平台缺口编号 G1–G13 见该文件 §5。

- Spike 结果（macOS 宿主，main 源码构建）[M]：构建会把 `public/bin/worker` 原样复制并保留可执行位；Backend 用 `import.meta.url` 定位并拉起；页面→Backend→Worker 闭环可用；`acdev stop` 时 Backend、Worker 及普通子进程都会被回收，自己 `setsid` 的孙进程在 macOS 上残留。
- 已知风险：`public/` 下的二进制同时作为网页资源对外提供（可以通过 `/app/<id>/bin/…` 下载）[M]；在缺口 G5 解决前，二进制中不得包含密钥。
- 运行时版本：没有可用的正式发布（npm 0.1.1，0.1.2 只发了一半），验收以本机从源码构建的最新 main 为准（工作区 `build/build-main.sh`；官方流程需要内网 cargo 注册表令牌，本工作区以源码替换 taffy、acss 绕过）[M]；上游更新后重测；第三方包安装到 `$XDG_DATA_HOME/acde/packages/<id>`（桌面的 `packages.install`），或作为系统包放到 `/usr/share/acde/packages` [S]。
- 编译目标：Dopame OS 的内核按 x86-64-v3 构建 [S]，原生 Worker 可以以 `-march=x86-64-v3` 为基线；镜像只有 x86_64。第三方包没有签名、仓库和更新渠道（G19）。
- 契约级别（v1.2.6）[S]：libacde 与 acdes 的管家都按 `MIN_API_LEVEL..=API_LEVEL` 收包，但两者现在都是 1，实际仍只收 `apiLevel` 1（G26 部分修复）。清单写 `apiLevel: 1`，仍随运行时契约版本重新发布。

## 10. 审查承接（v1.3.0）：构建矩阵、CMake 最低版本与 Windows

本节承接审查报告 §10.3、§10.4 与 T17。MUST 编号不变，下列要求细化 MUST 2（各目标平台构建）。

### 10.1 审查观测（419a77f3）

C++23 验证构建只在 Linux x86_64（GCC 14.2）上实测过，macOS arm64、Linux arm64 和 Windows x64 本轮缺测（ARCH-EDIT-001 §12.1）。原生 CMake 声明最低 3.20，实际使用 3.24 引入的 `LINK_LIBRARY` 生成器表达式（ARCH-EDIT-001 §12.4）。Prism 公开的构建说明覆盖 macOS 和 Linux，PhotoCraft 已有 Windows 发布（审查报告 T17）。

### 10.2 要求

1. CMake 最低版本按实际用到的 3.24 记。先在真实构建镜像上验证，再同步修改 `cmake_minimum_required` 与搭建文档。
2. CI 记录每个构建配置的实际编译命令。C++17 发布构建与 C++23 验证构建按 ARCH-EDIT-001 §12.1 的矩阵逐平台登记，缺测的平台写“缺测”，不写通过；与 C++17 相同的已知失败单列。
3. Windows（审查报告 T17）在成为发布目标、并且具备 SPEC-12 §10 的默认门禁之后才启动。启动后在干净的 Windows 环境记录从启动到打开 PSD、中文字体、保存、崩溃恢复与导出的全过程，并把进程、文件句柄、内存映射、字体和 GPU 后端的差异限制在平台边界。Windows 宿主没有 WebGPU（[PLATFORM-BASELINE](../architecture/PLATFORM-BASELINE.md)），验收的是 CPU 显示回退路径。
