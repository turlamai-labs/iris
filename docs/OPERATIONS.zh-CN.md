# 操作说明

`racket/iris/ops.rkt` 里的操作表就是整个产品。命令行（`racket/cli.rkt`）和 MCP 服务器（`racket/mcp.rkt`）只是它的薄适配层：每次调用指定一个操作名，传一个 JSON 对象作为输入。

本文是五个操作、输入、输出和错误码的权威说明。命令行参数和 MCP 工具名与它一一对应。

## 约定

- **像素**一律是物理像素，不是缩放后的点。
- **坐标**是虚拟桌面坐标。主屏左上角是 `(0, 0)`；主屏左边或上边的显示器 `x`、`y` 为负。
- **矩形**是 `{x, y, width, height}`。`(x, y)` 是左上角；`width`、`height` 至少为 1。
- **显示器 id** 是操作系统的名字（Windows 上形如 `\\.\DISPLAY1`）。一次会话内稳定，重启或重新插拔后可能变化；`monitor` 参数也可以直接传 `monitors` 列表里的序号。
- **窗口 id** 是操作系统的窗口句柄。只在同一会话的两次调用之间有意义。
- **缩放比例**是显示器的缩放系数（`1.5` 表示 150%）。

## 操作

### `monitors`（权限 `observe`）

输入：无。

输出：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `monitors[].id` | 字符串 | 显示器 id |
| `monitors[].name` | 字符串 | 可读名称（目前 Windows 上与 `id` 相同） |
| `monitors[].bounds` | 矩形 | 显示器完整范围 |
| `monitors[].workArea` | 矩形 | 去掉任务栏和菜单栏后的工作区 |
| `monitors[].scale` | 数值 | 缩放系数 |
| `monitors[].primary` | 布尔 | 是否主屏 |

### `windows`（权限 `observe`）

输入：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `title` | 字符串，可选 | 只保留标题包含该子串的窗口（不区分大小写） |

列出的窗口是可见、有标题的顶层窗口，不是系统用于 UWP 挂起的 cloaked 窗口，也不属于 Iris 进程自己。

输出：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `windows[].id` | 整数 | 窗口 id |
| `windows[].title` | 字符串 | 标题 |
| `windows[].pid` | 整数 | 所属进程 id |
| `windows[].process` | 字符串 | 可执行文件名 |
| `windows[].bounds` | 矩形 | 窗口范围（含 DWM 的不可见边框） |
| `windows[].minimized` | 布尔 | 是否最小化 |

### `capture`（权限 `capture`）

输入——恰好一个目标，外加可选的输出位置：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `window` | 整数 | `windows` 给出的窗口 id |
| `title` | 字符串 | 不区分大小写的子串，必须只匹配一个窗口 |
| `monitor` | 字符串或整数 | 显示器 id，或 `monitors` 里的序号 |
| `region` | 矩形 | 虚拟桌面上的物理像素区域 |
| `out` | 字符串，可选 | PNG 文件路径；若是目录则在其中生成文件名 |
| `shapes` | 数组，可选 | 按顺序画到结果上的图形，见 **图形** |

`window`、`title`、`monitor`、`region` 同时传多个是 `invalid-argument`。一个都不传就截整个桌面。

不传 `out` 时，文件写到系统临时目录下的 `iris/capture-<YYYY-MM-DD_HH-MM-SS-mmm>.png`。`out` 是已有目录时，在该目录里用同样的生成名。

输出：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `path` | 字符串 | PNG 的绝对路径 |
| `width`、`height` | 整数 | 文件的像素尺寸 |
| `bounds` | 矩形 | 实际截到的矩形 |
| `monitor` | 字符串或 null | `bounds` 左上角所在的显示器 |
| `scale` | 数值或 null | 该显示器的缩放系数 |
| `method` | 字符串 | `screen` 或 `print-window` |
| `source` | 对象 | 请求的目标，见下文 |
| `shapes` | 整数 | 画了几个图形（没画时为 0） |
| `measures` | 数组 | 每个 `measure` 图形的几何，见 **图形** |
| `elapsedMs` | 整数 | 截图、标注加编码的耗时 |

窗口目标的 `source`：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `kind` | 字符串 | `"window"` |
| `window` | 对象 | 解析到的窗口，结构与 `windows` 中一致 |

显示器、区域或桌面目标的 `source`：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `kind` | 字符串 | `"monitor"`、`"region"` 或 `"desktop"` |
| `monitor` | 对象或 null | `bounds` 左上角所在的显示器 |
| `requested` | 矩形 | 请求的矩形 |
| `clipped` | 布尔 | `bounds` 比 `requested` 小时为 `true` |

### `annotate`（权限 `edit`）

在一张已有 PNG 上画图形并写成新文件；输入文件从不被修改。

输入：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `path` | 字符串 | 要标注的 PNG（必须存在） |
| `shapes` | 数组 | 图形，见 **图形**（可以为空） |
| `out` | 字符串，可选 | 输出路径，或目录则在其中生成文件名。默认：输入文件名在 `.png` 前加 `-annotated` |

输出：`path`、`width`、`height`、`shapes`（数量）、`measures`、`elapsedMs`。

### `color`（权限 `capture`）

读桌面上一个物理像素。

输入：`x`、`y`（整数）——虚拟桌面上的一个点。

输出：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `hex` | 字符串 | `"#rrggbb"`，小写 |
| `rgb` | 3 个整数的数组 | 同一颜色的 `[r, g, b]` |
| `x`、`y` | 整数 | 读取的点 |
| `monitor`、`scale` | | 该点所在的显示器，与 `capture` 中一致 |

点在所有显示器之外时是 `invalid-region`。

### 图形

坐标是物理像素，原点是**图像**左上角（不是虚拟桌面）。图形按数组顺序绘制，后面的盖住前面的。某个图形用不到的字段必须不传。

| `type` | 字段 | 含义 |
| --- | --- | --- |
| `rect` | `x`、`y`、`width`、`height`、`color?`、`stroke?` | 矩形框 |
| `ellipse` | 同 `rect` | 内接于该矩形的椭圆框 |
| `arrow` | `x`、`y`（尾）、`x2`、`y2`（头）、`color?`、`stroke?` | 粗线加实心箭头（箭头 4 × `stroke`，至少 12 px） |
| `line` | `x`、`y`、`x2`、`y2`、`color?`、`stroke?` | 直线 |
| `pencil` | `x`、`y`（不用，填 `0`）、`points`、`color?`、`stroke?` | 沿 `points` 画折线，`points` 是至少两个 `[x, y]` |
| `highlighter` | 同 `pencil` | 宽而半透明（38 % 不透明度）的折线，`stroke` 默认 `16` |
| `text` | `x`、`y`（左上角）、`text`、`color?`、`size?` | 一行文字；带 1 px 深色阴影，任何背景上都看得清。字体是平台的中文界面字体 |
| `mosaic` | `x`、`y`、`width`、`height`、`block?` | 把矩形打码成 `block` 像素一格的平均色 |
| `number` | `x`、`y`（圆心）、`n?`、`color?`、`stroke?` | 实心圆（半径 12）加白边和白色数字。不给 `n` 时按数组顺序编号 1、2、… |
| `measure` | `x`、`y`、`x2`、`y2`、`color?`、`stroke?` | 虚线加标签 `Δx × Δy · 长度 px`；同样的数字会通过 `measures` 返回 |

默认值：`color` `#F0433A`、`stroke` `3`（`highlighter` 为 `16`）、`size` `20`、`block` `8`。`color` 是 `"#RRGGBB"`。完全落在图像外的图形跳过，不算错误；格式不对的图形是 `invalid-argument`，此时什么都不画、不截图。

`measures`（`capture` 和 `annotate` 的输出里都有）列出每个 `measure` 图形的 `{x, y, x2, y2, dx, dy, length}`，agent 不看图也能读到布局尺寸。

### 截图方式

- `print-window`：让窗口自己画一遍，PNG 里是窗口不被遮挡时的样子。窗口目标用这种方式。
- `screen`：从屏幕上复制像素。显示器、区域和桌面目标用这种方式；窗口画不出内容时（部分 GPU 渲染的窗口会这样）也退回到这种方式。调用方能区分两者。

## 错误

每个错误都是 `{"ok": false, "code": "...", "error": "...", "details": {...}}`。命令行把错误码映射成退出码；用法错误同样在标准输出上给这个对象，帮助文本走标准错误。MCP 服务器把同一个对象作为错误结果返回。

| 错误码 | 退出码 | 何时出现 |
| --- | --- | --- |
| `invalid-argument` | 2 | 字段类型或形状不对；同时给了多个目标；图形格式不对；`annotate` 的 `path` 不是 PNG |
| `unknown-operation` | 2 | 操作名不存在 |
| `target-not-found` | 3 | 没有匹配的窗口或显示器；`details.monitors` 列出显示器 id；`annotate` 在 `path` 找不到文件 |
| `ambiguous-target` | 3 | `title` 匹配到多个窗口；`details.candidates` 列出候选，便于改用 id |
| `window-minimized` | 3 | 窗口存在但已最小化 |
| `invalid-region` | 3 | `region` 宽高非正，或完全在所有显示器之外；`details.desktop` 是桌面矩形 |
| `capture-failed` | 4 | 操作系统拒绝截图 |
| `output-failed` | 4 | PNG 写不到 `out` |
| `platform-failed` | 4 | 列显示器或窗口时平台后端出错 |
| `unsupported` | 5 | 当前平台没有该操作的后端（目前的 macOS） |

## 新增一个操作

1. 在 `ops.rkt` 的操作表里加一项，带 summary、输入 schema 和 permission（`observe` 只读桌面，`capture` 会写文件，`edit` 会生成新文件）。
2. 扩展 `racket/tests/ops-test.rkt` 里的假适配器，不需要桌面会话就能覆盖新操作。
3. 命令行和 MCP 会自动从操作表拿到它；只有通用映射不够时才加命令行参数。
