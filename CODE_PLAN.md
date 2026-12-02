# Werfs 实施计划与技术验证报告

> 版本：0.14.4.0
> 日期：2026-11-24
> 仓库：https://gitee.com/masonwu21/Werfs
> 技术基线：Windows 10/11 x64 · C++20 · MSVC 19.4x · MIT · 无 WebView/.NET/Qt/JS 引擎
> 参考项目（**不提交**）：`WinUI-Gallery-3.0.4/`（控件设计）、`microsoft-ui-xaml-winui3-release-2.7.0/`（XAML 解析）

---

## 0. 一句话说明

**Werfs = WAML（声明式界面） + C++20（自绘引擎） + MVVM（数据绑定），目标是做成完整的控件图库（Gallery）：每个控件都有可运行、可交互、可阅读代码的示例页。**

当前 0.14.4.0 已完成**地基 + 布局层 + 应用外壳 + 样式与触发器 + 绑定/主题示例 + 列表虚拟化 + 图表与降采样 + Python 驱动的 MVVM 示例（`basic_py`）**：框架与示例分离、WAML 解析/校验/实例化、四种绑定模式（含 `FallbackValue` 与 `UpdateSourceTrigger=LostFocus`）与表单校验（`Required` / 正则 / 范围 / 自定义规则）、**浮层子系统（菜单含二/三级子菜单、工具栏溢出、模态）**、**57 个控件**（含六个布局面板、十个外壳控件、P0 补齐的 17 个、P1 的 8 个、图表的 `Chart`/`ChartPlot`，以及 `LoadingSpinner`/`AppBarToggleButton`/`BreadcrumbBar`/`RatingControl`/`SvgImage`/`ContentHost`）、**`Style`/`Setter`、`ResourceDictionary` 与 `Trigger`（可 `BasedOn`，触发器运行期求值并可恢复）**、**`ListBox` 纵向固定行高虚拟化（§7.29）**、**`TreeView` 层级列表（§7.36）**、**图表、实时流与四种降采样（§7.30）**、**Python 驱动的 MVVM 边界（§10d）**、**第二个 WAML + 第三个 VM 的子页组合（§10a.6）**、两种渲染后端、**285 个测试**全绿，并交付 **9 个可独立运行的示例**（`basic` / `list` / `editor` / `binding` / `theming` / `usercontrol` / `charts` / `animation` / `basic_py`，最后一个的 ViewModel 在 Python 里）共用一套宿主。

**`editor` 是集成点**：它同时用到文件对话框、菜单、工具栏、多标签和模态确认，把此前所有能力串在一个页面里。原本规划的独立 `files` 示例**已并入 `editor`**（见 §10b.1），因为「打开/另存为/选文件夹」只是编辑器的一个子集，分成两个示例等于让同一套对话框接线维护两遍。

---

# 第一部分：当前状态

## 1. 目录结构

```
framework/src/         框架：不认识任何示例
    core/              Widget 树、布局、失效传播、控件、值类型、主题
    mvvm/              ObservableProperty / RelayCommand / ObservableList / Binding
    waml/              Lexer、Parser、Validator、诊断、实例化
    platform/          Resources：资源与文件加载、VERSIONINFO、路径解析
    render/            SoftwareRender（测试）、D2DRender（真实）

samples/                示例树：单向依赖框架
    shared/SampleHost   窗口、D2D、DPI、输入分发、浮层分派（不含任何页面逻辑）
    basic/              Basic.waml + BasicVm.h + App.cpp + resources/
    list/               List.waml  + ListVm.h  + App.cpp + resources/
    editor/             Editor.waml + EditorVm.{h,cpp} + App.cpp + resources/
                        ↑ 菜单 + 工具栏 + 多标签 + 未保存提示 + 文件对话框

tests/  bench/  tools/ 框架级工具，不依赖示例
build.ps1  CMakeLists.txt
```

**铁律**：`framework/` 里**没有**任何示例的 `.waml`、ViewModel 或 `IDR_WAML_*`。资源 id 属于示例，定义在各自的 `<Name>Resource.h`；框架只提供「按类型名 + id 读取 RCDATA」的通用接口。

新增示例 = 复制 `samples/basic/` 改名、改资源 id、在 `build.ps1` 的 `$SampleRegistry` 加一行即可，框架零改动。示例若需要真正的逻辑（而不是全写在头文件里），把它放进自己的 `.cpp`——`Build-Sample` 会把示例目录下**所有** `.cpp` 一起编译，工具则通过 `$SampleVmSources` 拿到同一份实现。

> 资源头文件必须**每示例唯一**（`BasicResource.h` / `ListResource.h` / `EditorResource.h`）。同名的 `Resource.h` 会让同时引入两者的工具静默拿到其中一个，表现为「`IDR_WAML_*` 未声明」。
## 2. 能力清单

| 能力 | 状态 | 证据 |
|---|---|---|
| WAML 解析 + 静态校验（行列号 + 诊断码 + 建议） | ✅ | 285 用例全绿 |
| 四种绑定模式 + 双向回写 + 回声抑制 | ✅ | 绑定更新 89 ns/次 |
| DataTemplate / ObservableList | ✅ | 100 项构建 288 µs |
| **列表虚拟化**（纵向 + 固定行高）：有界高度的 `ListBox` 只实例化视口内的行 | ✅ | 1000 行模型 → 十几个行控件；8 个单元用例 + `interact` 14 条断言（§7.29） |
| **55 控件**：Page/Border/StackPanel/ScrollViewer/TextBlock/Button/CheckBox/TextBox/ListBox/TabView + **Grid/Canvas/WrapPanel/VariableSizedWrapGrid/Viewbox/Expander** + **MenuBar/MenuBarItem/MenuFlyout/MenuFlyoutItem/MenuFlyoutSubItem/MenuFlyoutSeparator/CommandBar/AppBarButton/ContentDialog** + P0/P1 补齐项 | ✅ | 类型注册表 56 项（含 DataTemplate/AppBarSeparator） |
| **Grid 行列布局**：`ColumnDefinitions="1*,2*,auto"` + `Grid.Row/Column/RowSpan/ColumnSpan` + 间距 | ✅ | 5 个测试锁定星号分配、固定混合、跨列、间距、auto 自适应 |
| **WrapPanel / VariableSizedWrapGrid**：换行流式 + 跨行列贴片（占用网格算法） | ✅ | 2 个测试锁定换行与跨行不重叠 |
| **Canvas**：绝对定位（`Canvas.Left/Top`） | ✅ | 2 个测试锁定偏移与显式尺寸 |
| **Viewbox**：等比缩放子内容 | ✅ | 1 个测试锁定缩小适配 |
| **Expander**：折叠展开 + 点击头部切换 | ✅ | 1 个测试锁定两态高度 |
| **TextBlock 自动换行**（`TextWrapping="Wrap"`） | ✅ | list 示例长段落渲染验证 |
| **TextBlock / TextBox 多行**：显式换行 + 按宽度折行；`TextBox` 在星号行内不再按「无界高度」撑开 | ✅ | editor 示例整篇文档渲染 |
| ScrollViewer（滚轮 + 键盘 + 自绘滚动条） | ✅ | 6 个测试：滚动范围、钳制、空白处滚轮、视口外不可点、四角探测、**绘制像素随滚动变化** |
| D2D 真实渲染 + 确定性快照 | ✅ | 两次渲染 SHA 相同 |
| 主题切换（Light/Dark，13 token） | ✅ | snapshot 双主题 |
| 高 DPI（DIP 布局 + 像素输入） | ✅ | 已验证 200% |
| 资源打包（单文件 exe，无外部依赖） | ✅ | probe 门禁 |
| **多示例 + 共享宿主**（`samples/shared`） | ✅ | 9 个示例（basic / list / editor / binding / theming / usercontrol / charts / animation / basic_py）共用同一 Win32+D2D 宿主 |
| **第二个 WAML + 第三个 VM 的子页组合** | ✅ | `ContentHost` + `HostOptions::onRootCreated`；`usercontrol` 的 `ServerEditor.waml` 回传数据给主 VM（`interact` 第 7 组） |
| **表单校验** | ✅ | `FieldRule` 组合 + `FieldState` 输出 UI-ready 错误/红框/`!`；`binding` 第 4 节与 `interact` 第 9 组 |
| **按页分派的验证工具** | ✅ | `snapshot` 与 `interact` 依据页面选择 ViewModel 与断言 |
| **文件选择器**（打开 / 保存 / 选文件夹） | ✅ **已接入示例** | `IFileDialogService` + Win32 实现；`editor` 的 File ▸ Open / Save as 真实可弹（§10b.1） |
| **动画**（隐式过渡 + 等待动画 + 渲染变换） | ✅ | `VisualState` + `AnimationHost`；`LoadingSpinner` 四种等待动画；`Opacity`/`ScaleX`/`ScaleY`/`Rotation`/`TranslateX`/`TranslateY` 只作用于绘制（见 §10b.2） |
| **Visibility + 转换器** | ✅ | `Collapsed` 不占位不点击；4 个内置转换器；未知名字是加载错误（7 用例） |
| **浮层**（Popup / Flyout） | ✅ | `OverlayLayer` 挂在根节点、整树绘制后叠加、点外关闭、边缘翻转；8 用例 |
| **模态**（ContentDialog） | ✅ | 半透明遮罩 + 吞掉点外点击 + Esc 只映射到「取消」；`IsOpen`/`Result` 双向绑定；4 用例 |
| **菜单栏**（MenuBar / MenuFlyout / 二/三级子菜单） | ✅ | 数据驱动菜单模型、快捷键文本、禁用项、悬停切换、任意深度子菜单；7 用例 |
| **工具栏 + 溢出**（CommandBar / AppBarButton） | ✅ | 窗口变窄时尾部按钮收进「⋯」，不裁剪；3 用例 |
| **快捷键表**（`Ctrl+N/O/S/W`） | ✅ | `ParseAccelerator`/`FormatAccelerator` 同一字符串；焦点控件优先（R23）；2 用例 |
| **单选模型**（Selector 基类） | ✅ | `SelectedIndex`/`SelectedItem` 双向；`ListBox` 点击与键盘选中；7 用例 |
| **TabView**（多标签切换/关闭/新增） | ✅ | 数据驱动标签条、×关闭请求、+新增、脏标记；**`CloseRequested` 已改为 TwoWay 并做成边沿信号**，关闭真正能回到 ViewModel（§7.16） |

## 3. 产物

| 产物 | 作用 |
|---|---|
| `waml_basic.exe` / `waml_list.exe` / `waml_binding.exe` / `waml_theming.exe` / `waml_editor.exe` / `waml_usercontrol.exe` / `waml_charts.exe` / `waml_animation.exe` | 真实 Win32 窗口，可交互；`--selftest` 无窗口自检 |
| `waml_tests.exe` | 285 个单元/集成用例 |
| `waml_interact.exe` | 无窗口驱动真实输入（点击、键盘、切换、菜单、对话框） |
| `waml_snapshot.exe` | D2D 渲染 + 确定性校验 |
| `waml_probe.exe` | 资源与交付模式门禁 |
| `waml_bench.exe` | 性能基线 |

构建：`pwsh -File build.ps1 <target>`，target 见 README

---

# 第二部分：技术验证结论

验证方式：配套一个可运行 spike，对 8 条高风险假设（H1–H8）做实测。

## 4. 结论：Go

**8 条假设全部通过；实施过程中发现并修复 10 个真实缺陷**（见第六部分），其中多个属于「静默失败」类型——这类缺陷若留到集成期，排查成本极高。

| 指标 | 计划预算 | 实测 | 结论 |
|---|---|---|---|
| 解析+校验吞吐 | ≥ 10 MB/s | **45–53 MB/s** | 通过（5×） |
| 视图实例化 | ≤ 120 µs / 100 元素 | **68 µs / 100 节点** | 通过 |
| 绑定更新（OneWay） | ≤ 150 ns | **89–93 ns** | 通过 |
| 双向回写 | ≤ 250 ns | **111–123 ns** | 通过 |
| 布局（100 项列表） | ≤ 400 µs | **~102 µs** | 通过 |
| 100 项 DataTemplate 构建 | （无独立预算） | **~288 µs** | 可接受 |
| 软件光栅 1280×800 一帧 | ≤ 6 ms | **0.41 ms** | 通过 |
| 快照确定性 | 逐字节一致 | **两次渲染 SHA 相同** | 通过 |

**不建议**在 v0.5 提前引入 codegen（`wamlc`）：当前数据远未触及预算。

**范围调整（v0.11 已解除）**：原先「不虚拟化的 `ListBox` 在 ~500 项时接近交互可接受边界（100 项 288 µs，线性外推 500 项约 1.4 ms），文档需明确「≤ 500 项」上限」。0.11 实现了纵向、固定行高的窗口化（§7.29），有界高度的列表只实例化视口内的行，因此这个上限不再存在；无界高度的列表（放在 `ScrollViewer` 里）仍按全量实例化，行为与之前一致。

## 5. 逐条假设

### H1 手写 Lexer/Parser 覆盖子集，行列诊断可用 —— **通过**

- 语法覆盖：元素/属性/自闭合/属性元素/文本内容/CDATA/注释/处理指令/实体（含 `&#x1F600;`）/标记扩展（含嵌套与引号）/`{}` 转义。
- 诊断：15 类诊断码全部有正反例覆盖，行列号精确到**码点**（UTF-8 中文前面的属性正确报在第 22 列而非第 24 字节列）。
- 未知元素/属性/枚举/token/绑定参数/绑定路径**全部**给出「最接近的名字」（Levenshtein，含阈值）。
- 实际输出：
  ```text
  test.waml(2,3): error WAML0101: 'Buton' is not a known WAML element (did you mean 'Button'?)
  test.waml(1,12): error WAML0102: 'wui/TextBlock' has no property 'Txt' (did you mean 'Text'?)
  test.waml(1,1): error WAML0104: 'TextPrimry' is not a valid color or theme token (did you mean 'TextPrimary'?)
  ```

**发现的问题**：元素诊断原本锚定在 `<`（第 1 列），改为锚定标签名（第 2 列起），与编译器习惯一致。

### H2 类型注册表 + 属性描述符 + 槽位，实例化无字符串查找 —— **通过**

- `Widget` 的值存在 `std::vector<Value>`，按类型内密集槽位索引；绑定在附加时解析一次路径，运行期只持有 `IPropertySource*`。
- 实例化 12 节点 5.0 µs、40 节点 18.2 µs、145 节点 97 µs ≈ **0.67 µs/节点**。
- **无反射的代价已量化**：9 个控件共 69 个属性注册，平均 **7.7 行/控件**。这个样板量在 20–30 控件规模下（约 200 行）可接受，但建议 v0.6 引入聚合式 `PropList` 初始化。
- **多模块限制已被规避**：属性表按实例构建，不依赖全局字符串表，不存在静态初始化顺序与跨 DLL 重复属性对象问题。

### H3 按属性对象订阅的绑定 ≤ 150 ns/次 —— **通过**

- OneWay **89–93 ns**，TwoWay **111–123 ns**（含通知遍历 + 类型转换 + 槽位写入 + 失效标记）。
- 路径每跳订阅：`{Binding Child.Value}` 验证了「中间对象替换 → 重建尾部链 → 继续跟随」的完整语义。

### H4 四种绑定模式 + 回声抑制 —— **通过**

| 模式 | 初始化 | VM→View | View→VM |
|---|---|---|---|
| OneTime | ✔ | ✘ | ✘ |
| OneWay | ✔ | ✔ | ✘ |
| TwoWay | ✔ | ✔ | ✔ |
| OneWayToSource | ✘ | ✘ | ✔ |

- 默认模式由**目标属性描述符**声明（`TextBox.Text` 默认 TwoWay），避免「忘记写 Mode 就静默失效」。
- 回声抑制：`applying_` 标志 + 值相等短路；连续 100 次回写无栈溢出、最终值正确。
- `LostFocus` 触发器正确延迟回写。
- 生命周期：`bindings released when widget destroyed`（observers 1→0）、`source destroyed before view`（视图存活、保留最后值）、`item binding updates do not leak`（列表清空后 observers 归零）。

### H5 DataTemplate 实例化可承受 100 项 —— **通过**

- 100 项构建 **288 µs**（p99 374 µs），布局 **102 µs**，帧内合计约 0.39 ms。
- **发现严重缺陷**：列表所有行渲染同一份数据（见 §6.1）。已修复并加回归测试。

### H6 软件路径可产出确定性快照 —— **通过（用 D2D WIC 而非 WARP 交换链）**

- 采用 **D2D WIC 位图渲染目标**（`ID2D1RenderTarget` on `IWICBitmap`），无需窗口、无需显示器、无需 D3D 交换链；与 D3D11 路径共享「D2D/DWrite 绘制抽象」，验证的是同一套渲染代码。
- 两次独立渲染器实例、两次 `Paint`：**像素哈希完全相同**。
- PNG 经 WIC 解码回验 720×900 成功；不同主题产生不同哈希。
- **未验证**：D3D11 + DXGI 交换链的确定性。快照金样应固定 DPI 与字体（当前用系统 Segoe UI，跨机器字体版本可能不同）。

### H7 自绘引擎与 WAML 耦合面小 —— **通过**

- 控件**零** WAML 感知：只声明 `TypeInfo`（类型名、内容模型、属性表），实现 `Measure/Arrange/OnPaint/输入`。
- WAML 侧只做「解析 → 写槽位 / 建 Binding」，不含任何渲染代码。
- 证据：新增控件只需在 `Types.cpp` 加约 8 行注册 + 一个类。

### H8 诊断质量足够 —— **通过**

- 6 处「最接近名字」建议全部有用。
- 诊断可机器解析：`file(line,col): severity CODE: message`，格式稳定有断言。
- **发现缺口**：绑定路径运行期失败原本**完全静默**。已增加 `IBindingDiagnostics` + `BindingErrorCount()`，见 §6.2。

## 6. 性能实测

### 6.1 解析 + 校验

| 文档 | 字节 | median | p99 | 吞吐 |
|---|---|---|---|---|
| 1 区块 / 12 节点 | 650 | 21.1 µs | 37.7 µs | 30.8 MB/s |
| 5 区块 / 40 节点 | 2258 | 42.4 µs | 66.4 µs | 53.3 MB/s |
| 20 区块 / 145 节点 | 8288 | 175.2 µs | 239.6 µs | 47.3 MB/s |

小文档吞吐偏低是固定开销（建 `SourceMap`、注册表首查）占比高；均在预算内。

### 6.2 规模曲线（线性证据）

每节点 1 属性，排除属性数量影响：

| 节点数 | 字节 | 耗时 | ns/节点 |
|---|---|---|---|
| 50 | 1088 | 30.3 µs | 541 |
| 100 | 2138 | 59.7 µs | 563 |
| 200 | 4238 | 112.7 µs | 547 |
| 400 | 8438 | 237.0 µs | 584 |
| 800 | 16838 | 469.2 µs | 582 |

**线性**（ns/节点稳定在 541–584）。修复前同样输入为 1243 → 1817 → 3179 → 5921 → 11315 ns/节点，**超线性（约 O(n²)）**。

### 6.3 其它

| 项 | median | p99 |
|---|---|---|
| 实例化 12 / 40 / 145 节点 | 5.0 / 18.2 / 97.0 µs | 8.2 / 36.2 / 218.6 µs |
| 绑定 OneWay / TwoWay | 92.5 / 114.5 ns | — |
| 布局 12 / 40 / 145 节点 + 100 项列表 | 44.4 / 55.9 / 93.8 µs | 62.0 / 92.9 / 168.8 µs |
| 软件光栅 1280×800 | 409.4 µs | 608.0 µs |
| DataTemplate 100 项构建 | 287.7 µs | 374.3 µs |

---

# 第三部分：实施中修复的缺陷

这些是 spike 的核心价值：**在写正式实现前就踩到了会在集成期才暴露的坑。**

## 7.1 【严重】列表所有行渲染同一份数据

**现象**：`ListBox` 的 5 行全部显示同一 `Title`，`Index` 全部相同。

**根因**：`Widget::SetDataContext` 的顺序错误。

```cpp
// 错误顺序
dataContext_ = dc;
RebindAll();                                   // ← 触发 ListBox 重建项，
                                               //    新项各自 SetDataContext(item)
for (auto& c : children_) c->SetDataContext(dataContext_);  // ← 又把 item 覆盖成父级 VM
```

**修复**：
1. **先**把继承的 context 下推给子级（跳过拥有自有 context 的子级），**再**执行 `RebindAll()`；
2. 子级若 `ownsDataContext_`，父级不再覆盖——即「本地值优先」。

**回归测试**：`list: each item keeps its own data context`；`waml_interact.exe` 断言 `row1 title = 'Item 2'`。

**影响**：这是 MVVM 列表的**功能性缺陷**。若未在 spike 发现，会以「模板不生效」形式出现，表面症状是「绑定没反应」，排查成本高。

## 7.2 【中】绑定路径错误完全静默

**现象**：`{Binding Tittle}`（拼错）运行期什么都不发生：目标保留旧值，无日志，无计数。

**修复**：
- 新增 `IBindingDiagnostics`（`OnBindingError(scope, path, message)`）+ `SetBindingDiagnostics()`；
- 新增 `BindingErrorCount()` 进程级计数；
- 错误信息含路径、控件类型与建议（`'Tittle' not found (did you mean 'Title'?)`）。

**关联缺陷**：`SetSource` 原本在 `source_ == source` 时直接 return，导致「先用空 context 失败、再重设同一 context」无法恢复。改为「仅当已成功解析到 leaf 时才短路」。

## 7.3 【中】解析在大单行文档上退化为 O(n²)

**现象**：8288 字节文档 1180 µs（7 MB/s），而 2258 字节 112 µs（20 MB/s）——体积 3.7×，耗时 10.6×。

**根因**：`SourceMap::Locate(offset)` 为算列号从行首逐码点扫描；解析器对每个元素、每个属性都立即调用。单行文档行首固定为 0，每次都是 O(n)，总计 O(n²)。

**修复**：解析期只存**字节偏移**，行列改为**只在真正产出诊断时**计算。诊断不发生时开销为零。

**验证**：曲线恢复线性；解析吞吐 7 → 47 MB/s（6.7×）。

## 7.4 【低】COM 生命周期导致的二次渲染崩溃

**现象**：第一次渲染成功，创建**第二个**渲染器时访问违例（`0xC0000005`）。

**根因**：构造函数 `CoInitializeEx`、析构函数 `CoUninitialize` 成对调用；第二个实例构造时，第一个实例的 `ComPtr` 成员尚未析构，而 COM 已被拆掉。

**修复**：改为进程级一次性 `EnsureCom()`，不在析构时 `CoUninitialize`。

**规范**：COM 引用计数按**进程**初始化，不按对象成对调用。

## 7.5 【低】`#define DrawText` 与 `PaintCtx::DrawText` 冲突

`windows.h` 在 `UNICODE` 下把 `DrawText` 展开为 `DrawTextW`，导致后端实现无法 override 纯虚方法。修复：包含 `windows.h` 后 `#undef DrawText`。

**规范**：平台层头文件必须 `#undef` 这组文本/GDI 宏，并禁止把 `windows.h` 带进公共头。

## 7.6 【严重】高 DPI 下界面「完全点不动、无法输入」

**现象**（200% 缩放机器）：窗口能打开、界面能画出来，但**点击任何控件都没有反应，键盘也无法输入**。

**根因**：DIP 与物理像素混用，三处单位不一致：

| 位置 | 用的单位 | 后果 |
|---|---|---|
| `ID2D1HwndRenderTarget`（默认 dpi 0） | D2D 按**系统 DPI** 把 DIP 放大 2× 再绘制 | 画面被放大 2 倍 |
| `ForceLayout(Size{clientW, clientH})` | 物理**像素** | 布局按 1× 排，与实际画面差 2 倍 |
| `WM_LBUTTONDOWN` 的 `GET_X_LPARAM` | 物理**像素**，直接当 DIP 做命中测试 | 点击落在错误控件上 |

**为什么 selftest 没抓到（假阳性）**：原 selftest 用控件自己的 `Bounds()`（DIP）直接 `MAKELPARAM` 发消息，等于**用 DIP 当像素**；而当时布局也是按像素排的，两边「错得一致」，所以恰好命中。它验证的是「内部坐标自洽」，不是「真实输入路径」。

**修复**：
1. 引入显式比例 `g.scale = GetDpiForSystem() / 96`；
2. 布局一律用 **DIP**；
3. 所有输入坐标经 `ToDip(px)` 换算后再做命中测试；
4. 处理 `WM_DPICHANGED`（更新 scale、`SetDpi`、清空画刷/字体缓存）；
5. 窗口尺寸**按 DIP 指定**（420×560 DIP），否则 100% 下的 780×960 px 在 200% 下只有 390×480 DIP，布局被挤扁。

**selftest 加固**（防再假阳性）：
- 点击坐标改为 `ToPixels(dip)`，即**模拟真实用户**的像素坐标；
- 新增**反向探针**：点击 (4,4) 空白处必须**不**改变状态——若 DPI 映射错了，正向用例可能偶然通过，反向用例不会；
- 现在驱动 TextBox 聚焦 + `WM_CHAR` 输入、CheckBox 切换，覆盖「无法输入」类症状。

200% DPI 下输出：

```text
system dpi=192, scale=2.00
window client 830x1088, D2D hwnd target ok
button dip=(192,119) -> pixel=(420,268), client=830x1088
click at (420,268): count 0 -> 1
textbox at pixel (415,429): focused=yes vm.Name='hi'
checkbox at pixel (64,511): toggled=yes
negative probe (4,4): count stayed 1 = yes
SELFTEST OK
```

**固化为规则**：
1. **演示/自检工具必须用「物理像素输入 + DIP 布局」验证**，不能拿内部坐标回灌；
2. **`Layout` 与命中测试一律在 DIP 空间**，平台层负责像素↔DIP 换算，且必须在 `SetProcessDpiAwarenessContext` **之后**读取 DPI（否则拿到虚拟化的 96）；
3. 高 DPI 矩阵仍需补 100%/125%/150% 与跨显示器移动。

## 7.7 【中】示例 WAML 与 ViewModel 属性名不一致

`Gallery.waml` 里写 `IsChecked="{Binding ShowSuggestions}"`，而 VM 注册的是 `Enabled`。因为 §7.2 之前没有诊断出口，这个错误被静默吞掉——复选框根本不参与绑定。

现已统一。这也正是加 `IBindingDiagnostics` 的意义：**这类问题应当在开发期直接报错，而不是等到「点了没反应」**。

## 7.8 【严重】资源打包的三个静默失败

**7.8.1 Manifest 类型写成宏名 → DPI 感知静默失效**

`app.rc` 里原本写 `1 RT_MANIFEST "app.manifest"`。rc.exe 不认识 `RT_MANIFEST`（其值 24 需要 `winuser.h`），把未知标识符当成**字符串类型名**，资源以 `"RT_MANIFEST"` 存储。Windows 只认 `RT_MANIFEST(24)`，因此清单**完全没有生效**：

- 进程仍是 DPI-unaware → 200% 下窗口被系统位图拉伸（模糊）
- `GetDpiForSystem` 被虚拟化为 96，掩盖了 §7.6 的 DPI 缺陷
- 无任何错误输出

修复：`1  24  "app.manifest"`，注释写明「必须用数字」。这意味着 **§7.6 的 DPI 修复此前只生效了一半**——`SetProcessDpiAwarenessContext` 有效，但清单里的 PerMonitorV2 从未被应用。

**7.8.2 VERSIONINFO 漏了数字 id**

`VS_VERSION_INFO VERSIONINFO`（无前导 id）能编译通过，exe 也能运行，但 shell 的文件属性里**没有任何版本信息**。修复：`1 VERSIONINFO ...`。

（附带陷阱：写成 `1 VS_VERSION_INFO VERSIONINFO` 会让 rc.exe 把 `VS_VERSION_INFO` 当文件名去找，报 `RC2135 file not found: VERSIONINFO`。）

**7.8.3 读取版本号的方式**

用 `FindResource(RT_VERSION)` + 强转 `VS_FIXEDFILEINFO*` 会读到全 0（长度前缀与 32 位对齐使其不是裸结构体）。必须用 `GetFileVersionInfo` + `VerQueryValueW`。另外 `verrsrc.h` 对该结构只有前向声明，新版 SDK 已移除 `ver.h`，需要包含 `winver.h`。

**验证**：`waml_probe.exe` 把三条都变成断言——manifest 必须能从 `RT_MANIFEST(24)` 找到且非 0 字节、VERSIONINFO 版本号必须等于本次编译的宏、图标组必须存在。

```text
WAML_DOC/101: 2694 bytes      [ ok ]
RT_GROUP_ICON/201: 118 bytes  [ ok ]
RT_MANIFEST/1: 1568 bytes     [ ok ]
RT_VERSION size: 1964         [ ok ]
file version: 0.14.4.0         [ ok ]
RESOURCE LAYOUT OK
```

**规范**：
1. 资源类型一律用**数字常量**，不用宏名；
2. 打包必须有**门禁测试**，不能靠人打开文件属性确认——缺 `.res` 的 exe 照常运行；
3. 增加「嵌入内容 == 源文件」的逐字节比较，防止 `.res` 陈旧。

## 7.9 Debug 读文件 / Release 读资源

**实现**：编译期开关 `WUI_WAML_LOOSE_FILES`（仅 debug 配置定义），不在运行时猜路径。

| | Debug | Release |
|---|---|---|
| 来源 | `samples/<name>/<Name>.waml` | `WAML_DOC` RCDATA |
| 改界面 | 改文件重跑即可 | 需重新构建 |
| 诊断文件名 | 真实路径 | `res:#101` |
| 失败回退 | 回退到嵌入资源 | 无回退 |

**为什么用编译期开关**：运行时「有文件就用文件」会让发布版因为工作目录里恰好有个同名旧文件而**静默加载错误界面**。编译期开关把「这是开发版」变成二进制属性，不可能被环境误触发。仍保留运行时逃生口 `WUI_WAML_DIR`。

**路径解析**：从 exe 目录**逐级向上**搜索（最多 6 层），而不是固定两级。写死「exe 目录 + 父目录」会漏，症状是「debug 开关没生效」（实际回退到了资源）。

**验证**：同一份 WAML 从资源渲染与从文件渲染，输出 PNG 的 SHA-256 完全相同，证明打包没有改变内容。Release 的 exe 单独拷到空目录仍能完整运行。

## 7.10 【环境】SmartScreen 每次启动拦截

**现象**：本地编译、未签名、无 MOTW 的 exe 双击弹「Windows 已保护你的电脑」，而同机其他未签名 exe 从不提示。

**根因**：**由自动化/沙箱会话创建的可执行文件带有一条未解析 SID 的 ACL 项**，被 SmartScreen 判为可疑来源。

```
S-1-4-151873615-607647326   Allow   DeleteSubDirectoriesAndFiles, Write, Delete, Synchronize
```

**决定性证据**（同一二进制、不同创建者/目录）：

| 文件 | 创建方式 | ACL 含 `S-1-4-*` | 双击 |
|---|---|---|---|
| 用户普通构建的 exe | 手动 `cl.exe` | 否 | 正常启动 |
| `waml_demo.exe` | 自动化会话构建 | **是** | 每次拦截 |
| 同一 exe 的**逐字节副本** | 自动化会话复制 | **是（继承）** | **每次拦截** |

最后一行是关键：**同一份二进制**，原文件能启动、副本被拦截，唯一差异是 ACL。这否定了「代码/编译参数/签名/MOTW/清单」等所有内容层面的解释。

**判定**：`icacls 目标.exe | findstr /i "S-1-4"`，有输出即被标记。

**解决**：产物输出到自动化创建的目录之外（`WUI_OUT`），或在普通终端里构建/复制一次。

**教训**：本问题被误判了五轮，全部是「先假设、后验证」，没有做对照实验。正确做法是**第一步就做最小对照**——要么让用户手动构建一个 20 行的 Win32 程序，要么做「同一二进制换目录」的实验。

期间顺带修掉的真实问题（与拦截无关但本身正确）：
- 清单不应编进 `.rc`，应走 `/MANIFESTINPUT:`（否则链接器跳过 `trustInfo` 注入）。
- 路径解析需逐级向上，固定两级会漏。
- `%~dp0` 末尾反斜杠在 `/I"%SRC%"` 中会吞掉下个参数（`D8003`）。
- `/Fo"dir\"` 同样吞反斜杠，.obj 落到当前目录。

## 7.11 【严重】`auto` 列被判成 0 像素固定列

**现象**：`samples/list` 的列表项模板里，第三列（`auto`）内容完全不显示，整行右侧一片空白。页面无报错，绑定错误数为 0。

**原因**：`ColumnDefinitions="36,1*,auto"` 的解析器只认大写 `"Auto"`。小写 `"auto"` 走到 `else` 分支，被当成「固定 0 像素」，这一列宽度恒为 0，子元素被测量进 0 宽度区域，`desired.w` 自然也是 0。

**为什么难发现**：布局成功、绘制成功、绑定成功、测试全绿——只是内容少了一列。这正是「静默失败」的典型形态。

**修复**：解析改为大小写不敏感（统一转小写后匹配）。同时修正另一处相关问题：`auto` 轨道测量子元素时必须给**无约束宽度**，否则用当前 0 宽去量，轨道永远塌缩。

**教训**：枚举名/关键字的大小写必须宽容。若坚持精确匹配，至少要在无法识别时**报诊断**而不是退化成 0。

## 7.12 【中】跨行贴片与后续项重叠

**现象**：`VariableSizedWrapGrid` 里一个 `RowSpan="2"` 的贴片会把后面一项盖在同一个格子上。

**原因**：原实现用「推进游标」的方式排布——一项结束就把游标移到下一格。遇到跨行项时，游标只前进一列，下一行同列的位置已被这个跨行项占用，于是重叠。

**修复**：改为**占用网格**算法——维护一张布尔占位图，每项扫描找到第一个能放下的矩形。`Measure` 与 `Arrange` 共用同一个 `PlanCells()`，保证两次布局不会对位置产生分歧。

**验证**：新增测试断言「三段贴片：第 0 项在 (0,0)、跨行项在 (0,1) 高 2 行、第 2 项必须跳到 (0,2) 而不是重叠」。

## 7.13 【中】`TextBlock` 不支持自动换行

**现象**：`samples/list` 里所有说明文字都被截断成一行，超出部分消失。

**原因**：`TextBlock::Measure` 完全忽略 `available`，按内容定尺寸且不换行。短文本没问题，长段落必然溢出。

**修复**：新增 `TextWrapping` 属性（`NoWrap`/`Wrap`）。`Wrap` 时按词贪心折行，长单词按字符断开，显式 `\n` 保留；`Measure` 用行高 × 行数作为高度，`OnPaint` 逐行绘制。

**设计取舍**：默认 `NoWrap`，与改动前行为一致，不影响任何现有页面。

## 7.14 【严重】滚轮在页面空白处完全无效

**现象**：`samples/basic` 页面内容明显超出窗口，但滚轮只在把光标移到某个控件上时才起作用；移到卡片之间的缝隙或右侧留白就完全不动。用户报的是「滚轮不起作用」。

**原因**（两层，缺一不可）：

1. `Widget::HitTest` 在 `children_` 非空时**只返回子节点的命中结果**，自身永不参与。指针落在空白处 → 返回 `nullptr` → 宿主回退到根节点 `Page` → `Page::OnPointerWheel` 向父级冒泡，但 `Page` 没有父级 → 返回 `false` → 事件被丢弃。滚轮从来没到过 `ScrollViewer`。

2. `StackPanel::Measure` **没有调用 `ApplySizeConstraints()`**，显式 `Height`/`Width` 被完全忽略。这让排查更困难：`ScrollViewer` 的滚动范围取决于内容高度，而内容的声明高度不生效，`MaxScroll` 会算成 0，看起来又像「本来就没东西可滚」。

**修复**：

- `ScrollViewer` 增加 `HitTest` 覆写：先问子节点（保证按钮点击正常），没有命中且点在视口内就**认领**该点击。同时加视口边界检查——滚出可视区的内容不再可点，与绘制时的裁剪保持一致。
- `StackPanel` 补上 `ApplySizeConstraints()`。顺带审计全部 14 个 `Measure` 实现，发现 `CheckBox` 同样遗漏，一并修复。

**教训**：`HitTest` 的「有子节点就不认领自己」是个危险的默认值——容器只要没铺满就会被指针事件穿透。凡是需要接收事件（滚轮、拖拽、背景点击）的容器，都应显式覆写 `HitTest`。另外，「显式尺寸不生效」会让滚动类问题伪装成布局问题，两者需要分开验证。

**测试**：新增 3 个用例锁定——空白处滚轮能滚动、视口外内容不可点、以及沿视口四角探测点全部能触发滚动（模拟宿主 `WM_MOUSEWHEEL` 的真实路径）。

**后续（同一问题的第二层，见 §7.15）**：滚轮生效后暴露出更根本的缺陷——滚动位置从未影响绘制。

---

## 7.15 【严重】滚动只动滚动条，内容不动

**现象**：滚轮修好之后（§7.14），滚动条滑块会移动、`ScrollOffset()` 也返回正确值，但界面上的内容纹丝不动。用户描述是「滚动条动了，界面没有滚动，下方的东西没上来」。

**原因**：滚动位置从未进入绘制路径。`ScrollViewer::OnPaint` 给子节点设了 `paintOffset_`，然后立刻恢复，而 `Widget::PaintTree` **根本不读 `paintOffset_`** —— 这个字段被写入后从未被消费。滚动条之所以会动，是因为滑块位置直接从 `offset_` 算出来；内容之所以不动，是因为绘制只用 `bounds_`。

**为什么前一个测试没抓到**：之前的断言只检查 `ScrollOffset() > 0`，而这个数值一直是正确的。**只验证状态、不验证像素**，是这个 bug 能活下来的根本原因。

**修复**：

1. `PaintCtx` 没有坐标变换栈，每个控件又都从自己的 `bounds_` 绘制，所以唯一的办法是在绘制期间平移 rect。新增 `PaintTreeAt(ctx, palette, shift)`，进入时 `bounds_ += shift`，退出时恢复——**绝不能让偏移留在 `bounds_` 里**，那是布局几何，会污染后续 `Arrange`。

2. shift 必须**沿整棵子树累加下传**。`bounds_` 是绝对坐标，只平移直接子节点的话，孙节点仍停在原地——这正是「面板动了、面板里的东西没动」的直接原因。

3. 引入 `Widget::PaintChildrenAt` 作为虚钩子：`PaintTreeAt` 在 `OnPaint` 之后调用它，`ScrollViewer` 覆写它以加上 `-offset_` 并 `PushClip`。**子节点不能在自己的 `OnPaint` 里画**，否则会被画两次（一次带偏移、一次不带），这也是第一版修复失败的另一个原因。

4. `HitTest` 相应对称：把屏幕坐标 + `offset_` 还原到内容空间，再向下传递。

**教训**：

- **验证要看到像素**。新增的测试直接比较两个滚动位置下 `SoftwareRasterizer` 的哈希，而不是读 `ScrollOffset()`。哈希不同才证明画面真的变了。
- **画与点必须用同一套坐标约定**。`PaintChildrenAt` 下传偏移、`HitTest` 回收偏移，两者必须严格对称，否则会出现「看得到点不到」或「点得到看不到」。
- 顺带给 `waml_snapshot` 加了滚动参数（第 5 个 argv），可以渲染任意滚动位置的画面，肉眼确认。

---

## 7.16 【严重】点击标签的 × 什么都不发生（关闭功能完全失效）

**现象**：`TabView` 的 × 能正常画出来、能正常命中（点上去也不切换标签），但**标签永远不消失**。切换和 `+` 新增都正常，只有关闭死掉。用户报的原话是「多标签切换、关闭、新建这些也没有」。

**根因有两层，第二层决定了第一层的修复方式**：

1. **属性声明成 `OneWay`**。`CloseRequested` 的语义是「控件通知 ViewModel：用户要求关掉第 N 个」，于是很自然地写成「只由控件发布」。但在本框架里 **`OneWay` 绑定会忽略目标侧发起的槽位变化** —— `Binding::OnSlotChanged` 只在 `TwoWay`/`OneWayToSource` 时回写源。所以 × 把值写进槽位后，**没有任何监听者读它**，请求凭空消失。

2. **改 `TwoWay` 之后仍然只关一次**。`ObservableProperty::Set` 在值相等时不通知；连点同一个标签的 × 第二次会写入同样的索引 → 不通知 → 又失效。

**修复**：

- 把 `CloseRequested` 声明为 **`TwoWay`**，并在属性注册处写清楚理由：它是控件的**回写通道**，和 `SelectedIndex` 同一性质，不是「只读的输出属性」。
- 发布时做成**边沿信号**：先写索引，再写回 `-1`。ViewModel 的契约变成「只处理 ≥ 0 的值，忽略复位」。复位由控件负责，而不是要求每个 ViewModel 记得清空 —— 否则每个示例都得自己实现一遍。
- 新增测试「关闭 ⇒ 提示 ⇒ 取消 ⇒ 标签保留」的完整驱动（`waml_interact` 第 6–8 项）。

**教训**：

- **`OneWay` 不是「单向」而是「忽略目标写入」**。凡是控件主动产出、ViewModel 消费的属性，必须 `TwoWay`。这一条应当写进属性注册的默认值讨论里：默认 `OneWay` 对「显示」类属性是对的，对「事件」类属性必然静默失效。
- **同一索引重复触发**是事件型属性的通病。值相等的短路优化会把第二次事件吃掉，而「第一次能关、第二次关不掉」这种症状最难被当成一个 bug 报告。
- 这个缺陷和 §7.2（绑定路径拼错静默）是同一族：**没有可观测出口的状态变化等于没发生**。

---

## 7.17 【严重】菜单打开就崩溃（返回 `const&` 绑到临时）

**现象**：带 `MenuBar` 的页面一进入 `Measure` 就访问违例（`0xC0000005`），而且**位置漂移**：有时在实例化、有时在布局、有时在绘制，同一个二进制跑三次有两次正常。这种不稳定最容易误判成内存破坏或线程问题。

**根因**：`MenuBarItem::MenuTitle()` 声明为 `virtual const std::wstring&`，而实现是 `return Title();`，`Title()` 返回**按值**的 `std::wstring`（它从属性槽解码出来）。于是返回的是一个绑定到临时量的引用，**表达式结束即悬空**。

它之所以「有时能跑」：悬空的 `std::wstring` 读的是刚释放的栈/堆内存，通常还残留着正确内容。测量一次侥幸读对；下一次被别的调用覆盖就变成垃圾指针 → 崩溃。

**修复**：接口改为**按值返回** `std::wstring`。标题通常只有几个字符，拷贝成本可以忽略；而「引用一个可能不存在的对象」是不可接受的。

**教训**：

- **不要把 `const &` 作为「省一次拷贝」的默认选择**。当被引用的值需要计算、解码或解码后再转换时，返回引用几乎必然悬空。`const&` 只适合「访问已存在的成员」。
- **崩溃位置漂移 = 读未初始化/已释放内存**，而不是「逻辑分支不同」。遇到这种症状应当先怀疑生命周期，而不是先怀疑并发。
- 这类缺陷 `--selftest` 也能抓到一半：它在崩溃前可能只跑一轮布局。所以示例的验证必须要求**多次布局 + 一次真实绘制**，`waml_interact` 的每一项都比对状态。

---

## 7.18 【中】浮层关闭时把自己删掉（use-after-free）

**现象**：点中菜单项后命令确实执行了，但随后崩溃；有时不崩，表现为下一次打开菜单异常。

**根因**：菜单项的点击链路是「层自己的 `OnPointerDown` → `Activate()` → `Close()` → 回调 → 拥有者 `reset()` 掉这个层」。**对象在自己的成员函数栈帧上被销毁**，返回时 `this` 已经无效。

**修复**：引入 `RetireLayer()`。关闭只把层**移交**给 `retiredLayer_`，真正释放推迟到下一次打开（或销毁）。代价是多留一帧的内存，换掉一整类悬空指针。

**教训**：**「回调里删自己」必须显式设计**。任何「拥有者通过回调得知子对象完成」的接口，都要问一句「回调期间子对象还活着吗」。推迟释放是最简单可靠的答案。

---

## 7.19 【中】`Border` 的 `BorderThickness` 只能是数字

**现象**：状态栏要「只要上边框」，写 `BorderThickness="0,1,0,0"` 直接编译失败：`'0,1,0,0' is not a valid number`。

**根因**：这个属性注册成 `VType::Number`，只能表达四边等宽。而单边分割线是**最普通的界面需求**（状态栏、工具栏、卡片分隔）。顺带修掉的相关问题：`Border` 之前**不把边框算进尺寸**，有边框的卡片会把自己的内容裁掉 1px。

**修复**：改为 `VType::Thickness`；四边分别绘制（`PaintCtx` 没有单边描边原语，用细长填充矩形即可）；`Measure`/`Arrange` 把边框厚度算进 chrome，和 padding 同等对待。

**教训**：**属性类型的选择就是能力边界**。一个「数字」看起来够用，但只要有一个调用方需要不对称值，它就必须是 Thickness。注册属性时应当问「四边会不会不同」——对 `Margin`/`Padding` 我们都答对了，对 `BorderThickness` 答错了。

---

## 7.20 【中】星号行里的 `TextBox` 被撑到 999927 像素高

**现象**：`editor` 的编辑区看起来是空的。文档文本绑定正确（槽位里有内容）、控件边界正确（`bounds` 有值），但屏幕上什么都没有。

**根因**（两层）：

1. `Grid` 给星号行的子元素下发**无界高度**（`1e6` 作为「无限」哨兵）。
2. `TextBox::Measure` 把这个高度**当真**，于是 `desired_.h = 999927`，再被 `Arrange` 一字不差地接受。文本从顶部开始绘制，第一行画在框内、其余全部在窗口之外 —— 视觉上就是「空白编辑区里有字但看不见」。

**修复**：无界高度是「你想多高都行」，不是「你有一百万像素」。`TextBox` 遇到 ≥ `1e6` 的高度约束时不再采纳，而是用自己的自然高度（一行）；显式 `Height` 与 `MinHeight` 仍然生效。同时把 `TextBox` 改成支持多行渲染（显式换行 + 按宽度折行 + 超出底部裁剪），否则编辑器里的长文档仍然只能看到第一行。

**教训**：**哨兵值必须在一处被识别，在其余所有地方被拒绝**。`1e6` 这个约定在 `ScrollViewer`/`Grid`/`Canvas` 里各写了一遍，`TextBox` 就是漏掉的那一个。正确的做法是把它变成一个具名常量或一次适配（`ClampUnbounded()`），而不是让每个 `Measure` 都自己判断。

---

## 7.21 【低】`TextBox` 不填满交给它的宽度

**现象**：编辑区里的输入框没有铺满卡片，右侧留出一大片空白。

**根因**：`Measure` 用**文本宽度**作为期望宽度（`max(160, textWidth)`），完全忽略 `available.w`。

**修复**：把 `available.w` 作为期望宽度（有界时）。

**教训**：和 §7.19 同类——**「内容尺寸」与「分配尺寸」是两个问题**。单行输入框应当拉满列宽，多行文本块应当按内容收缩；两者默认行为不同，不能一个 `Measure` 通吃。

## 7.22 【严重】触发器全部失效，因为样式定义比控件树先死

**现象**：`<Trigger>` 的测试里 `ActiveCount()` 返回 1，证明「触发器认为自己激活了」，但被它设置的属性**一个字都没变**。所有开销都正确、所有状态都正确，效果是零。

**根因**（生命周期，不是逻辑）：

`StyleTriggerHost` 的每个状态持有 `const StyleTrigger*`，指向 `CompiledDocument::styles` 里的 `StyleDesc::triggers`。而实际用法是：

```cpp
auto doc = CompileWaml(...);           // unique_ptr<CompiledDocument>
WidgetPtr root = doc->Instantiate(...); // 树建立
// doc 在函数返回时销毁 —— 但 root 还要用很久
```

文档一销毁，宿主指向的是已释放内存。`triggers[i].setters.size()` 读出来是 0（该内存已被别的分配覆盖），于是 `Activate` 的循环执行零次、`active` 置真、什么都没写。

**为什么极难发现**：

1. **状态变量在宿主自己的内存里**，不受影响，所以 `ActiveCount()` 一直是对的；
2. `setters` 为空时循环自然零次，没有崩溃、没有越界、没有任何异常信号；
3. 症状是「什么都没发生」，而这与「触发器语法没生效」几乎无法区分。

**修复**：宿主自己持有 `shared_ptr<const std::vector<std::shared_ptr<StyleDesc>>>`（`NodeDesc` 也携带同一份），生命周期由引用计数保证，与文档无关。

**教训**：

- **解析期的数据结构被运行期对象引用时，必须有共享所有权**。写下 `const X*` 的瞬间就要问：「X 的所有者是谁？它比我活得久吗？」
- **自省接口会骗人**。`ActiveCount()` 这种「我是否激活」的断言让人以为逻辑没问题，因为它测的是宿主自己的状态。断言要落在**效果**上：属性值变了没有。
- **这个 bug 只能被真实使用模式抓到**。它需要「文档释放、树存活」——而这正是 `waml_interact` 和所有示例的做法。纯单元测试如果一直持有 `doc`，会永远看不见它。

## 7.23 【中】`FallbackValue` 与 `LostFocus` 都是「解析了但没人用」

**现象**：写 `samples/binding` 时，两条本该演示框架能力的语句都毫无反应：`{Binding Missing, FallbackValue='…'}` 仍然显示旧值并计一次绑定错误；`UpdateSourceTrigger=LostFocus` 的输入框在失焦后**永远不回写**。

**根因**（两处各自独立，但形状相同）：

1. `FallbackValue` 被解析进 `BindingExpr::fallback`，但 `Parser::InstantiateNode` 拷贝 `BindingDesc` 时漏掉了这两个字段，`Binding` 也从未读过它们。语法合法、诊断为零、效果为零。
2. `Binding::Flush()` 早就实现了延迟回写，但全仓库**没有任何调用者**。`TextBox` 失焦走 `Widget::SetFocused(false)`，那里只改焦点标记、发重绘，不碰绑定。

**修复**：

- `BindingDesc` 增加 `hasFallback`/`fallback`，实例化时拷贝；`Binding::ResolveChain` 的所有失败分支（空 context、空路径、属性缺失、中间对象为空、转换失败）先尝试 `ApplyFallback`。**声明了 fallback 就不再计入 `BindingErrorCount`**——作者已经明确说了「路径可能不存在」，一个故意演示 fallback 的页面不应因此过不了宿主的零错误自检；日志仍然打印。
- `Widget::FlushBindings()` 遍历自己的绑定调用 `Flush()`，由 `Widget::SetFocused(false)` 触发。放在控件层而不是宿主层，是因为「失焦」对键盘焦点、点击切换、`Enter` 提交都是同一件事，宿主不该逐个补。

**教训**：

- **「解析成功」不等于「接通」**。两个功能都有字段、有 API、有注释，唯一缺的是一条赋值和一个调用点。这类断链不会被语法测试发现，只能由**使用它的页面**发现——所以示例不是文档，是验收。
- 写功能时应当顺手写一条**效果断言**（值变了没有），而不是只断言「解析出了字段」。`FallbackValue` 的测试此前不存在，`LostFocus` 的测试只验证了「延迟」，没有验证「最终会写」。
- 延迟写回这类机制必须绑定到**一个真实事件**上。`Flush()` 本身没有错，错在它没有主人。

## 7.24 显式尺寸吃掉自己的 margin，控件在布局里存在但在屏幕上消失

**现象**：`<ProgressBar Value="0.45" Height="6" Margin="0,6,0,10"/>` 在页面上**完全看不见**，但布局里确实占着一行 6 像素的位置（下面的元素被正常推开）。

**根因**：`desired_` 的约定是「内容尺寸 + margin」，所有 `Measure()` 都按这个写。但 `ApplySizeConstraints` 在**显式尺寸**路径上直接覆盖 `desired_`：

```cpp
if (explicitSize > 0) v = explicitSize;   // margin 被一起覆盖掉了
```

于是期望高度变成 6，而控件绘制时又用 `bounds_.h - margin.V()` 算内容区：`6 - 16 = -10`。绘制矩形高度为负，`OnPaint` 里 `if (box.h <= 0) return;` 直接返回——**一个像素都不画，也不报错**。

**为什么难发现**：

- 布局是正确的：`DesiredSize` 报 400x6，`Arrange` 给的也是 400x6，任何布局断言都会通过；
- 没有崩溃、没有越界、没有诊断码，症状就是「什么都没画」；
- 单元测试如果只断言 `DesiredSize`，会一路绿灯。真正抓到它的是**快照截图**——人眼一看就问「进度条呢」。

**修复**：显式尺寸按「内容尺寸」处理，把 margin 加回去，与所有 `Measure()` 的约定一致。

**教训**：

- **两条代码路径必须用同一个约定**。`Measure()` 说「含 margin」，`ApplySizeConstraints` 说「不含」，两者都"对"，合起来就产生负数。
- **负尺寸要钳制，但钳制会把 bug 变成静默**。`std::max(0.0f, ...)` 让绘制安全返回，同时抹掉了"这里算错了"的信号。如果当时断言 `box.h > 0`，问题会在第一帧就暴露。
- **快照是布局单测覆盖不到的**。`DesiredSize` 对、`Bounds` 对、`OpCount` 甚至是 0（而不是错），只有像素能说明问题。

---

## 7.25 【中】浮层关闭后 `ownLayer_` 不复位，控件从此打不开

**现象**：`ComboBox` 第一次点开列表、选中一行都正常；**再点就毫无反应**。`Flyout` 同理。

**根因**：控件用 `ownLayer_` 这个布尔记住"浮层是我开的"，`Open()` 开头 `if (ownLayer_) return;` 防止重入。但关闭走的是**三条不同路径**：

1. 控件自己调 `Close()` —— 会清 `ownLayer_`
2. 浮层因点外/`Esc` 自行关闭 —— `onClosed` 回调清 `ownLayer_`
3. **选中一行时，业务代码直接写 `IsOpen=false` 槽位** —— 这条路径**谁也没清 `ownLayer_`**

于是布尔永远停在 true，`Open()` 每次都在第一行返回。

**修复**：把三条路径收敛到 `OnSlotChanged` 里的 `IsOpen` 分支——它是所有关闭方式唯一的共同终点，`ownLayer_` 在那里统一维护。

**教训**：

- **一个状态若有 N 条关闭路径，就必须有 1 个收口点**。这里每条路径都"自己记得清理"，而事实是漏了一条。
- 症状极具误导性：交互测试的分步断言全绿（打开 ✓、选中 ✓、值回写 ✓、关闭 ✓），只有一个"**再开一次**"的断言能抓到它。这是为什么 `waml_interact` 值得为每个控件多走一步。
- 修法不是补第三个 `ownLayer_ = false`，而是把它挪到唯一必经的位置——补丁式修复会让第四条路径重复同样的错误。

---

## 7.26 【重要】加了动画之后，快照不再是确定性的

**现象**：给按钮加了悬停过渡后，`waml_snapshot` 的 light pass 报 `deterministic=NO`，而 dark pass 正常。测试全绿、交互全绿，只有快照门禁变红。

**根因**：快照工具为了防回归，会用**两个独立的渲染器把同一页面各渲一遍**，要求两次像素哈希完全一致。动画一引入，这个前提就被打破了：两次渲染之间动画仍在推进，第二遍拍到的是过渡中的另一帧。

更隐蔽的是"哪个 pass 会红"看起来随机：它取决于该主题下哪些控件恰好有在跑的过渡。

**修复**：快照是**静止帧**，所以渲染前必须让画面稳定下来——`AnimationHost::ResetAll()` 清掉上一轮的残留，然后用固定步长把当前过渡跑完，再排版、渲染。

**教训**：

- **动画与"可重复"天然冲突**，任何快照/截图/像素测试都会第一时间撞上它。这不是"以后再说"的问题，而是引入动画那一轮就必须解决的配套项。
- **修复要选固定步长而不是"一次跳到底"**。一次大 `dt` 也能到终点，但那是靠钳制侥幸；固定步长让"稳定下来"这件事本身也是确定性的。
- **测试的绿不代表门禁的绿**。205 个单元测试和 18 组交互全过，只有快照这一个环节能发现"同一个页面渲染两次不一样"。三道门禁各管一类风险，缺一道就会漏。

## 7.27 【中】"缓冲区为空才同步"：外部写入对控件不可见

**现象**：`AutoSuggestBox` 单独测全绿，但放进示例页（`Text` 走 TwoWay 绑定）后，**清空模型再输入会拼出 `Seoullo` 这种用户从未输入过的字符串**。

**根因**：

```cpp
if (editing_.empty()) editing_ = Get<std::wstring>(SlotOf("Text"));
```

这个"省事"的写法把两种不同情况混成了一个：

1. 缓冲区**从未初始化**
2. 缓冲区**有旧内容，但槽位被外部改过**

第二种情况下它不重新同步，于是屏幕上的字已经变了（槽位是新的），下一次按键却接在**旧缓冲**后面。

**为什么单独测不到**：单测从干净实例开始，第一条分支总是走"未初始化"，`editing_` 必然等于槽位。只有"先有内容 → 外部清空 → 再输入"这个序列才暴露。

**修复**：每次按键都从槽位重读。代价是一次 `Get<std::wstring>`，收益是槽位成为唯一真源。

**教训**：

- **"为空就初始化"是缓存失效逻辑里最危险的形状**。它把"缺省"和"脏"当成同一件事，而缓存系统里这两者必须分开判断。
- 一个控件只要持有跨事件的缓冲，就必须明确回答：**谁是真源**。这里答案是槽位；凡是偏离它的读取都要有理由。
- 这条缺陷和 §7.25、§7.26 是同一类：**状态在多处各自维护**。三次都是把状态收敛到单一位置才修掉。


## 7.28 【中】组字提交把模型里的文本吃掉了

**现象**：IME 测试里 `commit` 之后值变成了 `Hello, WAML! 中文`，而槽位原本是 `from-vm`——**用户输入的整段旧文本被一段毫不相干的字符串替换了**。

**根因**：`CommitComposition` 复用了 `editing_` 缓冲，而加载条件又是熟悉的那一行：

```cpp
if (editing_.empty()) editing_ = Get<std::wstring>(SlotOf("Text"));
```

`editing_` 里还留着上次按键时的内容（`"Hello, WAML! "`），槽位却已被绑定改成 `from-vm`。于是提交把 IME 结果接在了**陈旧缓冲**后面，再写回槽位。

**这和 §7.27 是同一个缺陷**，只是发生在另一个入口。当时只修了 `AutoSuggestBox::OnChar`，没有意识到 `TextBox` 里同样的写法还有三处（`OnChar`、`OnKeyDown`、`CommitComposition`）。IME 这一轮把第三处暴露了出来。

**修复**：三处全部改为每次从槽位重读。槽位是唯一真源。

**教训**：

- **修一个缺陷时要搜同类写法**，而不是只修报错的那一处。§7.27 当时的修复范围太窄，代价是同一个 bug 以新入口又出现一次。
- **新功能会点亮旧代码的暗角**。IME 之前没有任何路径会在"缓冲非空且槽位被外部改过"时提交，所以这个分支从没被执行过；IME 带来了这种时序。
- 断言要落在**最终值**上。`[I2]` 若只检查"长度变长了"就会通过；检查 `after == before + 确认字符` 才抓住了它。

## 7.29 列表虚拟化：三个「看起来对」的错法

v0.11 给 `ListBox` 加了纵向、固定行高的窗口化。实现过程中撞到的三个问题都不是崩溃，而是**数字对、画面也对、就是含义不对**，属于本项目最反复出现的那一类。

**7.29.1 视口高度被父面板改写，`Height` 形同虚设**

第一版 `Arrange` 直接采用 `finalRect` 的高度。放进 `ScrollViewer` 的 `StackPanel` 里时，父面板给的是它算出来的槽位高度，于是 `Height="260"` 得到了一个更高的矩形：`MaxScroll` 少算了差值，窗口多实现了行，而页面上一切正常。测试先抓到的是 `MaxScroll` 差 500 而不是「少了 500 高度」——**数字错得很小，像是精度问题**。

修复：`Arrange` 里，虚拟化状态下显式 `Height` 就是视口高度，父面板给得更高也不采纳（`ScrollViewer` 早就是这么做的，理由相同）。教训是**「我声明的高度」与「父面板给我的高度」是两件事**，前者是意图，后者是空间，只有明确要求拉伸时才相等。

**7.29.2 `ItemWidgetAt(i)` 的 `i` 是什么**

原实现里它直接索引 `itemWidgets_`，窗口化之后这个向量的 0 号是「第 realizedFirst_ 行」。于是 `ItemWidgetAt(1)` 在滚到第 500 行时会返回第 501 行，而所有既有调用方（`interact` 的断言、`Tests` 的列表用例）写的都是**模型下标**。改用模型下标换算，窗口外的返回空。这个改动让「返回空」第一次成为合法答案，所以调用方必须知道自己问的是什么——见 `Controls.h` 的契约注释。

**7.29.3 摘要标签读到了过期的另一半**

`samples/list` 第 8 节把控件发布的四个值印在页面上。第一版 ViewModel 只订阅了 `RealizedCount` 与 `FirstVisibleIndex`，忘了 `IsVirtualized`，截图于是显示：

```
model = 1000 rows · realized widgets = 12 · virtualized = no (no bounded height)
```

两句话来自同一个控件，互相矛盾。原因很直接：`RealizedCount` 到达时刷新标签，那时 `IsVirtualized` 还是旧值；等 `IsVirtualized` 自己到达时没有人再刷新。**这比不显示更糟——它看起来像证据。**

修复是把 `IsVirtualized` 也加进订阅列表。真正的教训是：**只要一个标签由多个来源拼成，就必须订阅全部来源**，而不是订阅「看起来会变的那几个」。

**验证**：8 个单元用例（覆盖窗口、滚动对齐、选中跨窗口、End 到模型末项、滚动后点击、绑定释放、无界高度不虚拟化、四属性发布）+ `interact` 的 14 条断言 + 双主题快照确定性。

---

## 7.30 图表：五个「画出来了」但都不对

图表功能的难点不在画线，而在**所有错误都长得像成功**。下面五个都是渲染正常、没有崩溃、断言能过，但语义是错的。

**7.30.1 一条格式串同时扮演两个角色**

```cpp
std::swprintf(buf, size, decimals > 0 ? L"%.*f" : L"%.0f", decimals, value);
```

`%.*f` 要两个变参（精度 + 值），`%.0f` 只要一个。`decimals == 0` 时格式串说「一个变参」，实参却给了两个——`value` 被当成下一个格式说明符去读。

**现象**：页面上 `drawn 0 of 10000000`、`generated 0 points`、`12 categories · 0 bars` 全是 0，而图表本身画得好好的。三次不同位置的「0」，同一个根因。

**教训**：格式串是**调用约定的一部分**，不是值。用三元运算符在两条格式串之间选，就必须同时选中匹配的实参列表。`/W4` 不会报这个（变参函数不做检查）。

**7.30.2 池化返回值被两次调用别名**

`Downsampled()` 一开始返回 `const std::vector<ChartPoint>&`（内部缓存）。看起来省一次分配，实际上第二次用不同预算调用时**原地重算同一块内存**，先前拿到引用的调用方看到的内容随之改变。测试里「细粒度视图应该比粗粒度大」直接失败——两个变量指向同一块。

**修复**：返回 `shared_ptr<const vector>`，每个 key 一份独立分配，由缓存摊薄。

**教训**：**返回内部缓冲区的引用 = 让调用方替你管生命周期**。「省一次分配」在这里换来了一个只有「同时持有两个视图」才会暴露的缺陷，而那个场景恰恰是这个 API 的正常用法。

**7.30.3 计数在错误的时机发布**

`DrawnPoints` 由控件发布给页面显示。第一版在 `Chart::OnPaint` 里发布——但图表是一个**子控件**，在 `OnPaint` 返回之后才绘制。于是发布的是**上一帧**的值，首帧永远是 0。

改成在 `PaintChildrenAt` 里（子控件绘制之后）发布，快照门禁立刻报 `deterministic=NO`：两次渲染之间的文字内容不同，因为**哪一帧被采样**不确定。

**最终修复**：计数只依赖「预算 + 数据」，两者在**布局期**就已知，所以放到 `ChartPlot::Fit()` 里算、`Chart::Arrange` 里发布。这样无论在布局后读还是绘制后读，值都一样。

**教训**：「什么时候能算出这个数」和「什么时候看起来合适发布」是两件事。选后者会让确定性测试变得随机——而随机性只在门禁里显形。

**7.30.4 `VType::Enum` 不是 `VType::Number`**

```cpp
value.type == VType::Number ? ... : /* 默认值 */
```

`EnumProp` 注册的槽位是 `VType::Enum`。这行代码让 `Downsample="None"` **静默变成默认值 LTTB**——降采样关不掉，而页面上「Downsampling OFF」的按钮看起来是生效的。

**教训**：类型判断用错分支时，代码不报错、不崩溃，只是永远走 else。三处枚举读取现在共用一个 `EnumSlotValue()` 助手。

**7.30.5 墙钟时间进了快照**

`PointsLabel` 里写了「generated in 154.2 ms」。快照门禁捕获：同一页面渲染两次哈希不同。

**教训**：**任何会被截图的东西都不能含未固定的测量值**。这条和 §7.26（动画破坏确定性）是同一类；不同的是动画还能靠 `ResetAll` 稳下来，墙钟时间没有这个选项，只能不进产物。测得的数字属于 benchmark，不属于截图。

**验证**：10 个单元用例（端点/顺序/尖峰保留/降采样确实减少工作量/边界退化/刻度 nice 数/缓存键/受控绘制量/柱状图数据/种类区分）+ `interact` 的 21 条断言（含真实帧率测量）+ 双主题快照确定性。

**7.30.6 缓存的绝对坐标让图表脱离页面**

`ChartPlot` 在 `Arrange` 时缓存了 `plot_`（绝对矩形），绘制时直接用它算每个像素位置。框架的滚动实现是「绘制期间临时平移 `bounds_`，并把位移向下传递」——于是页面里其他所有东西都会移动，**只有图表留在原地**。

**现象**：滚轮上下滚动时，卡片、文字、按钮都跟着走，图表固定在窗口某个位置不动，视觉上像浮在上面。

**这个缺陷能活过门禁，是因为测试视口恰好不需要滚动**。`interact` 用 1500 px 高，整页放得下，`maxScroll` 为 0，滚动测试在没有滚任何东西的情况下「通过」了。

**修复**：绘制路径一律从当前的 `bounds_` 推导区域（`PlotRectFrom(bounds_)`），缓存值只用于布局期的尺寸。同时把 interact 的滚动测试改成 700 px 短视口 + **像素级比较**（`237218/504000` 个像素不同才算滚动真的发生了）——比较 `OpCount` 或 bounds 都会让这个缺陷继续通过。

**教训**：门禁测的是「我断言的东西」，不是「用户看到的东西」。一个在不需要滚动的布局下测滚动的用例，测的是布局。

**7.30.7 两种源类型共用一个绑定槽时，`dynamic_cast` 失败被当成「没有数据」**

`Chart` 有 `Series` 和 `Stream` 两个槽，但页面自然只会写 `Series="{Binding ...}"`。第一版在 `Series` 分支里 `dynamic_pointer_cast<ChartSeries>`，绑定值是 `ChartStream` 时转换失败返回 null，于是两个都没设——图表渲染成空网格，标题却写着「live」。

**修复**：`Series` 槽同时接受两种源，按实际类型分派；并在构造函数末尾**回放**一次所有已绑定的槽（绑定可能在这个构造函数跑完之前就写入了，那时 `plot_` 还是 null，写入被静默丢弃且不会重试）。

**教训**：`dynamic_cast` 失败后 `if (ptr)` 静默跳过，是「看起来在工作」的最短路径。绑定的时序同理——写入被丢弃时不会有人告诉你。

**7.30.8 一个需要别人配合的功能，等于一个没实现的功能**

`ShowFps` 的帧率要靠 `ChartPlot::TickFrame(dt)` 累加。这个方法存在、有测试、注释写着「宿主每帧调用」——但**从来没有被调用过**：示例 VM 里有个 `AttachChart()` 负责接线，而 `AttachChart()` 也没人调用。于是 `fps_` 永远是 0，叠加层因为显示条件是 `fps_ > 0` 而永远不画。

**测试为什么是绿的**：它自己手动调 `TickFrame(1/60)` 20 次，然后断言 `Fps() > 0`。测的是「TickFrame 能累加」，而缺陷是「没人调用 TickFrame」。**测试精确地绕过了缺陷**。

**修复**：`ChartPlot` 在 `OnPaint` 里直接记录自己两次绘制的间隔（`lastPaintStampUs_`），自己去测。宿主若还有帧时钟，`TickFrame` 仍然可用，但不再是唯一来源。

并且把测试反过来写：**什么都不驱动**，只反复绘制，要求速率自己冒出来。另外加一条：一次 600 ms 的停顿不能被当成一帧，否则恢复后会有好几秒显示 0.2 fps。

**教训**：凡是「需要对方记得调用我」的功能，都要问一句「他忘了会怎样」。如果不调用时它安静地什么都不做，那它在真实使用中大概率就是什么都不做。

**7.30.9 子控件的坐标还没变，父控件就把它画了**

轴刻度标签由 `Chart::OnPaint` 画。框架的绘制顺序是 `OnPaint` → `PaintChildrenAt`，而滚动是靠 `PaintTreeAt` 在绘制期间平移 `bounds_` 并把位移向下传递。所以 `Chart::OnPaint` 运行时，子控件 `plot_` 的 `bounds_` **还没被平移**——由此算出的偏移恒等于 0。

**现象**：滚动时折线跟着走，x 轴刻度留在原地。上一轮我修了折线（改成从当前 `bounds_` 推导），但标签是另一条路径，没跟着改。

**修复**：标签改到 `PaintChildrenAt` 里画，用传进来的 `shift` 作为位移。这个 `shift` 才是这一帧真实的滚动量。

**两次验证都失败过，值得记录**：

1. 先按颜色在整页像素里找「标签行」，得到 delta 81 而折线是 200 —— 因为滚动 200 后标签行顶端被视口裁掉了，测量本身失真。
2. 改用「底边」测量，标签 delta 变成 0 —— 因为次要文字色在整页范围内也匹配了卡片外的其他文字，行的上下界被污染。

最后用 `RecordingPaintContext` 记录的 **DrawText 矩形**直接读坐标才得到干净结果：`249 → 49`，delta 恰好 200。**教训**：像素颜色统计适合回答「有没有变化」，不适合回答「变化了多少」——后者要么有精确的几何记录，要么测不准。

---

## 7.31 弹层锚点：控件在页面里，弹层在窗口里

`basic` 页滚到 Popups 一节后点 ComboBox / Flyout / Popup，卡片出现在窗口最底部而不是控件旁边。

**根因**：控件把 `bounds_.x/y` 直接当作弹层锚点，但 `bounds_` 是 Arrange 时的**未滚动**布局坐标；绘制时框架才临时把它平移 `-scroll`。弹层由根单独绘制、位于窗口坐标系，于是锚点比控件实际位置低了整个滚动量；再被 `FlyoutLayer` 的边界夹取，就贴到了窗口底边。这和 §7.30.6 的图表是同一个坐标系错误，只是这次错在输入事件里而不是绘制里。

**修复**：`Widget::ToWindow()` 是 `ToLocal()` 的逆——沿祖先链累加各滚动器的位移并减去，把控件坐标变成窗口坐标。所有弹层锚点（ComboBox、Flyout/Popup、AutoSuggestBox、MenuBar、CommandBar 溢出菜单）统一走它。

**回归测试**：把 Flyout 放在 400 px 高的填充之后、滚动到它只离视口顶端 20 px，再打开；断言卡片顶端落在控件可见底边 + 6 px，而不是窗口底部。修复前实测 `y=437`（贴底），修复后 `y=206`。

**教训**：一套坐标只能有一种含义。指针进来时 `ToLocal()` 把窗口坐标变成内容坐标，弹层出去时必须有对应的 `ToWindow()`；任何"拿 `bounds_` 直接用"的代码都要先问它在哪个坐标系。

---

## 7.32 弹层内容：卡片尺寸与第二次打开

`basic` 页 Popups 的第二项（Flyout）里内容被挤到卡片外；点一下里面的控件、关掉再打开，卡片就空了。第三项（Popup primitive）同样。

**根因 1**：`FlyoutLayer` 先让内容 `Measure()`，再把内容 `Arrange()` 进 `size - 2*kPad` 的矩形。测量值是**内容本身**的尺寸，卡片还要在四周加内边距；少加这 16 px 就让最后一行被挤出卡片，看起来像被压扁。

**根因 2**：声明的子控件在打开时从控件树里取出、所有权转给 layer；关闭时 layer 被丢弃，子控件随之销毁。第二次打开时控件树已经没有子控件，于是显示一个空 StackPanel。ComboBox/AutoSuggestBox 每次重建列表所以看不出来，Flyout/Popup 的静态子树一关就没了。

**修复**：卡片按测量尺寸**加上**两侧内边距；layer 只**借用**内容树（`FlyoutRequest::content` 改为裸指针），控件用 `savedContent_` 长期持有它，关闭后仍在，重新打开时直接复用。点击与 `IsOpen=true` 两条路径统一走 `BuildContentForSlotOpen()`，消除重复取出逻辑。

**回归测试**：一条断言卡片底边至少比内容底边低 4 px；两条分别在 Flyout 和 Popup 里点击内容、关闭、再打开，用绘制日志确认 `PressMe`/`PrimitivePayload` 仍在。

**教训**：把所有权"转出去"之前先问"关掉以后谁还拥有它"。一个可重复打开的弹层，内容的所有者必须是控件，不是某一次打开的 layer。

---

## 7.33 AutoSuggestBox 与输入法：没有接线的 IME 契约

`basic` 页的 AutoSuggest 用中文输入法打不进字；英文在中文输入法状态下上下键没反应、Enter 也选不中候选。

**根因**：宿主的输入法消息（预览 / 提交 / 取消 / 候选窗位置）只转发给实现了 `SetComposition` / `CommitComposition` / `CancelComposition` / `Composing` / `ImeCaret` 的控件，只有 `TextBox` 实现了它们。`AutoSuggestBox` 虽然继承 `Widget` 且可聚焦，但没重写这一组虚函数——宿主把候选发给它，全部落到默认空实现。于是一个中文 IME 吃掉英文字母、又无处交付结果：`Text` 槽永远是空的，没有候选项，上下键和 Enter 自然"没反应"。这不是键盘处理写错，而是文本控件只接了一半的输入协议。

**修复**：`AutoSuggestBox` 实现完整 IME 契约。预览只存在 `composition_` 里、画出但不写进 `Text`；提交时从槽重读文本、把结果追加到末尾，再 `Refresh()` 打开候选项；取消只丢预览。`ImeCaret()` 用与 `OnPaint` 相同的外边距和字体测量把候选窗放到文字末尾。

**回归测试**：模拟 `SetComposition` → `CommitComposition`，断言 `Text` 更新、候选项出现、Down + Enter 选中第二项；另一条断言取消预览后 `Text` 不变。此前两条分别 9 处和 1 处失败。

**教训**：一个控件"能打字"不等于它支持输入法。WM_CHAR 和 IME 结果串是两条独立路径，只接了前者，在有中文输入法的机器上就是不可用的控件。

**同一个 hook 的第二处遗漏**：接上 IME 后用户又反馈上下键"选不动"，而 Enter 已经正常。原因是控件只改了自己的 `highlighted_`，弹层里的 `FlyoutList` 在创建时把 `selected_` 固定成 0，绘制读的是它自己的值——Enter 用控件的索引所以提交正确，屏幕上却一直高亮第一行。现在 `OverlayLayer::Content()` 让控件拿回弹层里的列表，方向键和 ComboBox 的 `ApplySelection()` 都会把可见行同步过去。两条回归测试分别断言控件索引与列表 `Selected()` 一致；此前只断言 `Highlighted()` 的测试精确地绕过了用户看到的东西。

---

## 7.34 单行输入框不能被挤成一行以下

`binding` 页第四列的 OneWayToSource 输入框比另外三个矮一截（23 px vs 31 px），占位文字和输入内容都被裁掉，看起来像空白。

**根因**：`TextBox::Measure()` 为防止多行文档把高度撑到百万像素，在父容器给出有限高度时执行 `desired_.h = min(desired_.h, available.h)`。一个紧贴的 `StackPanel` 只给了 23 px，单行输入框就被压到 23 px——"防止太高"的夹取顺手也允许了"太矮"。

**修复**：夹取下限改为"一行文字 + 内边距"；多行文档仍按可用高度收敛，但单行框永远有足够高度。示例标记同时给五个输入框显式 `Height="32"`，四列对齐。

**验证**：`interact` 的 binding 页新增两组断言——五个输入框逐个走 IME 预览/提交（中文必须进入 Text），以及每个框高度 ≥ 30、两个按钮高度 ≥ 28；同时用截图确认四列对齐、占位文字完整。

---

## 7.35 虚拟化列表滚动崩溃：宿主持有的裸控件指针

`list` 页底部 1000 行的虚拟化列表，滚动时很容易崩溃。控件本身没有越界：崩溃来自宿主。

**根因**：`SampleHost` 用三个裸指针记录 `hovered` / `pressed` / `focused`。`HitTest` 返回的是行内最深的 `TextBlock`，于是 `hovered` 常指向某个行控件。滚动时 `ListBox::SetWindow` 会 `ClearChildren()` 释放离开窗口的行——它的 `shared_ptr` 引用归零，宿主手里的裸指针随之悬空。下一次 `WM_MOUSEMOVE` 调用 `g.hovered->OnPointerLeave()`，或滚轮后松开按键调用 `g.pressed->OnPointerUp()`，就是一次释放后使用。

**修复**：三个字段改为 `std::weak_ptr<Widget>`，通过 `Track()`（`shared_from_this`）记录、`Lock()` 取出强引用后再派发事件。对象还活着就照常处理；已经被虚拟化释放就跳过这一次事件，而不是调用野指针。`focused` 一并改掉：模板里若放可聚焦控件，同样会遇到这个问题。

**教训**：窗口化集合会**主动销毁**控件，任何跨消息保存的指针都必须能发现这件事。注册表式的"记住最后按下的控件"在静态页面里永远正确，一遇到虚拟化就成了悬空指针。

---

## 7.36 TreeView：把树做成"只画展开的分支"

在 `list` 页加入第 9 节展示层级数据。框架此前只有 `ListBox`/`TabView`，没有树。

**设计**：`ITreeItem` 是节点契约，`TreeNode` 是普通模型（标题 + 子项 + `IsExpanded`，都可绑定）。`TreeView` 在每次布局时把展开的分支扁平化成行向量，自己画缩进、箭头和标题——和 `TabView` 的标签条一样，**行是数据而不是子控件**，所以折叠的分支不花任何控件成本。展开/折叠只改节点上的属性，所以 ViewModel 的"展开全部"命令根本不需要认识控件。

**验证**：单元测试覆盖扁平化、深度、箭头点击、键盘上下/左右、选中两回写；`interact` 的 list 页新增一组断言，走真实的按钮 → 命令 → 节点属性 → 重排路径，并确认选中项写回 ViewModel。

---

# 第四部分：目标架构
## 8. 分层
```
┌─────────────────────────────────────────────────┐
│ samples/   每个示例自带 WAML + ViewModel + 资源      │
│   basic/ list/ editor/ binding/ theming/        │
│   usercontrol/ animation/                        │
│   ← 只写 WAML + ViewModel，不含渲染代码            │
│   shared/SampleHost  窗口/D2D/DPI/输入分发         │
├─────────────────────────────────────────────────┤
│ framework                                        │
│   waml     解析/校验/实例化                        │
│   mvvm     绑定/命令/集合                          │
│   core     控件/布局/输入/主题                      │
│   platform 资源/版本/路径/文件对话框                │
│   render   D2D / 软件光栅                          │
└─────────────────────────────────────────────────┘
```

**依赖方向恒为向下**：示例只依赖框架，框架不认识任何示例。新增能力（如文件对话框）加在 `platform`，示例通过接口调用。

## 9. 示例页面的区块模型

每个示例页由统一的区块构成，不是自由排版：

```
PageHeader        标题 + 一段说明（这个控件是什么、何时用）
ExampleCard ×N    每个示例教**一个**概念：
                    ├ 标题（例如 "TwoWay 绑定"）
                    ├ 可交互的演示区
                    └ 对应的 WAML 代码片段（可折叠）
相关控件          跳到相似控件的链接（页内锚点，非路由）
```

`basic` 与 `list` 目前是最朴素的形式（卡片直接排下来），`binding` 示例会把「代码片段可折叠」这一栏补上。

**不做路由**：曾经计划一个带侧栏导航的 gallery 应用（左栏列页、右栏切换）。现在每个示例是独立 exe，导航由操作系统完成——双击哪个跑哪个。少一层自研路由，也少一处 bug，代价只是切换示例要开新窗口。

---

## 10a. 示例矩阵（samples/）

示例不是「一堆 demo」，而是一条**由简到繁的学习路径**，同时是框架能力的验收矩阵。每个示例独立可构建、可运行、可单独截图，任何一个失败都说明某项框架能力退化。

### 10a.1 分层原则与顺序

示例按**概念难度递增**排列，顺序是刻意设计的：前四个不需要任何新框架能力，`usercontrol` 才开始逼出组件层设计。集大成的 gallery 已不再单独存在——每个示例本身就是它的一个分类页。

```
samples/
  1. basic/        基础：单个组件、单一数据源            ✅
  2. list/         集合：DataTemplate 与布局面板         ✅
  3. editor/       集成：菜单 + 工具栏 + 多标签 + 未保存提示 + 文件对话框  ✅
  4. binding/      绑定：四种模式的完整对照              ✅
  5. theming/      主题：Light/Dark 与 token             ✅
  6. usercontrol/  组合：页面 → 卡片 → 徽章三层数据源       ✅ 已完成
  7. animation/    动效：四种等待动画 + 注入式帧时钟         ✅ 已完成（10b.2）
  8. charts/       图表：百万点与降采样                    ✅ 已完成（0.12）
```

**`files/` 已并入 `editor/`（本轮决定）**：原计划第 6 个示例 `files` 有四个区块（打开 / 另存为 / 选文件夹 / 读取预览）。逐条对照后发现它们**全部是编辑器的子集**——编辑器本来就要「打开文件成为新标签」「另存为」「读取内容显示」；只有「选文件夹」一项是编辑器不需要的，而它只是同一个 WinUI 对话框的一个标志位（`FOS_PICKFOLDERS`），没有独立的框架能力。

拆成两个示例的代价是：**同一套对话框接线维护两遍**，而且第二个示例会因为「只验证对话框、没有真实用途」而退化成按钮演示。合并后 `editor` 的 File 菜单就是那段能力的验收现场，`waml_interact` 的第 9 项直接断言「菜单里的 New 真的创建了文档」。

因此示例总数从 8 个收敛到 7 个，且顺序不再有「系统集成」这一档 —— `editor` 直接跨到了集成层。

**为什么 `usercontrol` 排第六**：它依赖的能力（`DataContext` 可绑定）当时在框架里还不存在（见 10a.6）；实现时发现底层 §7.1 的修复已经打通了它，只差标记层验证，因此成本比预期低得多。把它排在概念演进的中段、而不是最前，可以让前几个示例立即开工，同时把框架改造集中在一次迭代里完成，而不是一开始就卡在设计决策上。

`editor` 不是「控件演示」，而是**横切能力的验收**：它把文件对话框、菜单、工具栏、标签页、模态确认串在一个页面里，因此它的完成同时意味着 §10b.1 与 §10c 全部落地。

**依赖方向**：示例之间**不互相引用**。每个示例自带 WAML、ViewModel 和资源 id。

### 10a.2 `samples/basic/` — 基础组件

**目的**：用最少的代码展示「WAML 长什么样、怎么绑、怎么响应」。这是新用户的第一个入口。

**数据源**：一个 `BasicVm`，所有控件共享它。

| 示例 | 内容 | 教什么 | 框架能力 |
|---|---|---|---|
| TextBlock | 静态文本 + FontSize/FontWeight/Foreground | 声明式属性、主题 token | 已有 |
| Button | 点击改计数 | `Command` 绑定、失效重绘 | 已有 |
| TextBox | 输入回写 | `Mode=TwoWay`、默认模式 | 已有 |
| CheckBox | 勾选联动可见性 | 布尔绑定、绑定驱动状态 | 已有 |
| Border | 卡片外观 | Padding/CornerRadius/背景 | 已有 |

**验收**：五个控件各一个示例，全部可交互且状态正确。

### 10a.3 `samples/binding/` — 四种绑定模式对照

**目的**：绑定是 MVVM 的核心，但「OneTime 和 OneWay 到底差在哪」很难靠文字讲清。这里用**并排四列**、同一个数据源，让差异肉眼可见。

| 示例 | 内容 | 教什么 |
|---|---|---|
| 四模式并排 | 同一 `Name` 分别以 OneTime/OneWay/TwoWay/OneWayToSource 绑到四个 TextBox | 改 VM → 哪些变；改输入框 → 哪些回写 |
| StringFormat | `{Binding Count, StringFormat='Count: {0}'}` | 值格式化 |
| FallbackValue | 绑定一个不存在的路径 | 失败兜底与诊断上报 |
| LostFocus | `UpdateSourceTrigger=LostFocus` | 回写时机差异 |

**表单校验（已实现，v0.14.4）**：同页追加第 4 节，规则集中在 VM，不放进 WAML：
- `validation::FieldRule` + `Required` / `RegexMatch` / `Range` / `LambdaRule` 四种可组合规则；`LambdaRule` 是自定义校验的逃生口。
- `FieldState` 订阅字段值，触碰后实时产出 `Error`、`BorderColor`、`Marker`；未触碰时只保留错误文本供 `CanSubmit` 使用，不显示红框和 `!`。
- WAML 只绑定 UI-ready 的 `EmailError` / `EmailBorderColor` / `EmailMarker` 等扁平属性；`SubmitCommand.CanExecute` 同步到 `CanSubmit` 与按钮 `IsEnabled`，`ShowErrorsCommand` 用来一次性 reveal 全部必填错误。

**验收**：OneTime 列在 VM 变化后**不动**（最容易误判的一条）；空表单不能提交，触碰后空必填项显示红框和 `!`，`admin` 被自定义规则拒绝，四个字段合法后提交成功并回显全部值（`waml_interact.exe samples/binding/Binding.waml` 第 9 组）。

### 10a.4 `samples/list/` — 集合与模板

**目的**：列表是真实应用最常见的结构，也是 §7.1 缺陷的现场。v0.11 起它同时是**虚拟化的验收现场**（§7.29）。

| 示例 | 内容 | 教什么 |
|---|---|---|
| 基础列表 | `ItemsSource` + `ItemTemplate` 显示 4 项 | DataTemplate 实例化 |
| 每项独立 | 每行显示**自己的** Index 与 Title | 数据上下文隔离（回归 §7.1） |
| 动态增删 | 按钮 Add/Remove 改 `ObservableList` | 集合变更通知 |
| 空列表 | 0 项时的表现 | 边界情况 |
| **虚拟化列表**（第 8 节） | 1000 行装进 `Height="260"` 的 `ListBox`，页面上直接显示 `RealizedCount` | 窗口化：控件数跟着**视口**走，不跟着数据走 |
| 静态面板对照 | 非虚拟化列表（在 `ScrollViewer` 里）与虚拟化列表同页 | 两条路径的差别是**约束**，不是开关 |

**验收**：每行内容互不相同（直接对应曾经「所有行渲染同一份数据」的缺陷）；虚拟化列表在 1000 行模型下只持有十几个行控件，且滚动后首行仍显示它自己的模型行（`interact` 的 14 条断言）。

### 10a.5 `samples/theming/` — 主题与 token

**目的**：展示「同一份 WAML 换主题」，这是 token 设计的意义所在。

| 示例 | 内容 | 教什么 |
|---|---|---|
| 主题切换 | 按钮在 Light/Dark 间切换，整页即时重绘 | token 解析与重绘边界 |
| token 面板 | 12 个 token 各显示一块色卡与其名字 | 语义化颜色的含义 |
| 硬编码 vs token | 左边 `#FF0000`，右边 `Accent`，切换主题 | token 跟随主题，字面量不变 |
| 自定义颜色 | `Foreground="#6B6B6B"` | 字面量与 token 混用 |

**验收**：切换后背景/文字/强调色全部变化，且**硬编码的红色保持不变**（证明 token 与字面量是两条路径）。

### 10a.6 `samples/usercontrol/` — 父子组件、多数据源与第二个 WAML 子页 ⭐

**目的**：这是**框架目前做不到**的一件事，也是它必须补上的能力——让一个子组件拥有**自己的**数据源，而不继承父级。

**场景**：一个「设置面板」页，页面本身绑 `PageVm`（标题、主题），嵌入两个 **`ServerCard`** 子组件实例，每个卡片绑**各自的** `ServerVm`（名称、端口、启用状态）。改卡片 1 的端口不影响卡片 2，也不影响页面。

```
PageVm (页面数据源)
 ├ Title, Theme
 └ Cards: ObservableList<ServerCardVm>   ← 每个元素是一个独立数据源
      ├ ServerCardVm#1  Name="alpha" Port=8080 Enabled=true
      └ ServerCardVm#2  Name="beta"  Port=9090 Enabled=false

ServerCard（可复用组件，自己的 VM 是自己的 DataContext）
 ├ Name / Port / Enabled 绑定到 **卡片自己的** VM
 └ 内部再嵌一个 StatusBadge，绑卡片 VM 的派生状态
```

**为什么这是关键能力**：没有它，「组件复用」只能靠复制粘贴 WAML，无法把「一个卡片」封装成一处定义、多处实例化、各自独立。MVVM 的价值有一半在这里。

**框架缺口（实测后修正）**：

这一节最初写于动手之前，结论错了一半。实际实现时逐条验证，真实情况是：

| 当初的判断 | 实测结果 | 结论 |
|---|---|---|
| `DataContext` 无 WAML 可写属性 | **已存在**：`Types.cpp` 早就把它注册成 `VType::Ref` 槽位，`Widget::BindType` 还专门缓存了 `dataContextSlot_`，`SetSlotValue` 里有对它的转发分支 | **无需改动**，标记层直接可用 |
| 无 `ContentControl` / `UserControl` 类型 | 正确，但这**不是阻碍** | `ItemTemplate` 本身就是「组件定义」，列表决定实例数 |
| `DataContext` 绑定会自我覆盖 | 未发生 | `Instantiate` 已经是「先下推父级 context，再解析本节点绑定」 |
| `Source=` 被拒绝 | 正确 | 但 `DataContext` 已覆盖真实需求，`Source=` 属可选补充 |

**真正要做的事只有一件**：写一个用 `DataContext` 换数据源的页面，并断言其独立性。框架层面零改动。

这也是一次教训：**没有实测的「缺口清单」不可信**。原表把「属性表里没有 `DataContext`」写成事实，而它当时就在 `Types.cpp:109`；如果照着原计划先去改框架，会做一堆无用的改动。

**验收（已全部通过）**：
- 页面标题与三个卡片的 `Port` 互不影响；
- 卡片 1 改端口，卡片 2 不受影响；
- 卡片内嵌徽章跟随**卡片**的 `Enabled`（beta 显示 Offline，另两张 Online）；
- 页面汇总 `OnlineCount` 跟随各卡片，但页面从不写卡片字段；
- `waml_interact.exe samples/usercontrol/UserControl.waml` 六组断言全绿。

**第二个 WAML + 第三个 VM（已实现，v0.14.4）**：

- 主 WAML 内嵌两个独立 VM：`LeftVm` / `RightVm` 通过 `DataContext` 绑定的两个 Border 分别显示自己的 `Title` / `Note`。
- `ServerEditor.waml` 是独立文档，绑定第三个 VM `ServerEditorVm`（Name / PortText / SaveCommand / CancelCommand），通过 `Popup.EditorFlyout` 里的命名 `ContentHost` 挂进主树。
- 框架新增 `ContentHost`（把外部实例化的子树作为普通 child 参与 measure/arrange/paint/hit-test）与 `HostOptions::onRootCreated`（main root 实例化并挂好主 DataContext 后回调）。App.cpp 在回调里加载、编译、实例化子 WAML 并 `SetContent`，`CompiledDocument` 静态保活。
- Save 不直接操作 UI：子页只调用主 VM 注入的命令，主 VM 把 Name/Port 写入 `SubmittedName` / `SubmittedPort` 并调用 `PopupBase::ClosePopup()` 关闭浮层；主页面随即显示提交结果。Cancel 同样走注入的关闭回调。
- 验收：`waml_interact.exe samples/usercontrol/UserControl.waml` 第 7 组断言（两个 VM 独立、子 WAML 已挂载、弹框打开、Save 按钮可达、主 VM 收到数据并显示）全绿；两个页面 `--selftest` 的 `BindingErrorCount()` 均为 0。

**为什么没有 `UserControl` 类型 / `ServerCard.waml` 模板文件**

计划里设想过 `<UserControl Source="ServerCard.waml"/>`，即「编译期文档引用」。没有做，理由不是成本，而是它解决的问题不存在：`ItemTemplate` 里写一次模板、列表实例化三次，已经达成「一处定义、多处实例化、各自独立」。再引入一个文件级模板机制，只会多一层路径解析与打包复杂度，换来的表达力零。

**推荐路径**：先做方案 1。它用最小改动达成「父子两数据源」的目标，且不需要模板机制。方案 3 若做，应在 v1.0 之后单独评估。

**验收**：
- 页面标题改 `Theme`，两个卡片的 `Port` 不变；
- 卡片 1 改端口，卡片 2 不受影响；
- 卡片内嵌的 `StatusBadge` 跟随**卡片**的 `Enabled`，而非页面的；
- 用 `waml_interact.exe` 断言三者的独立性。

### 10a.7 控件覆盖范围（原 gallery 职责）

曾经计划单独做一个 `gallery` 示例作为所有控件页的目录。**该计划已取消**：它本质上是把其他示例再抄一遍，维护成本高、教学价值低。取而代之的是——每个示例本身就是它的一个分类页，`build.ps1` 一次构建全部，想看哪个直接运行哪个。

因此本节保留下来的是**唯一仍然有用的部分**：控件清单与分级（下面 10a.7.1），用来决定「下一个做哪个控件」。

#### 10a.7.1 组件清单：来源与分级

清单取自本项目参考的 WinUI-Gallery 数据文件（`ControlInfoData.json`，**不提交**），18 个分组、126 个条目。剔除后剩 90 个待实现控件：

| 类别 | 数量 | 处理 |
|---|---|---|
| 概念/设计页（Fundamentals / Design / Accessibility） | 15 | 不是控件。其中 Binding、Style、Resources、Custom & User Controls 四项分别由 `binding/`、迭代 2、`usercontrol/` 覆盖 |
| 需要 OS 子系统集成 | 14 | **不做**：`WebView2`、`MediaPlayerElement`、`MapControl`、`Capture Element`、`Sound`、通知中心、Badge、JumpList、`AppWindow`、`AppWindowTitleBar`、`ContentIsland`、`System Backdrops`、`SystemBackdropElement`。注：**`Storage pickers` 已改判**——文件/文件夹选择不列为控件，而是作为横切能力实现，见 §10b.1 |
| 纯控件 | 97 | 已完成 15 个 → **82 个待实现**（其中 P0 余 16） |

**不追求一次做完**。按日常使用频率与实现成本分三档：

| 档位 | 数量 | 范围 | 何时做 |
|---|---|---|---|
| **P0 必做** | **23**（✅ 全部完成） | 日常界面几乎必用、且**不需要新子系统** | ✅ |
| P1 常用增强 | 16（**14 已完成**） | 浮层落地后批量解锁；剩 `TeachingTip` / `SplitView` | ✅ `ComboBox` `Flyout` `ToolTip` `Popup` `ContentDialog` `AutoSuggestBox` `MenuFlyout` `CommandBar` `AppBarButton` `AppBarToggleButton` `AppBarSeparator` `MenuBar` `BreadcrumbBar` `RatingControl` |
| P2 长尾 | 51 | 其余虚拟化集合形态、日期、媒体、动画、窗口管理 | 按需再议，不承诺 |

**P0 清单**（23 个全部 ✅ 完成）：

| 分组 | 控件 | 新增框架能力 |
|---|---|---|
| 布局 | ✅ `Grid` | 行列定义 + 跨行跨列 |
| 布局 | ✅ `Canvas` | 绝对定位 |
| 布局 | ✅ `WrapPanel` | 换行排列 |
| 布局 | ✅ `VariableSizedWrapGrid` | 换行 + 单项跨行跨列 |
| 布局 | ✅ `Viewbox` | 缩放子内容 |
| 布局 | ✅ `Expander` | 折叠展开 + 高度变化重排 |
| 布局 | ✅ `RelativePanel` | **元素间相对关系**（附加属性 + 按名查兄弟） |
| 基础输入 | ✅ `ToggleButton` | 布尔 + 视觉状态 |
| 基础输入 | ✅ `RepeatButton` | 按住连续触发 |
| 基础输入 | ✅ `HyperlinkButton` | 链接样式 |
| 基础输入 | ✅ `RadioButton` | **组互斥**（GroupName 全树作用域） |
| 基础输入 | ✅ `Slider` | 拖动 + 数值范围 + 步进吸附 |
| 基础输入 | ✅ `ToggleSwitch` | 布尔 + 滑块位置 |
| 文本 | ✅ `PasswordBox` | 掩码显示（继承 TextBox，仅换显示串） |
| 文本 | ✅ `NumberBox` | 数值输入 + `IsValid` 上报 |
| 状态 | ✅ `ProgressBar` | 纯渲染（Value 为 0..1 比例） |
| 状态 | ✅ `ProgressRing` | 弧形绘制（分段线段） |
| 状态 | ✅ `InfoBar` | 内联提示条（关闭即塌陷） |
| 状态 | ✅ `InfoBadge` | 数字角标 |
| 媒体 | ✅ `Image` | **WIC 解码（可注入服务）+ 缩放** |
| 媒体 | ✅ `PersonPicture` | 圆形头像（椭圆遮罩 + 首字母） |
| 图形 | ✅ `Line` | `PaintCtx::DrawLine` |
| 图形 | ✅ `Shape` | `PaintCtx::FillEllipse` |

**布局这一组已覆盖 WinUI-Gallery 的 Layout 分类**：`Border`、`StackPanel`、`ScrollViewer` 已有；本轮补齐 6 个。`SplitView` 归 P1（需浮层式面板），`LayoutPanel` 是自定义布局基类，不作为示例条目。

**P0 里的五项框架改造全部完成**：

1. ✅ **`RelativePanel` 的附加属性与按名查兄弟** —— 锚点属性写在**子元素**上，所以和 `Grid.Row` 一样注册进 `AddLayoutProps`（放到 panel 上会被 validator 拒绝，第一版就是这么错的）。解析靠 `Widget::Name()` 线性查兄弟，加 8 层深度上限：两个元素互指会给出错误位置而不是无限递归。
2. ✅ **`Image` 的 WIC 解码** —— 放在可注入的 `IImageService` 后面，理由与文件对话框相同：测试/快照/交互工具绝不能碰 COM 和文件系统。WIC 而非自带解码器，因为它在 Windows 上白送 PNG/JPEG/BMP/GIF/TIFF/ICO，自带解码器则是更多代码、更少格式。解码结果按源缓存，失败**不**缓存（文件可能稍后才出现）。
3. ✅ **`PaintCtx` 增加 `DrawLine` / `FillEllipse` / `DrawBitmap`** —— 只有三个原语，没有路径语言。`ProgressRing` 用 64 段折线绕圆，`PersonPicture` 用椭圆遮罩裁剪位图；这让三个后端各只多三个方法，而不是各自实现一套几何。
4. ✅ **`RadioButton` 的组作用域** —— 按 `GroupName` 在**整棵树**里查同组，而不是「同一父节点」。一组单选按钮经常被拆在多个面板里（换行、分列），按父作用域会让一次重排悄悄改变互斥关系。
5. ✅ **`TextBlock` 的 `FontFamily`**（等宽字体）—— 见下节的接入方式。

**本轮顺带修掉的两个框架缺陷**：

- **显式 `Height` 吃掉了自己的 `Margin`**。`desired_` 的约定一直是「内容 + margin」，但 `ApplySizeConstraints` 在显式尺寸路径上直接覆盖了它。于是 `Height="6" Margin="0,6,0,10"` 得到一个高 6 的槽位，控件自己的绘制矩形算出来是 **-10**：在布局里占着位置，屏幕上一个像素都没有，也没有任何诊断。`ProgressBar` 就是这样在页面上消失了。修复是让显式尺寸也走「内容尺寸」语义，把 margin 加回去。
- **缺 `HorizontalAlignment` / `VerticalAlignment`**。写一个左对齐的按钮是不可能的，只能塞进额外容器。两轴都做成枚举（`Stretch`/`Left`/`Center`/`Right`），而不是「非左即右」的布尔——「居中」用布尔表达不出来。由**父面板**应用，因为只有父面板知道剩多少空间；`Stretch` 保持原行为，所以加上它没有移动任何已有布局。

**已完成的三项**：`Grid` 行列布局、`VariableSizedWrapGrid` 跨行列、`TextBlock` 自动换行。

**P1 — 16 个，已完成 14 个**：`ComboBox`、`Popup`、`Flyout`、`MenuFlyout`、`ToolTip`、`ContentDialog`、`AutoSuggestBox`、`CommandBar`、`AppBarButton`、`AppBarToggleButton`、`AppBarSeparator`、`BreadcrumbBar`、`MenuBar`、`RatingControl` ✅；仅剩 `TeachingTip`、`SplitView` 待做（后者需要内容/窗格双区布局）

这 16 个共同卡在一个缺失子系统上：**浮层（Popup/Flyout）**。它要处理 z-order、点外关闭、焦点陷阱、窗口外定位，成本高于 P0 任意单项——但做完这一次，其中大多数会顺带完成。

> **P1 已部分提前**：`MenuBar`、`MenuFlyout`、`CommandBar` 及其按钮，加上 P2 里的 `TabView`，已合并进 **§10c** 单独规划——真实编辑器界面离不开它们，且共享同一套浮层与单选模型。分四批交付（§10c.4），第一批 `Visibility` 最便宜、可立刻做。

**P2 — 按需，不承诺（51 个）**：虚拟化集合的其余形态（`ListView`/`GridView`/`TreeView`/`ItemsRepeater`/`FlipView`/`ItemsView`/`TableView`/`PullToRefresh` —— `ListBox` 的纵向窗口化已在 v0.11 落地，见 §7.29）、日期时间（4 个）、动画过渡（7 个）、导航容器（`NavigationView`/`TabView`/`Pivot`/`SelectorBar`）、分割按钮（3 个）、`ColorPicker`、`RichEditBox`、滚动增强（`PipsPager`/`PagerControl`/`SemanticZoom`/`AnnotatedScrollBar`/`ScrollView`）、画刷（`AcrylicBrush`/`RadialGradientBrush`）、`ThemeShadow`、`IconElement`/`AnimatedIcon`、`Compact Sizing`、`Clipboard`、`Chart`、`InkCanvas`、`AnimatedVisualPlayer`、`TitleBar`、`Window`、`LayoutPanel`、命令对象（`StandardUICommand`/`XamlUICommand`）

**为什么这样切**：P0 覆盖「写一个真实窗口界面」的绝大部分，且除 `RelativePanel`/`Image`/画线/组互斥外都是低风险增量。P1 被浮层统一卡住，集中攻克一次即可解锁一批。P2 里的虚拟化与动画是另一个量级（见 R4、§10b.2），混进 P0 会拖垮进度。

### 10a.8 实施顺序与依赖

| 顺序 | 示例 | 依赖的框架能力 | 状态 |
|---|---|---|---|
| 1 | `basic` | 无 | **✅ 已完成** |
| 2 | `list` | 无 | **✅ 已完成** |
| 3 | `editor` | **Visibility → Selector → 浮层 → 模态**（10c.3）+ **`IFileDialogService`**（10b.1） | **✅ 已完成**（四批全落地） |
| 4 | `binding` | 无 | **✅ 已完成**（含 `FallbackValue`/`LostFocus` 两处框架修复，§7.23） |
| 5 | `theming` | 无（主题已支持） | **✅ 已完成**（宿主新增 `HostOptions::themeProperty` 实时切换） |
| 6 | `usercontrol` | **`DataContext` 可绑定**（10a.6） | **✅ 已完成**（底层 §7.1 已就绪，标记层可直接用；`Source=` 仍不需要） |
| 7 | `animation` | **帧时钟 + 过渡**（10b.2） | **✅ 已完成**（`VisualState` + `AnimationHost` 并入 `basic` 卡片；独立页面用 `LoadingSpinner` 展示四种等待动画） |
| ~~—~~ | ~~`files`~~ | — | **已并入 `editor`**（§10b.1 说明理由） |

**`editor` 从第七位提前到第三位**。原顺序把它排在 `files` 之后、`animation` 之前，理由是「它是集成点，要等前面能力齐备」。实际做下来发现这个顺序判断反了：

- 它依赖的四批能力（Visibility / Selector+TabView / 浮层 / 模态）**互不阻塞**，而且前两批早已完成；
- 更重要的是，**只有把整套东西放进一个真实页面，缺陷才会暴露**。本轮一口气修掉了 6 个问题（§7.16–7.21），其中「× 关不掉标签」和「菜单打开就崩」两项**在单控件测试里完全测不出来** —— 它们分别需要「控件 + ViewModel + 绑定模式」和「控件 + 真实布局 + 真实绘制」的组合才会触发。继续排在末位意味着这些缺陷会继续潜伏。

**关键判断（保留）**：`usercontrol` 仍是第一个被框架能力卡住的示例，信息量最大——它逼出「组件复用」这一层设计。`animation` 最后，因为要改绘制与失效流程。

**关于控件覆盖数**：完整对齐 WinUI-Gallery 是 90 个待实现控件，**不一次做完**。已完成 15 个；P0 余 16 个，P1 的 16 个（含菜单、工具栏、`TabView` 相关）等浮层子系统完成后顺带解锁，P2 的 51 个按需再议。

### 10a.9 构建与打包

每个示例是**独立可执行文件**（便于单独调试与截图）：

| 目标 | 产物 | 说明 |
|---|---|---|
| *（无参数）* | 全部示例 | **默认**，等价于 `samples` |
| `samples` | 各示例 | 构建所有示例（release） |
| `basic` / `list` | 单个示例 | 只构指定示例 |
| `all` | 全部 | 示例 + 全部工具与测试 |

`build.ps1` 用 `$SampleRegistry` 表驱动：一个示例 = 表里一行，分发逻辑共用，不再为每个示例写目标函数。每个示例复用 `samples/shared/SampleHost`（Win32 窗口 + D2D + DPI + 输入分发），避免重复。

---

## 10b. 系统集成与动效（已实现能力）

这两项都**不是控件**，而是横切能力：文件选择器把 Win32 对话框桥接进 MVVM，动画给所有控件加一层随时间变化的属性层。本节保留当时的设计推演；实现状态以 §15b 的勾选为准，3b.A / 3b.C 均已完成。

### 10b.1 文件与文件夹选择

#### 现状与缺口

示例目前只能演示内存里的数据。一旦要「打开一个文件」「另存为」，就撞上两个空缺：

1. **没有系统对话框的封装**。现代做法是 COM 的 `IFileOpenDialog` / `IFileSaveDialog`（Vista 起），能用它同时覆盖「选文件」「选文件夹」（`FOS_PICKFOLDERS`）「保存」。旧的 `GetOpenFileName` 是 ANSI 时代遗留，不支持文件夹选择，无现代导航栏，**不采用**。
2. **MVVM 里没有「请求宿主做某事」的通道**。ViewModel 不该直接 `new` 一个 HWND 对话框——那会让 ViewModel 依赖 UI 线程与窗口句柄，也就无法在无窗口的 `waml_interact` 里跑。

#### 设计

用**服务接口 + 命令**，ViewModel 只表达意图：

```cpp
// framework/src/platform/FileDialog.h
namespace wui {

struct FileFilter {
    std::wstring label;        // L"WAML 文件"
    std::wstring pattern;      // L"*.waml"
};

struct FileDialogRequest {
    std::wstring title;
    std::wstring defaultExtension;    // 不含点
    std::vector<FileFilter> filters;
    std::wstring initialPath;         // 可空
    bool pickFolders = false;         // true = 选目录
};

struct FileDialogResult {
    bool accepted = false;
    std::vector<std::wstring> paths;  // 多选时 >1
};

// 宿主实现；framework 只声明，不实现 Win32 部分。
class IFileDialogService {
public:
    virtual ~IFileDialogService() = default;
    virtual FileDialogResult ShowOpen(const FileDialogRequest&) = 0;
    virtual FileDialogResult ShowSave(const FileDialogRequest&) = 0;
};

// 当前宿主注册的服务；未注册时所有调用返回 accepted=false。
void SetFileDialogService(IFileDialogService* service);
IFileDialogService* FileDialogService();

} // namespace wui
```

ViewModel 侧只依赖接口，测试里注入一个返回固定结果的假实现即可。

#### WAML 用法

对话框不能凭空弹，必须由用户动作触发，所以挂成**命令**：

```xml
<StackPanel Orientation="Horizontal" Spacing="8">
  <Button Content="打开…"  Command="{Binding OpenCommand}"/>
  <Button Content="另存为…" Command="{Binding SaveCommand}"/>
  <Button Content="选文件夹…" Command="{Binding PickFolderCommand}"/>
</StackPanel>

<TextBlock Text="{Binding SelectedPath, StringFormat='已选择: {0}'}"
           TextWrapping="Wrap" Foreground="TextSecondary"/>
```

#### ViewModel 用法

```cpp
class EditorVm final : public sample::ObservableObject {
public:
    EditorVm() {
        open_.Set(std::make_shared<wui::RelayCommand>([this] { OnOpen(); }));
        Make("OpenCommand", open_);
        Make("SelectedPath", SelectedPath);
    }

    void OnOpen() {
        auto* dialogs = wui::FileDialogService();
        if (!dialogs) return;                       // 无宿主：静默，不崩溃

        wui::FileDialogRequest req;
        req.title = L"打开 WAML 文件";
        req.defaultExtension = L"waml";
        req.filters = {{L"WAML 文件", L"*.waml"}, {L"所有文件", L"*.*"}};

        const auto result = dialogs->ShowOpen(req);
        if (!result.accepted || result.paths.empty()) return;
        SelectedPath.Set(result.paths.front());
    }

    wui::ObservableProperty<std::wstring> SelectedPath{"SelectedPath", L"(未选择)"};
private:
    wui::ObservableProperty<wui::RefPtr> open_{"OpenCommand"};
};
```

#### 任务拆分

| 编号 | 任务 | 验收 |
|---|---|---|
| 10b.1.1 | `IFileDialogService` 接口 + 全局注册点 | 无宿主时返回 `accepted=false`，不崩 | **✅** |
| 10b.1.2 | Win32 实现（`IFileOpenDialog` / `IFileSaveDialog` + `FOS_PICKFOLDERS` / `FOS_ALLOWMULTISELECT`） | 三种模式都能弹出并返回正确路径 | **✅** |
| 10b.1.3 | COM 生命周期（`CoCreateInstance` + `CoTaskMemFree`） | 连续弹 100 次无泄漏、无崩溃 | **✅** |
| 10b.1.4 | 宿主接入 | 示例窗口里点击能弹出 | **✅** `editor/App.cpp` 注册 Win32 实现 |
| 10b.1.5 | 假实现供无窗口测试 | `waml_interact` 能断言「命令被调用」 | **✅** 测试注入 fake；interact 显式注册 nullptr |
| ~~10b.1.6~~ | ~~`samples/files/` 示例~~ | **已并入 `samples/editor/`** | **合并** |

#### 示例：~~`samples/files/`~~ → 并入 `samples/editor/`

原计划的四个区块逐一对照后再看，全是编辑器的一部分：

| 原区块 | 合并后的归属 | 在 editor 里的位置 |
|---|---|---|
| 1 打开文件 | File ▸ Open（支持多选，每个文件成为一个标签） | `EditorVm::OpenDocument` |
| 2 另存为 | File ▸ Save as…（预设文件名、扩展名、过滤器） | `EditorVm::SaveDocumentAsImpl` |
| 3 选文件夹 | **不并入** —— 编辑器不选文件夹。`FOS_PICKFOLDERS` 仍由服务支持，只是没有示例页演示 | 平台层保留能力 |
| 4 读取预览 | 打开的文本直接成为文档内容（比「显示前 20 行」更有用） | `EditorVm::ReadTextFile` |

**为什么合并**：拆开的话，「选文件夹」那一个区块会独占一个示例，而它只是同一个对话框加一个标志位；而 1、2、4 三个区块如果单独做，会退化成「按钮 → 弹框 → 显示路径」的纯演示，**没有真实用途来暴露接线错误**。合并后它们都承担关键路径：打开的文件必须真的成为可编辑的标签，否则示例本身就不成立。这比「四个区块各点一次」严格得多。

**不做的部分**：不做最近文件、不做拖放（`WM_DROPFILES` 属另一能力）、不做路径记忆持久化。

#### 风险

| 风险 | 说明 | 应对 |
|---|---|---|
| R13 对话框阻塞 UI 线程 | 模态对话框期间不重绘 | 可接受（与系统行为一致）；不引入异步 |
| R14 COM 初始化顺序 | 宿主未 `CoInitialize` 时弹框失败 | `SampleHost` 已有 `ole32` 初始化，做成显式前置断言 |
| R15 无窗口环境 | 测试与 CI 无桌面 | 服务接口可注入假实现，测试永远不碰真对话框；`waml_interact` 显式 `SetFileDialogService(nullptr)` |

### 10b.2 动画

#### 现状与缺口

所有属性变化都是**瞬时**的：`ScrollTo` 直接改 `offset_`，`SetExpanded` 直接改 `expanded_`。UI 能工作，但没有任何过渡，`Expander` 展开是硬跳变，悬停也没有渐变。

缺三样东西：

1. **帧时钟**：没有「每 16 ms 推进一次」的驱动。目前只在有输入时 `InvalidateRect`。
2. **可插值的属性**：属性槽是 `Value` 联合体，没有「从 A 到 B 的中间态」概念。
3. **动画对象与 WAML 语法**：用什么声明一段动画。

#### 设计（分两期，先做能立住的）

**一期：帧时钟 + 隐式过渡（`Transitions`）**

不做关键帧，只做「属性变化时自动补间」。这是 90% 场景，也避免了 `Storyboard`/`Timeline` 的重型语法。

```cpp
// framework/src/core/Animation.h
namespace wui {

enum class Easing { Linear, EaseOut, EaseInOut };

// 单个属性的补间状态。由 Widget 持有，按槽位索引。
struct Tween {
    int slot = -1;
    float from = 0, to = 0;
    float elapsed = 0, duration = 0;
    Easing easing = Easing::EaseOut;
    bool active = false;
};

// 全局帧时钟：宿主在消息循环里推进，返回 true 表示仍需重绘。
bool AdvanceAnimations(float deltaSeconds);
bool HasActiveAnimations();
void SetAnimationEnabled(bool);   // 测试与快照必须关掉

}
```

驱动方式：宿主在 `WM_TIMER` 或空闲时以固定步长推进，`AdvanceAnimations` 返回 true 时 `InvalidateRect`。**快照工具必须显式关闭动画**，否则确定性哈希会随帧漂移——这条要写进 `Snapshot.cpp`。

WAML 语法（新增 `Transitions` 属性，作用于单个控件）：

```xml
<Border Background="CardBackground" CornerRadius="8"
        Transition.Duration="0.18" Transition.Easing="EaseOut">
```

可动画的属性白名单（一期只做数值型）：`Opacity`、`CornerRadius`、`Width`、`Height`、`Margin`/`Padding` 的四个分量、`ScrollViewer` 的偏移、`Expander` 的展开高度。

**二期：关键帧（`Storyboard`）**

只有一期不够用时才做——例如「点按钮让卡片左右抖动」。届时引入：

```xml
<Storyboard x:Name="Shake">
  <DoubleAnimation Target="Card" Property="Canvas.Left"
                   From="0" To="12" Duration="0.1" AutoReverse="True" RepeatCount="3"/>
</Storyboard>
```

二期依赖 `x:Name` 查找（`RelativePanel` 也需要它，见 §10a.7.1），所以两者应一起做。

#### 任务拆分

| 编号 | 任务 | 验收 |
|---|---|---|
| 10b.2.1 | 帧时钟 + `AdvanceAnimations` | 测试里手动推进时间，断言中间值单调 |
| 10b.2.2 | 数值属性补间（`Opacity` 先行） | 0→1 过渡时 `Opacity` 落在 (0,1) |
| 10b.2.3 | `Transition.*` 属性注册 + 白名单 | 未列入的属性写 `Transition.Duration` 报诊断 |
| 10b.2.4 | `Expander` 接入（高度补间） | 折叠→展开不再硬跳 |
| 10b.2.5 | `ScrollViewer` 滚轮平滑滚动 | 一格滚轮产生约 150 ms 缓动 |
| 10b.2.6 | 快照工具强制关闭动画 | 双主题哈希仍确定 |
| 10b.2.7 | `samples/animation/` 示例 | 见下 |

#### 示例：`samples/animation/`

| 区块 | 内容 |
|---|---|
| 1 注入式时钟 | 宿主 `onFrame` → `AnimationVm.Tick(dt)` → `Phase`，四个控件共读一个相位 |
| 2 Windows 式转圈 | `Kind="Ring"`：12 段圆环，亮头拖出渐隐尾巴 |
| 3 四竖条 | `Kind="Bars"`：四根圆角竖条按错位正弦波改变长度 |
| 4 五球越顶 | `Kind="Dots"`：每步最右的球沿上方半圆运动到队首，全程可见 |
| 5 经典弹跳 | `Kind="Bounce"`：三点依次抬升，即常见的输入中指示 |
| 6 阻尼移动 | 普通 `Border` 的 `TranslateX` 绑定弹簧积分出的位移：过冲后回摆，布局盒不动 |
| 7 渐隐渐显 | `Opacity` 绑定积分出的 alpha：`PaintCtx` 把透明度乘进整棵子树的颜色 |
| 8 变大变小 | `ScaleX`/`ScaleY` 绑定缓动出的系数：围绕控件中心缩放绘制结果，`Bounds()` 不变 |
| 9 暂停 / 调速 | `Toggle` 停止推进并调暗形状；`Slider` 调速度；快照固定相位 |

**渲染变换与布局属性分开**（对 R18 的回应）：等待动画之外，普通控件也需要动。为此在 `AddLayoutProps` 里加了六个 `AffectsRender` 属性（`Opacity`、`ScaleX`、`ScaleY`、`Rotation`、`TranslateX`、`TranslateY`），由 `Widget::PaintTreeAt` 在 `OnPaint` 前后压入/弹出 `PaintCtx` 的透明度与变换栈。它们是**绘制期**的，不写 `bounds_` / `desired_`，因此不会触发重排；`Width`/`Height`/`Margin` 仍然是 `AffectsMeasure`，不拿它们做逐帧动画。D2D（窗口与快照）、录制上下文和软件光栅都实现了这组栈，测试用录制输出锁定「缩放后绘制矩形变大、layoutBox 不变」。

#### 风险

| 风险 | 说明 | 应对 |
|---|---|---|
| R16 确定性快照被破坏 | 动画让同一份 WAML 在不同帧渲染不同 | 快照/测试强制 `SetAnimationEnabled(false)`，并加门禁 |
| R17 帧驱动与空闲 | 无输入时也必须重绘，否则动画不动 | 有活动动画时持续 `InvalidateRect`，结束后停止（不空转） |
| R18 属性白名单蔓延 | 什么都能动会让布局每帧重算 | 布局类属性（`Width`/`Height`）标为 `AffectsMeasure`，动画期间限制只允许少量控件使用 |
| R19 与滚动修复的交互 | 滚动偏移现在在绘制期应用（§7.15），动画改的是同一个量 | 动画只改 `offset_` 的目标值，绘制期平移逻辑不变 |

### 10b.3 实施顺序建议

先做文件选择器，再做动画。理由：文件选择器是**纯增量**（新增文件 + 一个接口 + 一个示例），不触碰任何现有渲染路径；动画要改 `Widget` 的绘制与失效流程，风险高一个量级，应等滚动那批修复稳定之后再动。

两者都不阻塞 `binding` / `theming` 示例——那两个仍不依赖任何新能力，可以并行先做。

---

---

## 10c. 菜单 / 工具栏 / 多标签编辑界面（已实现能力）

这一组是**面向真实编辑器应用**的能力，比控件本身重要得多：真正的程序都有一个菜单栏、一条工具栏、一排标签页，以及「关掉时有未保存改动怎么办」。

本节保留当时的缺口清单作为历史记录；实现状态以 §15b 的 3b.B 为准，菜单、工具栏溢出、多标签、模态与未保存提示均已完成。

### 10c.1 共同缺口

| 缺口 | 影响 | 目前状态 |
|---|---|---|
| **浮层（Popup/Flyout）** | 菜单下拉、右键菜单、标签溢出列表都靠它 | 历史缺口：**已完成**（根节点 `OverlayLayer` + 点外关闭 + 边缘翻转，§15b.3b.B） |
| **模态（ContentDialog）** | 「未保存，是否保存？」必须模态 | 历史缺口：**已完成**（遮罩 + 吞键式焦点约束，§7.18 / §15b.3b.B） |
| **单选模型（Selection）** | 标签栏要知道「当前是哪个」 | **没有**。`ListBox` 连选中都不支持 |
| **命令路由** | 菜单项与工具栏按钮调用同一个动作，且随焦点变化启用/禁用 | 只有控件级 `Command`，无全局路由 |

前两项已在 §10a.7 的 P1 里登记为「16 个控件被浮层卡住」。本节把它们**提前**，理由见 10c.4。

### 10c.2 控件与能力

#### 菜单

| 项 | 说明 | 新增能力 |
|---|---|---|
| `MenuBar` | 顶部横排（文件 / 编辑 / 查看） | 布局 + 浮层 |
| `MenuBarItem` | 一个可下拉的顶级项 | 浮层锚点 |
| `MenuFlyout` | 下拉面板 | **浮层** |
| `MenuFlyoutItem` | 单个菜单项（含图标、快捷键文本、禁用态） | 浮层内容 |
| `MenuFlyoutSeparator` | 分隔线 | 无（复用 `Line`） |
| `MenuFlyoutSubItem` | 二/三级子菜单（可继续嵌套） | 同一浮层内递归绘制 + 位置翻转 |

WAML 形态（`Flyout` 是附加属性形式，与 WinUI 一致）：

```xml
<MenuBar>
  <MenuBarItem Title="文件">
    <MenuFlyout>
      <MenuFlyoutItem Text="新建"  Accelerator="Ctrl+N"
                      Command="{Binding NewCommand}"/>
      <MenuFlyoutItem Text="打开…" Accelerator="Ctrl+O"
                      Command="{Binding OpenCommand}"/>
      <MenuFlyoutSeparator/>
      <MenuFlyoutItem Text="保存"  Accelerator="Ctrl+S"
                      Command="{Binding SaveCommand}"
                      IsEnabled="{Binding CanSave}"/>
      <MenuFlyoutSubItem Text="导出">
        <MenuFlyout>
          <MenuFlyoutItem Text="导出为 PNG" Command="{Binding ExportPngCommand}"/>
          <MenuFlyoutItem Text="导出为 SVG" Command="{Binding ExportSvgCommand}"/>
        </MenuFlyout>
      </MenuFlyoutSubItem>
    </MenuFlyout>
  </MenuBarItem>
  <MenuBarItem Title="编辑">…</MenuBarItem>
</MenuBar>
```

#### 工具栏

| 项 | 说明 | 新增能力 |
|---|---|---|
| `CommandBar` | 横排按钮组，可分主次区 | 布局 + 溢出 |
| `AppBarButton` | 图标 + 可选文字 | 图标（依赖 `Image`/`SymbolIcon`） |
| `AppBarToggleButton` | 可切换的工具栏按钮 | 复用 `ToggleButton` |
| `AppBarSeparator` | 竖分隔线 | `Line` 旋转或专用绘制 |
| 溢出（`IsCompact`） | 窗口窄时收进「⋯」 | 浮层 + 测量反馈 |

```xml
<CommandBar>
  <CommandBar.PrimaryCommands>
    <AppBarButton Icon="New"  Label="新建" Command="{Binding NewCommand}"/>
    <AppBarButton Icon="Save" Label="保存" Command="{Binding SaveCommand}"/>
    <AppBarSeparator/>
    <AppBarToggleButton Icon="Bold" Label="粗体" IsChecked="{Binding IsBold}"/>
  </CommandBar.PrimaryCommands>
</CommandBar>
```

#### 多标签

| 项 | 说明 | 新增能力 |
|---|---|---|
| `TabView` | 标签条 + 内容区 | **单选模型** + 横向滚动 |
| `TabViewItem` | 单个标签（标题 / 可关闭 / 内容） | 关闭按钮 + 脏标记 |
| 关闭 / 新增 | 每个标签的 `×`，末尾的 `+` | 命令 + 命中测试 |
| 溢出 | 标签过多时出现下拉列表 | 浮层 |
| 拖拽重排 | 可选，二期 | 拖放（`WM_DROPFILES` 之外的自定义拖拽） |

```xml
<TabView ItemsSource="{Binding Documents}"
         SelectedItem="{Binding ActiveDocument, Mode=TwoWay}"
         AddTabCommand="{Binding NewDocumentCommand}"
         CloseTabCommand="{Binding CloseDocumentCommand}">
  <TabView.ItemTemplate>
    <DataTemplate>
      <StackPanel Orientation="Horizontal" Spacing="6">
        <TextBlock Text="{Binding Title}"/>
        <!-- 未保存标记：有改动时显示 • -->
        <TextBlock Text="•" Foreground="Accent"
                   Visibility="{Binding IsDirty, Converter=...}"/>
      </StackPanel>
    </DataTemplate>
  </TabView.ItemTemplate>
</TabView>
```

> ⚠️ `Visibility` 与转换器当前都不存在，见 10c.3 的「绑定层补强」。

#### 未保存提示

这是本组里**唯一纯粹的流程问题**，也是最能体现 MVVM 价值的地方：

| 场景 | 行为 |
|---|---|
| 关闭单个标签 | 若 `IsDirty` → 弹确认（保存 / 不保存 / 取消） |
| 关闭窗口 | 逐个检查脏文档；多个脏文档可「全部保存」 |
| 切换到另一文档 | **不提示**（改动仍在内存，只是焦点变了） |

流程设计——**ViewModel 决定「问不问」，View 负责「怎么问」**：

```cpp
class DocumentVm {
public:
    void RequestClose() {
        if (!IsDirty.Get()) { Closed.emit(); return; }
        // 交给宿主弹窗：ViewModel 不持有对话框
        pendingClose_ = true;
        PromptCloseRequested.emit(FileTitle.Get());
    }

    // 宿主在用户选择后回调
    void ResolveClose(CloseChoice choice) {
        if (choice == CloseChoice::Save)     { Save(); Closed.emit(); }
        else if (choice == CloseChoice::Discard) { Closed.emit(); }
        // Cancel: 什么都不做，标签保留
        pendingClose_ = false;
    }
};
```

宿主侧用 `ContentDialog` 呈现三选一，按钮文案与默认按钮（Enter 触发「保存」还是「取消」）由 View 决定——**危险操作默认应落在「取消」上**。

### 10c.3 依赖的框架补强

菜单/工具栏/标签栏本身是「注册类型 + 实现 Measure/Arrange/OnPaint」，真正的成本在下面四项：

| 编号 | 补强项 | 说明 | 阻塞谁 |
|---|---|---|---|
| 10d.3.1 | **浮层子系统** | `PaintCtx` 增加「在当前控件之上绘制」的层；点外关闭；窗口边缘翻转；z-order | 菜单、子菜单、溢出列表 |
| 10d.3.2 | **模态遮罩** | 全窗口半透明层 + 焦点陷阱 + Esc 关闭 | 未保存提示 |
| 10d.3.3 | **单选模型** | `Selector` 基类：`SelectedIndex`/`SelectedItem`/`SelectionChanged`，`ListBox` 也接入 | `TabView`、未来的 `ComboBox` |
| 10d.3.4 | **命令路由** | 焦点所在控件 → 向上冒泡找处理器；快捷键分发（`Ctrl+S`） | 菜单快捷键、工具栏启用态 |
| 10d.3.5 | **绑定层补强** | `Visibility` 属性（`Visible`/`Collapsed`）+ `BoolToVisibility` 转换器 | 脏标记、禁用态的更复杂表达 |

**`Visibility` 值得单独说**：目前只能绑 `IsEnabled`，而「按条件显示/隐藏」在标签栏（脏标记）、信息栏、空状态里到处都是。它比浮层便宜得多，应该**先单独做完**——不等浮层。

### 10c.4 实施顺序

分成四批，每批独立可交付。**四批已全部完成**（本轮）：

| 批次 | 内容 | 依赖 | 可验收的成果 | 状态 |
|---|---|---|---|---|
| **A** | `Visibility` + `BoolToVisibility` | 无 | 能按条件隐藏元素；标签脏标记可用 | **✅** |
| **B** | 单选模型 + `TabView` / `TabViewItem` | A | **多标签切换、关闭、新增**都能工作；关闭暂不提示 | **✅** |
| **C** | 浮层 + `MenuBar` / `MenuFlyout` / `CommandBar` | A | 菜单可下拉、工具栏可溢出 | **✅** |
| **D** | 模态 + 未保存提示 | B | 关脏标签时弹出「保存/不保存/取消」 | **✅** |

**为什么这样排**：

- **A 最先**，因为它最便宜且立刻被 B 用上；单独做它也能改善现有示例（`InfoBar` 之类）。
- **B 排 C 之前**，尽管「多标签」听起来比「菜单」复杂。原因是：`TabView` 只需要**单选模型**（已能被 `ListBox` 复用），不需要浮层；而菜单没有浮层根本无法实现。先做能独立成立的那个。
- **C 的浮层**是这一整组的最大单项成本，但它同时解锁 P1 里的 16 个控件（`ComboBox`、`Flyout`、`ToolTip`、`ContentDialog`、`AutoSuggestBox`……），所以一次投入回报最大。
- **D 最后**，因为它是 B 和 C 的组合应用，本身不引入新机制。

**批次 C 的实际落地形态**（与规划略有出入，记录理由）：

| 规划项 | 实际实现 | 为什么 |
|---|---|---|
| `Popup` / `Flyout` 控件 | **`OverlayLayer` 接口**，不是控件 | 浮层不进布局树，做成控件会「参与测量但不可见」，反而要处处特判 |
| 独立的 `MenuFlyout` 弹出控件 | 菜单层 + `PopupMenuItem` 数据模型 | 菜单内容是数据而不是控件树，ViewModel 才能构造它（见 §10c.2 的取舍） |
| 命令路由（`10d.3.4`） | **宿主级快捷键表** + 焦点控件优先 | 命令路由要「向上冒泡找处理器」，需要控件注册表；快捷键表覆盖了 `Ctrl+N/O/S/W` 且只需一次查找 |
| 焦点陷阱 | 模态层**吞掉所有键**（含 Tab） | 完整焦点陷阱需要焦点链；吞键达到同样效果且没有新状态 |

### 10c.5 示例：`samples/editor/`

这是**第三个示例**（顺序上紧跟 `list`），也是第一个「像真实程序」的示例：一个多文档文本编辑器骨架。它同时吸收了原计划的 `files` 示例。

**实现文件**：`samples/editor/` = `Editor.waml`（39 节点 / 22 绑定）+ `EditorVm.h` + `EditorVm.cpp` + `App.cpp` + `resources/`。

| 区块 | 内容 | 验证方式 |
|---|---|---|
| 1 菜单栏 | File（New/Open/Save/Save as/Close▸）/ Edit / Help | `interact` 第 9 项：下拉、点项执行命令、关闭、释放浮层槽 |
| 2 工具栏 | New / Open / Save / Close / Reopen | `interact` 第 10 项：宽窗全显示、窄窗溢出 |
| 3 标签栏 | 三个初始文档：切换、`×` 关闭、`+` 新建、脏标记 • | `interact` 第 1–3 项 |
| 4 编辑区 | `TextBox` TwoWay 绑 `ActiveContent`，多行折行显示 | `interact` 第 4 项：打字 → 脏标记出现；删掉 → 恢复干净 |
| 5 状态栏 | 路径 + saved/modified + 标签数 | 快照目视 + `interact` 第 11 项（空文档时回落文案） |
| 6 未保存提示 | 关脏标签 → 保存 / 不保存 / 取消 | `interact` 第 6–8 项：提示出现、标签仍在、取消保留、放弃移除 |
| 7 文件对话框联动 | File ▸ Open 真实弹出并成为新标签；Save as 落盘 | `EditorVm::OpenDocument` / `SaveDocumentAsImpl`；无窗口时服务为 nullptr |

**三条被刻意编码的规则**（`EditorVm.h` 顶部注释，也是这个示例真正的教学内容）：

1. **ViewModel 决定「问不问」，View 决定「怎么问」**。`EditorVm` 里没有任何对话框对象，它只把 `PromptOpen` / `PromptMessage` 置真；`ContentDialog` 是 WAML 里声明一次的那个元素。这条让整个关闭流程可以在无窗口环境里被断言（`interact` 第 6–8 项就是这么做的）。
2. **关闭脏文档不能丢数据**。所有入口（`×`、菜单、未来的窗口关闭）都汇到 `RequestClose`，而「取消」分支**什么都没删** —— 因为删除发生在用户同意之后。
3. **「脏」是内容而不是标志位**。`Document::RecomputeDirty` 拿当前文本与打开/保存时的快照比较，所以「打一个字再删掉」会回到干净状态。存一个 `bool dirty` 的写法做不到这一点（与 §7.2 同族：状态漂移）。

**快捷键**：`Ctrl+N/O/S/W` 通过 `HostOptions::accelerators` 注册，`ParseAccelerator` 与菜单上的 `Hint="Ctrl+N"` 用**同一个字符串**解析，所以菜单显示的快捷键和真正生效的快捷键不会漂移（R23：焦点控件先拿到按键，输入框里的 `Ctrl+A` 仍是选文字）。

**与原计划的差异**：原第 5 区块「关闭窗口守卫」未单独做 —— 关窗口时的逐个询问需要 `WM_CLOSE` 拦截与「全部保存」批量流程，而它的核心机制（模态 + 脏检查）与第 6 区块完全相同，只是多一层循环。留作 v0.8 收尾项：它不引入新能力，却是真实使用中最容易出问题的地方，先让单标签流程稳定更划算。

### 10c.6 风险

| 编号 | 风险 | 影响 | 应对 | 结果 |
|---|---|---|---|---|
| R20 | 浮层的 z-order 与裁剪冲突 | `ScrollViewer` 的 clip 会裁掉弹出的菜单 | 浮层不走子树绘制，而是挂在根节点的「顶层列表」里 | **✅** `Widget::SetOverlay` 转发到根，`PaintTreeAt` 在整树之后绘制 |
| R21 | 焦点陷阱不完整 | 模态期间 Tab 能跑到背后控件 | 模态期间命中测试短路 | **✅ 简化方案**：`DialogLayer::OnKeyDown` 吞掉所有键（含 Tab），不需要焦点链 |
| R22 | 标签关闭时绑定泄漏 | 关掉标签后旧树仍订阅 VM | 关闭前 `DetachBindings()` | 部分：`ListBox::RebuildItems` 已 detach；`TabView` 的内容是**单个复用子树**，不发散新建，所以不产生新订阅 |
| R23 | 快捷键与 `TextBox` 冲突 | 在输入框里按 `Ctrl+A` 应全选文字而非触发菜单 | 命令路由先给焦点控件一次机会，未处理才冒泡 | **✅** `WM_KEYDOWN` 顺序：浮层 → 焦点控件 → 快捷键表 |
| R24 | 脏标记判定不准 | 撤销回初始状态后仍显示「已修改」 | 记录「初始快照哈希」，内容相同即视为干净 | **✅** `Document` 直接比较文本与 baseline（`RecomputeDirty`） |
| R25 | 标签过多时布局退化 | 每个标签都参与测量，几十个时变慢 | 逐期：先做横向滚动，溢出下拉放二期 | 一期：标签宽度缓存 + 条带可横向滚动 |

### 10c.7 不做

| 项 | 原因 |
|---|---|
| 拖拽重排标签 | 需要自研拖放（非 `WM_DROPFILES`），成本高于收益，二期再议 |
| 标签浮动成独立窗口 | 需要多窗口管理，另一个量级 |
| 撤销/重做栈 | 这是文档模型（`UndoStack`）而非 UI 能力，可由示例自己实现 |
| 富文本编辑 | `RichEditBox` 属 P2，与 GUI 框架层无关 |

---

## 10d. Python 驱动的示例（`samples/basic_py`）

**目标**：验证「ViewModel 可以由外部运行时提供」这一架构边界——UI 引擎、WAML、绑定全部留在 C++，ViewModel 用 Python 写。两种运行方式共用同一份实现：

| 方式 | 进程 | 入口 |
|---|---|---|
| `python main.py` | 系统 CPython | Python 加载 `_wui.pyd`，宿主在 Python 线程上跑消息循环 |
| `waml_basic_py.exe` | C++ 启动器 | 嵌入系统 CPython → `import main` → `main()`；不复制任何 Python DLL |

**桥接契约**：Python VM 在 `_wui_props` 里声明每个绑定属性的种类（`text`/`int`/`float`/`bool`/`command`）；native 侧为每个属性生成一个 `IPropertySource`、为每个 callable 生成一个 `ICommand`。Python 写入经 `ObservableObject.__setattr__` → `_wui._notify` → `NotifyFromPython()` 通知 binding；View 写入经 `WriteFromView()` 写回 Python 属性并调用 `on_changed(name, value)`，派生文本留在 ViewModel。`updating_` 标志是回声抑制，与 `Binding` 内部同构。

**为支持外部源而对框架做的两处小改动**：
1. `PropertyTable::Add(name, IPropertySource*)` 重载——原模板只接受 `ObservableProperty<T>&`，外国运行时的源无法注册；
2. `HostOptions::markupPath` + `sample::Shutdown()`——前者避开「`python main.py` 下命令行首参是 main.py 而非 WAML」的误判；后者保证 PyObject 引用在 `Py_FinalizeEx()` 之前释放。

**踩到的坑（都已固化在代码注释里）**：
- CMakeLists 当时 `add_test(NAME unit ...)` 重复，configure 直接失败；框架源文件列表也落后于 `build.ps1`（缺 Animation/VisualStates/TextInput/TextInputWin32）。本次同步。
- `Python3::Module`/`Python3::Python` 在 Windows 上链接的是 `pythonXY.lib`；稳定 ABI 必须显式链接 `python3.lib`，并且**包含 Python.h 的翻译单元也要定义 `Py_LIMITED_API`**，否则 `pyconfig.h` 的 `#pragma comment(lib,"python311.lib")` 会悄悄把它拉回来。
- 本机 CPython 3.11 的 `EXTENSION_SUFFIXES` 只有 `.cp311-win_amd64.pyd` 和 `.pyd`，**没有 `.abi3.pyd`**；模块文件名因此用 `_wui.pyd`，「稳定 ABI」由编译宏而非文件名表达。
- `PyMem_RawFree` 不在稳定 ABI 中，`Py_DecodeLocale` 的缓冲区按进程生命周期保留；`PyConfig` 也不在 `python3.lib` 里，启动器用 `Py_SetProgramName` + `Py_InitializeEx`。
- GUI 子系统没有 stderr，启动器把 Python 的 `sys.stderr` 指向 exe 旁的 `python_error.log`，否则导入失败完全不可见。

**验证**：`python main.py --selftest` 与 `waml_basic_py.exe --selftest` 均输出 `SELFTEST OK`、`binding errors: 0`，且 exe 目录中没有 Python DLL。

---
# 第五部分：迭代路线

> 示例建设与框架迭代**并行推进**。示例矩阵见 10a；下面每轮的示例交付项都已标注对应小节。

## 11. 迭代 0：示例地基（v0.5.x）← 先做这个

在铺开多个示例之前，先把重复的宿主代码抽出来，否则六个示例会有六份 Win32 窗口 + D2D 初始化。

| 任务 | 说明 | 验收 |
|---|---|---|
| 0.1 抽出共享宿主 | `samples/shared/AppHost.{h,cpp}`：窗口、D2D、DPI、输入分发、主题 | 现有 gallery 改为调用它，行为不变 |
| 0.2 页面与宿主解耦 | 宿主只认「一个根 Widget + 一个 DataContext」 | 换 WAML 不改编译单元 |
| 0.3 抽出示例资源 | `resources/` 的 rc/manifest/ico 提到 `samples/shared/resources/` | 各示例共享同一份图标与清单 |
| 0.4 `samples/basic/` | 五个基础控件示例（10a.2） | ✅ 已交付 |
| 0.5 `build.ps1` 目标 | `basic` 目标 + 产物 `waml_basic.exe` | `pwsh -File build.ps1 basic` |

**为什么先做 0.1–0.3**：不做的话，后面每加一个示例就多一份复制粘贴，违反「框架不认识示例」的原则，也会让 §R6（代码漂移）提前发生。

## 12. 迭代 1：~~可导航的 Gallery 骨架~~ → **已取消**

原计划做一个带侧栏导航的单体应用：多页资源打包、VM 驱动路由、文件级引用其他示例的 WAML。

**取消理由**：这套设计的目的是「把六个示例组织成目录」，但六个示例本身已经是独立可执行文件，`build.ps1` 一条命令全部构建。为了在应用内部再模拟一次导航，需要引入多页资源枚举、路由、跨示例文件级引用三套机制——**每套都只为这一个应用服务**，而换来的是「不用关窗口就能切页」。

更关键的是它和工程质量冲突：文件级引用要求 gallery 在构建期读取 `samples/*/` 的源文件，这会让示例的构建产物依赖彼此的源码树，一处 WAML 语法错误会同时打挂多个目标。

**保留的部分**：其中「多文档资源打包」在单示例需要分页时仍有价值（例如 `theming` 示例要演示多种主题）。真到那时再单独评估，不作为路线节点。

**同期交付示例**：`binding/`、`theming/`（见 10a.3、10a.5），均不依赖任何新能力。

## 13. 迭代 2：布局与样式补齐（v0.7）

| 任务 | 说明 | 状态 |
|---|---|---|
| 2.1 `Grid` 控件 | 行列定义 + 跨行列 | **✅ 已完成** |
| 2.2 `Style` / `Setter` | 具名样式，可 `BasedOn` | **✅ 已完成** |
| 2.3 `ResourceDictionary` | WAML 内定义颜色/尺寸常量 | **✅ 已完成**（具名字面量） |
| 2.4 等宽字体 | FontFamily 属性 | **✅ 已完成**（测量与绘制均传递字体名，含等宽族识别） |
| 2.5 `StackPanel` 的 `Justify` | Start/Center/End/SpaceBetween | 待做 |
| 2.6 **`Trigger`** | 「属性等于某值时追加 setter」，激活/恢复两态 | **✅ 已完成** |

**风险（已消解）**：属性优先级（本地值 > 样式 > 默认值）需明确并测试 —— 见下方 §13.1，三条优先级各有一个测试锁定。

### 13.1 `Style` 的实现与取舍

**语法**（`<Style>` 是资源元素，不是控件，因此不占位、不计入子元素数量）：

```xml
<Style x:Key="Surface" TargetType="Border">
  <Setter Property="Background" Value="CardBackground"/>
  <Setter Property="BorderThickness" Value="1"/>
</Style>
<Style x:Key="EditorSurface" TargetType="Border" BasedOn="{StaticResource Surface}">
  <Setter Property="Background" Value="ControlFill"/>
</Style>

<Border Style="{StaticResource EditorSurface}" BorderThickness="0,1,0,0"/>
<!--                                  ↑ 本地值覆盖样式，这是设计的重点 -->
```

| 决策 | 选择 | 理由 |
|---|---|---|
| 何时解析 | **加载期**，不是绘制期 | `Setter` 写了类型上不存在的属性 → 带行号的加载错误；写成绘制期查找，拼错就是**静默无效**（§7.2 同族） |
| 优先级 | 本地值 > 样式链（基类在前）> 默认值 | 写在内联的属性必须赢，否则样式只能靠删掉才能局部覆盖 |
| `BasedOn` | 链式，**基类先应用** | 派生样式覆盖基类，符合继承语义 |
| `TargetType` 不同能否 `BasedOn` | **不允许** | 「从 Button 样式派生一个 TextBlock 样式」是笔误，不是特性 |
| `Style` 声明位置 | 任意位置，**先于使用也先于声明** | 整棵树先收集再验证；要求「先声明后使用」是一条没有理由的规则 |
| `Setter` 里的绑定 | **显式拒绝** | 样式持有的是「对所有使用者相同的字面量」，没有 per-instance 源可读；拒绝好过接受后静默不生效 |
| 模板内是否生效 | **是** | `CloneTree` 必须搬运 `style` 指针；漏掉会让「模板外的相同标记有样式、列表行没有」 |

**优先级的三条测试**（`waml_tests.exe style`）：无本地覆盖 → 样式生效；有本地覆盖 → 本地赢且样式其余项仍生效；`BasedOn` → 派生赢、基类项继承。

### 13.2 `ResourceDictionary` 的实现与取舍

**语法**（元素名只是分组，值是元素体）：

```xml
<ResourceDictionary>
  <Color x:Key="Brand">#0A84FF</Color>
  <Number x:Key="CardRadius">6</Number>
  <Thickness x:Key="StatusPad">14,8,14,8</Thickness>
</ResourceDictionary>
```

| 决策 | 选择 | 理由 |
|---|---|---|
| 形状 | **具名字面量表**，不是对象树 | 真正缺的能力是「这个颜色只写一次」；值树会引入生命周期、可变性与类型系统，回报不成比例 |
| 替换时机 | **类型转换之前** | 于是同一个名字可以当颜色、数字、或整个 `Thickness` 用，不必为每种类型做一套资源 |
| 能否互相引用 | 可以，**深度上限 8** | 调色板可以分层；有上限才能把循环变成诊断（WAML0207）而不是死循环 |
| 用在哪 | 属性、`Setter` 的 `Value`、`BasedOn`、`Style` 本身都可以 | 一个 `{StaticResource X}` 语法覆盖全部引用点，用户不用记四种写法 |
| 与标记扩展的关系 | **在绑定解析之前**替换 | 否则 `{StaticResource X}` 会被当成未知标记扩展（实测就是这么失败的） |

> 实测踩到的坑：把替换放在「是不是绑定」判断**之后**时，`Background="{StaticResource Brand}"` 报 `unsupported markup extension 'StaticResource'`；`Setter` 里则报「必须是字面量」。两处都改成先展开、再判断，才是正确的顺序。

**为什么不做 `{x:Static}` / `VisualState`**：那是另一层（状态与模板选择），而本轮要解决的是「重复的字面量」和「按值换外观」。`VisualState` 需要状态机与过渡动画，等 `animation` 落地后再做才有意义，否则会设计出一套只能用 `Setter` 模拟的状态机。

### 13.3 `Trigger` 的实现与取舍

**语法**（写在 `<Style>` 里，与 `<Setter>` 并列）：

```xml
<Style x:Key="Tinted" TargetType="CheckBox">
  <Setter Property="Background" Value="CardBackground"/>
  <Trigger Property="IsChecked" Value="True">
    <Setter Property="Background" Value="ControlFill"/>
  </Trigger>
</Style>
```

| 决策 | 选择 | 理由 |
|---|---|---|
| 何时求值 | **运行时**，这是它和 `Setter` 唯一的本质区别 | 条件取决于运行中的值，加载期无法回答 |
| 恢复方式 | **记录激活前基线**，条件不再成立时写回 | 就地覆盖、事后重算是**错的**：停用的触发器会把值永久留在元素上（勾选框取消勾选后仍是高亮色） |
| 与本地值的关系 | **触发器不写本地设置过的槽位** | 本地 > 样式，而触发器属于样式；否则内联 `FontSize="11"` 会在触发器一激活时被悄悄改掉 |
| 基线记录时机 | **只在该触发器首次激活时** | 第二次激活时槽位已持有触发值，把它记成基线会让停用变成空操作 |
| 多个触发器 | **两趟**：先全部停用，再全部激活 | 单趟会让 A 的输出改变 B 的条件，结果取决于声明顺序 |
| 继承 | 沿 `BasedOn` 链收集，基类在前 | 与 `Setter` 同一规则 |
| 能否监视 `Ref` 属性 | **拒绝**（WAML0104） | 对象没有值相等语义，比较必然任意 |
| 空触发器的 `Trigger` | **加载错误**（WAML0106） | 永远不会生效的条件；报错好过让人猜「为什么没反应」 |
| 无触发器的元素 | **不分配宿主** | 绝大多数控件没有触发器，不该为此付出每个元素的代价 |
| 重入保护 | 宿主写槽位时置 `writing_`，回调直接返回 | 触发器可以监视自己写的属性，没有这层会无限重入 |

**§7.22 生命周期缺陷（本轮最难的一个）**

现象：所有触发器测试都显示 `ActiveCount()==1`，但属性值**一点没变**。

根因：`StyleTriggerHost` 的状态里存的是 `const StyleTrigger*`，指向 `CompiledDocument::styles` 里的 `StyleDesc`。而 `waml_interact` / 测试的用法是「`Compile` → `Instantiate` → 丢弃 `unique_ptr<CompiledDocument>`」——widget 树比它来自的文档活得更久。文档一销毁，宿主读到的是已释放内存，`triggers[i].setters` 变成空 vector，于是 `Activate` 循环零次、`active=true` 但什么都不写。

它「看起来像逻辑正确」是因为 `active` 标志在宿主自己的内存里，不受影响；只有指向外部的数据是垃圾。

**修复**：`StyleTriggerHost` 自己持有 `shared_ptr<const vector<shared_ptr<StyleDesc>>>`，`NodeDesc` 也携带同一份。宿主从此自给自足，不依赖任何外部生命周期。

**教训**：

- **「解析期的数据结构被运行期对象引用」必须有共享所有权**。加 `const X*` 的时候要问一句「X 的所有者是谁，活多久」。
- 这个 bug 的症状极具误导性：**状态变量是对的，被观察的数据是错的**。`ActiveCount()` 这种自省接口反而让人相信逻辑没问题。断言必须落在**效果**上（属性值变了没），不能只看「触发器认为自己激活了」。
- 如果当时只做单元测试、不做页面级验证，这个 bug 会漏掉——它需要「文档被释放、树还活着」这个真实使用模式。`waml_interact` 正是这个模式。

### 13.4 `FontFamily` 与 P1 弹出层

**`FontFamily`：为什么是尾部默认参数**

`ITextService::Measure`/`LineHeight` 和 `PaintCtx::DrawText` 有约 147 处调用点。给它们加一个必填参数意味着全量改写，而其中几乎没有人用得上字体族。所以加的是**带默认值的尾参**：

```cpp
virtual Size Measure(const std::wstring&, float, int, const std::wstring& family = L"") = 0;
```

代价是每个实现多一个参数、几个缓存键要多带上字体族。**缓存键是最容易漏的地方**：DWrite 的 layout 缓存、渲染器的 format 缓存都以「字号+权重」为键，不把字体族并进去，第二个字体就会拿到第一个的格式——而且只在同一尺寸出现两种字体时才复现。

headless 文本服务让等宽族名用 **0.6 em** 而不是 0.55 em 的字宽。这不是为了好看：它让 `FontFamily` 在**没有 DWrite 的布局测试里可观测**。否则这个属性会变成"测试覆盖了但从未真正验证"的那种功能。

**`ComboBox`：字符串列表，不是模板集合**

一项就是一行字符串，所以 `Items` 是 `;` 分隔的文本。为什么不是逗号：真实数据里就有「Paris, France」，一个会撞上数据的分隔符比一个不好看的分隔符糟糕得多。真正的项模板（`ItemsSource` + `DataTemplate`）需要的是模板集合而非字段集合——`ListBox` 在 v0.11 已经有了窗口化版本（§7.29），但 `ComboBox` 的弹出列表还没接上去，在这里假装支持只会得到一个"模板被静默忽略"的控件。

`SelectedText` 从 `SelectedIndex` **派生**并写回槽位，所以绑哪个都不会矛盾。方向键在收起状态下直接改选中项（Windows 惯例）——必须先展开才能改值的下拉框会被认为反应迟钝。

**`Flyout`：内容离开控件树**

这是它与菜单最本质的差别：菜单画的是一个行数据模型，`Flyout` 承载**真实控件**。所以它必须在打开时把声明的子控件从树里**取出来**放进浮层：

- 留在树里 → 被父布局 `Measure`，收起的弹层仍然占位
- 留在树里 → 被上层的 `ScrollViewer` 裁剪（浮层就是为解决这个而存在的）

关闭时的三种路径（点外、`Esc`、业务写 `IsOpen`）全部收敛到槽位，这也是 §7.25 那个缺陷的成因。

**`ToolTip`：故意不是浮层**

它 `HitTest` 恒返回空，点击穿透到下面的控件。走浮层会有两个问题：浮层会夺走决定"何时隐藏"的悬停状态；而且浮层在指针按下时会关闭/吞掉事件，工具提示正好在用户动手的那一刻消失。`Flyout` 是给用户**操作**的东西，`ToolTip` 只是给元素**贴标签**。

代价是气泡画在元素自己占的空间里，可能被过紧的父容器裁掉——换来的是不介入事件分发。





### 13.5 `VisualState` 与动画

**为什么 `VisualState` 不能用 `Trigger` 实现**

这是这一层存在的唯一理由，值得写清楚。`Trigger` 监听"属性等于某值"——元素自己就知道条件是否成立。但**"指针正按在它上面"不是属性**：没有任何绑定能观察到它，也没有槽位可以比较。悬停和按下完全由输入层决定，所以必须有一套"由外部选择状态"的机制。

于是两者分工明确，且都能在加载期校验：

| | 谁决定 | 典型用途 |
|---|---|---|
| `Trigger` | 元素自己，看属性 | 勾选后变色、无文档时变灰 |
| `VisualState` | 输入层 | `PointerOver` / `Pressed` / `Focused` / `Disabled` |

**状态优先级与恢复**

「本地 > 视觉状态 > 样式 > 默认」。状态赢样式，因为它是更具体更晚的决定；输给本地值，理由与触发器相同。

离开状态必须**恢复**。做法是进入时把被改动的槽位原值存进 `saves_`，离开时写回。这样 `Normal` 不必把其它状态的每个属性再声明一遍——那会让每加一个状态就要在 `Normal` 里补一行，是最容易漏的形状。

**`Normal` 必须隐式存在**。它是"没有任何状态修饰"。若当成"未知状态名"忽略掉，上一个状态的值会永久留在控件上——§7.26 就是这个。

**时间注入，不读系统时钟**

`AnimationHost::AdvanceAll(dt)` 由调用方给秒数。宿主从 `QueryPerformanceCounter` 算真实 `dt`（并钳制到 0.1 s，否则窗口拖动或休眠恢复后一个巨大的 `dt` 会把所有动画一次跳到终点）；测试给精确的 `1/60` 并断言中间值。

内部读时钟会让每个动画测试天生不稳定——这是不可接受的取舍，因为动画的价值恰恰在于"中间过程正确"，而中间过程只有靠精确时间才能断言。

**动画插值什么、不插值什么**

只插值 `Number`、`Color`（字面量）、`Thickness`。`Text`/`Ref`/`Bool` 在终点一次性切换：插值字符串没有意义，假装能做到只会在前 0.2 秒产生垃圾。

token 颜色（`Accent`、`CardBackground` 等）**不插值**，直接切换。token 由绘制器按主题解析，两个 token 之间的数值混合会得到一个既不属于亮色也不属于暗色的颜色。

**中断时从当前值续接**

新时间线在已有动画的槽位上接管时，`from` 取**当前值**而不是声明的起点。否则快速悬停再移开会让控件先跳回起点再往前走，肉眼可见的抖动。

**布局属性不做动画**

改 `Width`/`FontSize` 会触发重排，一帧里反复重排的代价与收益不成比例。目前的状态过渡只动绘制属性。



### 13.6 `PopupBase`、`Popup` 与 `AutoSuggestBox`

**为什么把三处逻辑抽到一个基类**

`Flyout` 和 `ComboBox` 原本各有一份"取出声明的子控件、装进浮层、关闭时复位标志"的实现。它们不只是重复，而是**重复了同一个缺陷**（§7.25 的 `ownLayer_` 漂移）。把这段抽进 `PopupBase` 之后：

- 关闭路径收敛到一处（`OnSlotChanged` 的 `IsOpen` 分支）
- 子类只回答两件事：**长什么样**、**何时打开**
- 新增第三种弹层（`Popup`、`AutoSuggestBox`）不再需要重新实现一遍关闭约定

`PopupBase::OpenWith` 里还有一条自愈规则值得记：

```cpp
if (ownLayer_ && root->Overlay() == nullptr) ownLayer_ = false;
```

宿主可能在控件不知情的情况下摘掉浮层（窗口销毁、测试用例之间复位）。此时标志位说"开着"、根上其实什么都没有；**相信根，不相信自己的标志**——否则控件会永远拒绝打开，症状与 §7.25 一模一样但成因完全不同。

**`Popup` 是最小原语**

它只做"把声明的子控件显示在控件旁边"，不掺任何筛选或选择逻辑。保留它而不是让作者直接用 `Flyout`，是因为"在这里开个卡片"本身就是正当需求，多一层约定反而是负担。

**`AutoSuggestBox` 的两个关键决定**

*筛选用子串，不用前缀*。用户更常输入词中间的特征片段（"lon" → London、"se" → Seattle/Seoul）。前缀匹配会把这类输入判成无结果，而"无结果"在下拉框里表现为**列表根本不出现**，用户会以为控件坏了。

*每次按键都从槽位重读文本*。它没有光标模型（刻意如此：看不见光标的建议框仍然能正确输入，而光标意味着为这一个特性重写 `TextBox`）。但"缓冲区为空才同步"是错的，见 §7.27。

**槽位驱动打开需要子类参与**

`IsOpen` 是 TwoWay，ViewModel 可以把它设为 true。但基类只知道"该开一个浮层"，不知道**里面放什么**——那只有子类清楚。所以有个 `BuildContentForSlotOpen()` 钩子：返回空表示"这个控件不能这样打开"，返回内容则照常开。没有这个钩子时，绑定 `IsOpen` 会**静默无效**。


### 13.7 IME：为什么不走原生 `EDIT` 孤岛

计划里给 IME 留了退路：不达标就切一个原生 `EDIT` 控件当"孤岛"。**没有走这条路**，而且事后看这个决定是对的。

原生 `EDIT` 能免费拿到 IME、选区、剪贴板、鼠标定位——听起来全是想要的。但它会把文本框变成**框架里两个不同的东西**：焦点、绘制、滚动、主题、绑定都要为它再写一遍；而 `TextBox` 已经是 40 多个控件里被引用最多的之一。为了一个特性换来第二条文本路径，长期成本远高于自己接 `WM_IME_*`。

**设计要点（三条，缺一条就不可用）**

1. **组字是预览，不进槽位。**
   组字期间字符串每个字母都在变（`z` → `zh` → `zhong`）。若写进 `Text` 槽位，每敲一个字母就触发一次绑定与 ViewModel，取消时还要逐一撤回。做法是把它拼进 `DisplayText()`——那是所有绘制路径的唯一入口，于是"显示它"和"不改值"同时成立。

2. **候选窗跟着光标，不跟着控件角落。**
   `ImeCaret()` 复用绘制器自己的 padding 与行高来算位置。用第二种算法算一遍是候选窗高出一行的经典原因；而行数是组字中会变的（多行框），所以要先按前缀里的换行数算出行号。

3. **组字中的 `WM_CHAR` 不插入。**
   否则 `zhong` 会以字母形式混进候选词旁边——拼音既在预览里、又作为字面字符被插入一遍。

**能测与不能测的边界**

这一轮最重要的一条纪律是**不夸大验证范围**：

| 环节 | 验证方式 |
|---|---|
| 组合状态机（预览/确认/取消/光标矩形） | `waml_tests.exe` 6 例 + `waml_interact.exe` 4 组，**无需 IME** |
| 宿主把 `WM_IME_*` 翻成框架调用 | 交互测试按宿主的**同一顺序**驱动同一组调用 |
| 操作系统真的发这些消息 | **无法自动验证**，提供 `tools/ImeProbe.cpp` 手动确认 |

第三行不是遗漏，是性质：真实 IME 的候选窗属于 IME 自己的窗口，自动化驱动不可复现。把它写清楚比假装覆盖了更有用。

## 14. 迭代 2b：组件复用能力（v0.7+）⭐

**这是 `samples/usercontrol/` 的前置条件，也是 MVVM 价值兑现的关键一步**（详见 10a.6）。

| 任务 | 说明 | 验收 |
|---|---|---|
| 2b.1 `DataContext` 可绑定 | 让它成为 WAML 可写属性，`DataContext="{Binding SelectedServer}"` 切换子树数据源 | 子组件绑到自己的 VM，不继承父级 |
| 2b.2 初始化顺序修正 | 先解析绑定、再下推 context，避免自我覆盖 | 嵌套两层仍正确 |
| 2b.3 内置组件复用 | 「卡片」形态：同一 WAML 片段多处实例化、各自独立 | 改一卡片不影响另一卡片 |
| 2b.4 `samples/usercontrol/` | 父页面 + 两个子卡片 + 内嵌状态徽标 | 三数据源独立性有断言 |
| 2b.5（可选）`Source=` 绑定参数 | 解掉 v0.5 的禁用 | 仅在 2b.1 不够用时做 |

**判断依据**：`Widget::SetDataContext(dc, own)` 已支持「本地值优先」（`ownsDataContext_`，§7.1 的修复正是为此），所以底层就绪，**只缺标记层入口**——这也是选方案 1 而不是模板机制的原因。

**不做**：`UserControl` 模板机制（`Source="ServerCard.waml"`）。它需要编译期文档引用，会让打包与路径解析复杂化，收益与 2b.1 重叠。v1.0 之后再评估。

## 15. 迭代 3：控件覆盖到完整（v0.8）

| 批次 | 控件 | 新增框架能力 |
|---|---|---|
| 3.1 | TextBlock / Border / StackPanel / Page | 无 |
| 3.2 | Button / CheckBox / TextBox | 无 |
| 3.3 | ListBox | **选中支持**（SelectedIndex / SelectionChanged） |
| 3.4 | ScrollViewer | 无 |
| 3.5 | 新增 `Slider` | 拖动 + 数值属性 + 范围约束 |
| 3.6 | 新增 `ProgressBar` | 无输入，纯渲染 |
| 3.7 | 新增 `ToggleSwitch` | 布尔 + 动画位置 |
| 3.8 | 新增 `ComboBox` | 弹出层（需要 z-order 与浮层绘制） |
| 3.9 | 新增 `RadioButton` | 组互斥（需要 GroupName 作用域） |
| 3.10 | 新增 `Expander` | 折叠展开 + 高度动画 |

**每批次独立可交付**，不必等全部完成。

## 15b. 迭代 3b：系统集成与动效（v0.7/v0.8）

三项横切能力，详细设计见 §10b 与 §10c。**3b.A / 3b.B / 3b.C 均已完成。**

### 3b.A 文件选择器 —— ✅ 完成

| 任务 | 说明 | 验收 | 状态 |
|---|---|---|---|
| 3b.A.1 | `IFileDialogService` 接口 + 注册点 | 无宿主时返回未接受，不崩溃 | **✅** |
| 3b.A.2 | Win32 实现（打开 / 保存 / 选文件夹） | 三种模式均可用，路径正确 | **✅** |
| 3b.A.3 | COM 生命周期与资源释放 | 连续 100 次无泄漏 | **✅** |
| 3b.A.4 | 宿主接入 + 假实现供测试 | `waml_interact` 可断言命令被调用 | **✅** |
| ~~3b.A.5~~ | ~~`samples/files/`~~ | 并入 `editor` 的 File 菜单 | **合并** |

### 3b.B 编辑器界面 —— ✅ 完成

按 §10c.4 的四批推进，四批**全部落地**：

| 任务 | 说明 | 验收 | 状态 |
|---|---|---|---|
| 3b.B.1 | `Visibility` + `BoolToVisibility` | 按条件隐藏元素；脏标记可用 | **✅** |
| 3b.B.2 | 单选模型（`Selector` 基类）+ `ListBox` 接入 | `SelectedIndex` 双向可用 | **✅** |
| 3b.B.3 | `TabView` / `TabViewItem` | 多标签切换、关闭、新增可用 | **✅**（关闭请求见 §7.16 修复） |
| 3b.B.4 | 浮层子系统（根节点挂载 + 点外关闭 + 翻转） | 菜单能弹出且不被裁剪（R20） | **✅** |
| 3b.B.5 | `MenuBar` / `MenuFlyout` / `CommandBar` | 菜单可下拉、工具栏可缩窄溢出 | **✅** |
| 3b.B.6 | 模态 + `ContentDialog` | 遮罩、Esc 只映射取消、吞掉点外 | **✅** |
| 3b.B.7 | 未保存提示流程（三选一） | 选取消则标签保留 | **✅** |
| 3b.B.8 | `samples/editor/` | 七个区块全部可交互 | **✅** |

**与原计划的偏差**（都记录在案，不是遗漏）：

1. **浮层不是「顶层列表」而是单层**：原计划允许栈（子菜单嵌套浮层）。实现改为「菜单层自己递归绘制子菜单」，省掉整个栈与 z-order 管理；`MenuLayer` 保存一条打开路径，因此二/三级乃至更深的子菜单都在同一个浮层内工作，代价仍是不支持「浮层里再开浮层」（如对话框里的下拉框），当前没有调用方需要。
2. **模态不做焦点陷阱，改为吞键**：`DialogLayer::OnKeyDown` 对所有键返回 true，包含 Tab。效果等价（Tab 到不了背后控件），但没有焦点链状态。
3. **命令路由缩为快捷键表**：原计划的「向上冒泡找处理器」需要控件注册表；`Ctrl+N/O/S/W` 由宿主统一维护一张表，够用且更简单。真正的命令路由（如「撤销」随焦点控件变化）留到实现 `UndoStack` 时再做。

### 3b.C 动画（最后）

| 任务 | 说明 | 验收 |
|---|---|---|
| 3b.C.1 | 帧时钟 + `AdvanceAnimations` | 手动推进时间可断言中间值 |
| 3b.C.2 | 数值属性补间（`Opacity` 先行） | 过渡期间值落在两端之间 |
| 3b.C.3 | `Transition.*` 属性 + 白名单 | 白名单外属性报诊断 |
| 3b.C.4 | `Expander` 高度补间 | 不再硬跳变 |
| 3b.C.5 | `ScrollViewer` 平滑滚动 | 滚轮有约 150 ms 缓动 |
| 3b.C.6 | **快照强制关闭动画** | 双主题哈希仍确定（门禁） |
| 3b.C.7 | `samples/animation/` | 五个区块全部可交互 |

**关键约束**：动画一旦引入，**确定性快照**就必须显式关闭它，否则哈希随帧漂移。这条要写进 `Snapshot.cpp` 并有测试守住——§7.14/§7.15 已经证明「看起来能跑但显示不对」的缺陷代价很高。

**关键帧（`Storyboard`）留到二期**：它依赖 `x:Name` 查找，与 `RelativePanel` 是同一块基础设施，应一起做。

## 16. 迭代 4：示例质量（v0.9）

| 任务 | 说明 |
|---|---|
| 4.1 代码片段自动化 | 示例页的 WAML 代码块从源文件**读取**，不手抄（避免文档漂移） |
| 4.2 每个示例一概念 | 拆细不堆砌 |
| 4.3 主题切换控件 | UI 上的 Light/Dark 切换按钮 |
| 4.4 搜索 | 按控件名过滤侧栏 |
| 4.5 无障碍基础 | `AutomationRole` 已存在，补齐焦点顺序与键盘导航 |

## 17. 迭代 5：收尾（v1.0）

| 任务 | 说明 |
|---|---|
| 5.1 性能门禁 | 每个迭代跑 bench，退化即失败 |
| 5.2 打包 | 单文件 exe + 图标 + 版本信息（已具备） |
| 5.3 文档 | README 面向使用者，本文件面向贡献者 |
| 5.4 CI | 构建 + 65+ 测试 + probe 门禁 |

---

# 第六部分：决策与风险

## 18. 关键技术决策

| 决策 | 内容 | 为什么 |
|---|---|---|
| D1 | 不引入反射，用类型注册表 + 显式属性描述符 | 运行时零字符串查找，89 ns/更新 |
| D2 | 加载与实例化两段分离 | 校验错误在加载期暴露；一份编译视图可多次实例化 |
| D3 | MVVM 用显式属性表，按属性对象订阅 | 避免每次更新做字符串哈希 |
| D4 | 布局用 DIP，输入用像素 | 高 DPI 正确；已验证 200% |
| D5 | 框架不含任何示例符号 | 否则加第二个示例时框架要改 |
| D6 | 诊断必须可观测，不静默失败 | spike 期踩过「列表所有行渲染同一份数据」 |
| D7 | 用编译期开关切 debug/release 标记来源 | 运行时探测会让发布版静默读错文件 |
| D8 | 资源类型用数字常量而非宏名 | 宏名会被 rc.exe 当字符串类型，静默失效 |
| D9 | COM 按进程初始化，不按对象成对 | 否则第二个实例崩溃 |
| D10 | 构建脚本用 PowerShell 而非 cmd 批处理 | 参数以数组传递，消除 `%~dp0`/`/Fo"dir\"` 尾部反斜杠吞参数与转义引号两类缺陷；`call :label` 的读取缓冲边界问题（曾导致 `all` 目标偶发「cannot find the batch label」）也随之消失 |

## 19. 风险登记

| 编号 | 风险 | 影响 | 缓解 |
|---|---|---|---|
| R1 | 无 Grid 导致版面僵硬 | 卡片布局难看 | 迭代 2 优先做 |
| R2 | 无样式系统导致 WAML 冗长 | 示例可读性差 | 迭代 2 做 Setter |
| R3 | ListBox 无选中 | 导航只能按钮 | 迭代 3.3 |
| R4 | ~~不虚拟化，列表 >500 项卡顿~~ **已关闭** | 大规模示例受限 | **v0.11 已实现纵向固定行高窗口化**（§7.29）：有界高度的 `ListBox` 只保留视口内的行 |
| R5 | 页面切换绑定泄漏 | 内存增长 | 切换时强制 detach + 测试 |
| R6 | 代码片段与真实 WAML 漂移 | 文档失信 | 迭代 4.1 自动提取 |
| R8 | 每控件 7.7 行注册样板 | 30 控件时约 230 行重复 | v0.6 引入聚合式 `PropList` |
| R9 | 跨机器字体不一致 | 快照金样误报 | CI 固定或内嵌字体子集 |
| R10 | ~~IME 未实现~~ **已完成** | 自绘 TextBox 现在可输入中文 | 组字为预览、确认才写值；选区/剪贴板/鼠标点选也已由同一套 caret+anchor 模型实现（§20） |
| R11 | ~~`DataContext` 不可绑定~~ **误报** | — | **已关闭**：实测它早在 `Types.cpp:109` 注册为 Ref 槽位，无需任何框架改动，`usercontrol` 示例直接可用（见 10a.6） |
| R12 | 示例之间复制宿主代码 | 六份 Win32+D2D 初始化重复，改动发散 | 迭代 0 先抽 `samples/shared/` |
| R13 | 文件对话框阻塞 UI 线程 | 模态期间不重绘 | 可接受（与系统行为一致）；不引入异步 |
| R14 | COM 初始化顺序 | 宿主未 `CoInitialize` 时弹框失败 | `SampleHost` 已初始化 `ole32`，做成显式前置断言 |
| R15 | 无窗口环境无法测对话框 | CI 与 `waml_interact` 碰不到真对话框 | 服务接口可注入假实现，测试永不弹真框 |
| R16 | **动画破坏确定性快照** | 同一份 WAML 不同帧渲染不同，哈希漂移 | 快照与测试强制 `SetAnimationEnabled(false)`，加门禁测试 |
| R17 | 帧驱动与空闲空转 | 动画结束后仍在重绘，CPU 不降 | 仅在 `HasActiveAnimations()` 为真时续帧 |
| R18 | 动画属性白名单蔓延 | 布局类属性每帧重算，掉帧 | 一期只开放数值型；`AffectsMeasure` 属性限用 |
| R19 | 动画与滚动偏移交互 | 两者都改 `offset_`，可能互相覆盖 | 动画只改目标值，绘制期平移逻辑（§7.15）不动 |
| R20 | 浮层与裁剪冲突 | `ScrollViewer` 的 clip 会把弹出的菜单裁掉 | 浮层不进子树绘制，挂在根节点的顶层列表 |
| R21 | 焦点陷阱不完整 | 模态期间 Tab 跑到背后控件 | 模态时标记根节点，命中测试短路 |
| R22 | 标签关闭后绑定泄漏 | 旧树仍订阅 VM，内存增长 | 关闭前 `DetachBindings()`，测试断言观察者归零 |
| R23 | 快捷键与输入框冲突 | `Ctrl+A` 该全选文字而非触发菜单 | 命令路由先给焦点控件机会，未处理才冒泡 |
| R24 | 脏标记判定不准 | 撤销回初始状态仍显示「已修改」 | 记录初始内容哈希，相同即视为干净 |
| R25 | 标签过多布局退化 | 每标签都参与测量，几十个时变慢 | 一期横向滚动，溢出下拉放二期 |

## 20. 未覆盖 / 明确不做

| 项 | 状态 | 说明 |
|---|---|---|
| IME 组字（自绘 TextBox） | **✅ 已实现** | 走 `WM_IME_*`：组字为预览、确认才写值、取消无需撤销；候选窗随光标 |
| 选区、剪贴板、鼠标点选定位 | **✅ 已实现** | `TextBox` 用 caret + selection anchor 支持鼠标点击定位与拖选、Shift+方向键扩展选区，Ctrl+A/C/X/V 走 `IClipboardService`（无宿主时可注入假实现）；`waml_tests.exe` 有专门用例：`input: mouse click places textbox caret`、`input: textbox drag selection and clipboard shortcuts`、`input: Shift+arrow extends the selection and Backspace deletes it` |
| 虚拟化列表 | **✅ 已实现（纵向 + 固定行高）** | 见 §7.29。横向、可变行高、行复用均未做 |
| `VisualState` / `FontFamily` / 等宽字体 | **✅ 已实现** | `VisualState` + 动画过渡见 §2 / §15b；`FontFamily` 已登记并影响测量与绘制（含等宽族名识别），`waml_tests.exe` 有对应用例 |
| 无障碍（UIA Provider） | 未实现 | 仅保留 `AutomationRole` 属性位 |
| 原生孤岛（`NativeHost`） | 未实现 | 类型注册表预留了命名空间 |
| D3D11 + DXGI 交换链 | 未验证 | 用 D2D WIC 目标替代 |
| 多窗口 / 高 DPI 矩阵 | **部分验证** | 已测单显示器 200%；需补 100%/125%/150% 与跨显示器 |
| 跨机器字体一致性 | **风险** | 快照用系统 Segoe UI |
| `ElementName` / `RelativeSource` / `MultiBinding` | 未实现 | 计划 v0.6 |
| 多模块（DLL）类型注册 | 未验证 | 明确不支持 |

## 21. 验收标准（v1.0）
1. **示例矩阵齐备**（10a）：`basic`、`list`、`editor`、`binding`、`theming`、`usercontrol`、`animation` 七个可独立运行的示例，`build.ps1` 无参数即全部构建。（`files` 已并入 `editor`。）
2. **组件复用成立**：`usercontrol` 里三个卡片实例各有独立数据源，互不影响（10a.6 的六组断言，已通过）。
3. ~~**系统集成可用**：`files` 示例里三种对话框~~ → **已达成**：`editor` 的 File ▸ Open / Save as 走真实 `IFileDialogService`；无窗口环境下注册 nullptr 并安全返回（10b.1）。
4. **编辑器界面可用**（§10c）：**✅ 已达成** —— `editor` 能开多个标签、切换、关闭；改过内容后关标签会弹出「保存/不保存/取消」，**选取消则标签保留**（`interact` 第 6–8 项断言）。
5. **动效可用且不破坏确定性**：`animation` 示例的过渡肉眼连贯，同时双主题快照哈希仍确定（10b.2 + R16）。
6. **控件覆盖 P0 清单**：42 个控件都有示例，每页 ≥3 个可交互示例。
7. **每个示例可读代码**：页面上能看到对应 WAML 片段，且与真实文件一致（文件级引用，非手抄）。
8. **主题可切换**：Light/Dark 即时生效，无需重启。
9. **构建零警告**（`/W4`），测试全绿，probe 门禁通过。
10. **单文件分发**：无 DLL、无外部资源目录。

## 22. 下一步（按投入产出排序）

> 本轮完成的已划掉；顺序按「现在最该做什么」重排。

1. ~~`Visibility` + `BoolToVisibility`~~ ✅
2. ~~文件选择器~~ ✅
3. ~~单选模型 + `TabView`~~ ✅
4. ~~浮层 + 菜单/工具栏~~ ✅
5. ~~模态 + 未保存提示~~ ✅
6. ~~`editor` 示例~~ ✅
7. ~~`binding` / `theming` 示例~~ ✅（同时补上 `FallbackValue` 与 `LostFocus` 的接线，§7.23）
8. ~~**`DataContext` 可绑定**（迭代 2b.1）~~ ✅：实测它早已注册为 Ref 槽位（§7.1 / R11），`usercontrol` 直接可用，无需框架改动。
9. ~~**`Style` / `ResourceDictionary`**（迭代 2.2–2.3）~~ ✅：样式、具名字面量与 `Trigger` 已落地（§13 / §2），`editor` 与 `theming` 页已在用。
10. **关窗口守卫**（§10c.5 未做项）：`WM_CLOSE` 拦截 + 逐个询问脏文档 + 「全部保存」。机制全都有了，只差一层循环；但它是真实使用中最容易丢数据的地方，优先级不低。
11. ~~**动画一期**（迭代 3b.C、§10b.2）~~ ✅：`VisualState` 过渡、四种等待动画与确定性快照门禁均已落地（§15b / §7.26）。
12. ~~**`TextBox` 剩余部分**~~ ✅：IME 直接接 `WM_IME_*` 保持单一实现；选区、剪贴板与鼠标点选定位共用 caret + anchor 模型，`Ctrl+A/C/X/V`、拖选、Shift+方向键均有测试（§20）。
13. **绑定失败可观测到所有宿主**：Debug 下断言 `BindingErrorCount()` 为 0，让「拼错属性名」在开发期立即暴露。
14. **`wamlc` 仍不做**：解析 8 KB 仅 175 µs，启动期成本可忽略。

每完成一项都应能独立构建、跑测试、截图验证。

---

# 附录

## A. 测试清单（285 用例）

`waml_tests.exe` 可带过滤子串只跑一组，例如 `waml_tests.exe grid`。

| 分组 | 数量 | 覆盖 |
|---|---|---|
| parse | 8 | 元素/属性/嵌套/注释/处理指令/实体/文本内容/属性元素/`x:Name` |
| diag | 11 | 15 类诊断码矩阵 + 建议质量 + 码点列号 + 转义 + 索引器拒绝 |
| value | 2 | 颜色（token/hex/非法）、Thickness（1/2/4 值） |
| instantiate | 3 | 树结构、默认值、绑定附加、DataContext 继承 |
| binding | 20 | 4 模式、默认模式、StringFormat、类型转换、嵌套路径、缺失路径、**`FallbackValue` 应用与恢复**、LostFocus 延迟与**失焦提交**、回声抑制、重绑、生命周期、诊断 sink、失败恢复 |
| list | 3 | 模板实例化、数据上下文隔离（回归）、订阅泄漏 |
| chart | 12 | 降采样端点保序/尖峰保留/工作量确实减少/边界退化/刻度 nice 数/缓存键/受控绘制量/柱状图/种类区分/自测 fps/轴标签随滚动位移 |
| virtual | 8 | 有界高度只实现视口内的行、滚动后窗口移动且行数据对齐、选中跨窗口进出、End 到模型末项并滚入视口、滚动后点击命中正确行、行滚出窗口释放绑定、无界高度保持全量实例化、`RealizedCount`/`IsVirtualized` 发布到 ViewModel |
| layout | 6 | 垂直/水平排列、**Border padding（含边框占位）**、**边框单边厚度**、**Page 多子节点堆叠与弹性填充**、失效冒泡、显式尺寸 |
| grid | 5 | 星号分配、固定+星号混合、跨列、间距、auto 列自适应 |
| wrappanel / viewbox / expander | 3 | 换行、等比缩放、两态高度 |
| canvas | 3 | 绝对定位、子项尺寸、在 StackPanel 内的高度传递 |
| variablesizedwrapgrid | 2 | 跨列、跨行不重叠 |
| border | 1 | Canvas 内的显式高度 |
| scrollviewer | 5 | 滚动范围与钳制、短内容、空白处滚轮、视口外不可点、四角探测 |
| input | 6 | 点击/键盘/禁用、TextBox 输入、CheckBox 切换、命中测试 |
| render | 3 | 记录式确定性、光栅确定性、主题切换 |
| perf | 5 | 5 项预算守卫 |
| visibility | 2 | `Collapsed` 不占位、不参与命中测试与绘制 |
| converter | 3 | `BoolToVisibility` 双向、`Not` 取反、未知名字报加载错误并给建议 |
| filedialog | 2 | 无宿主时安全返回、假实现往返路径 |
| selector | 3 | 点击选中、双向往返、键盘移动并钳制 |
| tabview | 5 | 切换标签换内容、点×不选中、+调命令、增删后选中有效、标题来自模型 |
| **p1-popup2** | **9** | Popup 打开声明子控件/ViewModel 驱动 IsOpen 生效/点外关闭回写槽位；AutoSuggestBox 子串大小写无关筛选/未输入不提示/输入开列表并回车提交高亮项/Escape 不清文本/退格无匹配则关闭/同前缀保持打开 | 已实现 |
| **animation** | **13** | 四条缓动曲线端点一致/中点各异、数值插值并精确落点、零时长立即生效、延迟期间不动、被中断时从当前值续接（不跳回起点）；视觉状态进入生效/离开恢复、按下优先于悬停/禁用优先于两者、离开清除按下（拖出不会卡住）、过渡是动画而非瞬变、未知状态名报错并列出合法值、空状态报错、非法 Transition 报错、无状态不分配宿主 | 已实现 |
| **p1-popups** | **11** | ComboBox 分隔符/派生 `SelectedText`/方向键直选/打开浮层/点外关闭不改值/选中回写模型；Flyout 承载子控件/绑定驱动 IsOpen/点外关闭同步回槽/逃生键/卡内点击不关闭；ToolTip 悬停显隐且不拦截点击；FontFamily 改变测量宽度/传递到绘制/缺省不记录字体/等宽族名识别 | 已实现 |
| **shell** | **10** | 菜单打开/执行/关闭、点外关闭且吞掉点击、禁用命令不执行且菜单不关、子菜单两级 Esc、工具栏溢出与边界、溢出菜单携带隐藏命令、对话框模态性（吞点外）、Esc 映射取消、Enter 映射默认、快捷键解析与格式化一致 |
| **style** | **19** | 样式生效、本地覆盖样式、`BasedOn` 继承与覆盖、裸 key 与 StaticResource 等价、后置声明可解析、单子元素容器内放 Style、以及错误路径：未定义 key（带建议）、未知属性（带建议）、非法值、类型不匹配、`BasedOn` 环、`BasedOn` 类型不一致、重复 key、缺 `TargetType`、Setter 内禁止绑定；另含模板内生效、样式计数 |
| **resource** | **9** | 颜色/尺寸/Thickness 命名、在 Setter 内使用、资源嵌套引用、环检测、未定义 key（带建议）、重复 key、字典不计入子元素、普通属性引用 |
| **trigger** | **13** | 激活/恢复两态、不覆盖本地值、首帧即生效、多触发器独立、`BasedOn` 继承、无触发器不分配宿主；错误路径：未知被监视属性（带建议）、空触发器、缺 `Value`、`Ref` 属性不可触发、非法值；与资源组合 |
| **p0-controls** | **24** | 进度条值域与钳制、圆环分段、信息条关闭即塌陷且仅 ✕ 可关、角标圆点/胶囊、Line 包围盒与描边、Shape 矩形/椭圆分原语、开关点击与拖出取消、开关空格键、超链接悬停下划线、超链接命令、滑块点击跳转/拖动钳制/键盘步进、滑块步进吸附、RepeatButton 按下即发、密码框掩码但值可读、数值解析（整串消费）、`IsValid` 上报、单选跨面板互斥、单选不可取消、`RelativePanel` RightOf/Below、环指不递归、Image 占位符、Image 注入服务、Image 解码失败回退、头像首字母、头像圆形 |
| *（无前缀）* | 2 | 页面级集成：basic 页滚动、滚动后按钮仍可点 |

**另有 `waml_interact.exe` 的页面级验收**（不是单元测试，是真实输入驱动）：

| 页面 | 检查项 | 覆盖 |
|---|---|---|
| Basic.waml | 6 组 | 绑定、命令、TextBox 回写、CheckBox、Visibility 链路 |
| List.waml | 4 组 | 每行独立数据、增删、标签切换与 `+` |
| Binding.waml | **9 组** | 四模式初始值、VM 变化只到 OneWay/TwoWay、StringFormat、FallbackValue、输入只从 TwoWay/OneWayToSource 回写、LostFocus 失焦提交、IME、最小高度、**表单校验（红框/`!`/自定义规则/提交成功）** |
| Theming.waml | 4 组 | 初始 Light、按钮翻转 bool、再翻回、页面同时含 token 与字面量 |
| Editor.waml | **12 组** | 标签切换、`+`、打字变脏、**删字变干净**、干净标签直接关、**脏标签询问**、**取消保留标签**、**放弃移除标签**、菜单命令、工具栏溢出、空文档回落、关闭后重开布局 |
| UserControl.waml | **7 组** | 三层数据源独立性、卡片编辑隔离、开关作用域、模板实例位置不同、**两个内嵌 VM、第二个 WAML 子页挂载、Save 回传并显示** |

## B. 复现方式

```bat
pwsh -File build.ps1 all

build\release\waml_tests.exe
build\release\waml_interact.exe samples\basic\Basic.waml
build\release\waml_interact.exe samples\list\List.waml
build\release\waml_interact.exe samples\binding\Binding.waml
build\release\waml_interact.exe samples\theming\Theming.waml
build\release\waml_interact.exe samples\editor\Editor.waml
build\release\waml_snapshot.exe samples\editor\Editor.waml editor-light.png editor-dark.png 660
build\release\waml_probe.exe

build\release\waml_basic.exe           :: 交互窗口（基础控件示例）
build\release\waml_list.exe            :: 集合与布局
build\release\waml_binding.exe         :: 四种绑定模式并排
build\release\waml_theming.exe         :: Light/Dark 实时切换
build\release\waml_editor.exe          :: 菜单 + 工具栏 + 多标签 + 未保存提示
build\release\waml_editor.exe --selftest :: 写 selftest.log 并返回退出码
```

## C. 构建环境说明

CMake/Ninja 在某些受限沙箱下**无法使用**：两者都通过管道捕获子进程 stdout 来解析诊断，而受限沙箱禁止创建该管道，导致 configure 挂起而非报错。`build.ps1` 直接驱动 `cl.exe`/`link.exe`（子进程继承 stdio），在受限与完全权限下都可工作。常规开发机仍应使用 CMake —— 这是**环境限制**，不是设计结论。

## D. 代码规模

| 区域 | 文件 | 行数 |
|---|---|---|
| `framework/src/waml` | 4 | ~1570 |
| `framework/src/mvvm` | 4 | ~918 |
| `framework/src/core` | 10 | ~6419 |
| `framework/src/render` | 4 | ~662 |
| `framework/src/platform` | 4 | ~700 |
| `tests` | 3 | ~2994 |
| `tools` | 5 | ~1596 |
| `bench` | 1 | ~257 |
| `samples/basic` | 3 | ~182 |
| `samples/list` | 3 | ~248 |
| `samples/editor` | 4 | ~830 |
| `samples/shared` | 2 | ~728 |

**`framework/src/core` 从 ~2000 行涨到 ~6419 行**，增量几乎全部来自本轮：`Overlay.{h,cpp}`（浮层 + 菜单 + 对话框，约 900 行，其中约一半是注释）、`Controls.cpp` 里的 MenuBar/CommandBar/ContentDialog（约 900 行）、以及 TextBox 多行渲染。这是**应用外壳的真实成本** —— 菜单、工具栏、模态这些「看起来只是控件」的东西，实际要处理浮层定位、翻转、点外关闭、生命周期、键盘路由，而且每一处都必须有注释说明为什么那样做，否则下一个改动的人会把 `RetireLayer` 当成多余的防御代码删掉。

对照 H1 的「≤ 1500 行覆盖 WAML 子集」：`Parser.cpp` 实测 1327 行（含诊断文案、位置映射、标记扩展解析、验证器、实例化器），优于预期，且本轮零改动 —— 外壳能力全部加在 core 层，解析器没有为新控件增加一行。