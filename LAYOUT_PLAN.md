# Werfs 布局规范对齐与下游同步计划

本文档记录 Werfs 对照 WPF / WinUI 3 布局规范的差距盘点、分阶段改进方案、非破坏兼容性决策、下游消费项目（Vokonote / Rocpaint / Jmark / Earthvo / PentPDF）同步策略与验收标准。

## 1. 总体设计原则

1. **对齐 WPF / WinUI 3 核心布局契约**
   - `Measure` / `MeasureOverride` 返回的 `DesiredSize` 包含 `Margin`。
   - `Arrange` 分配给子元素的槽位（slot）是外边界框；子元素在扣除自身 `Margin` 后的可用区域内，按显式 `Width`/`Height`、`MinWidth`/`MaxWidth`/`MinHeight`/`MaxHeight` 以及 `HorizontalAlignment`/`VerticalAlignment` 决定实际可视尺寸与位置。
   - 显式 `Width`/`Height` 存在时覆盖 `Stretch`（且对齐退化为起始侧 `Left`/`Top`，与 WPF `GetAlignmentOffset` 一致）。
   - `RenderSize`（Werfs 中 `OnPaint` 实际绘制的区域）不包含 `Margin`。
2. **最小侵入（Option B）保持既有契约**
   - 保留 `Widget::Measure()` 返回含 `Margin` 的 `desired_`，`Bounds()` / `bounds_` 继续表示外边距框（margin-box），这样直接调用 `child->Arrange(Rect)` 的外部代码与既有测试不需要重写。
   - 在 `Widget` 上新增统一辅助函数 `ArrangeInSlot(Widget& child, const Rect& slot, bool fixedW = false, bool fixedH = false)`：
     - 先计算 `avail = slot.Deflate(child.Margin)`；
     - 在 `avail` 内解析子元素的显式宽高（>0 时固定）和 Min/Max 约束，得到可视宽高 `vw, vh`；
     - 当 `fixedW` / `fixedH` 为 true（主轴锁定场景，如 StackPanel 主轴）时不拉伸覆盖槽位长度；
     - 根据 `HorizontalAlignment` / `VerticalAlignment` 计算偏移 `dx` / `dy`（`Left`/`Stretch`/`Top` 或显式尺寸限制时为 0，`Center` 为剩余一半，`Right`/`Bottom` 为剩余全部）；
     - 调用 `child.ArrangeCached(Rect{slot.x + margin.l + dx, slot.y + margin.t + dy, vw, vh})` 或等价的 margin-box 矩形，使子元素 `OnPaint` 扣除 `Margin` 后精确落在 `(slot.x + margin.l + dx, ..., vw, vh)`。

## 2. 有意的非对齐与暂缓项（保护下游）

- **Grid 默认 `RowDefinitions` 保持 `"Auto"`**：WPF 默认是 `"*"`，但下游 5 个项目中有 53 处 `<Grid>` 省略 `RowDefinitions` 并依赖内容高度行。Werfs 保留 `"Auto"` 默认值，并在 README 明确标注这是与 WPF 的有意差异；需要满高行时显式写 `RowDefinitions="*"`。
- **显式 `Width="0"` 与未设置区分暂缓**：Werfs 全框架以 `Width/Height/Min*/Max* > 0` 表示“已设置”，改为 NaN 哨兵会波及所有控件和下游自绘代码。本次仅支持 WAML 字面量 `"Auto"` 映射到 `0`（未设置哨兵），真正零尺寸用 `Visibility="Collapsed"` 或固定尺寸容器表达。
- **不做 Margin Collapse（外边距合并）**：WPF / WinUI 3 本身也不做 CSS 式 margin collapse。
- **不实现 WPF 专属 `SharedSizeGroup`**：属于 WPF 特有扩展，非 WinUI 3 核心规范。

## 3. 分阶段任务

### P0 — 核心布局契约与测量约束
- [x] `Types.cpp`：`HorizontalAlignment` / `VerticalAlignment` 加上 `AffectsMeasure` 标志（原先为 `0`，运行时绑定修改不触发布局）。
- [x] `Widget::SetSlotValue`：非绑定写入且值未变化时跳过 `SetDirtyUpwards` 与 `LayoutEpoch` 递增，但保留观察者通知（保证 TwoWay 初始化推送不回归）。
- [x] `ApplySizeConstraints`：`Min*`/`Max*` 与显式尺寸统一按“内容尺寸”语义处理（`desired_` 含 Margin），修正 Max 未加回 marginExtra 的不一致，或明确 content-box 语义后由 `ArrangeInSlot` 一致换算。
- [x] 新增 `ArrangeInSlot` 并接入 `Grid`、`StackPanel`（交叉轴）、`Border`、`Page`（同时修复 explicitH 忽略 margin 与 slack 分配）、`WrapPanel`（交叉轴）、`Canvas`、`Expander`（同时修复宽度漏加 `pad.H()`）。
- [x] 统一无界测量常量 `kUnboundedMeasure`：`StackPanel::Measure` 主轴传无界、`WrapPanel` 排列方向传无界、`Canvas::Measure` 双向传无界、`Viewbox::Measure` 双向传无界；修正 `Grid` 在有界宽度下 Auto 列给子元素传 `1.0e6f` 导致文本/输入框不换行或撑爆的问题。
- [x] 基础 `Widget::Measure` / `Widget::Arrange` 遍历 `LayoutChildren()`（跳过 `Collapsed`），`Widget::Arrange` 扣除 `Padding`。

### P1 — 面板与容器行为纠偏
- [x] `WrapPanel`：垂直方向（`Orientation="Vertical"`）真正换行；支持交叉轴对齐与按行交叉尺寸分配槽位。
- [x] `VariableSizedWrapGrid`：注册 `Padding` 槽位并生效；Measure/Arrange 跳过 `Collapsed` 子元素且保持索引一致。
- [x] `ScrollViewer`：全面消费 `Padding`（Measure/Arrange/滚动条/绘制/命中测试）；新增 TwoWay 可绑定 `ScrollOffset` 槽位并与内部 `offset_` 双向同步（参考 `TextBox::SetScrollOffset` 防循环模式）；修正 `Arrange` 对显式 Height 的 `min` 截断。
- [x] `Viewbox`：`Stretch` 从 Bool 改为标准枚举 `{"None", "Fill", "Uniform", "UniformToFill"}`（默认 `Uniform`），新增 `StretchDirection`（`UpOnly`/`DownOnly`/`Both`，默认 `Both`）；子元素按自然尺寸测量与排列，通过 `PaintChildrenAt` 中 `PushClip` + `PushTransform` 实现真实视觉缩放（含字体等比缩放）。
- [x] `Image`：`Stretch` 枚举末尾追加 `"UniformToFill"`（保持 0/1/2 索引不变），`OnPaint` 根据 Stretch 计算目标矩形（Uniform 等比包含居中、Fill 拉伸填满、None 原尺寸居中、UniformToFill 等比覆盖裁剪居中）。
- [x] `TextBlock`：重写 `Arrange` 或在最终宽度变化时按实际可用宽度重新换行（解决 Measure 用有限剩余宽、Arrange 宽度不同时换行缓存过期）。
- [x] 命中测试：`Widget::HitTest` 在子元素未命中时，若容器自身 `Background` 非透明（或定义了画刷 Token）则认领该命中，修复带背景 Grid/Border/StackPanel 点击穿透。
- [x] `Grid` 行/列定义字面量校验：未知 token（如 `"Aotu"`）在编译期报 `WAML0104`，支持逗号或空格分隔、`Auto`/`*` 大小写不敏感、非负小数与星号系数；以 `{` 开头的绑定表达式跳过字面量校验。
  - 补充说明：`Grid` 的 `Auto` 列在测量子元素时**保留 WPF 的无界宽度语义**（`kUnboundedMeasure`），因为 WPF 的 Auto 轨道本来就是按内容自然宽度 sizing；真正修复了 `TextBox` 在无界宽度下保持自然宽、且其它容器统一用 `kUnboundedMeasure` 常量替代散落的 `1.0e6f` 字面量。

### P2 — WAML 字面量与附加属性快赢项
- [x] 枚举字面量比较改为 ASCII 大小写不敏感（如 `Stretch="uniform"`、`Orientation="horizontal"`）。
- [x] `Width`/`Height`/`MinWidth`/`MinHeight`/`MaxWidth`/`MaxHeight` 支持字面量 `"Auto"`（映射为 0 = 未设置），其他数值属性（如 Opacity）不接受 `"Auto"`。
- [x] `Padding` 与 `BorderThickness` 拒绝负值分量（报 `WAML0104`），`Margin` 仍允许负值。
- [x] 注册 `Canvas.Right` / `Canvas.Bottom` 并实现 Left+Right / Top+Bottom 同时指定时的拉伸布局。

## 4. 下游消费项目同步方案

五个项目均以**源码方式**直接引用 `..\Werfs`（`D:\Cplusplus\Werfs`），没有框架源码副本，因此同步重点是验证它们在新布局规则下编译通过、自身布局与自测不回归。

| 项目 | 说明 | 构建 / 自测入口 | Werfs 路径覆盖 |
|---|---|---|---|
| Vokonote | 离线同声传译（v1.4.1） | `build.ps1 -SelfTest` | `-WuiRoot` / CMake `WUI_ROOT`（默认 `..\Werfs`） |
| Rocpaint | 图片浏览与编辑（v1.0.3） | `build.ps1 -Run`（Release + `--selftest`） | 环境变量 `WERFS_DIR`（默认 `..\Werfs`） |
| Jmark | 原生 Markdown 编辑器（v2.4.8） | `build.ps1 -Tests`（Release + `JmarkTests.exe`） | `-WERFS_ROOT` / `WERFS_ROOT`（默认 `..\Werfs`） |
| Earthvo | 本地语音合成工作台（v1.1.0） | `build.ps1 -Config Release`（或默认 Debug）后在 `build\<Config>\` 运行 `Earthvo.exe --selftest`（不加 `-Run`，宿主的 `--selftest` 会写 `selftest.log` 并自动退出） | 脚本固定取 `..\Werfs`；CMake `WUI_ROOT` 缓存变量可覆盖 |
| PentPDF | PDF / Office 阅读器（v1.6.0） | `build.ps1 -Run`（Release + `--selftest`，严禁 `--printtest`） | 环境变量 `WERFS_DIR` |

同步措施：
1. 保留 `Grid` 默认 `RowDefinitions="Auto"`、`Image` 既有 Stretch 枚举索引、`SvgImage` 直接 `Arrange` 兼容行为。
2. 下游 4 处自定义 `::Arrange`（Rocpaint 2 处、Jmark 1 处、PentPDF 1 处）逐一核对是否受 `Bounds` 语义影响。
3. 五个项目串行全量构建并运行各自 selftest / 单元测试；若个别标记因“显式 Width 覆盖 Stretch”修复而出现非预期表现，最小化调整对应 WAML（去掉冗余 Width 或显式声明期望对齐），绝不回退引擎核心契约。

## 5. 验收标准

- Werfs `build.ps1 tests` 编译通过，`build\release\waml_tests.exe` 全部测试通过（含新增布局回归用例）。
- 五个下游消费项目全部重新构建成功，自带 `--selftest` / `JmarkTests` 全部通过。
- `README.md` 更新布局规则文档，并新增“下游消费项目”章节记录上述五个项目。

## 6. 当前执行状态

- 引擎核心 P0 / P1 / P2 改动已完成，`waml_tests.exe` **362/362 通过**（原 349 项 + 新增 13 项回归测试，更新 1 项 Viewbox 旧行为断言）。`build.ps1 all`（全部示例与工具）以及 `waml_probe.exe`（资源探针 `RESOURCES OK`）与 9 个内置示例 `--selftest` 均通过。
- 五个下游消费项目已全部重新构建并自测通过（**未修改任何下游受版本控制的源码/标记文件**）：
  - Vokonote：`build.ps1 -SelfTest` 退出码 0，日志含 `WAML compile ok` / `RunSample returned 0`。
  - Rocpaint：`build.ps1 release -Run` 输出 `selftest exit=0`。
  - Jmark：`build.ps1 -Tests` 输出 `179/179 tests passed`。
  - Earthvo：`build.ps1 -Config Release` 后运行 `Earthvo.exe --selftest`，`ExitCode=0`，`selftest.log` 输出 `SELFTEST OK` 与 `binding errors: 0`。
  - PentPDF：`build.ps1 release -Run` 输出 `selftest exit=0`（未使用 `--printtest`）。
- 版本号按修改幅度递增为 `0.24.0.0`（次版本号 +1）。
