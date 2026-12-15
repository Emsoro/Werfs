# Werfs 从 KerneTile / KTUI 借鉴的改进项

> 记录日期：2026-12-15
> 对比对象：本地 `D:\Cplusplus\KerneTile`（当前版本，CMake 版本 2.7.0）
> 前提：保持 Werfs 的现状定位——Windows x64、单文件 exe、零 WebView/.NET/JS 运行时。**不把跨平台与多后端移植列入改进项。**

## 总原则

Werfs 已领先的部分（WAML 编译期校验、MVVM 绑定诊断、单文件资源打包、离线 bench）应保留；需要从 KerneTile 借鉴的是**运行时工程化**：局部失效、按需帧泵、可观测性、可插拔样式、语义化无障碍与可视化调试。

## P0：先做，收益最高

### 1. 脏区/瓦片失效 + 按需帧泵

- **KerneTile 证据**：`core/include/kernetile/tile/dirty_tracker.hpp:30-67`（签名比较、局部 `invalidate_region`、`dirty_coords` 与 `culling_ratio`）；`KTUI/include/ktui/animation/motion.hpp:239-252`（`tick_all()` 返回是否仍有活动动画）。
- **Werfs 现状**：`framework/src/platform/AppWindowWin32.cpp:239/474/523/771` 多处 `InvalidateRect(hwnd, nullptr, FALSE)`，帧定时器在 `:736` 随窗口生命周期常驻（`:1185` 销毁时 KillTimer）。
- **改法**：
  1. 在 `PaintCtx` / `HwndPaintContext` 上增加脏矩形或 16×16 瓦片累加器，取代整窗失效。
  2. 局部重绘后使用幂等哨兵失效缓存签名，避免偶数次重绘自我抵消导致残影。
  3. 帧定时器改为“脏区非空或存在活动动画时才运行”；静止状态停表。
- **验收**：静止窗口 CPU 占用接近 0；滚动/动画时输出剔除率；连续局部重绘无残影。

### 2. 运行时帧遥测 + bench 门禁

- **KerneTile 证据**：`KTUI/include/ktui/app/frame_telemetry.hpp:19-77`，120 帧无每帧堆分配环，记录 `layout_ms/paint_ms/total_ms`、P95、估算 FPS。
- **Werfs 现状**：`bench/Bench.cpp` 与 `selftest.log` 已具备离线数字，但运行时不可见；仓库内未见 `.github/workflows`。
- **改法**：
  1. 将同构遥测环接入 `AppWindow` / `FrameClock`，暴露 F12 面板或日志输出。
  2. 把 `waml_bench.exe` 纳入 CI/本地一键门禁，固化 parse/instantiate/binding/layout/raster 结果。
- **验收**：F12 可看 P95 与平均帧时；bench 输出可复现并可作为版本间回归基线。

## P1：架构补强

### 3. 可插拔样式注册表 + 作用域样式

- **KerneTile 证据**：`KTUI/include/ktui/theme/style_registry.hpp:48-62`，优先级为“单控件 > 局部 scope > 全局 > 内置默认”，零 RTTI、O(1) 查找。
- **Werfs 现状**：已有 `StyleTrigger` / `VisualState`，但样式不能绑定、不能跨文件共享（README 已知边界）。
- **改法**：保留 WAML 中的 Trigger 表达，底层换成 `StyleRegistry::use<IButtonStyle, Concrete>()`；新增 `StyleScopeGuard` / `ThemeScopeGuard`，让换肤与局部定制不修改 WAML。
- **验收**：同一 WAML 可在不同作用域切换样式实现；无需 RTTI 即可定位样式接口。

### 4. RenderBox + keyed reconciliation + 池化虚拟化

- **KerneTile 证据**：`KTUI/include/ktui/tree/reconciliation.hpp`、`KTUI/include/ktui/widgets/virtual_list/virtual_list_logic.hpp:81-170/243-302`（行池、overscan、builder）。
- **Werfs 现状**：`VariableList` 已有可变行高与行池；`ListBox` 仍固定行高、无行复用（`README.md:739`）。
- **改法**：引入轻量中间 RenderBox 树与 keyed diff；统一 `ListBox` / `VariableList` 行池；补 overscan 与横向虚拟化。
- **验收**：1000 行模型只实例化视口附近十几个行控件；更新列表不重建整棵树。

### 5. 无障碍语义树 + Win32 UIA（Windows-only）

- **KerneTile 证据**：`KTUI/include/ktui/a11y/a11y_tree.hpp:11-70`（仅辅助技术激活时建树，模态时只暴露顶层）、`KTUI/include/ktui/a11y/semantics.hpp:9-10`（角色/状态/远程操作）。
- **Werfs 现状**：仅有 `framework/src/core/Types.cpp:175` 的 `AutomationRole` 属性位，无 UIA Provider（`CODE_PLAN.md:2232`）。
- **改法**：构建 `SemanticNode` 树（Role/State/Bounds/Name/RemoteAction），实现 Win32 UIA Provider；无读屏器时零构建开销。
- **验收**：读屏器可遍历真实控件树；模态弹窗时不会读到背景控件。

## P2：体验与产品化

### 6. 弹簧物理与场景转场

- **KerneTile 证据**：`KTUI/include/ktui/animation/*`（SpringSolver、hero/scene transition、gesture arena）；`tick_all()` 以 settle 状态驱动停止。
- **Werfs 现状**：已有注入式 `dt` 与槽位动画、VisualState，但只有线性/Ease 缓动，无弹簧、关键帧、场景转场。
- **改法**：补 `SpringSolver` 与转场原语，复用 `onFrame(dt)`；动画全部 settled 后配合 P0 帧泵停表。

### 7. 内置 Inspector 与发布门禁

- **KerneTile 证据**：F12 Inspector、CI 矩阵、单文件 SDK 脚本 `scripts/amalgamate.py`。
- **Werfs 现状**：有 `selftest.log`、截图、bench 与 `tools/ResourceProbe.cpp`，但缺可视化诊断与自动门禁；仓库内未见 `.github/workflows`。
- **改法**：F12 面板显示控件树、脏瓦片、帧时、绑定错误；CI 跑 bench / selftest / screenshot 并校验内嵌 WAML 与源文件一致。

## 明确不照搬

- 多 GPU/CPU 后端、PAL 多端抽象、CMake presets 复杂矩阵——会破坏 Werfs 的单文件与零运行时优势。
- 当前项目的 MVVM/DataTemplate——Werfs 的绑定体系本身更强，不需要反向补。
- 149k 行规模与四仓拆分——Werfs 当前约 5 万行自有代码，保持紧凑更利于审计。

## 建议顺序

`P0-1 脏区与帧泵` → `P0-2 遥测与门禁` → `P1-3 样式注册表` → `P1-4 RenderBox/虚拟化` → `P1-5 UIA` → `P2 动效/Inspector`。

## 当前版本基准基线（2026-12-15）

- 环境：Windows，MSVC 19.44.35230.0，VS 2022 x64，Release。
- Werfs：`build/release/waml_bench.exe`；KerneTile：临时程序 `build/bench_compare/out/Release/kt_bench.exe`（位于 `build/`，不进入源码）。
- 注意：以下为同机轻量对比，不是严格同构基准；Werfs 的 parse/raster 在当前项目无对应实现，KerneTile 的 `State<T>` 更新也不等价于 Werfs 的完整 Binding。

| 指标 | Werfs 当前值 | KerneTile 当前值 |
| :--- | :--- | :--- |
| 解析 + 校验 large(8288 B) | median 264.2 us，31.37 MB/s | 无对应实现（C++ 内嵌 DSL，无标记解析） |
| 实例化 145 节点 / 145 Button | median 319.2 us | median 39.5 us |
| 单次绑定更新（1 监听） | oneway 137.3 ns/update | `State<int>` + 1 listener 9.5 ns/update |
| 双监听更新 / twoway | twoway 277.2 ns/update | `State<int>` + 2 listeners 12.4 ns/update |
| 布局 145 节点 | median 0.0 us | median 0.4 us |
| 软件光栅 1280×800 | median 670.0 us | 无对应基准 |
| DataTemplate 构建 100 项 | median 222.6 us | 无 DataTemplate（VirtualList builder 未单独计时） |
| 测试套件 | 322/322，2.501 s | 9/9 CTest，10.86 s |
| 主 Gallery exe | `waml_showcase.exe` 2.9 MB | `ktui_gallery.exe` 2.8 MB |

**解读**：KerneTile 在 C++ 原生对象创建与响应式状态更新上显著更快；Werfs 独有的是标记解析、编译期诊断与软件光栅完整链路，这也是它的核心体验优势。两版 README/CODE_PLAN 中的旧性能数字（如 45–53 MB/s、89–93 ns）与本机实测有差异，后续应以本节为回归基线。

## P0-1 实施结果（2026-12-15）

改动文件：`framework/src/platform/AppWindowWin32.cpp`（未改动控件核心 API）。

**已实现**

- 窗口级 64 px 脏瓦片位图：已知局部事件（同控件内 hover、overlay hover）只标记指针邻域的瓦片；未知/全局变化（主题、尺寸、DPI、点击、键盘、IME、绑定导致的整树失效）仍走整窗失效。
- `FlushDirtyRegion()` 把脏瓦片转换成一组局部 `InvalidateRect`；`dirtyAll` 优先，确保保守正确。
- 16 ms 帧定时器改为按需启停：`RequestFrame()` 在有脏区/动画时启动并重置时钟，`WM_TIMER` 在 `AnimationHost::AnyBusy()` 为假且无待绘区域时 `StopFrame()`，静止窗口不再每 16 ms 空转。
- 动画重启时时钟从 0 开始，避免把空闲间隔当成一次大 `dt`。

**验证**

- `pwsh -File build.ps1 all`：`BUILD OK (all)`。
- `waml_tests.exe`：322/322 通过，1.487 s。
- `waml_basic.exe --selftest`：`SELFTEST OK`，D2D target ok，binding errors 0。
- `waml_interact.exe`：`INTERACTION OK`（含 hover / 键盘 / IME 路径）。

**改动后 bench（同一台机器，波动范围内的样本）**

| 指标 | 改动前 | 改动后 |
| :--- | ---: | ---: |
| parse large | 264.2 us / 31.37 MB/s | 241.1 us / 34.38 MB/s |
| instantiate 145 节点 | 319.2 us | 410.1 us |
| oneway | 137.3 ns | 153.2 ns |
| twoway | 277.2 ns | 260.0 ns |
| software raster 1280×800 | 670.0 us | 853.8 us |
| DataTemplate 100 项 | 222.6 us | 485.7 us |

微基准不经过窗口路径，以上差异属于运行抖动，不能当作该项改动带来的性能提升。

**边界（尚未完成）**

- 控件树仍只有布尔脏标记，没有逐控件像素边界；未知来源的失效仍整窗重绘。
- `Paint()` 仍会遍历整棵控件树；本项减少的是空闲帧与失效区域数量，不是逐控件光栅量。
- 下一步若要继续提升，需要在 `Widget` 层记录失效矩形并让 `PaintCtx` 按脏区裁剪，即 P1 的 RenderBox/局部失效深化。

## P0-2 实施结果（2026-12-15）

改动文件：`framework/src/core/Telemetry.h`（新增）、`framework/src/platform/AppWindow.h`、`framework/src/platform/AppWindowWin32.cpp`、`samples/shared/SampleHost.cpp`、`.github/workflows/ci.yml`（新增）。

**已实现**

- `FrameTelemetry` 使用 120 个样本的定长环，记录 `layout_ms`、`paint_ms`、`total_ms`、`dirty_tiles`，提供 `p95_frame_ms()`、`estimated_fps()` 和均值读取；记录路径没有每帧堆分配。
- `Impl::Paint()` 在布局与绘制之间打点，并把本次脏瓦片数一起写入遥测；`AppWindow::Telemetry()` 暴露只读引用，未创建窗口时返回静态空样本。
- selftest 在真实 HWND/D2D 路径绘制一帧后输出遥测，日志样本：`frames=2 avg_layout=2.880ms avg_paint=13.128ms p95=18.357ms fps=62.5`。
- 新增 `.github/workflows/ci.yml`：`windows-2022` 上运行 `pwsh -File build.ps1 all`、`waml_tests.exe`、`waml_basic.exe --selftest`、`waml_interact.exe`、`waml_bench.exe`，覆盖构建、窗口、交互和性能输出。

**验证**

- `pwsh -File build.ps1 all`：`BUILD OK (all)`。
- `waml_tests.exe`：325/325 通过。
- `waml_basic.exe --selftest`：`SELFTEST OK`，binding errors 0，D2D target ok。
- `waml_interact.exe`：`INTERACTION OK`。
- `waml_bench.exe`：parse/instantiate/binding/layout/raster/DataTemplate 全部输出成功。

**边界**

- F12 可视化面板尚未实现；目前遥测通过日志暴露，API 已为后续 Inspector 预留。
- CI 已把 bench 作为固定步骤输出，但尚未对每项数值设置阈值或做版本间自动比较。
- 遥测只覆盖 `AppWindow` 的呈现帧，离线 bench 的数字仍来自独立计时路径。

## P1-3 实施结果（2026-12-15）

改动文件：`framework/src/waml/StyleRegistry.h`（新增）、`framework/src/waml/Waml.h`、`framework/src/waml/Parser.cpp`、`tests/Tests.cpp`。

**已实现**

- `StyleRegistry` 提供进程级 `Register/Find/Keys/OwnerHandle/Clear`，按 `Key` 去重替换；`StyleScope` 提供实例化期覆盖表，查找顺序为 scope → 全局注册表。
- `NodeDesc::styleKey` 与 `StyleOwner` 让编译后的节点保有一个轻量样式引用，注册表/作用域通过 owner 持有样式对象生命周期；不使用 RTTI。
- WAML 解析时先解析 `Style="{StaticResource Key}"`，再应用节点自身的属性，因此优先级仍是“内联属性 > 作用域样式 > 全局样式 > 内置默认”。
- 找不到样式 key 时，诊断建议同时包含文档内与全局注册表中的 key；原有样式绑定拒绝行为保持不变。
- 单元测试覆盖：内联值覆盖样式、全局样式被另一文档共享、作用域覆盖文档样式但不覆盖内联值。

**验证**

- `waml_tests.exe`：实现时为 324/324；加入 TreeDataGrid 测试后为 325/325。
- 完整构建、selftest、interact 均在 P1-3 后通过。

**边界**

- 样式解析发生在实例化期，不在每次绘制时查表；运行中替换注册表样式不会自动刷新已实例化控件。
- 本项提供 C++ 注册表与作用域 API，尚未新增 WAML 语法来声明跨文件共享样式。

## P1-4 审计结论与 TreeDataGrid（2026-12-15）

改动文件：`framework/src/core/Controls.h`、`framework/src/core/Controls.cpp`、`framework/src/core/Types.cpp`、`tests/Tests.cpp`。

**审计结论**

- `ListBox` 已有 `RecycleRows`、`TakePooledRow` 和 `kOverscan = 1`；`VariableList` 已有可变行高与行池。因此没有再叠加一套通用 keyed RenderBox diff，避免重复引入两套列表生命周期。
- 仍缺少逐控件像素级脏矩形、横向虚拟化和通用 keyed reconciliation；这些没有被记为已完成。

**TreeDataGrid 已实现**

- 新增 `ITreeGridItem`（列数与单元格文本）和 `TreeNode::SetCell/TreeCell`，列 0 仍是带展开箭头与缩进的标题列。
- `TreeDataGrid` 继承 `TreeView`，复用模型扁平化、展开状态、选中项、滚动与键盘路径；`TreeView` 的相关辅助方法改为 `protected`，没有复制第二套层级逻辑。
- 增加表头与多列行绘制；指针命中测试扣除表头高度，`ScrollOffset`、`ColumnCount` 等属性参与 WAML 绑定。
- `wui/TreeDataGrid` 已注册 `ItemsSource`、`SelectedItem`、`Background`、`ItemHeight`、`Indent`、`Padding`、`FontSize`、`FontWeight`、`ScrollOffset`、`ColumnCount`。
- 单元测试断言表头文本、行标题、额外单元格文本（`Active`），以及点击表头下方选中第 0 行。

**验证与边界**

- TreeDataGrid 加入后：`pwsh -File build.ps1 all` → `BUILD OK (all)`；`waml_tests.exe` → 325/325；`waml_basic.exe --selftest` → `SELFTEST OK`；`waml_interact.exe` → `INTERACTION OK`。
- 尚未实现排序、列宽调整/重排、上下文菜单、多选，以及 TreeView 的三态复选框、逐节点图标、过滤、懒加载和拖放。

## 阶段复测（2026-12-15，全部改动之后）

同机 Release 环境，`waml_bench.exe` 的最新样本；与“当前版本基准基线”对照，仅用于观察数量级，不能把单次波动归因于某项改动。

| 指标 | 初始基线 | 全部改动后 |
| :--- | ---: | ---: |
| parse large(8288 B) | 264.2 us / 31.37 MB/s | 183.9 us / 45.07 MB/s |
| instantiate 145 节点 | 319.2 us | 162.2 us |
| oneway | 137.3 ns/update | 90.1 ns/update |
| twoway | 277.2 ns/update | 161.4 ns/update |
| 软件光栅 1280×800 | 670.0 us | 494.8 us |
| DataTemplate 100 项 | 222.6 us | 149.6 us |
| 单元测试 | 322/322 | 335/335 |

## P1-5 实施结果（2026-12-15）

改动文件：`framework/src/core/A11y.h`（新增）、`framework/src/core/Core.h`、`framework/src/core/Overlay.cpp`、`framework/src/platform/UiaProvider.h`（新增）、`framework/src/platform/AppWindowWin32.cpp`、`build.ps1`、`CMakeLists.txt`、`tests/Tests.cpp`。

**已实现**

- `SemanticNode` 语义树从真实控件树派生，记录 `Role/Name/Value/Bounds/State/Action`；通过 `weak_ptr<Widget>` 回指控件，UIA 缓存 provider 时不会因窗口关闭而悬空。
- 角色映射覆盖按钮、复选/单选、编辑框、下拉、列表、树、菜单、对话框、进度、滑块、链接、图像、文本/标题/状态与分组；`TextBlock` 的 `AutomationRole` 从原先的死属性变为真正参与语义映射。
- 状态映射包括 Enabled、Focusable、Focused、Selected/Checked、Expanded/Collapsed、ReadOnly、Offscreen；动作映射包括 Invoke、Toggle、ExpandCollapse、SetText、SetValue。
- `OverlayLayer` 新增 `AutomationName()` 与 `IsModal()`：菜单/对话框/浮层/提示各给出可读顶层名称；Tooltip 明确不遮挡背景。活动覆盖层取代文档树，模态层只暴露自身，Flyout 则并入其承载的真实控件子树。
- `Win32A11yProvider` 实现 `IRawElementProviderSimple`、`IRawElementProviderFragment`、`IRawElementProviderFragmentRoot` 以及 Invoke/Toggle/SelectionItem/ExpandCollapse/Value 模式；`WM_GETOBJECT` 时按当前状态重建语义树，不常驻建树、无读屏器时零开销。
- 链接加入 `uiautomationcore.lib` 与 `oleaut32.lib`；头文件内也保留 `#pragma comment(lib, ...)`，下游单文件构建无需额外发现新库。

**验证**

- `pwsh -File build.ps1 all`：`BUILD OK (all)`。
- `waml_tests.exe`：330/330 通过；新增 5 个 a11y 用例，覆盖角色/名称/边界/命中、显式 `AutomationRole`、折叠节点排除、模态对话框隐藏背景、Tooltip 不隐藏背景。
- `waml_basic.exe --selftest`：`SELFTEST OK`，`frames=2 avg_layout=2.857ms avg_paint=11.034ms p95=14.425ms fps=72.0`。
- `waml_interact.exe`：`INTERACTION OK`。

**边界**

- 没有真实读屏器参与的端到端验证；已验证的是语义树数据、Provider 编译链接与窗口回归路径。
- 菜单行和对话框按钮由 Overlay 自行绘制、没有 Widget 节点，目前只暴露顶层名称与边界，尚未展开为独立 UIA 子项。
- UIA `SetFocus` 直接设置控件焦点位，尚未反向同步 `AppWindow` 的键盘焦点选择；键盘导航仍由宿主消息路径负责。

## P2 实施结果（2026-12-15）

改动文件：`framework/src/core/Animation.h`、`framework/src/platform/AppWindowWin32.cpp`、`samples/shared/SampleHost.cpp`、`tests/Tests.cpp`。

**已实现**

- `SpringSolver` 提供刚度/阻尼/质量与静止阈值，`Advance(dt)` 将大步长拆成有界的子步保持稳定；`SetTarget()` 中途改目标不会重置速度，`Settled()` 时精确吸附到目标。
- `SceneTransition` 提供 `Start/Reverse/Advance/Progress/Running/Finish`，反向从当前进度继续，适合页面/场景的交叉淡入与滑入；与既有 `Ease` 曲线复用同一套缓动函数。
- 窗口宿主新增 F12 Inspector：`WM_KEYDOWN` 切换，绘制在文档与覆盖层之后，显示帧数/P95/FPS、layout/paint/frame 均时、脏瓦片数、绑定错误数、控件数、覆盖层与模态状态、焦点与 hover 控件，以及 UIA Provider 状态。
- selftest 通过真实 `HWND` 发送 F12 按下/抬起并重绘一帧，使 Inspector 绘制路径进入自动回归；随后再切换关闭。

**验证**

- `pwsh -File build.ps1 all`：`BUILD OK (all)`。
- `waml_tests.exe`：332/332 通过；弹簧用例验证起速、跨目标改向与精确静止，转场用例验证中点进度与反向终点。
- `waml_basic.exe --selftest`：`SELFTEST OK`，`frames=3 avg_layout=2.106ms avg_paint=16.167ms p95=23.704ms fps=54.7`（多出的一帧来自 F12 路径）。
- `waml_interact.exe`：`INTERACTION OK`。

**边界**

- 弹簧与转场目前是可复用的 C++ 原语，尚未接入 WAML 属性语法或 `VisualState` 动作；现有 slot timeline 仍是标记层的主要动画路径。
- F12 面板是诊断 HUD，不是完整控件树浏览器：尚未展开树节点、列出全部绑定错误或点击选中控件。
- F12 目前由窗口宿主独占，应用不能用它注册自定义加速器。

## 组件补强（2026-12-15）

改动文件：`framework/src/core/Controls.h`、`framework/src/core/Controls.cpp`、`framework/src/core/Types.cpp`、`tests/Tests.cpp`。

**TreeView / TreeDataGrid**

- 新增可选 `ITreeCheckItem` 与 `TreeNode::CheckState`（0/1/2 = 未选/选中/不确定），不破坏既有 `ITreeItem` 实现者；`ShowCheckBoxes` 已注册到两种控件的 WAML 类型。
- 复选框有独立命中带（`x + indent*depth + 28`），与原有 `x + 8` 展开箭头不冲突；点击/空格在三态间循环，勾选不改变 `SelectedItem` 单选锚点。父节点按子节点自动回算不确定态。
- 顺带修正滚动后的行命中：绘制按 `-offset_` 平移，命中测试此前没有把 `offset_` 加回，滚动后点击 chevron/复选框/行会错位。
- `TreeDataGrid` 新增 `SortColumn`/`SortAscending` 两路 TwoWay 属性；`Flatten` 增加受保护的 `SortChildren` 钩子，根层与每层子节点都做稳定排序；点击表头切换列与升降序，表头显示 `^`/`v`，选中项仍按模型身份重定位。
- 新增测试：复选框三态与父节点回算、勾选不影响单选、空格切换；表头点击排序、模式写回与箭头绘制。

**其他控件**

- `TabView` 接入既有的双参 `OnKeyDown(vk, modifiers)`：Ctrl+Tab 向后循环、Ctrl+Shift+Tab 向前循环，带首尾回绕；普通 Tab 仍留给焦点导航。
- 修复了一个由 `Widget::OnKeyDown(vk, modifiers)` 默认转发单参虚方法引起的潜在递归：覆盖双参的控件在默认分支必须调用 `Widget::OnKeyDown(vk)`。

**验证**

- `waml_tests.exe`：335/335 通过。
- `pwsh -File build.ps1 all`、`waml_basic.exe --selftest`、`waml_interact.exe`：在最终验证中全部通过。

**边界**

- TreeView 仍没有 Ctrl/Shift 范围的键盘多选；复选框表达“选中集合”，但没有 `SelectedItems` 绑定属性。
- 菜单行与对话框按钮仍不是独立控件；TreeDataGrid 仍无列宽调整、重排与上下文菜单。
- TabView 的 accelerator 表仍未把 Ctrl+Tab 作为全局快捷键注册；当前覆盖的是 TabView 获得焦点时的键盘路径。
