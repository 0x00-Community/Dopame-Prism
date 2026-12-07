# 用户命令对照（Photoshop → 本实现）

本文逐条列出用户在编辑器里能触发的命令，并把每条命令和 Photoshop 的同一条命令对照。每一行回答三个问题：这条命令在 Photoshop 里做什么，我们做到了哪一步，实现它的代码在哪里。改动一条命令的行为时，应当同时更新它所在的那一行。

本文只写命令的行为，不写命令背后的结构。命令、菜单和命令 id 在页面代码里的位置见 [page.md](page.md) §0.3 与 §27，进程之间怎样协作见 [architecture.md](architecture.md)，命令发出的方法和 op 以 [protocol.md](protocol.md) 为准。文中的文件路径都相对 `apps/editor-ui/src`。

## 怎样读这份文档

第 1 节到第 7 节大致按菜单栏的顺序排列，第 8 节是工具。早期加入的几条文件、选择和图层菜单的命令留在第 1 节里，没有挪到对应的节，所以按菜单找不到一条命令时，可以在全文里搜索它的菜单路径。

命令表都有四列，每列只写一类内容。第一列的表头在第 5 节写作“菜单”，在第 7 节写作“面板 / 命令”，在第 8 节写作“工具”。第三列在第 5 节写作“本实现 / 初值”。

| 列 | 内容 |
|---|---|
| 命令 | 菜单路径、工具名或面板上的操作，括号里是默认快捷键 |
| Photoshop | 这条命令在 Photoshop 里的行为，是对照的基准 |
| 本实现 / 限制 | 我们的行为，以及它与 Photoshop 的差别 |
| 入口 | 实现这条命令的文件、函数或组件 |

“本实现 / 限制”一列有三种写法，从写法就能看出命令实现到了什么程度。

| 写法 | 含义 |
|---|---|
| 只写“同” | 行为与 Photoshop 一致 |
| 以“同”开头，后面有补充 | 行为一致，补充的是实现方式或细小的差别 |
| 不以“同”开头 | 只实现了一部分，单元格先写做了什么，再用“没有”“只做”“v1 不做”等词写出缺少的部分 |

“入口”一列给出路径时，路径相对 `apps/editor-ui/src`。只给出名字时，它通常是同一行或上一行给出的文件里的函数，或者是 `actions/index.ts` 转出的命令函数。“protocol §5.18”这样的引用指 [protocol.md](protocol.md) 的章节。

第 2 节的“调整控件”和第 6 节的“画布右键菜单”是两张附表，列的含义写在各自的表头里。

## 命令在代码里的结构

一条菜单命令由菜单项和命令函数两部分组成。菜单项写在 `ui/app/menus/` 里，每个顶层菜单一个文件。每个菜单项带一个稳定的命令 id，例如 `edit.transform.scale`，菜单改名或移动时 id 不变。`ui/app/menus.ts` 按顺序拼装菜单栏，并提供按 id 和按快捷键查找命令的函数。菜单项的 `run` 调用 `actions/` 里的命令函数，界面只经 `actions/index.ts` 调用它们，所以菜单、快捷键、右键菜单、面板和动作回放执行的是同一个函数。

```mermaid
flowchart TB
  subgraph entry["触发命令的地方"]
    menubar["menuBar.tsx<br/>菜单栏"]
    keys["app.tsx shortcut<br/>快捷键"]
    canvas["canvasMenu.tsx<br/>右键菜单"]
    gestures["ui/viewport/gestures/<br/>画布手势"]
  end
  subgraph menus["菜单表"]
    files["ui/app/menus/*.ts<br/>菜单项、id、keys"]
    lookup["ui/app/menus.ts<br/>拼装、按 id 查找"]
  end
  barrel["actions/index.ts"]
  dirs["actions/ 的各目录<br/>命令函数"]
  menubar --> lookup
  keys -- "menuShortcut" --> lookup
  canvas -- "menuCommand(id)" --> lookup
  lookup --> files
  files -- "run" --> barrel
  canvas --> barrel
  gestures --> barrel
  barrel --> dirs
```

按下快捷键时，`ui/app/app.tsx` 的 `shortcut` 先处理 Esc 和模态编辑，再用 `menuShortcut` 按菜单项的 `keys` 找到命令。用户改过的快捷键按命令 id 存储，所以菜单改名不会让它们失效。命令 id 的写法、查找方式和快捷键覆盖的存储见 [page.md](page.md) §27。画布上的手势在 `ui/viewport/gestures/` 里，由 `ui/viewport/viewport.tsx` 分派，它们也只经 `actions/index.ts` 调用命令。

## 共同规则

下面四条规则对所有命令都成立，表里不再逐行重复。

**拒绝提示。** 命令不能执行时，拒绝提示集中由 `actions/core/guard.ts` 发出，经 `state/notify.ts` 的 `notify('refusal', …)` 显示在画布顶部。`guardLayer` 的参数 `locks: { verb, refuse }` 列出一组锁，图层自己的或所在组的这些锁中任何一把生效，命令就被拒绝。`verb` 接在 “Could not …” 后面，组成与 Photoshop 相同的提示。不经过 `guardLayer` 的命令改用 `actions/core/internal.ts` 的 `lockBlocks`，它在拒绝时显示同样的提示并返回 true。两者都由 `lockRefusal` 判断是否拒绝。目标是蒙版时，只有“全部锁定”会拒绝。目标是像素时，列出的每一把锁都会拒绝。

**快速蒙版与组。** 在快速蒙版模式下，画笔画到通道上，不管当前图层是什么，这由 `guardLayer` 决定。需要 `guard.mask` 的命令在快速蒙版里被拒绝，提示是 “This command does not work in Quick Mask mode yet.”。组的蒙版和普通蒙版一样能画，但组本身没有像素，所以以组为目标的像素命令提示 “because the target layer is a group”。调整图层同理。

**用历史步骤做预览的对话框。** Layer Style、Fade 和 Background Eraser 的拖动等操作用历史步骤做预览。第一次提交是一个新步骤，之后的提交带 `amend` 替换它，所以对话框只留下一步，Cancel 会撤掉这一步。Esc 执行对话框自己的 Cancel，也就是 `DialogFrame` 的 `buttons.cancel` 或对话框自己的 `useCancel`，因此不会把预览步骤留下。取消函数按打开顺序入栈，上层对话框关闭以后，下层对话框的 Cancel 仍然有效。按住 ⌥ 时，Cancel 按钮变成 Reset。

**动作录制。** 可录制的命令在检查通过、即将提交时调用 `recordStep`（`state/presets/macroStore.ts`）。被拒绝的命令不会留下步骤，详见“窗口 ▸ 动作”。

## 1. 编辑（Edit）

| 命令 | Photoshop | 本实现 / 限制 | 入口 |
|---|---|---|---|
| Edit ▸ Preferences…（⌘K）▸ Interface | Color Theme 四个色块（立即生效）、UI Font Size（Tiny / Small / Medium / Large，重启后生效）、Standard Screen Mode 的画布底色跟随主题 | Interface 是第一页，打开时就在这一页。四个主题色块点下立即换主题（Cancel 换回打开时的主题）；UI Font Size 只做 Small / Medium / Large，立即生效，不用重启，不影响画布缩放。主题和字号写进 `dopame.prefs`；画布周围的 Default 底色和标尺颜色在 OK 后跟随主题（对话框开着时预览的只有界面颜色）。色块、复选框、单选可用 Tab 聚焦（见 page.md §11） | `ui/dialogs/prefs/preferences.tsx`；`platform/prefs.ts` `applyAppearance` |
| Edit ▸ Keyboard Shortcuts…（⌥⇧⌘K） | 按应用程序菜单列出命令，点一条命令再按新组合键；与别的命令冲突时提示并取消那条命令的快捷键；Use Default 恢复默认 | 同，只做应用程序菜单这一组，不做面板菜单和工具这两组，也不能存成快捷键组。覆盖按命令 id 存在 `dopame.shortcuts.v2`，菜单改名或移动不影响已改的快捷键。早期版本按菜单路径存在 `dopame.shortcuts`，启动时迁移一次；对不上任何命令的条目写进控制台，并在对话框顶部列出，直到点 Dismiss（[page.md](page.md) §27） | `ui/dialogs/prefs/shortcuts.tsx`；`ui/app/shortcutOverrides.ts` |
| Edit ▸ Copy（⌘C）/ Copy Merged（⇧⌘C）/ Cut（⌘X） | 复制选区内容（Copy Merged 取合成） | 页面内的剪贴板，所有打开的文档共用，存直通 RGBA。有选区时取选区边界内的像素，alpha 乘以选区覆盖率；没有选区时取整个图层（Copy Merged 取整个画布的合成）。protocol §5.18 | `actions/layers/clipboard.ts`：`copySelection`、`cutSelection`、`selectedPixels` |
| Edit ▸ Paste（⌘V） | 贴到新图层 | 在当前图层上面新建图层，放回复制时的位置 | `paste` |
| Edit ▸ Paste Special ▸ Paste in Place（⇧⌘V）/ Paste Into（⌥⇧⌘V）/ Paste Outside | 原位粘贴；贴入：以选区为图层蒙版、内容居中在选区里；外部粘贴：以反选为蒙版 | 同；贴入 / 外部粘贴把剪贴板矩形移到选区外接矩形的中心，`pixels.paste` 的 `mask`，选区随后取消（可 Reselect）。⌘V 本身仍是原位粘贴（Photoshop 是贴到视图中心） | `paste(kind)` |
| Edit ▸ Toggle Last State（⌥⌘Z） | 在当前状态与上一状态之间来回切换 | 第一次撤销一步并记住光标，紧接着再按就重做回来 | `toggleLastState` |
| File ▸ New…（⌘N） | 新建文档，名称默认 Untitled-1、Untitled-2……，每次启动从 1 数起 | 同；对话框建议下一个编号，用 `Untitled-N` 这个名字建文档后计数前进到 N，改成别的名字不占编号（M430 前计数只在名字为空时前进，第二次新建又建议 Untitled-1） | `newDocument`、`nextUntitled` |
| File ▸ Revert（F12） | 回到上次存储的版本 | 没有“上次存储”的概念：一路撤销回打开时的状态（仍可重做） | `revert` |
| File ▸ Close All（⌥⌘W） | 关闭全部文档 | 同（逐个关闭，不提示保存） | `closeAll` |
| File ▸ Open…（⌘O） | 打开 Photoshop 认识的所有格式 | 选择器列出 PSD、PSB、PNG、JPEG、GIF、BMP、TIFF、Targa（.tga / .vda / .icb / .vst）、Portable Bit Map（.pbm / .pgm / .ppm / .pnm / .pam）、Photoshop Raw（.raw）、SVG；Worker 按内容嗅探格式，扩展名只用于选择器过滤，只有 .raw 先出“Photoshop Raw Options”对话框描述版式（宽、高、通道数、交错、8 / 16 位、字节顺序、文件头，Swap 与 Guess 按钮）。灰度 Targa、PGM 打开成灰度文档，PBM 打开成位图文档，`maxval` 大于 255 的 Portable Bit Map 打开成 16 位文档（protocol §3.1.1） | `openImage` |
| File ▸ Save（⌘S） | 写回文档自己的文件；未命名或格式存不下图层时出 Save As | 写回只在文档有可写的 PSD 目标时发生（打开时可写的 .psd，或上次 Save / Save As 写的文件），不弹窗；.psb 与 .psd 相同，写回 PSB（M427）；其余（未命名、打开自 PNG / JPEG / GIF / BMP / TIFF / SVG 等平面格式、源文件只读、写回失败）一律出存储选择器，建议名为原名换成 .psd（.psb 保留 .psb），状态栏说明原因。当前运行时从 File ▸ Open 选来的文件只读，所以打开的 PSD 第一次 ⌘S 也会问（[page.md](page.md) §18）。M442 起写之前先预检：这次存储有兼容条目（打开时就改了的、这次改的、没保留的）时先出对话框，Replace / Save 写预检过的那份一次，Save a Copy… 写副本，Cancel 不写、`*` 保留 | `saveDocument` → `savePsd('save')`；规则在 `model/saveTarget.ts`，预检在 `model/saveFlow.ts` 与 `actions/document/saveFlow.ts` |
| File ▸ Save As…（⇧⌘S） | 总是询问，默认文档所在文件夹与文档名 | 总是出存储选择器，建议名为文档文件名（.psd 或 .psb），类型有 Photoshop 与 Large Document Format 两种，选中名字的扩展名决定写 PSD 还是 PSB；`startIn` 传文档的句柄，当前运行时忽略它（选择器从系统记住的文件夹开始）。写成功后该文件成为以后 ⌘S 的目标。写之前与 ⌘S 一样预检；选回原文件（运行时按宿主上的文件身份判断，O42）时预检列出打开时就改了的条目；选中别的已存在文件时由存储选择器问是否替换（M449） | `saveDocumentAs` → `savePsd('saveAs')` |
| File ▸ Save a Copy…（⌥⌘S） | 选格式写一个副本，文档的标题与存储目标不变；存不下图层的格式先拼合 | 格式：Photoshop (*.PSD)、Large Document Format (*.PSB)、BMP、GIF、JPEG、Photoshop PDF、PNG、Portable Bit Map（File Type 选 Standard 时按图像模式写 PBM、PGM 或 PPM，Encoding 选 Binary 或 ASCII；选 Portable Any Map 时写带透明度的 PAM；16 位文档写 16 位）、Photoshop Raw（文件头字节数、交错或非交错顺序，16 位文档可选 Mac / IBM PC 字节顺序，有 Alpha 通道时可选是否写入）、Targa（Photoshop 的“Targa 选项”：16 / 24 / 32 位/像素与 RLE 压缩，灰度文档只写 8 位灰度）、TIFF；PSD / PSB 保留图层，其余拼合后写，对话框写明每种格式会丢什么，丢了的写进兼容报告；报告的标题和说明写目标格式，例如“Portable Pixel Map Compatibility”“cannot be stored in the Portable Pixel Map file …”（M430 前一律叫 PSD Compatibility）。建议名为 `<文件名> copy.<扩展名>`。M443 起写之前先预检，与 Export As、Quick Export、Save for Web 等所有导出相同：这次导出有兼容条目，或目标是文档自己的文件时先问（Replace、Cancel、Choose Another Name…），Cancel 不写；副本从不清除 `*`（[page.md](page.md) §18） | `ui/dialogs/file/saveCopy.tsx` `SaveCopyDialog` → `saveCopy`；预检在 `actions/document/fileWrites.ts` `writeCopy` |
| File ▸ Export ▸ Artboards to Files… | 每个画板一个文件（格式、前缀、可选包含重叠区域、背景） | 只做 PNG（位深跟文档，对话框写出，M456）与文件名前缀；文件是画板自己的内容与背景，裁到画板矩形，不含别的画板和散图层（没有“包含重叠区域”）。选文件夹后逐个写 `<前缀_>画板名.png`；已存在且是打开文档自己的文件不替换，结果消息列出（M443，写进文件夹的命令都一样） | `ui/dialogs/layer/artboards.tsx` `ExportArtboardsDialog` → `exportArtboardsToFiles` |
| File ▸ Automate ▸ Photomerge… | 六种布局（Auto、Perspective、Cylindrical、Spherical、Collage、Reposition），源文件列表（Browse…、Remove、Add Open Files），Blend Images Together、Vignette Removal、Geometric Distortion Correction、Content-Aware Fill Transparent Areas；结果是一个新文档，每张照片一个图层，融合时各带蒙版 | M440（page.md §36，native §6.99）：同 PS 的对话框与选项；源文件拼合后放进新文档 `Untitled_Panorama`，Worker 的 `layers.photomerge` 用特征点、RANSAC 和整体配准对齐，投影到透视、柱面或球面，图割找接缝、按曝光调增益、多频段融合，每层一个硬边蒙版；状态栏显示阶段与百分比，Esc 取消；填充透明区域在盖印出的 “Panorama” 图层上做内容识别填充（PS 填在拼好的图层上）；投影选择、接缝和曝光没有与 Photoshop 的结果对照 | `ui/dialogs/automate/photomerge.tsx` `PhotomergeDialog`；`actions/automate/photomerge.ts` `photomerge` |
| Select ▸ All Layers（⌥⌘A）/ Similar Layers | 选中所有图层（背景层除外）/ 与当前图层同类的图层 | 同；底层名为 “Background” 时不选；同类按图层 `kind` | `selectAllLayers` / `selectSimilarLayers` |
| Layer ▸ Hide Layers（⌘,） | 隐藏所选图层 | 同；所选里有隐藏的就全部显示（历史 “Show Layers”） | `hideLayers` |
| Edit ▸ Fill…（⇧F5） | Contents（前景 / 背景 / 黑 / 50% 灰 / 白 / 图案 / 内容识别）、Blending | Contents 全部支持，Opacity 可调（内容识别忽略 Opacity）；其他混合模式 v1 不做。走 `fill.apply`；内容识别走 `fill.content_aware`（protocol §5.0），需要选区，每次随机种子 | `ui/dialogs/edit/edit.tsx` `FillDialog`；`actions/paint/fill.ts` `fillWith` |
| Edit ▸ Content-Aware Fill… | 工作区：取样区域（自动 / 矩形 / 自定，画笔增减）、填充设置（颜色适配 无 / 默认 / 高 / 非常高，旋转适配 无 / 低 / 中 / 高 / 完全，缩放，镜像）、输出到当前图层 / 新图层 / 复制图层，预览面板 | 画布右侧停一个面板，分取样区域、填充设置、输出三节，下面是 Preview、Cancel、OK（M421）；选项栏照旧有取样区域、画笔、输出与预览。设置非默认时才写进 `fill.content_aware` 的 `color`、`rotation`、`scale`、`mirror`；预览显示过之后改填充设置会重新预览；下次打开沿用上次的输出、画笔与填充设置。画出的取样区域超出默认范围时带上 `context`。没有“复制图层”输出和单独的预览面板 | `ui/overlays/contentAwareFillPanel.tsx`；`actions/filters/contentAwareFill.ts` |
| Edit ▸ Define Pattern… | 矩形选区内（或整个画布）的图像成为图案预设 | 取合成；图案是页面上的预设库（`model/patterns.ts`，`store.patterns`），和 Photoshop 一样不属于文档内容；填充时把图案块的像素随 op 一起发（protocol §5.1 `fill.pattern`）。缩略图由 `patternThumb` 平铺生成 | `definePattern` |
| Edit ▸ Fade…（⇧⌘F） | 把上一历史步骤的结果按不透明度 / 模式淡回它之前的状态 | 走 `history.fade`（protocol 的 Fade 一节）。预览提交 “Fade <步骤名>” 并 amend；OK 留一步，Cancel 撤销 | `actions/core/history.ts` `fadeTarget`；`FadeDialog` |
| Edit ▸ Stroke… | Stroke（宽度、颜色）、Location（内 / 居中 / 外）、Blending | 同 Photoshop 的三组设置，Blending 只有不透明度 | `StrokeSelectionDialog`（`ui/dialogs/select/selection.tsx`）；`actions/select/selection.ts` `strokeSelection` |
| File ▸ Open / Save As（PSD 的调整、填充图层与样式） | — | 15 种调整图层、纯色 / 渐变填充图层、九种图层效果双向保留（protocol §3.2）；部分映射的写进 PSD Compatibility 报告 | `native/src/document/psd/psd_layers.cpp` |
| File ▸ Open / Save As（PSD 与 PSB 的智能滤镜） | 智能滤镜的列表、开关、混合选项与滤镜蒙版存进文件，打开时恢复 | 约 50 种滤镜与 47 种滤镜库效果按表对应（native §6.96，部分对应未经 Photoshop 文件核对）；不能应用的 Photoshop 滤镜关着显示、原样写回，打开时写进 PSD Compatibility 报告；没有 Photoshop 对应项的滤镜只存在像素里，也写进报告 | `native/src/document/psd/psd_filters.cpp`；`native/src/assets/psd/psd_filter_effects.cpp` |
| Filter ▸ 上次滤镜（⌃⌘F）；滤镜对话框记住设置 | 菜单顶部是上次用过的滤镜名，⌃⌘F 按原设置再做一次；各滤镜对话框打开时是上次的设置 | 同 PS。对话框的状态由 `ui/hooks/sticky.ts` `useSticky` 按对话框保存（页面重载后清空）；上次滤镜记在 `store.lastFilter`。没有 ⌃⌥⌘F（带对话框重做） | `applyLastFilter`；`useSticky` |
| Filter ▸ Convert for Smart Filters；对智能对象使用滤镜 | 智能滤镜：滤镜列在图层下方，可单独或整体隐藏、删除、双击重新编辑，带滤镜蒙版 | 菜单项把像素图层转成智能对象。之后 Filter 菜单里的滤镜（对话框预览照旧，在 GPU 上叠在当前结果上，但忽略选区）都追加为智能滤镜；图层面板在图层下列出 “Smart Filters” 和每个滤镜（最新的在上），眼睛图标单独 / 整体开关，右键菜单 Disable / Enable、Delete Smart Filter、Clear Smart Filters；变换智能对象时滤镜在变换之后重算。双击滤镜行重新打开它的对话框（带原设置）：打开时先把该滤镜临时关掉，预览叠在去掉它的结果上，OK 撤销这一步后用新参数替换（历史 “Edit <滤镜名>”），Cancel 撤销；不是最后一个滤镜时 GPU 预览的顺序是近似的；只由 Worker 预览的滤镜（例如 Extrude）M432 起在原位置换上新参数预览，顺序准确。滤镜库一次应用的几个效果是一组（M432 起每次应用带自己的 `group`，相邻两次应用同样的效果也是两组），双击其中任一个打开整组，OK 在原位置替换这一组（后面的滤镜和它们的开关不变，历史一步），Cancel 不改；M432 起编辑时预览在原位置换上新的一组（page §32.3.1）。双击滤镜行右侧的滑块图标打开 Blending Options（模式、不透明度，带预览，历史一步）。右键 “Smart Filters” 行可以添加（全部显示或按选区）、停用、链接、删除滤镜蒙版；单击蒙版缩略图在蒙版上画，⇧ 单击停用，画的时候没有本地预览，松手后由 Worker 刷新。没有拖动排序；液化与变形仍要求像素图层。protocol §5.17.2 | `actions/layers/smartFilters.ts`；`ui/panels/layerSubRows.tsx` `SmartFilterRows`；`ui/dialogs/layer/smartFilterBlend.tsx`；`actions/filters/filters.ts`（`whole` 预览） |
| Layer ▸ Smart Objects ▸ Convert to Smart Object / New Smart Object via Copy / Edit Contents / Reset Transform / Export Contents… / Replace Contents…；Layer ▸ Rasterize ▸ Smart Object | 智能对象：变换不损失原像素，可编辑、替换、导出内容，可加智能滤镜 | 打开 PSD 时链接智能对象（链接的文件不在文档里）成为只能变换的智能对象，属性面板写 Linked Smart Object；Edit Contents 对它拒绝，没改动时存储写回原来的链接（M442）。没有 Convert to Linked、Relink、Update Modified Content。在智能对象上画、填充或调整时出询问，Rasterize 是单独的一步历史（M442）。New Smart Object via Copy 复制图层，副本的内容与原图层各自独立（历史 “New Smart Object via Copy”）。Edit Contents 把内容开成新文档 `<图层名>.psb`，在里面 ⌘S 把合成图写回原图层（历史 “Edit Contents”），原文档已关或图层已删时拒绝，工作区开着时也拒绝。Reset Transform 撤掉累积变换、保持中心。Replace Contents 读 PNG / JPEG 换内容并保持中心，Export Contents 把内容存成 PNG。智能滤镜见上一行。Free Transform 的拖动预览仍是当前像素，提交后由 Worker 从源图重画。图层缩略图右下角有标记，属性面板显示内容尺寸、缩放、角度。protocol §5.17.1 | `actions/layers/smartObjects.ts`；`actions/document/documents.ts` `editSmartContents` / `saveDocument`；`actions/paint/text.ts` `convertToSmartObject`、`rasterizeType`；`ui/panels/properties.tsx` |
| Select ▸ Select and Mask… | 工作区：调整边缘画笔 / 画笔、视图模式、边缘检测、全局调整、净化颜色、输出 | 停靠在右侧的属性式对话框（画布可见，Photoshop 的四个分区）：视图 洋葱皮 / 蚂蚁线 / 叠加 / 黑底 / 白底 / 黑白 / 图层（O M V A T K Y，F 轮换），显示边缘（J）、显示原稿（P）；半径 + 智能半径；Smooth、Feather、Contrast、Shift Edge；净化颜色 + 数量；输出到选区、图层蒙版、新图层、带蒙版的新图层、新文档、带蒙版的新文档（勾选净化颜色时只能选后四个）。对话框打开时选项栏换成调整边缘画笔（R）/ 画笔（B）、加 / 减、大小（[ ]），画布上拖动在页面里画出笔迹，松手后发一次给 Worker；⌘Z 去掉最后一笔。高品质预览、记住设置、透明度滑块没有做。protocol §5.6.1.1 | `ui/dialogs/select/selection.tsx` `SelectAndMaskDialog`；`ui/options/optionsBar.tsx`；`ui/viewport/gestures/selectMask.ts`；`ui/overlays/selectMask.tsx`；`actions/select/selection.ts` `previewRefine` / `finishRefine` / `cancelRefine` / `setSelectMask`。开着时不能切换、新建、打开、关闭或复制文档，点标签得到拒绝提示（M419，page.md §23.2） |
| Edit ▸ Assign Profile… | 改变颜色数值的含义（不改数值）：不做色彩管理 / 工作 RGB / 指定配置文件 | 同 PS 三个选项；配置文件只有内置的 sRGB、Display P3、Adobe RGB (1998)、ProPhoto RGB。`image.assign_profile`（protocol §3.3），可录为动作 | `ui/dialogs/edit/profiles.tsx` `AssignProfileDialog`；`actions/document/profiles.ts` `assignProfile` |
| Edit ▸ Convert to Profile… | 把颜色数值转换到目标配置文件，外观不变 | 意图固定为相对比色（显示但不可改），没有黑场补偿 / 仿色选项。`image.convert_profile` | `ConvertProfileDialog`；`convertProfile` |
| File ▸ Open 时的 Embedded Profile Mismatch | 使用嵌入的 / 转换到工作空间 / 丢弃 | 同 PS 三个选项，默认“使用嵌入的”；取消则不打开。只在嵌入了受支持的非 sRGB 配置文件时出现（先用 `asset.profile` 探测） | `ProfileMismatchDialog`；`actions/document/files.ts` `openImage` |
| Edit ▸ Free Transform（⌘T） | 变换框 | 有选区时只变换选中的像素（形状图层忽略选区，整层变换）。对组（M388，同 Photoshop）：组里所有像素、形状、文字、智能对象图层一起用一个外接框变换（有选区时拒绝，组里有锁定位置的图层时拒绝）；文字图层只能移动和等比缩放（改字号、行距、段落框和锚点，仍是文字，`model/textRuns.ts` `scaleText`），旋转、斜切、扭曲含文字的变换整个拒绝并说明；Warp 对组仍拒绝。单个文字图层的 Free Transform 也走同一规则。选项栏 X / Y / W / H / 角度框里（M386，同 Photoshop）：输入新值按 Enter 应用这个值，框保持焦点、文字全选，变换框不结束；再按 Enter（或值没改时按 Enter）提交变换；Esc 取消变换（输了没应用的值一起丢掉）。判定是纯函数 `ui/widgets/fieldKeys.ts` `fieldKeyAction`，`NumberField` 的 `onSubmit` / `onCancel` | `actions/transform/transform.ts` `beginTransform` |
| Edit ▸ Transform ▸ Scale / Rotate / Skew / Distort / Perspective | 进入对应模式的自由变换 | Scale、Rotate 就是普通变换框；Skew / Distort / Perspective 把框变成（或保持）任意四边形（`updateQuad`）。提交时，映射是仿射的（平行四边形或没有四边形）发 6 个数，否则发 3×3 矩阵（protocol §5.5），步骤名按模式取 Skew / Distort / Perspective / Free Transform | `transformMode`、`transformHomography`、`transformAffine`、`commitTransform` |
| Image ▸ Image Rotation ▸ Arbitrary… | 任意角度旋转画布（°CW / °CCW），画布扩大到能容下旋转后的图像，背景图层露出的角用背景色 | 同 PS；一步 “Rotate Canvas”；文字、形状图层变成像素图层；protocol §5.19 | `RotateArbitraryDialog`；`rotateArbitrary` |
| Edit ▸ Content-Aware Scale（⌥⇧⌘C） | 内容识别缩放：按变换框缩放时保留重要内容；Amount、保护（Alpha 通道）、保护肤色 | 变换框只缩放和移动（不能旋转），Enter 提交 `layer.content_aware_scale`（protocol §5.5.2）。拖动时的预览是普通缩放，提交后才是接缝裁剪的结果。选项栏有 Amount 滑块（0–100 %，100 % 时不发这个参数）、Protect 下拉框（文档的 Alpha 通道，不含快速蒙版）和保护肤色按钮（M422）。只对像素图层、无选区 | `beginContentAwareScale`、`setContentAwareScale`、`contentAwareArgs`；`actions/transform/transform.ts` `commitTransform`；选项栏 `ContentAwareFields` |
| Edit ▸ Puppet Warp | 操控变形：在图层网格上加图钉，拖图钉弯曲，⌥点图钉删除；模式（刚性 / 正常 / 扭曲）、浓度、扩展、图钉深度、旋转 | 点网格上加图钉（位置换算回未变形前），拖图钉弯曲，⌥ 点删除，选中图钉后在它周围 28 px 的圆环附近 ⌥ 拖动旋转（旋转变成 Fixed，角度写进选项栏），Enter 确定、Esc 取消。选项栏（M422）：Mode 刚性 / 正常 / 扭曲，Density 少 / 正常 / 多，Expansion（px，可为负），Show Mesh，Rotate Auto / Fixed 与角度，删除全部图钉。网格是图层覆盖范围上的三角网，权重用网格上的测地距离，变形用移动最小二乘（native §6.55）。预览用 257 点的场交给 GPU（滤镜 kind 40），确定时 2 px 一点（最多 2049 点）经 `filter.liquify` 提交。没有图钉深度 | `model/geometry/puppet.ts`、`puppetMesh.ts`；`actions/transform/puppet.ts`；`ui/overlays/puppet.tsx`；`ui/viewport/gestures/navigate.ts` `puppetGesture` |
| Edit ▸ Transform ▸ Warp | 网格变形：角点、方向线手柄、在网格内拖动；网格（默认、3×3、4×4、5×5、自定）、拆分（交叉、垂直、水平）；15 种变形样式与弯曲、水平 / 垂直扭曲、方向 | 双三次 Bézier 曲面的网格（`model/geometry/warp.ts`，相邻块共用边上的控制点）。选项栏（M422）：Split 三个按钮，选中后在曲面上点一下就在那里加一列、一行或两者（de Casteljau 拆分，形状不变）；Grid 下拉框，Custom 时出现 Columns / Rows（1–50）；Warp 下拉框是 15 种样式，Custom 是自由网格；方向切换；Bend、H、V 滑块。选样式后曲面由 `warpStyles.ts` 的 `warpMapper` 拟合而来（每块误差 ≤ 0.5 px，不够时自动细分，最多 32 × 32 块），画布上拖弯曲手柄改 Bend；在样式上拖网格或手柄就转成 Custom。单块网格画 1/3 等参线和全部手柄；多块时画网格线和锚点，只显示选中锚点的手柄。预览走 GPU 滤镜（kind 37），Enter / ✓ 提交 `layer.warp`（protocol §5.5.1，1 × 1 时参数与以前相同），Esc / ✗ 取消。整层变形：有选区时提示先取消选择；不变形图层蒙版；没有“移去变形拆分” | `actions/transform/warp.ts`；`model/geometry/warpFit.ts`；`ui/overlays/warp.tsx`；`ui/viewport/gestures/navigate.ts` `warpGesture`；选项栏 `WarpOptions` |
| Edit ▸ Transform ▸ Rotate 180° / 90° / Flip | 精确的旋转和翻转 | 绕图层（或选中像素）边界的中心做精确的四分之一转和翻转；中心取整到使像素中心落在像素中心上，最近邻采样，所以没有任何像素值改变 | `transformPreset` |
| 变换框上的拖动 | ⌘ 拖角 = Distort，⌘ 拖边 = Skew；Perspective 拖角时镜像 | 模式来自 Edit ▸ Transform 或 ⌘。选中像素的变换和 Transform Selection 只允许仿射：只有边上的 Skew。拖动规则见 `model/geometry/projective.ts` `dragQuad`：Distort 自由移动角点；Perspective 移动角点，并把同样的位移镜像到沿拖动主轴共边的那个角点；Skew 让一条边的两个角点沿边滑动；任何模式下拖边的手柄都移动这条边的两个角点 | `ui/viewport/viewport.tsx`（变换手势）；`dragQuad` |

## 2. 图像（Image）

| 命令 | Photoshop | 本实现 / 限制 | 入口 |
|---|---|---|---|
| Image ▸ Duplicate… | 复制文档 | Worker 复制整个文档（`document.duplicate`，protocol §4），页面为它开新会话、新标签，名字是 “<原名> copy”。模糊画廊、内容识别填充或 Select and Mask 开着时禁用（M419） | `actions/document/documents.ts` `duplicateDocument`；`DocumentSession.duplicate` |
| Image ▸ Apply Image… | 把源（文档 / 图层 / 通道，可反相）按混合模式与不透明度混合到当前图层；保留透明区域、蒙版 | 源是“合并”或本文档的一个图层，通道 RGB / 红 / 绿 / 蓝，反相、混合模式（图层混合模式列表）、不透明度；没有别的文档、蒙版与“保留透明区域”；Worker 预览 | `ui/dialogs/image/applyImage.tsx`（`image.apply`） |
| Image ▸ Trim… | 按透明或左上 / 右下角像素颜色裁掉边缘 | Worker 的 `canvas.trim` 合成并找出与透明（或角点颜色）不同的范围，只裁勾选的边，一个事务；没有可裁的给出提示、不留历史步骤 | `TrimDialog`（`ui/dialogs/image/image.tsx`）；`actions/image/image.ts` `trimImage` |
| Image ▸ Reveal All | 把画布扩大到能装下所有图层（含画布外的隐藏像素） | 同（Worker `canvas.reveal_all`），背景图层新增部分填背景色；一个历史步骤 “Reveal All” | `actions/image/image.ts` `revealAll` |
| 裁剪工具 ▸ 删除裁剪的像素 | 勾选时删掉画布外的像素；不勾选时保留为隐藏像素 | 同（`canvas.crop` 的 `delete_cropped`，默认勾选）；Image ▸ Crop 与裁切总是删除 | 选项栏 `ui/options/optionsBar.tsx`；`store.cropDelete` |
| Image ▸ Image Rotation | 整个画布旋转 / 翻转 | 无损（protocol §5.19） | `rotateImage` |
| Image ▸ Crop | 裁到选区 | 画布裁到选区边界 | `cropToSelection` |
| Image ▸ Adjustments ▸ HDR Toning… | 局部适应：边缘光（半径、强度）、色调和细节（灰度系数、曝光、细节）、高级（阴影、高光、自然饱和度、饱和度）、色调曲线；其他方法 | 只有“局部适应”，没有色调曲线与其他三种方法；对数亮度的基础 / 细节分解（protocol §5.11）；它是滤镜种类，所以对智能对象会成为智能滤镜；Worker 预览 | `HdrToningDialog`（`tone.tsx`） |
| Image ▸ Adjustments ▸ Match Color… | 让当前图层的颜色统计接近另一图像 / 图层：明亮度、颜色强度、渐隐、中和；源可以是别的文档 | 源只能是同一文档里的图层；YCbCr 均值 / 标准差匹配（Reinhard 式），没有“使用选区计算”的两个选项；Worker 预览（提交后撤销，通用的 `previewWorkerOp` / `finishWorkerOp`） | `ui/dialogs/image/matchColor.tsx` |
| Image ▸ Adjustments ▸ 各项 | 破坏性调整，带 Preview | 共用控件（见下面“调整控件”）+ Preview，OK 时破坏性应用。Gradient Map 对话框从前景色 → 背景色开始（`initialAdjustment`） | `ui/dialogs/image/adjust.tsx` `AdjustDialog`；`applyAdjust` |
| Image ▸ Auto Tone（⇧⌘L）/ Auto Contrast（⌥⇧⌘L）/ Auto Color（⇧⌘B）/ Adjustments ▸ Equalize | 从直方图算参数，立即应用 | Worker 由图层直方图计算（protocol §5.7），和 Photoshop 一样不开对话框直接应用 | `actions/image/adjust.ts` `autoAdjust` |
| Image ▸ Adjustments ▸ Replace Color… | 吸取颜色，容差内的颜色改 H/S/L | 点画布取色；Fuzziness 放宽匹配（灰度预览同 Color Range）；Hue / Saturation / Lightness 改变匹配到的颜色。对话框不挡画布 | `ReplaceColorDialog` |

### 调整控件（Image ▸ Adjustments 与调整图层 Properties 共用）

`ui/widgets/adjustShared.tsx` 的 `AdjustControlsProps`：`onChange` 每次编辑都触发（预览），`onCommit` 在一次手势结束时触发（松开滑块或曲线、离开输入框或按 Enter），Properties 面板就在这时记一个历史步骤。

| 调整 | Photoshop | 本实现 |
|---|---|---|
| Curves | Channel 下拉（RGB / 红 / 绿 / 蓝，每通道一条曲线，复合曲线在通道曲线之后）；RGB 下叠画各通道曲线；Auto；黑 / 灰 / 白场吸管在画布上取样；网格里显示该通道直方图 | 同 Photoshop（`CurvesControls`）。Auto = 每通道 0.1 % 剪切的黑白点（与 `adjust.auto` tone 同一算法，`autoClip`），写成通道曲线的端点；黑 / 白场把每个通道曲线的端点移到取样值，灰场在每个通道上加一点（取样值 → 取样色的亮度）。吸管开着时对话框不挡画布，点画布取合成色（`armAdjustPick` / `adjustPickAt`）。没有铅笔画曲线、Show Clipping、Options。GPU 用三张合成后的 256 项表（`curvesTable`），与 Worker 同一顺序 |
| Levels | Channel 下拉，每通道输入黑 / 灰 / 白与输出黑 / 白；该通道直方图；Auto；三个吸管 | 同 Photoshop（`LevelsControls`）。Auto 设每通道输入黑白点；吸管：黑 / 白场设每通道输入黑 / 白，灰场设每通道 γ 使取样值落到取样色的亮度。GPU 用三张 256 项浮点表（`levelsTable`） |
| Hue/Saturation | Edit 下拉：Master 与六个色彩范围，各有色相 / 饱和度 / 明度；两条色谱之间的范围滑块（内侧两个定全范围，外侧两个定衰减），默认范围同 Photoshop；Colorize；图上拖动工具 | 同 Photoshop（`HueSaturationControls`、`HueBars`）：拖动内 / 外滑块改单个界，拖动范围带整体平移；上方读数 `from°/start° end°\to°`；下方色谱显示调整后的颜色。勾选 Colorize 时色相取前景色、饱和度 25，Edit 只剩 Master。没有图上拖动工具和范围吸管 |
| Black & White | 六个颜色滑块；Tint 与色相 / 饱和度 | Tint 打开后显示色相 / 饱和度滑块（HSB，亮度保持色调色的亮度，默认 225 / 211 / 179 = 色相 42°、饱和度 20 %，同 Photoshop）与色块；色调按 Color 混合模式（SetLum + ClipColor）上色（`BlackWhiteControls`）。没有 Auto 与预设 |
| Color Balance | Tone Balance 单选（阴影 / 中间调 / 高光）决定显示哪三个滑块 | 同 Photoshop（`ColorBalanceControls`） |
| Photo Filter | Filter 下拉（预设滤镜及其颜色）或 Color，Density，Preserve Luminosity | 预设表 `PHOTO_FILTERS`（名字 + RGB）；`PhotoFilterControls` |
| Channel Mixer | 每个输出通道的红 / 绿 / 蓝权重和常数；Monochrome 输出一个灰色通道 | Monochrome 时用红色那一行作为灰色输出（对应 Photoshop 的 Gray 通道），打开时初值 40 / 40 / 20，和 Photoshop 一样（`ChannelMixerControls`） |
| Selective Color | Colors 选范围，Cyan / Magenta / Yellow / Black 改这一范围的油墨，Method 为 Relative / Absolute | 同 Photoshop（`SelectiveColorControls`） |
| Gradient Map | 渐变（默认前景 → 背景）与 Reverse；点渐变条打开渐变编辑器 | 点渐变条在对话框 / 属性面板之上打开渐变编辑器（只有颜色色标，Gradient Map 不用不透明度）；Enter / Esc 只关编辑器（捕获阶段处理键盘）；Reverse 翻转色标与中点。GPU 显示用每图层 4096 项表（`adjustTable`），与 Worker 同一查表（`GradientMapControls`） |

## 3. 图层（Layer）

| 命令 | Photoshop | 本实现 / 限制 | 入口 |
|---|---|---|---|
| Layer ▸ New ▸ Artboard… | 新建画板：名字、预设或宽高、背景 | 同；放在最右画板右边 100 px（没有画板时在 (0, 0)），画布随之变大（protocol §6 Artboards）。page.md §19 | `ui/dialogs/layer/artboards.tsx` `NewArtboardDialog` → `newArtboard` |
| Layer ▸ New ▸ Artboard from Group / Artboard from Layers | 把所选顶层组 / 所选图层变成画板，矩形取内容外接矩形 | 同；from Group 只接受不是画板的顶层组，from Layers 接受所选顶层图层（已有的画板除外） | `artboardFromGroup`、`artboardFromLayers`（`actions/layers/artboards.ts`） |
| Layer ▸ Ungroup Layers（画板） | Ungroup Artboards：去掉画板，内容留下 | 同（`layer.ungroup`） | `ungroupLayer` |
| Layer ▸ New ▸ Layer via Copy（⌘J）/ Layer via Cut（⇧⌘J） | 选区内容复制 / 剪切到新图层 | 没有选区时 ⌘J 复制整个图层，和 Photoshop 一样。有选区时（M386）：像素图层上新图层只含选区里的像素（羽化 / 消除锯齿的覆盖率照乘，位置不变，紧贴原图层之上、同一个组里，名字 “Layer N”，不带蒙版：取的是图层像素本身，不乘图层蒙版）；文字 / 形状 / 智能对象 / 填充 / 调整图层和组没有可取的像素，⌘J 整层复制（“… copy”），⇧⌘J 拒绝并说先栅格化（判定是纯函数 `model/viaCopy.ts` `viaCopyPlan`）。Layer ▸ Duplicate Layer 不再绑 ⌘J：以前它在菜单里排在前面，⌘J 总是整层复制 | `layerViaCopy` |
| Layer ▸ Merge Down / Merge Layers（⌘E） | 选了多层时合并所选，否则向下合并；对组是 Merge Group | 对组：组的内容合成一层，带组的不透明度和模式。合并后（M388）活动图层是结果（下面那层），所以连按 ⌘E 继续向下合并；规则是被删的活动图层由它原位置下面最近的留存图层接替（`model/layerTree.ts` `nextActive`，删除图层同理）。下面那层带图层样式时先把样式栅格化进它的像素再合并（protocol §5.4）；它同时带蒙版时拒绝 | `actions/layers/layers.ts` `mergeDown` |
| Layer ▸ Merge Visible（⇧⌘E） | 所有可见层合到最上面的可见层 | 隐藏层保留 | `mergeVisible` |
| 盖印可见图层（⌥⇧⌘E）/ 盖印所选图层（⌥⌘E） | 按住 ⌥ 选 Merge Visible / Merge Layers：把可见内容（或所选图层）合成到当前层上方的新图层，原图层不动；只选一层时 ⌥⌘E 把它的副本合并到下一层 | `layer.stamp`；可见盖印叫 “Layer N”，所选盖印叫 “<最上层名> (merged)”。菜单栏没有 ⌥ 换项，所以 Layer 菜单里多了一项 Stamp Visible；只选一层时 ⌥⌘E 是向下盖印（`layer.merge_down` `keep`，历史 “Stamp Down”） | `stampVisible` / `stampSelected` |
| Layer ▸ Flatten Image | 拼合 | 一个不透明的 Background，底色白；隐藏层丢弃 | `flattenImage` |
| Layer ▸ Arrange（⇧⌘] / ⌘] / ⌘[ / ⇧⌘[） | 移动图层次序 | Bring to Front / Send to Back 在同一父级的兄弟之间到顶 / 到底；Bring Forward / Send Backward（M388，同 Photoshop）一次一格，旁边是组就进组（向下进为组的最上层，向上进为最下层），在组边上再走一步就出组（`model/layerTree.ts` `arrangeStep`，page.md §20）；画板不进组；不会移到 Background 下面，Background 自己不动 | `arrangeLayer` |
| Layer ▸ Align | 对齐到选区或所选图层 | 有选区时对齐到选区边界，否则对齐到所选图层的总边界（只有一层时对齐到画布） | `alignLayers` |
| Layer ▸ Distribute | 均匀分布 | 至少三层；中心（或边）在最外两层之间等距 | `distributeLayers` |
| Layer ▸ Group Layers（⌘G）/ New Group / Layers 面板的文件夹按钮 | 编组 | 包住当前图层；`empty` 时在当前层上面新建空组（文件夹按钮） | `groupLayer` |
| Layer ▸ New Adjustment Layer / Adjustments 面板 | 在当前层上新建调整图层，Properties 显示设置 | Photoshop 的默认值 + 全显示蒙版。菜单顺序同 Photoshop（`model/adjustments.ts` `LAYER_ADJUSTMENTS`，Desaturate 不是调整图层）；默认值（`defaultAdjustment`）除了本身必然改变图像的种类外，都让图像保持不变。Properties 面板实时编辑（`DocumentSession.previewAdjustment` 只改显示），手势结束时提交一步（`commitAdjustment`）；提交后的设置变化（撤销、别处编辑）会让面板重新挂载 | `newAdjustmentLayer`、`commitAdjustment`；`ui/panels/properties.tsx` `AdjustmentProperties`、`AdjustmentsPage` |
| 选中调整图层 | 调整图层没有像素，总是以蒙版为目标 | 同 Photoshop（`DocumentSession.setActive`） | — |
| Layer ▸ New Fill Layer ▸ Pattern… | 图案填充图层：选图案、缩放、与图层链接、贴紧原点 | 用第一个预设图案（Checkerboard）建层；Properties 里点图案换图（随请求发一次图块像素）、Scale 1–1000 %（只发参数）。图案从画布原点平铺；没有角度、链接、贴紧原点；PSD 导出为像素。protocol §5.17 | `newFillLayer('pattern')`；`ui/panels/properties.tsx` `PatternFillProperties` |
| 渐变编辑器（选项栏渐变条） | 预设、名称 / 新建、渐变类型（实底 / 杂色）、平滑度；上方不透明度色标、下方颜色色标、中点菱形；点空白加色标、拖动移动、拖离删除；色标颜色可为前景 / 背景 / 用户色 | 同 Photoshop，只有“实底”，没有平滑度、杂色渐变、导入 / 导出；用户预设存在浏览器本地（Alt-点击删除）。两色、中点 50 % 的渐变照旧发 `from` / `to`，其余发 `stops`（protocol §5.2） | `ui/dialogs/edit/gradientEditor.tsx`；`model/gradient.ts`、`state/presets/gradientPresets.ts` |
| 图层样式 ▸ 渐变叠加、渐变填充图层的“渐变” | 渐变条，点开渐变编辑器 | 原来的“从 / 到 / 起止不透明度”四行换成一个渐变条（`GradientField`），点开同一个渐变编辑器（含不透明度色标）；两色、中点 50 % 时仍写 `from` / `to` | `ui/widgets/gradientField.tsx` |
| 渐变的“方法”（Method：Perceptual / Linear / Classic） | Photoshop 2023 起：选项栏 Method、图层样式渐变叠加与描边渐变、渐变填充；新渐变工具默认 Perceptual | 选项栏（渐变工具，默认 Perceptual，同 PS）、图层样式的渐变叠加 / 描边渐变（Method 行，默认 Classic，旧文档不变）、Properties 的渐变填充（Method 行）；渐变条按所选方法画。Perceptual = Oklab 插值，Linear = 线性光，Classic = sRGB 编码值（`native.md` §6.84；Perceptual 的公式是我们的选择，没有对过 PS 像素）；没有 PS 2024 的 Smooth / Stripes | `ui/options/optionsBar.tsx`；`ui/widgets/gradientField.tsx` `GradientMethod`；`model/gradient.ts` `gradientTable` |
| Layer ▸ Layer Style ▸ Pattern Overlay… | 混合模式、不透明度、图案（图案拾色器）、缩放、与图层链接、贴紧原点 | 混合模式、不透明度、图案（内置与已定义的图案）、缩放 1–1000 %；图案从文档原点平铺。没有“与图层链接”“贴紧原点”、从当前图案新建预设；同时开着颜色 / 渐变叠加时图案叠加画在它们上面（PS 在下面）；图层复合切换到另一个图案会被拒绝（一个事务只带一份图案像素）；不进 PSD | `previewLayerStyle`（带图案像素）；`ui/dialogs/layer/layerStyle.tsx` |
| Layer ▸ Matting ▸ Defringe… / Remove Black Matte / Remove White Matte | 去边与移去黑 / 白色杂边；颜色净化 | 去边按宽度从完全不透明像素向半透明边缘传颜色；黑 / 白杂边按预乘反推颜色（`layer.matting`）；没有“颜色净化” | `actions/paint/retouch.ts` `matting`；`DefringeDialog` |
| Layer ▸ New Fill Layer ▸ Solid Color / Gradient | 纯色填充（前景色）或渐变填充（前景 → 背景） | 默认值同 Photoshop；Properties 编辑，每次修改一步；有选区时 Worker 把它遮罩到选区（protocol §5.17） | `actions/paint/shapes.ts` `newFillLayer`；`FillProperties` |
| Layer ▸ Layer Style ▸ Blending Options… | 不透明度、填充、Blend If（灰色 / 红 / 绿 / 蓝，本图层与下一图层两条带三角的色带，⌥ 拖动分开三角）、挖空、通道限制等 | 不透明度、填充、Blend If 四个通道两侧（⌥ 拖动把三角分成两半，数值显示为 “lo / hi”；拖动未分开的三角两半一起动；分开的两半可以再合上）；组和调整图层也能打开，只有混合选项页（没有填充和效果）。没有挖空、通道限制、内部效果混合成组、剪贴图层混合成组等其它高级混合选项；Blend If 不影响图层效果 | `openLayerStyle`、`previewLayerStyle`（带 `layer.blend_if.set`）；`ui/dialogs/layer/layerStyle.tsx` `BlendIfSection` |
| Layer ▸ Layer Style ▸ … | 效果列表 + 设置 | 只有有像素的图层能加样式。打开某个效果时自动勾上它（同 Photoshop）。每次修改（防抖后）提交预览，第一次新步骤、之后 amend；OK 留一个 “Layer Style” 步骤，Cancel 撤销。各效果默认值同 Photoshop（`model/styles.ts` `DEFAULT_STYLE`），没有样式的图层从全部关闭开始 | `openLayerStyle`、`previewLayerStyle`；`ui/dialogs/layer/layerStyle.tsx` |
| Layers 面板的混合模式下拉框；选项栏的 Mode（画笔 / 铅笔、渐变、油漆桶）；图层样式里各效果的混合模式 | Photoshop 的 27 种模式，按菜单顺序分 6 组：Normal、Dissolve │ Darken、Multiply、Color Burn、Linear Burn、Darker Color │ Lighten、Screen、Color Dodge、Linear Dodge (Add)、Lighter Color │ Overlay、Soft Light、Hard Light、Vivid Light、Linear Light、Pin Light、Hard Mix │ Difference、Exclusion、Subtract、Divide │ Hue、Saturation、Color、Luminosity；组用 Pass Through 开头；画笔的 Behind、Clear 跟在 Dissolve 后面 | 全部 27 种，Worker 与 GPU 同一套公式（protocol §6）。Fill 对特殊八种（Color Burn、Linear Burn、Color Dodge、Linear Dodge、Vivid Light、Linear Light、Hard Mix、Difference）按 Photoshop 的方式起作用：源色拉向中性色、不减覆盖率。Apply Image / Calculations 的列表去掉 Dissolve、色相 / 饱和度 / 颜色 / 明度和（与算术 Subtract 重名的）Subtract，与 Photoshop 一样；SVG 导出没有对应 CSS 的模式按 Normal 画并在提示里报出。列表比窗口下方的空间长时会盖住按钮，所以打开列表的那次按下若原地松开不选任何项（`Dropdown` 记下按下位置，移动超过 4 px 或在列表里重新按下才生效），按住拖到某项再松开仍可选择 | `model/wire/layer.ts` `BLEND_MODES` / `BLEND_INDEX` / `FILL_SPECIAL`；`ui/panels/layers.tsx`；`ui/options/optionsBar.tsx` `PAINT_MODES`；`ui/dialogs/image/channelSource.tsx` `CALC_BLENDS` |
| Layers 面板的锁按钮 | 四把锁：透明像素、像素、位置、全部 | 顺序同 Photoshop（`ui/panels/layerLocks.tsx` `LOCK_BUTTONS`）；只因所在组或“全部”而生效的锁显示为开但变暗。行尾的锁标：全部锁定时实心，部分锁定时浅色（`LockBadge`）。protocol §5.14 | `toggleLock` |
| Layer ▸ Create / Release Clipping Mask（⌥⌘G） | 剪贴到下一层 | 切换当前层对下方图层的剪贴；面板上剪贴组的基底层名字加下划线（`isClipBase`） | `toggleClippingMask` |
| Layers 面板：Shift / ⌘ 点击 | 范围选 / 增减 | Shift 选当前行到点击行之间的所有行；⌘ 加入或移出这一层（至少保留一层） | `ui/panels/layers.tsx` |
| Layers 面板：拖放 | 拖到行上 / 行间 | 组的行中间一半表示“放进组”，其他行按中线分上下；拖到最后一行下面表示放到它下面。落点换算见 [page.md](page.md) 的图层树一节 | `dropAt`；`model/layerTree.ts` `planDrop` |

## 4. 选择（Select）

| 命令 | Photoshop | 本实现 / 限制 | 入口 |
|---|---|---|---|
| Select ▸ Modify ▸ Border / Smooth / Expand / Contract | 一个数字框 | 同 Photoshop | `ModifySelectionDialog`；`modifySelection` |
| Select ▸ Color Range… | 点图像取样（Shift 加样），Fuzziness，选区预览 | 实时灰度预览由页面按 protocol §5.6.2 的覆盖率公式逐像素计算（`colorRangeValue`）；点画布在合成上取样（`sampleColorRange`，样本存在 `store.colorSamples`）。对话框不挡画布 | `ColorRangeDialog` |
| Select ▸ Focus Area… | 按清晰度自动选出对焦区域：对焦范围（自动）、图像杂色级别（自动）、柔化边缘、输出到选区 / 蒙版 / 新图层等；视图模式、加减画笔 | 对焦范围（可勾 Auto）、图像杂色级别、柔化边缘、输出到 新选区 / 添加 / 减去 / 交叉；画布上即时预览（Worker 提交再撤销）。没有视图模式、加减画笔、输出到蒙版或新图层，杂色级别没有 Auto | `FocusAreaDialog`；`selection.focus_area` |
| Select ▸ Edit in Quick Mask Mode（Q，工具栏颜色块下面的按钮） | 快速蒙版 | 进入时建一个快速蒙版通道，退出时删除（protocol §5.15）；显示为 Photoshop 的红色覆盖层 | `toggleQuickMask`；`ui/app/toolbar.tsx` `QuickMaskButton` |
| Select ▸ Save Selection… | 目标通道，然后操作 | 新通道，或与已有通道组合 | `SaveSelectionDialog`；`saveSelection` |
| Select ▸ Load Selection… / ⌘ 点击通道缩略图 | 源通道、反相、与当前选区的组合方式 | 同 Photoshop | `LoadSelectionDialog`；`loadSelection` |
| Select ▸ Grow / Similar | 加入相邻（或全部）在魔棒容差内的像素 | 按选区颜色和魔棒容差（protocol §5.6） | `growSelection` |
| Select ▸ Transform Selection | 只变换选区轮廓 | 选区上的自由变换框；蚂蚁线实时跟随（显示端的选区矩阵 `selectionInverse`），提交时只移动选区不动像素 | `beginTransformSelection` |

## 5. 滤镜（Filter）

带对话框的滤镜都在 `ui/dialogs/filters/*`，经 `actions/filters/filters.ts` 预览和应用；参数含义以 protocol §5.11 为准。

- **扭曲类滤镜**（以及 Mosaic、Crystallize、Pointillize、Blur / Blur More、Sharpen / Sharpen More、Despeckle、Median、Dust & Scratches、Diffuse、Wind 等）在选区边界内（没有选区时整个画布）计算，和 Worker 一样；预览因此需要这个框和画布尺寸（`withDistortBox` 填 `FilterPreview.box` / `canvas`）。录制动作时不录这两个字段，播放时重算。
- **没有对话框的滤镜**（Clouds、Solarize、Blur 等）：`applyFilterNow`。打开 HUD 时先短暂显示 GPU 预览（它的计算在后面的帧里跑），以便和 Worker 的结果对照。

| 菜单 | Photoshop | 本实现 / 初值 | 入口 |
|---|---|---|---|
| Liquify…（⇧⌘X） | 独立工作区：左侧工具（向前变形、重建、顺时针旋转扭曲、褶皱、膨胀、冻结 / 解冻、脸部、手 / 缩放），中间预览，右侧画笔 / 重建 / 蒙版 / 视图选项 | 工作区布局同 PS；工具：向前变形 W、重建 R、顺时针旋转扭曲 C（按住 ⌥ 逆时针）、褶皱 S、膨胀 B（⌥ 互换）；画笔大小、密度、压力、速率；`[` `]` 改大小；⌘Z 撤销一笔（16 步）；Restore All；Show Mesh（按反向映射逐像素画，网格精确跟随内容）；Preview 关掉显示原图。预览在页面上按 mip 级别（长边 ≤ 1400）计算，OK 时把整张位移场一次发给 Worker（protocol §5.1）。没有冻结 / 解冻、平滑、左推、脸部识别、缩放 / 平移、显示背景、网格保存 / 载入；有选区时也作用于整个图层 | `ui/dialogs/filters/liquify.tsx` `LiquifyDialog`；`model/liquify.ts` `LiquifyField`；`actions/filters/liquify.ts` |
| Blur ▸ Box Blur… | (2r+1)² 方块内的均值 | 同 | `BoxBlurDialog` |
| Blur ▸ Lens Blur… | 景深图（无 / 透明度 / 图层蒙版、模糊焦距、反相）、光圈（形状三角形到八边形、半径、叶片弯度、旋转）、镜面高光（亮度、阈值）、杂色 | 同（Worker 预览，`lens_blur`）；没有“设置焦点”的点按、杂色的高斯 / 单色选项；智能对象上景深按“无” | `LensBlurDialog` |
| Blur ▸ Motion Blur… | 沿一条线的均值 | 同 | `MotionBlurDialog` |
| Blur ▸ Radial Blur… | 数量、模糊方法（旋转 / 缩放）、品质（草图 / 好 / 最好），在“模糊中心”框里点选中心；没有预览 | 同，另加画布预览（Worker，`filter.apply` `radial_blur`）；中心框里旋转画同心圆、缩放画射线 | `RadialBlurDialog` |
| Distort ▸ Wave… | 多个波发生器 | 只有一个发生器，两个轴上用同一个波；边缘像素重复 | `WaveDialog` |
| Distort ▸ ZigZag… | 从中心向外的波纹 | 以选区（或画布）中心为圆心，在内切椭圆处衰减到 0 | `ZigZagDialog` |
| Distort ▸ Twirl… | 旋转 | 中心处转 Angle，到内切椭圆处衰减到不转 | `TwirlDialog` |
| Distort ▸ Pinch… / Spherize… | Amount -100..100 % | 同 | `AmountDistortDialog` |
| Distort ▸ Polar Coordinates… | 直角 ↔ 极坐标 | 同 | `PolarDialog` |
| Distort ▸ Ripple… | Amount -200..200 %，Size | Amount 是波高占四分之一波长的比例，负值反相；Size 选波长 | `RippleDialog` |
| Image ▸ Adjustments ▸ Color Lookup… | 3DLUT 文件（内置一批 LUT + 载入）、Abstract、Device Link，可作调整图层 | 只有“载入 3D LUT…”（`.cube`，`LUT_3D_SIZE` 2–65、`DOMAIN_MIN/MAX`、`TITLE`；1D LUT 报错），破坏性应用，画布预览；没有内置 LUT、Abstract / Device Link、调整图层形式 | `ColorLookupDialog`；`model/cube.ts` |
| Filter ▸ Filter Gallery… | 艺术效果、画笔描边、扭曲、素描、纹理、风格化六组约 47 种效果，缩略图、效果图层叠加 | 全部四十七种：艺术效果 ▸ 彩色铅笔 / 木刻（Cutout）/ 干画笔 / 胶片颗粒 / 壁画 / 霓虹灯光（发光颜色：色块 + 十六进制输入，点色块取前景色）、绘画涂抹（六种画笔类型）、调色刀、塑料包装、海报边缘、粗糙蜡笔、涂抹棒、海绵、底纹效果、水彩，画笔描边 ▸ 强化的边缘 / 成角的线条 / 阴影线（Crosshatch）/ 深色线条 / 墨水轮廓（Ink Outlines）/ 喷溅 / 喷色描边（描边方向四选一）/ 烟灰墨，扭曲 ▸ 扩散亮光 / 玻璃（只有“磨砂”纹理）/ 海洋波纹，素描 ▸ 浅浮雕（光照八方向）/ 粉笔和炭笔 / 炭笔 / 铬黄 / 炭精笔（纹理固定画布）/ 绘图笔（描边方向四选一）/ 半调图案（网点 / 圆形 / 直线）/ 便条纸 / 影印 / 塑料效果 / 网状 / 图章 / 撕边 / 水彩画纸（除铬黄、水彩画纸外用前景色、背景色），纹理 ▸ 龟裂缝 / 颗粒（只有一种颗粒类型）/ 马赛克拼贴 / 拼缀图 / 染色玻璃 / 纹理化（砖形 / 粗麻布 / 画布 / 砂岩，不能载入纹理文件），风格化 ▸ 照亮边缘；左侧分组列表、右侧参数；效果图层叠加：设置区下方是效果图层列表（上面的后应用），每层一行，效果名放不下时以省略号截断、悬停显示全名（M430），每层自己的设置和眼睛开关，“New” 复制当前层、“Delete” 删除；点左侧效果改的是选中层；几层一起在一个提交里应用（历史一步 “Filter Gallery”，只有一层可见时用该效果名）；没有缩略图；预览在画布上（Worker） | `ui/dialogs/filters/gallery.tsx`；参数表 `model/filterGallery.ts` |
| Filter ▸ Lens Correction…（⇧⌘R） | 自动校正（镜头配置文件）与自定：几何扭曲、色差、晕影、变换（垂直 / 水平透视、角度、比例） | 只有“自定”：移去扭曲、红 / 青与蓝 / 黄色差、晕影数量与中点、角度、比例；没有自动校正、透视与网格；Worker 预览 | `LensCorrectionDialog`（`tone.tsx`） |
| Filter ▸ Camera Raw Filter…（⇧⌘A） | Camera Raw：基本面板（白平衡、色调、存在感）、曲线、细节、HSL、分离色调、镜头、效果、校准…… | 只有“基本”面板：色温、色调、曝光、对比度、高光、阴影、白色、黑色、清晰度、自然饱和度、饱和度；一个对话框，预览由 Worker 计算；也可作为智能滤镜。公式见 protocol §5.11，是近似，不是 ACR 的处理管线 | `CameraRawDialog` |
| Filter ▸ Blur Gallery ▸ Field Blur… | 画布上的场景模糊：多个图钉，各自的模糊量，之间平滑过渡 | 打开时中心一个 15 px 的图钉；点空白处加图钉（0 px）、拖动移动、⌥ 点删除；选中的图钉（黄色）由选项栏 Blur 设定，图钉外圈的弧长表示模糊量；其余同 Tilt-Shift | `actions/filters/fieldBlur.ts`；`ui/overlays/fieldBlur.tsx`；`fieldBlurGesture` |
| Filter ▸ Blur Gallery ▸ Iris Blur… | 画布上的光圈模糊：中心钉、椭圆（拖动改大小、圆角）、内部四个点（清晰范围）、旋转点 | 椭圆、虚线的清晰范围、中心钉、两个半径点、一个清晰范围点和蓝色旋转点；选项栏 Blur；其余同 Tilt-Shift。没有圆角（方形）控制 | `actions/filters/irisBlur.ts`；`ui/overlays/iris.tsx`；`irisGesture` |
| Filter ▸ Blur Gallery ▸ Tilt-Shift… | 画布上的移轴模糊：中心钉、实线（清晰范围）、虚线（过渡）、旋转点；模糊量、扭曲、对称扭曲；“模糊效果”面板（光源散景等） | 画布上画中心钉、两条实线、两条虚线（裁到画布内）和蓝色旋转点：拖钉移动、拖白点改清晰范围 / 过渡、拖蓝点旋转；选项栏 Blur 0–500 px，Enter / ✓ 确定、Esc / ✗ 取消。预览由 Worker 计算（拖完后 250 ms），确定时沿用最后一次预览，历史一步 “Tilt-Shift”；也可作为智能滤镜。没有场景模糊、光圈模糊、路径模糊、旋转模糊，没有扭曲与散景 | `actions/filters/tiltShift.ts`；`ui/overlays/tiltShift.tsx`；`tiltShiftGesture` |
| Filter ▸ Render ▸ Lens Flare… | 镜头光晕：在预览图上点选中心，亮度 10–300 %，四种镜头 | 同 PS 的对话框布局（缩略图上点选中心、亮度、镜头类型）；画面是本编辑器自己的光晕模型（核心、光晕、光环、沿中心线的鬼影、电影镜头的横向条纹），不是 Photoshop 的像素复刻；GPU 预览与 Worker 同一公式（protocol §5.11） | `LensFlareDialog` |
| Image ▸ Adjustments ▸ Shadows/Highlights… | 按局部明暗提亮阴影、压暗高光：数量、色调、半径（另有颜色、中间调等） | 阴影 35 %、高光 0 %、色调 50 %、半径 30 px 的默认值同 PS；没有颜色校正、中间调、黑白剪切。它是一个滤镜种类，所以对智能对象就成为智能滤镜。预览由 Worker 计算（提交后撤销再提交，200 ms 防抖），因为局部亮度需要先模糊整层。protocol §5.11 | `ui/dialogs/filters/tone.tsx`；`previewWorkerFilter` / `finishWorkerFilter` |
| Blur ▸ Smart Blur… | 半径、阈值、品质（低 / 中 / 高）、模式（正常 / 仅限边缘 / 叠加边缘） | 同（Worker 预览，`smart_blur`）；品质隔行取样窗口 | `SmartBlurDialog` |
| Blur ▸ Surface Blur… | 保边模糊：只平均与中心像素相近的值（Radius、Threshold） | 权重 `1 − \|差\| / (2.5·Threshold)`（截到 0），按邻居 alpha 加权；Worker 用滑动直方图，每像素与半径无关地扫 256 级；GPU 预览在半径大于 8 时降到 mip 级别计算（protocol §5.11） | `SurfaceBlurDialog` |
| Pixelate ▸ Color Halftone… | 最大半径、各通道网角 | 同 Photoshop 的 RGB 用法（三个通道角度，默认 108° / 162° / 90°）；Worker 预览 | `ColorHalftoneDialog`（`ui/dialogs/filters/artistic.tsx`） |
| Stylize ▸ Oil Paint… | 画笔（风格化、清洁度、缩放、硬毛刷细节）、光照（角度、闪亮） | 风格化、清洁度、角度、闪亮；没有缩放与硬毛刷细节；Kuwahara 近似，不是 Photoshop 的笔触算法；Worker 预览（300 ms 防抖） | `OilPaintDialog` |
| Noise ▸ Reduce Noise… | 强度、保留细节、减少杂色（颜色）、锐化细节；高级模式可逐通道 | 亮度 / 色度分开：亮度做保边（表面模糊）去噪再轻微锐化，色度单独高斯模糊；没有逐通道高级模式和 JPEG 伪影选项。Worker 预览（共用 `useWorkerPreview`）。protocol §5.11 | `ReduceNoiseDialog`（`ui/dialogs/filters/detail.tsx`） |
| Sharpen ▸ Smart Sharpen… | 数量、半径、减少杂色、移去（高斯 / 镜头 / 动感模糊 + 角度），另有阴影 / 高光渐隐 | 数量 0–500 %、半径、减少杂色、三种“移去”与动感角度；没有阴影 / 高光渐隐。“镜头模糊”这里是方框模糊近似。Worker 预览 | `SmartSharpenDialog` |
| Noise ▸ Median… | 每通道取 Radius 方块内的中值 | 同 | `MedianDialog` |
| Noise ▸ Dust & Scratches… | Radius 的中值，只在与原像素相差超过 Threshold 处应用 | 同 | `DustScratchesDialog` |
| Noise ▸ Add Noise… | 加噪声 | 每次打开对话框换一个种子 | `AddNoiseDialog` |
| Other ▸ High Pass… | 128 加上高斯模糊去掉的细节 | 同 | `HighPassDialog` |
| Other ▸ Minimum… / Maximum… | 方块内最暗 / 最亮值 | 同 | `ExtremeDialog` |
| Other ▸ Offset… | 平移图层，Undefined Areas 决定空出的部分 | 透明 / 重复边缘 / 环绕（环绕可做无缝平铺） | `OffsetDialog` |
| Other ▸ HSB/HSL… | Input Mode、Row Order | Input Mode 固定 RGB；Row Order 为 HSB 或 HSL，写入红、绿、蓝通道 | `HsbHslDialog` |
| Other ▸ Custom… | 5×5 卷积，Scale、Offset | 初值是 Photoshop 的锐化示例（中心 5，上下左右 -1） | `CustomFilterDialog` |
| Pixelate ▸ Mosaic… | 方格 | 从画布原点起的 Cell Size 方格，每格取均值 | `MosaicDialog` |
| Pixelate ▸ Crystallize… / Pointillize… | 晶格 / 点状 | Cell Size 的晶格；Pointillize 的点之间用背景色 | `CellFilterDialog` |
| Pixelate ▸ Facet / Fragment / Mezzotint… | 彩块化（无对话框）、碎片（四份偏移 4 px 的副本取平均，无对话框）、铜版雕刻（类型：精细点 … 长描边 十种） | 同；铜版雕刻对话框只有 Type 下拉，画布预览（Worker）；随机种子在对话框打开时取一次 | `applyFilterNow` / `MezzotintDialog` |
| Render ▸ Clouds / Difference Clouds | 用当前前景 / 背景色 | 每次一个新种子 | `renderClouds` |
| Render ▸ Fibers… | 竖直纤维 | 在背景色和前景色之间；Randomize 换种子 | `FibersDialog` |
| Stylize ▸ Emboss… | 从 Angle 打光的灰色浮雕 | 同 | `EmbossDialog` |
| Stylize ▸ Tiles… | 随机错开的方块 | 空隙显示背景色 | `TilesDialog` |
| Stylize ▸ Trace Contour… | 每通道在 Level 处画细线 | Lower / Upper 选画在哪一侧 | `TraceContourDialog` |
| Stylize ▸ Wind… | 亮像素顺风拖出条纹 | Wind（8 px）或 Blast（24 px），从左或从右 | `WindDialog` |

## 6. 视图（View）

| 命令 | Photoshop | 本实现 / 限制 | 入口 |
|---|---|---|---|
| 带预览的对话框开着时缩放、平移 | 色阶、曲线、高斯模糊等对话框开着时 ⌘+ / ⌘− / ⌘0 / ⌘1、按住空格拖动、滚轮仍作用于画布，工具不起作用 | 同：View 菜单的四条缩放命令（按用户改过的快捷键）在窗口捕获阶段处理，焦点在对话框数字框里也行；画布上中键或空格拖动平移，⌘ 空格单击放大、⌥ 空格单击缩小，滚轮按偏好缩放或平移；普通单击什么也不做。对话框以外的面板、菜单仍点不到。没做：单击画布移动滤镜小预览框（我们没有小预览框） | `ui/hooks/dialogNav.ts`；`ui/dialogs/frame.tsx`；`ui/app/app.tsx` |
| View ▸ Proof Setup ▸ Working CMYK / Custom…，View ▸ Proof Colors（⌘Y） | 软校样：按 Proof Setup 的设备配置文件、渲染意图、黑场补偿、模拟纸色 / 黑墨显示；标题栏 “(RGB/8/CMYK)” | 同（里程碑 378）。Working CMYK = 系统 ICC 目录里第一个名字含 SWOP 或 “Generic CMYK” 的 CMYK 输出配置文件（macOS 是 ColorSync 的 Generic CMYK Profile；都没有时用内置的合成近似配置，标明 “built-in approximation”）。Custom… 是 Customize Proof Condition：Device to Simulate（系统目录里所有 CMYK 输出配置文件 + 内置近似）、四种意图、BPC、Simulate Paper Color（隐含 Black Ink）/ Black Ink；改动即时预览，Cancel 恢复。没做：Preserve Numbers、自定义校样的存储 / 载入、Working CMYK 在 Color Settings 里选择；旧的 sRGB / Mac / 色盲校样仍在同一子菜单 | `ui/dialogs/edit/proofSetup.tsx`；`actions/document/proof.ts`；`ui/app/menus/view.ts` |
| View ▸ Gamut Warning（⇧⌘Y） | 超出校样色域的颜色画成灰色（默认 50 % 灰，Preferences 里可改） | 同，灰 = (128, 128, 128)，可与 Proof Colors 同时开或单独开（单独开时其余像素照常显示）；颜色固定（没做 Preferences 里的颜色 / 不透明度）。色域来自 lcms2 的色域检查，按 33³ 格点插值后以 0.5 为界，所以边界与逐像素检查有 1–2 级的出入 | `actions/document/proof.ts` `toggleGamutWarning` |
| View ▸ New Guide… | 方向、位置 | 位置以 px 为单位 | `NewGuideDialog` |
| 从标尺拖出参考线 | 上标尺 = 水平，左标尺 = 竖直；⇧ 落到标尺刻度上；⌥ 换方向；指针旁显示位置 | 同；和移动工具拖参考线是同一个手势（`trackGuide`）。⇧ 吸附到当前缩放下标尺的细刻度（`snapToTick`，至少整像素），⌥ 按下期间换成另一方向。松开在任一标尺上、视图外或文档范围外时不建 | `ui/overlays/rulers.tsx`；`ui/viewport/gestures/guide.ts` `trackGuide` |
| 移动工具拖参考线 | 未锁定、显示时可拖；拖回任一标尺或拖出画布删除；⇧ 吸附刻度，⌥ 换方向 | 同；命中范围 4 个屏幕像素（`actions/select/guides.ts` `guideAt`），参考线优先于选区和图层的移动。新位置、换方向、删除都是一步（`placeGuide`：New / Move / Delete Guide） | `ui/viewport/gestures/move.ts` `dragGuide`；`trackGuide` |
| 移动工具点参考线；Delete | 点击选中参考线（高亮），Delete 删除 | 选中的画成 2 px 蓝线；点画布别处或撤销后失效（选中记录轴、序号和位置，对不上就不算）。Delete / ⌫ 删除是一步 “Delete Guide” | `selectGuide`、`deleteSelectedGuide`；`ui/app/app.tsx` `shortcut` |
| 双击参考线 | 打开参考线设置 | 打开 “Edit Guide”（New Guide 同一对话框，带当前方向和位置），OK 是一步 “Move Guide”，值不变时不留步骤 | `NewGuideDialog`（`dialog: 'editGuide'`） |
| View ▸ Snap / Snap To ▸ Guides、Grid | 吸附 | 吸附距离 8 个屏幕像素（`SNAP_PX`）。目标：参考线、画布边缘，显示网格时加上最近的网格线或细分线（`targets`、`gridStep`）。移动图层时吸附它们的边和中心（`snapShift`） | `snapValue`、`snapShift` |
| View ▸ Show ▸ Grid | Preferences ▸ Guides, Grid | 每 `gridSpacing` 个文档像素一条网格线，`gridSubdivisions` 个细分；灰色实线 + 点状细分，只画在画布上 | `ui/overlays/guide.tsx` |
| View ▸ Show ▸ Pixel Grid | 放大到 500 % 以上时在每个像素之间画细线（默认开） | 同（默认开，`store.pixelGrid`）；只画视口里看得见的那部分像素，1 个设备像素宽、半透明灰；菜单里是 View ▸ Pixel Grid | `GuideOverlay` |
| 参考线显示 | 1 px 青色线横贯视图 | 正在从标尺拖出的那条也画 | `GuideOverlay` |

参考线按文档保存在页面上，v1 不存进文件、也不参与恢复（`model/wire/snapshot.ts` `Guides`）。

### 画布右键菜单

右键（或 ⌃ 单击）只打开菜单，不画、不提交；打开时记下指针处的目标（文档坐标、是否在画布内、命中的参考线、⌘ 或移动工具时的图层列表），菜单内容由纯函数 `canvasMenuFor(target, tool, state, doc)`（`ui/app/canvasMenu.tsx`）按下面的顺序决定，第一条命中的生效。行尽量直接按命令 id 取菜单栏的同一命令（`menuCommand('edit.transform.skew')`），标签和禁用状态与菜单栏一致。切换文档时菜单关闭（`endSession`）。

| 顺序 | 目标 | 菜单 | 入口 |
|---|---|---|---|
| 1 | 自由变换 / 变形 / 有改动的裁剪框 / 透视裁剪 | 变换：Scale、Rotate、Skew、Distort、Perspective（当前模式打勾）、Warp，Rotate 180° / 90° 顺 / 逆，Flip Horizontal / Vertical，Commit / Cancel Transform。旋转和翻转作用在正在进行的变换框上，不另提交（菜单栏的 Edit ▸ Transform 同理，`transformPreset`）。变形：Commit / Cancel Warp。裁剪：Crop / Cancel，未动过的默认裁剪框不算 | `modalRows` |
| 2 | 正在编辑文字 | Paste Lorem Ipsum，Commit Text，Cancel Text Editing | `textRows` |
| 3 | 移动工具指在参考线上 | Edit Guide…，Delete Guide，Lock Guides，Clear Guides，New Guide… | `guideRows` |
| 4 | ⌘ 右键（任何工具），或移动工具右键，指在画布内 | 指针下的图层（当前图层打勾），点选设为当前；没有时一行禁用的说明 | `layerRows`；`DocumentSession.layersAt` |
| 5 | 画布外（粘贴板） | Default、Black、Dark Gray、Medium Gray、Light Gray、Custom…（拾色器）；存进偏好 `pasteboard` / `pasteboardCustom`，决定画布四周的颜色（GPU 与 CPU 显示都用） | `pasteboardRows`；`platform/prefs.ts` `pasteboardOf` |
| 6 | 抓手 / 缩放 / 旋转视图 | Fit on Screen、Fill Screen、100%、200%，Zoom In / Zoom Out 以右键点为中心 | `viewRows` |
| 6 | 画笔类（画笔、铅笔、橡皮擦、图章、修复、减淡 / 加深 / 海绵、模糊 / 锐化 / 涂抹、混合器画笔等） | 在指针处打开画笔预设选择器（与选项栏同一组件 `BrushPickerPopover`） | `ui/options/brushPicker.tsx` |
| 6 | 其他工具：有选区 / 没有选区 | 选区菜单（Deselect、Select Inverse、Feather…、Layer via Copy……），或常用命令（选择类工具多 Select All、Reselect） | `selectionRows`、`defaultRows` |
| — | 文档标签右键 | Close、Close Others、Close All（有改动的文档照常询问保存，取消则停下） | `docTabMenuFor`；`ui/viewport/docTabs.tsx`；`actions/document/documents.ts` `closeOthers` |

## 7. 窗口（Window）与面板

| 面板 / 命令 | Photoshop | 本实现 / 限制 | 入口 |
|---|---|---|---|
| Brush Settings ▸ Shape Dynamics / Transfer | 形状动态：大小抖动、最小直径、角度抖动、圆度抖动、最小圆度（及压力控制）；传递：不透明度 / 流量抖动 | 页面为每个笔点随机生成 [大小, 流量, 角度, 圆度]，随 `dab_shapes` 发给 Worker，GPU 预览用同一组数（protocol §5.1）。没有压力等控制源（运行时报告 Pressure: n/a）、不透明度抖动（笔画的不透明度是整笔上限）、湿度 / 混合 | `paint/dabs.ts` `DabShaper`；`BrushSettingsPanel` |
| Brush Settings ▸ Wet Edges（湿边） | 笔画中间淡、外轮廓深（水彩）；Photoshop 里中间约一半强度 | 整笔覆盖率 m 映射成 `m·(2 − 1.5m)`：满覆盖 50 %，软边峰值 67 %；只在像素上的画笔类工具（不在蒙版上）；GPU 预览与 Worker 同一公式，逐笔 golden 最大差 0–1。硬笔尖只有约 1 px 的边（PS 的硬笔尖湿边有更明显的边，我们没有做腐蚀边）；没有和 PS 像素逐一对比 | `ui/panels/brushSettings.tsx`；`render/gpu/shaders/common.ts` `wetEdge`；native `wet_edge` |
| Window ▸ Brush Settings（F5） | 画笔设置面板：笔尖形状（大小、角度、圆度、硬度、间距）、形状动态、散布、纹理、双重画笔、颜色动态、传递……，底部描边预览 | 笔尖形状同画笔弹出框；散布：Scatter 0–1000 %（垂直于笔画方向，或 Both Axes 两个方向）、Count 1–16、Count Jitter。散布只在页面上改变笔点位置与数量（`ScatterDabs`），Worker 与 GPU 收到的仍是普通笔点，所以预览与提交一致。底部预览用同一笔点生成器画一条 S 形。没有形状动态、传递等逐笔点变化的选项（要扩展笔点协议），设置不随页面重载保存 | `ui/panels/brushSettings.tsx`；`paint/dabs.ts` `ScatterDabs` |
| Window ▸ Character / Paragraph | 字符面板（已安装字体的家族与样式、大小、行距、字偶距、字距、垂直 / 水平缩放、基线偏移、颜色、仿粗斜体、全部大写、小型大写、上下标、下划线、删除线、OpenType 按钮，面板菜单）与段落面板（对齐、两端对齐、左 / 右 / 首行缩进、段前 / 段后间距），作用于正在编辑的文字、选中的文字图层，或下一次的文字设置 | 两个标签同一面板（同 PS 的组合）。字符：字偶距下拉框 Metrics / Optical / Manual 加千分之一 em 的数值（编辑中插入点未选字时改插入点前那一对）；垂直、水平缩放 1–1000 %；八个样式按钮；OpenType 按钮是标准连字、上下文替代、自由连字、花饰字、文体替代、标题替代、序数字、分数，字体里没有的变暗（`text.layout` 的 `features`），旧式数字只在面板菜单里；面板菜单列出全部样式与 OpenType 项和 Reset Character。段落：左 / 中 / 右对齐、两端对齐（末行左，段落文字才有）、五个间距框（竖排文字标为上 / 下缩进），Reset Paragraph。选中一段文字时字符项只改这段的 run；选中文字图层时整层重新排版并提交（历史 “Character” / “Paragraph”）；都没有时存进文字工具的默认值（颜色改前景色）。段落设置整层一份，没有逐段落设置；视觉字偶距是近似算法，存 PSD 时写成 Metrics 并在导出报告里说明（native §6.94） | `ui/panels/type.tsx`；`ui/panels/typeControls.tsx`；`restyleTextLayer` |
| History ▸ Create new snapshot（相机按钮）；点快照 | 快照：保存当前状态，之后随时点回去 | 快照列在打开时状态的下面，名称 Snapshot N；点快照把整个文档换成那时的状态，作为一步可撤销的历史（PS 直接跳过去，不加步骤）。快照不写入日志，页面重载 / 恢复后没有了，同 PS 关闭文档后的行为；不能作为历史画笔的源 | `ui/panels/history.tsx`；`DocumentSession.takeSnapshot` |
| Window ▸ Layer Comps | 图层复合：记录各图层的可见性、位置、外观（不透明度、混合模式、图层样式），一键切换版本 | 面板列出 Last Document State 和各复合；底栏 上一个 / 下一个、更新、新建、删除。新建时记录全部图层的可见性、不透明度、混合模式、样式和边界左上角；应用时只对变化的图层发 `layer.visibility.set` / `opacity` / `blend` / `style` / `translate`，一步 “Apply Layer Comp”。复合存于文档（`document.comps.set`），随日志恢复；不写进 PSD；没有改名、注释、选择要记录的属性 | `ui/panels/layerComps.tsx`；`actions/layers/comps.ts` |
| Window ▸ Actions | 动作面板（History 的第二个标签）：组 → 动作 → 步骤，勾选列开关步骤，展开的步骤列出参数；底栏 Stop、Record、Play、New Set、New Action、Delete | 同 Photoshop 的布局；播放时把选中行（正在播放的步骤）滚动到可见；滤镜库的步骤按滑块名列出参数，下拉框显示选项名 | `ui/panels/actions.tsx` |
| Actions ▸ 勾选列 | 开关一个步骤；对动作或组是其全部步骤 | 同 | `actions/automate/macros.ts` `toggleEnabled` |
| Actions ▸ New Action… | 命名后立即开始录制 | 加到选中的组（没有组时新建一个），立即开始录制 | `newMacro`；`NewActionDialog` |
| Actions ▸ Play | 播放选中的动作，或从选中步骤播到动作末尾 | 用同样的命令函数逐条执行（关闭录制：`setReplaying`），每步等它的提交生效（先让一个宏任务过去，因为命令可能同步或在微任务里排队提交，再等 `DocumentSession.idle()`）；某一步没让文档变化就停下并提示“不可用”，和 Photoshop 一样；工作区（模糊画廊、内容识别填充、Select and Mask）开着时，以及 M430 起自由变换、Transform Selection、内容识别缩放、变形、操控变形、透视变形开着时，Play 按钮禁用，双击动作或直接调用 `play` 拒绝并提示“Could not play an action while Free Transform is open. Apply or cancel it first.”，和 Photoshop 在自由变换时禁用动作面板一样 | `play` |
| Actions 默认组 | Photoshop 自带 Default Actions | 两个只用本编辑器能录制的命令组成的动作（`defaultSets`） | `state/presets/macroStore.ts` |
| 展开的步骤 | 显示参数 | 每行一条 “名称: 值” | `stepDetails` |
| Histogram（Expanded View） | 每通道直方图和统计；有缓存时标 “cached data” | 从合成读，级别使像素数不超过约一百万；级别大于 0 时相当于 Photoshop 的 cached data。RGB / Colors 的统计用亮度（Photoshop 的 RGB 均值与之接近） | `ui/panels/histogram.tsx` |
| Info | 指针下颜色、位置、选区尺寸、文档尺寸 | 颜色是合成的 8 位 RGB；颜色取样点在每次文档变化后重读 | `ui/panels/info.tsx` |
| Navigator | 缩略图上红框标出可见区域；拖框或点击滚动，滑块缩放 | 缩略图取能覆盖框的最粗级别的合成，编辑后重读；视图移动不改文档，单独订阅 | `ui/panels/navigator.tsx` |
| Channels | 合成与红 / 绿 / 蓝，然后 Alpha 通道；快速蒙版模式下显示 Quick Mask | 缩略图只在这一页显示时读取（每次刷新都要读合成） | `ui/panels/channels.tsx`；`DocumentSession.requestChannelThumbs` |
| Paths | 每条路径一行；选中的显示在画布上，钢笔工具扩展它，底栏按钮作用于它 | 行内缩略图 30 px | `ui/panels/paths.tsx` |
| History 左列 | 设置历史记录画笔的源 | 同 | `ui/panels/history.tsx` |
| Properties（形状图层） | Live Shape Properties：尺寸、位置、圆角、填充 | Enter 或离开输入框时 `shape.update`；颜色块点击取前景色，输入框接受十六进制 | `ui/panels/properties.tsx` |

## 8. 工具

| 工具 | Photoshop | 本实现 / 限制 | 入口 |
|---|---|---|---|
| Artboard 工具（V，与移动工具同组） | 拖出画板；拖画板移动（内容跟着走）；拖控制柄改大小；选中画板四边的 “+” 加同尺寸画板；选项栏 Size 预设、宽高、背景、Add New Artboard | 同；改大小时只画草稿框，松开后重合成；没有画板参考线、自动嵌套、Clip Content 开关（总是裁剪）。page.md §19 | `ui/viewport/gestures/artboard.ts` `artboardTool`；`ui/overlays/artboard.tsx`；`ui/options/artboardOptions.tsx` |
| 工具栏按钮：按住 / 按下后拖出 | 按住约半秒或按下后拖出按钮，立即弹出这一组的工具列表，在某一行上松开就选中它 | 同（`HOLD_MS` 450 ms；拖出按钮矩形即弹出）；松开时按指针下的行（`data-tool-id`）选工具，所以不依赖指针捕获。右键按钮也弹出列表 | `ui/app/toolbar.tsx` `pressTool` |
| 工具栏按钮：⌥ 单击 | 在这一组里轮换到下一个工具 | 同，包括没有字母快捷键的工具（单行 / 单列选框等），不弹列表 | `nextInGroup` |
| 工具记忆 | 每组记住上次用的工具，当前工具、前景 / 背景色、画笔大小、污点修复与移除工具的选项在重新启动后恢复；临时切换（按住空格的抓手）不算 | 同；`groupTool`、`tool`、`fg`、`bg` 以及工具选项 `options`（画笔大小、污点修复的类型与对所有图层取样、移除工具的两项）变化时写进 localStorage `dopame.toolbar.memory`，启动时逐项校验后恢复（`restoreToolMemory`），坏的一项丢掉、其余照用。空格抓手不改 `tool`，所以不会被记住。其余工具选项（硬度、不透明度等）还不跨重载保存 | `platform/toolbarPrefs.ts` `loadToolMemory` / `saveToolMemory`；`ui/app/toolDefs.ts` |
| 临时工具（按住工具字母） | 按住工具快捷键不放就临时换到那个工具，松开回到原来的工具；轻按一下是永久切换 | 按下时立即换工具；按住 ≥ 300 ms（`SPRING_MS`，按 keydown / keyup 事件的 `timeStamp` 计，页面处理慢不影响）或按住期间在画布上按下过鼠标，松开就回到按下前的工具；松开时还在拖动则等拖动结束再回去。按住一个字母时再按另一个，松开后回到最初的工具。窗口失焦（丢了 keyup）时忘掉按住的键，不回退。⇧ 轮换也一样。输入框里的按键、⌘ / ⌃ 组合、对话框开着时不触发。空格抓手仍是原来的做法（不改 `tool`） | `ui/viewport/gestures/spring.ts` `SpringTools`；`ui/app/app.tsx` `shortcut` |
| ⇧F1 / ⇧F2 | 界面颜色主题变暗 / 变亮一档 | 同，四档 Pro Dark → Medium Gray → Light Gray → Light，两端不再循环；写进首选项，状态栏显示新主题名 | `actions/core/appearance.ts` `stepInterfaceTheme` |
| F10 / ⌃F2：键盘进入菜单栏 | Windows：F10 或单按 Alt 激活菜单栏；macOS：系统快捷键 ⌃F2 把焦点移到（系统）菜单栏；之后方向键、回车、Esc、首字母 | F10 和 ⌃F2 都把焦点放到 File 标题上（不展开）；←→ 换菜单，↓ / Enter 展开，菜单里 ↑↓ / Home / End / 首字母移动、Enter 执行、→ ← 进出子菜单、Esc 一层层退出，最后把焦点还给原来的元素。不做单按 ⌥（macOS 没有，且 ⌥ 是高频修饰键）。对话框开着、全屏模式下不起作用。右键菜单和下拉列表也能用键盘（[page.md](page.md) §11.5） | `ui/app/menuBar.tsx` `focusMenuBar`；`ui/widgets/menuKeys.ts` |
| 选项栏放不下 | 尾部的控件被截掉 | 尾部放不下的控件收进行末 »：点开是一个弹出层，里面就是这些控件本身（同一份选项栏的第二份渲染，改值即时生效）；不再横向滚动（M372 的 « » 滚动提示去掉了） | `ui/options/overflow.tsx` `OverflowStrip` |
| Brushes 面板 ▸ Import Brushes…（.abr） | 导入 Photoshop 画笔文件：笔尖、预设名、大小、间距及全部动态设置，放进以文件名命名的组 | 读 ABR 6.1 / 6.2（Photoshop 7 起的格式，也接受版本号 10）：`samp` 段的取样笔尖（8 / 16 位，原样或 PackBits），`desc` 段里每个预设的名称、`Dmtr` 直径、`Spcn` 间距（按 `sampledData` 键对上笔尖）；超过 512 px 的笔尖缩小（与 Define Brush 相同）。形状动态、散布、纹理、双重画笔、颜色动态、传递等不导入，提示里按名字列出并标成“部分导入”；计算出的（非取样）笔尖、旧的 ABR 1 / 2、图案段不读；读不出的笔尖逐个跳过并说明。只用合成的 ABR 文件测过（这台机器上没有 Photoshop 存的 .abr） | `formats/abr.ts` `parseAbr`；`actions/paint/brush.ts` `importBrushes`；`ui/panels/brushes.tsx` |
| 画笔类笔尖 | Brush Preset 选择器：Size、Hardness、Angle、Roundness；Spacing 在 Brush Settings 面板 | 选择器里一起给出 Spacing；预览按 Worker 画一个印点的方式生成（`tipPixels`）。Spacing 是笔尖短轴的比例，扁笔尖也能画出连续笔画 | `ui/options/brushPicker.tsx`；`ui/viewport/viewport.tsx` |
| Dodge / Burn / Sponge | Range + Exposure；Sponge 的 Mode + Flow | 用画笔的大小和硬度；Exposure（Sponge 为 Flow）作为笔画强度 | `store.tone`；`Viewport` |
| Blur / Sharpen / Smudge | Strength 每个工具单独记 | 同（`store.focus`）；Blur 组在 Photoshop 没有默认快捷键（`ui/tools/faces.ts`） | — |
| Smudge | Strength、Finger Painting | 每 5% 笔尖大小一个印点，使涂抹平滑；每个印点的拾取率取 Strength^(间距 / (size/4))，让单位距离的涂抹长度与常规 25% 间距时相同。笔尖保持圆形（和 Worker 的涂抹一样）。Finger Painting 从前景色开始 | `Viewport` |
| Clone Stamp | ⌥ 点击设源；没有源时提示 | Aligned：源偏移由设源后的第一笔确定，直到下一次 ⌥ 点击（`store.cloneSource` / `cloneOffset`） | `Viewport` |
| History Brush | 从历史步骤画回 | 等于偏移为 0 的仿制，源是历史源步骤时的图层（`DocumentSession.historySourceId`） | `Viewport` |
| Pattern Stamp Tool（S） | 用图案绘画；对齐、印象派效果 | 选项栏选图案（内置与自定义）和“对齐”；预览是半透明前景色笔画，松开后换成 Worker 的结果（`stroke.pattern`，图案随请求作为二进制发送）；没有印象派效果 | `commitPatternStroke` |
| Pencil Tool（B） | 硬边铅笔；自动抹除 | 与画笔共用笔尖设置，覆盖率只有 0 / 1（`tool: "pencil"`）；预览是硬度 100 % 的画笔，松开后换成 Worker 的结果。没有“自动抹除”（取样是异步的，预览颜色会不对） | `ui/viewport/gestures/paint.ts` |
| Color Replacement Tool（B） | 模式（色相 / 饱和度 / 颜色 / 明度）、取样（连续 / 一次 / 背景色板）、限制（连续 / 不连续）、容差 | 同 Photoshop（`tool: "color_replace"`，protocol §5）；预览是半透明前景色笔画，松开后换成 Worker 的结果；没有“查找边缘”限制与消除锯齿开关；不作用于蒙版 / 通道 | `ColorReplaceOptions` |
| Curvature Pen Tool（P） | 单击加平滑点，曲线自动穿过所有点；双击得到角点（再双击变回平滑）；拖动已有点移动它；单击起点闭合；Esc / Enter 结束 | 同 PS 的操作方式；手柄自动算：平滑点的切线方向 = 下一点 − 上一点，两侧手柄长 = 各自相邻线段长 / 3（Catmull-Rom 式），开放路径两端与角点手柄为零；每次改动整条子路径重算并用 `path.set` 提交（与钢笔工具同一路径数据，可撤销，可用路径选择 / 直接选择 / 描边 / 填充）；连续快速点击按顺序串行提交。没有 PS 的“在线段上单击插点”“Alt 拖手柄”，点的位置之外的手柄是算出来的、没有逐点记忆（直接选择工具改过手柄后再用曲率钢笔会重新算） | `ui/viewport/gestures/paths.ts` `curvaturePen`；`model/paths.ts` `curvatureAnchors`；`actions/select/paths.ts` `curvatureCommit` |
| Freeform Pen Tool（P） | 手绘路径，曲线拟合（像素）、磁性 | 拖动画出路径：RDP 简化（屏幕上 2 px），每个锚点用 Catmull-Rom 切线（`(p[i+1] − p[i−1]) / 6`）给出两侧手柄，终点回到起点 8 px 内时闭合；加到当前路径或新建 Work Path（`path.set`）。没有曲线拟合选项与磁性模式，锚点比 Photoshop 多 | `model/paths.ts` `fitFreeform`；`ui/viewport/gestures/select.ts` `freeformPen` |
| Single Row / Single Column Marquee Tool | 单击选一整行 / 一整列像素 | 同（`selection.set` 1 px 宽的矩形，按修饰键走新建 / 添加 / 减去 / 交叉） | `singleLine` |
| Magnetic Lasso Tool（L） | 沿边缘自动吸附的套索：宽度、对比度、频率；点击加锚点，Backspace 删除，双击 / 回到起点 / Enter 闭合 | 边缘图由 Worker `edges.read` 按 256² 块在原分辨率算好（强度、梯度方向、非极大抑制后的亚像素边缘中心），页面按文档修订号缓存并在指针周围预取；活线在页面上逐帧算（PhotoCraft 的 Mortensen–Barrett 代价：边缘中心 0.43、强度 0.43、梯度方向 0.14、长度 0.02，走廊为指针路径两侧“宽度 + 1.5” px，离指针路径越远越贵），256 px 一段，段端吸到边缘上，路径点落在亚像素边缘中心。对比度是成为边缘的最低强度；起点吸到宽度内最强的边；活线长于 `1.5 × (10 + 2·(100 − 频率))` px 时在 `10 + 2·(100 − 频率)` px 处自动加锚点；指针周围（宽度 + 256 px）的块和活线发现缺的块插到队首先取，活线外接框的块排在后面；缺块时先画直线，块到了再重算（`?perf` 下每块的等待与往返、每次缺块都记 `[perf] edges`）；闭合时把最后一段活线也加进去，结果是多边形选区（`selection.set` polygon）。没有钢笔压力宽度 | `model/liveWire.ts`；`session/magnetic.ts`；`ui/viewport/gestures/select.ts` `magneticLasso` / `trackMagnetic` |
| Patch Tool（J） | 圈出要修的区域，拖到好的区域；Patch 正常 / 内容识别；正常时“源 / 目标”、透明，内容识别时结构 1–7、颜色 0–10；扩散 | 选区外拖动画套索，选区内拖动显示移动后的选区轮廓。正常模式松开后 Worker 用修复画笔同一解算（选区作覆盖率），“源”留选区在原处，“目标”同一事务里把选区移过去；内容识别模式（M421）发 `mode: "content_aware"` 带结构与颜色，在拖到的区域附近合成，结构 7 是逐像素复制，颜色越高越向周围颜色融合。没有扩散与“透明”（`patch.apply`，protocol §5.0a） | `ui/viewport/gestures/select.ts` `patchTool`；`actions/paint/retouch.ts` `patchSelection`；`ui/options/tools/retouch.tsx` `PatchOptions` |
| Content-Aware Move Tool（J） | 选中物体拖到别处，原处内容识别填充；模式 移动 / 扩展；结构、颜色；放下时变换 | 一个事务：`selection.translate` 到放下处，`patch.apply`（内容识别模式，结构与颜色来自选项栏，M421）把物体融进新位置，“移动”时再把选区移回原处做 `fill.content_aware` 后移到新位置；没有放下时变换 | `actions/paint/retouch.ts` `contentAwareMove`；`ui/options/tools/retouch.tsx` `ContentAwareMoveOptions` |
| Red Eye Tool（J） | 点红眼；瞳孔大小、变暗量 | 点击附近找最红的像素，按瞳孔大小定阈值做 8 连通增长，3×3 羽化，向暗中性灰替换（`red_eye.apply`）；找不到红色时给出警告、不改像素 | `fixRedEye` |
| Healing Brush / Spot Healing Brush | 修复；污点修复的类型 内容识别（默认）/ 创建纹理 / 近似匹配，对所有图层取样 | Healing 预览成仿制；Spot Healing 预览成半透明深色笔画（同 Photoshop）；提交后 Worker 的像素替换预览。选项栏 Type 三选一（`stroke.apply` 的 `type`，protocol §5，缺省内容识别）和 Sample All Layers（`sample_all`：在可见合成上修复，结果按笔刷覆盖范围合并进当前图层，空图层上也能用），两项记在 `spot`；污点修复没有模式 | `actions/core/guard.ts` `commitStroke`；`ui/options/optionsBar.tsx` |
| Remove Tool（J） | 涂抹要去掉的东西，松开后按周围内容填充；大小、对所有图层取样、每笔后移除（关掉时笔画累积，按 ✓ / Enter 才移除） | 同 Photoshop 的三项选项。拖动时页面在叠加画布上画 Worker 将要填的洞：笔画按 `size / 2 + clamp(round(size / 10), 2, 16)` 外扩、首尾相近时闭合、围住的区域填满、再乘选区，半透明品红（`paint/removeHole.ts` 与 Worker 的 `remove_hole` 同一规则、同样的 float32 运算，两边用同一份 `native/tests/fixtures/remove-hole.json` 测试逐字节一致；逐帧在页面算，不过进程，ADR-004；上一次算洞慢时拖动中最多每 3 倍耗时重算一次，其间先画外扩后的笔画）；松开（或按 ✓ / Enter）时发一个 `stroke.remove`（protocol §5.0b），历史名 “Remove Tool”；Esc 或 ✗ 丢掉累积的笔画；圈住物体也会把圈内去掉，叠加层在笔画闭合时就把圈内一起画出来。大小与画笔共用（`[` `]` 照样可用）；三项选项重载后保留（工具记忆）。没有 Photoshop 的生成式 AI 模式 | `ui/viewport/gestures/remove.ts`；`actions/paint/remove.ts`；`ui/overlays/removeStrokes.tsx` |
| Background Eraser | Sampling、Limits、Tolerance、Protect Foreground Color | 拖动时反复发送到目前为止的整条笔画；第一次是新步骤，之后 amend | `actions/paint/paint.ts` `backgroundErase` |
| Magic Eraser | 擦掉油漆桶会填充的区域；在 Background 上先把它变成普通图层 “Layer 0” | 同；选项是油漆桶的设置加 Anti-alias（protocol §5.1） | `magicErase` |
| Quick Selection | 第一笔 New，之后自动切到 Add；Sample All Layers、Enhance Edge | 图割（native §6.72）；拖动时反复发送整条笔画，同一时刻最多一个请求在途，第一次新步骤、之后 amend（protocol §5.6）；不对所有图层取样时去掉当前图层完全透明的像素（PS #12919）；`?perf` 下松手到显示新选区的时间记为 `[perf] gesture quick-selection` | `quickSelect` |
| Pen | 点击 = 角点，拖动 = 平滑点（手柄跟随指针），点开放子路径的第一个锚点闭合 | 没有活动路径时新建 Work Path（或新子路径）；Enter / Esc 结束开放子路径 | `actions/select/paths.ts` `penAnchor`、`penFinish` |
| Path Selection / Direct Selection | 拖整个子路径 / 拖锚点或其一个手柄（⌥ 独立） | Delete 删掉选中的锚点（只剩零个锚点的子路径一起删）；编辑以一次提交结束；选中路径文字图层时先试起止标记，拖它的 `tp:` 路径时文字实时重排（page.md §35） | `editPath`、`deletePathAnchor`；`model/paths.ts` `moveHandle`、`deleteAnchor` |
| Add Anchor Point | 在线段上加点 | 找最近线段和参数 t（`hitSegment`），用 de Casteljau 在 t 处拆分并插入平滑锚点，曲线形状不变（`insertAnchor`） | `Viewport` |
| Convert Point | 在手柄上拖只移动这个手柄；在锚点上拖拉出平滑手柄，点击变角点 | 同（`convertAnchor`） | `Viewport` |
| ⌘Enter / Paths 面板 “Load path as a selection” | 路径转选区（Shift 加，⌥ 减） | 同 | `selectionFromPath` |
| Paths 面板 “Stroke path with brush” | 沿路径用画笔描边 | 沿展平的路径按画笔间距放印点 | `strokePath` |
| Paths 面板 “Make work path from selection” | 容差默认 2 px | 同 | `pathFromSelection` |
| Horizontal Type Tool（T）的点击、新图层位置与选项栏 | 单击空白处开始点文字、拖框开始段落文字，单击已有文字进入编辑；选项栏改字体、字形、大小、行距、字距、对齐、消除锯齿 | 字体框列出已安装的全部家族、可打字搜索，样式框列出该家族的全部样式（M437，page.md §34）。M388 起同 Photoshop：点中判定只看可见（含祖先组）文字图层的文字框；新文字图层放在活动图层正上方，活动图层是组时进组的最上面；没在编辑时选项栏改所有选中的文字图层（一个事务 “Character”）并显示活动文字图层的值，编辑中改编辑中的文字（page.md §20） | `ui/viewport/gestures/text.ts` `typeTool`；`ui/options/typeOptions.tsx`；`actions/paint/text.ts` `commitText` / `restyleSelectedText` |
| Vertical Type Tool / Vertical Type Mask Tool（T，⇧T 轮换） | 竖排文字：单击得到竖排点文字（列从右往左，每段一列），拖框得到竖排段落文字；蒙版版本得到竖排文字形状的选区 | 同 PS：中日文直立、用字体的竖排字形（`vert`）和竖排度量，拉丁字母与数字顺时针转 90°（PS 缺省），框文字按框高换列、避头尾同横排；↑ / ↓ 沿列移动插入点，← / → 换列；选项栏第一个按钮切换方向（选中文字图层时改图层，否则换成另一方向的工具）。字符面板在竖排时有 Standard Vertical Roman Alignment 与 Tate-Chu-Yoko 两个勾选（PS 在面板菜单里）；段落按钮显示为顶 / 中 / 底对齐。没有标点挤压（mojikumi）、竖排“左 / 右下划线”、字符旋转、Tate-Chu-Yoko 的上下 / 左右微调 | `ui/viewport/gestures/text.ts` `typeTool`；`actions/paint/text.ts` `beginText` / `toggleTextOrientation`；native §6.87 |
| Type on a Path / 形状内文字（横排与竖排文字工具） | 文字工具停在路径上时光标带波浪线，单击后文字沿路径排列；停在闭合路径里面时光标带括号，单击后文字在形状里换行；路径选择或直接选择工具拖起点、终点标记，拖过路径翻转文字；放不下时终点标记出现加号；编辑路径时文字重排 | M439（page.md §35，native §6.98）：路径来自路径面板选中的路径、活动形状图层的轮廓或矢量蒙版；字距、字偶距、基线偏移、对齐都有效；拖路径、锚点、手柄时实时重排，松开后一次提交；PSD 经文档的 `Txt2` 读写路径与范围。竖排文字没有形状内文字（Worker 拒绝）；区域文字没有起止标记；生成的 `Txt2` 未在 Photoshop 里核对 | `ui/viewport/gestures/text.ts` `typePathAt` / `typePathMarker`；`actions/paint/typePath.ts`；`ui/overlays/typePath.tsx`；`model/geometry/textPath.ts` |
| Triangle Tool（U） | 三角形（PS 2022 起）：拖出框内的等腰三角形，Shift = 等边，Alt 从中心；选项栏与属性面板有圆角半径 | 同 PS：顶点在框上边中点、底边在框下边；Shift 把高定为宽 × √3/2（等边）；圆角半径（选项栏 Radius，与矩形工具的半径分开记）在三个角上画与两边相切的圆弧，最大到内切圆；属性面板 W / H / X / Y / 角度 / 半径实时可改；拖动预览与 Worker 用同一套顶点（`triangleOutline`）；Copy SVG 写 `<polygon>`，Copy CSS 写 `clip-path`。没有 PS 属性面板里逐角不同的半径 | `ui/viewport/gestures/shapes.ts`；`model/shapeOutline.ts` `triangleOutline`；native `triangle_outline` |
| Polygon Tool / Line Tool（U） | 多边形（边数、星形比例）；直线（粗细）、箭头 | 多边形按拖出的框内切；直线从起点拉到终点，Shift 以 45° 为步长；选项栏有边数、星形比例 %、粗细 px；没有箭头、平滑拐角，旋转整张图后多边形的顶点仍朝上 | `model/shapeOutline.ts`（预览与 Worker 同一顶点公式） |
| Rectangle / Rounded Rectangle / Ellipse | 新形状图层，前景色填充 | 放在当前层上面；拖动中的草稿按将来图层的样子画出 | `actions/paint/shapes.ts` `createShape`；`ui/overlays/selection.tsx` |
| Color Sampler | 点击加取样点（最多 4 个），⌥ 点击删最近的；画带编号的靶标 | 同 | `Viewport`；`GuideOverlay` |
| Ruler | 拖测量线（Shift 取 45° 的倍数）；选项栏显示起点、宽高、角度、长度；Straighten Layer | 拉直：绕画布中心旋转当前层，使测量线变水平（比 45° 陡时变竖直），用双三次的 `layer.transform` | `ui/options/rulerOptions.tsx`；`actions/transform/transform.ts` `straightenLayer` |
| 指针读数（HUD） | 拖动时指针旁的深色小标签：选框 W / H，移动 ΔX / ΔY，自由变换旋转角或 W / H %，拖参考线 X / Y | 同；一个组件 `PointerHud`，由手势写 `store.pointerHud`（`showHud`），松开指针时清掉（`Viewport` 的 pointerup、标尺拖动结束）。靠近窗口右 / 下边时翻到指针另一侧。角度顺时针为正，像素取整。⌃⌥ 拖动改笔刷大小 / 硬度还没有，读数也没有 | `ui/overlays/hud.tsx`；`ui/viewport/gestures/select.ts`、`move.ts`、`navigate.ts`、`ui/overlays/rulers.tsx` |
| Move | 移动图层；参考线可拖 | 移动时把图层的边和中心吸附到参考线和画布边缘 | `Viewport` |
| Gradient | 选项栏渐变选择器（Basics 预设），Reverse；点渐变条打开渐变编辑器 | 点色板打开 Gradient Editor，点右侧小箭头打开预设选择器（含“Saved”）；Reverse 翻转全部色标与中点；缩略图用和 Worker `gradient.apply` 相同的 t 公式（`gradientT`），所以显示的就是拖出来的结果；色板画在浅色棋盘格上，透明色标看得出透明 | `ui/options/gradientPicker.tsx`；`gradientSwatch` |
