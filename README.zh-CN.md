# Iris（中文说明）

面向人和 agent 的截图工具，支持 Windows 和 macOS。一个引擎，两个薄入口：命令行和 MCP 服务器。每张截图都是 PNG，附带截图时用的精确几何信息。

- [命令行](#命令行) · [MCP](#mcp) · [桌面程序](#桌面程序windows) · [从源码构建](#从源码构建)
- [English](README.md)

## 它做什么

Iris 回答这几个问题：*有哪些屏幕*，*有哪些窗口*，*把那块矩形给我存成 PNG*，*在上面画个框、加个箭头、打个码*，*那个点是什么颜色*。

- **显示器** — id、物理像素边界和工作区（虚拟桌面坐标，允许负坐标）、缩放比例、是否主屏。
- **窗口** — 顶层窗口的标题、进程名、id、边界和最小化状态。
- **截图** — 按窗口（id 或标题）、显示器（id 或序号）、区域 `{x, y, width, height}`，或整个桌面。返回 PNG 路径，以及精确边界、所在显示器、缩放比例、截图方式和耗时。
- **标注** — 矩形、椭圆、箭头、文字、马赛克五种图形，`capture --shapes` 截图时直接画上，`annotate` 给已有 PNG 画；坐标以图像左上角为原点，物理像素。
- **取色** — `color --at X,Y` 返回桌面某点的 `#rrggbb`。

像素一律是**物理像素**，坐标一律是**虚拟桌面坐标**，以主屏左上角为原点。区域超出桌面时会被裁回桌面范围，并在结果里标 `clipped: true`。

被其他窗口挡住的窗口按它自己的样子截（`PrintWindow`）；如果这样截出来是空的，就退回截屏幕上实际看到的内容，并标 `method: "screen"` 让调用方知道。最小化的窗口报错（`window-minimized`），不会悄悄给一张错图。

## 命令行

每个命令在标准输出上只打印一个 JSON 对象。

```
racket racket/cli.rkt monitors
racket racket/cli.rkt windows [--title 子串]
racket racket/cli.rkt capture [--window ID | --title 子串 | --monitor ID | --region X,Y,W,H] [--shapes JSON|@FILE] [--out 文件]
racket racket/cli.rkt annotate --path FILE --shapes JSON|@FILE [--out 文件]
racket racket/cli.rkt color --at X,Y
racket racket/cli.rkt operations [--schema]
racket racket/cli.rkt version
```

示例：

```
$ racket racket/cli.rkt capture --title "notes.md" --out C:\tmp\notes.png
{"ok":true,"path":"C:\\tmp\\notes.png","width":800,"height":600,
 "bounds":{"x":100,"y":100,"width":800,"height":600},
 "monitor":"\\\\.\\DISPLAY1","scale":1.5,"method":"print-window",
 "source":{"kind":"window","id":101,"title":"notes.md - Editor"},
 "elapsedMs":412}
```

`--monitor` 可以是显示器 id，也可以是 `monitors` 列表里的序号。不带 `--out` 时，PNG 存到 `%TEMP%\iris\capture-<时间戳>.png`（macOS 是 `$TMPDIR`）。`--out` 是目录时自动生成文件名。

`--shapes` 是图形数组，`[{"type":"rect","x":10,"y":20,"width":200,"height":120}]` 这样；`@FILE` 从文件读。图形种类和字段见 [docs/OPERATIONS.zh-CN.md](docs/OPERATIONS.zh-CN.md#图形)。

### 退出码

| 码 | 含义 |
| --- | --- |
| 0 | 成功 |
| 2 | 用法或参数错误（`invalid-argument`、`unknown-operation`） |
| 3 | 目标问题（`target-not-found`、`ambiguous-target`、`window-minimized`、`invalid-region`） |
| 4 | 截图、输出或平台失败（`capture-failed`、`output-failed`、`platform-failed`） |
| 5 | 当前平台不支持（`unsupported`） |

错误带 `code`，有用时带 `details`（例如标题匹配到多个窗口时列出候选窗口）。

## MCP

`racket/mcp.rkt` 是基于家族库 `mcp-stdio` 的 stdio MCP 服务器，把同一个操作表暴露为工具：

| 工具 | 对应操作 |
| --- | --- |
| `iris_monitors` | `monitors` |
| `iris_windows` | `windows`（可选 `title` 过滤） |
| `iris_capture` | `capture`（`window`、`title`、`monitor`、`region`、`shapes`、`out`） |
| `iris_annotate` | `annotate`（`path`、`shapes`、`out`） |
| `iris_color` | `color`（`x`、`y`） |

客户端配置示例（Claude Desktop 或任何 stdio MCP 客户端）：

```json
{
  "mcpServers": {
    "iris": {
      "command": "racket",
      "args": ["<iris 路径>/racket/mcp.rkt"]
    }
  }
}
```

工具结果是 JSON 文本；Iris 错误以 MCP 错误结果返回，`code` 与命令行一致。

## 平台状态

| 平台 | 状态 |
| --- | --- |
| Windows 10/11 | 可用：显示器、窗口、截图、标注、取色（纯 Racket FFI，不需要 C 编译器），以及带热键框选、标注、取色和贴图的桌面程序。 |
| macOS | 规划中（ScreenCaptureKit，需要屏幕录制权限）。引擎目前加载的是占位实现，返回 `unsupported`。 |
| Linux | 等 Linux 桌面成熟后再做。 |

## 安装（Windows）

发布产物在 [releases 页面](https://github.com/turlamai-labs/iris/releases)，两个文件装的是同一个引擎：

- `iris-<版本>-windows-x64.msi`：安装包，开始菜单里的入口启动热键程序。
- `iris-<版本>-windows-x64.zip`：免安装，解压到任意目录直接运行 `Iris.exe`，不写注册表。

每个文件旁边都有 `.sha256` 校验文件，release 里还有一份 `SHA256SUMS`：

```
sha256sum --check SHA256SUMS
```

Windows 安装包没有发行商签名，首次运行 SmartScreen 可能提示。更新：程序启动时检查 release 上的更新清单，只有 Ed25519 签名与程序内置公钥匹配才会下载，下载后再核对 SHA-256 才交给安装器；没有你的确认不会安装任何东西。

## 桌面程序（Windows）

一个小 Windows 程序把同一个引擎包给键盘和鼠标用：按 **Ctrl + Alt + A**，在任意显示器上拖一个矩形，松开后按 `Enter`（或 `C`）把 PNG 复制到剪贴板并存到 `%TEMP%\iris\capture-<时间戳>.png`；`S` 只保存，`P` 贴到屏幕上，`Esc` 取消。拖动时尺寸徽标显示的是物理像素。

松开后选区下方出现工具栏：数字键 `1`–`6` 或点按钮切换矩形、椭圆、箭头、文字、马赛克和取色，在选区里拖一下就是一个图形（文字是点一下后输入，`Enter` 提交），`Ctrl + Z` 撤销上一个，色板换颜色。宿主只做实时预览，最终图形交给引擎按和 `--shapes` 完全相同的 JSON 渲染，所以人画的和 agent 画的是同一张图。取色工具点一下，`#rrggbb` 就进了剪贴板。

贴图窗口置顶显示截图，拖动移动，滚轮围绕光标缩放，`Ctrl + C` 复制，`Esc` 或右键菜单关闭。程序已在运行时再带 `--capture` 启动一次，会让现有实例弹出覆盖层，方便其他工具绑定热键；带 `--pin <png>` 启动可以把一张已有 PNG 贴到屏幕上。文件名和几何信息与 `iris capture --region` 截同一块矩形的结果一致。

Iris 常驻在通知区。托盘菜单提供截图、重复上次区域（`Ctrl + Alt + Z`，不弹覆盖层，照常复制到剪贴板并保存）、显示窗口、打开截图文件夹和退出；关闭窗口只是隐藏到托盘，并提示一次。主窗口有「历史」页（最近截图的缩略图，右键复制、贴图、打开或删除，双击打开）和「设置」页（热键、开机自启、启动后隐藏到托盘、浅色/深色/跟随系统、遮罩深浅）。偏好保存在 `%LOCALAPPDATA%\Iris\settings.json`；再次启动 Iris 会打开窗口，而 `--capture` 和 `--pin` 不会。

在 Windows 上用 [Rivet](https://github.com/turlamai-labs/rivet) 和 Visual Studio 2022（C++ 桌面工作负载、Windows App SDK）构建：

```
raco pkg install --auto --no-docs https://github.com/turlamai-labs/rivet.git#cb4ce9b573466420
raco rivet build        # 产物：.rivet/stage/RivetHost.exe
```

## 从源码构建

需要 Racket 9.x（CS）。引擎不需要 C 编译器——Windows 后端是纯 FFI。桌面程序另外需要上面的 Rivet 工具链。

```
raco pkg install --auto --no-docs https://github.com/turlamai-labs/mcp-stdio.git \
  https://github.com/turlamai-labs/rivet.git#cb4ce9b573466420 crypto
raco test racket/tests
racket scripts/mcp-smoke.rkt
raco test tests/           # Windows：真实截一张 16 × 16 的 PNG
```

`racket/tests/` 跑的是假适配器，不需要桌面会话；`racket/tests/update-test.rkt` 离线验证更新信任链。`scripts/mcp-smoke.rkt` 用进程内管道驱动真实的 MCP 服务器。发版：推一个 `v<版本>` 标签，`release.yml` 构建 MSI 和免安装 zip，用 `UPDATE_ED25519_PRIVATE_KEY_B64` 里的密钥给 `update-manifest.json` 签名，缺密钥就拒绝发布（`scripts/make-update-manifest.sh`、`scripts/verify-update-feed.rkt`）。换密钥用 `scripts/update-keys.sh`。

## 许可证

AGPL-3.0-or-later，见 [LICENSE](LICENSE)。
