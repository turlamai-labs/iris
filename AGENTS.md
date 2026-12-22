# Iris

## 家族入口

- 使用 `{skills_root}/tlai-product/SKILL.md` 定位当前任务规则。设计/UI 同时读取该技能的 `references/design-standard.md` 与仓内设计、行为和 token 真源。产品方向和商业化资格查产品总仓 `turlamai.github.io` 的 `PORTFOLIO.md`。

## 这是什么

截图工具：列出显示器和窗口，把窗口、显示器、区域或整个桌面截成 PNG，并返回精确几何。给人和 agent 同时用：命令行与 MCP 共用一个引擎。Windows 可用，macOS 规划中，Linux 暂不做。

## 平台与入口

| 入口 | 技术栈 | 目录 | 状态 |
| --- | --- | --- | --- |
| Windows 采集后端 | Racket FFI（user32/gdi32/dwmapi） | `racket/iris/platform/windows.rkt` | 可用 |
| macOS 采集后端 | Racket FFI（ScreenCaptureKit） | `racket/iris/platform/macos.rkt` | 规划（当前为占位，返回 `unsupported`） |
| Windows / macOS 桌面宿主（热键框选） | Rivet | `windows/`、`macos-host/` | 规划 |
| CLI | Racket | `racket/cli.rkt` | 可用 |
| agent 入口（MCP） | Racket + mcp-stdio | `racket/mcp.rkt` | 可用 |

核心用例在 `racket/iris/ops.rkt` 的操作表上，CLI 与 MCP 都只是适配层；做法见 `policy.md`「核心能力可被 agent 调用」。

## 结构

- `racket/iris/` — 引擎：`geometry.rkt` 矩形运算，`platform.rkt` 适配器接口，`platform/` 各平台后端，`png.rkt` 编码，`ops.rkt` 操作表
- `racket/cli.rkt`、`racket/mcp.rkt` — 两个入口
- `racket/tests/` — 用假适配器测操作表，不需要桌面会话
- `scripts/` — `mcp-smoke.rkt` 真实 MCP 冒烟，`check-release-version.sh` 版本门禁
- `design/` — 设计契约与静态预览（先于界面实现）
- `site/` — 产品站 iris.jrtx.site，按 site-kit 骨架；改站点先读 `turlamai/site-kit` 的 README，资产用 `sync.sh` 同步、`check-site.py` 检查
- `docs/OPERATIONS.md` — 操作、错误码与坐标约定

## 完成门禁

```sh
raco test racket/tests
racket scripts/mcp-smoke.rkt      # 需要桌面会话
bash scripts/check-release-version.sh
```

## 本仓不变式

- 像素一律物理像素，坐标一律虚拟桌面坐标（主屏左上为原点，允许负值）；每个截图结果都带回实际 bounds、所在显示器和缩放比例。
- 每个命令只输出一个 JSON 对象；退出码 0/2/3/4/5 分别表示成功、用法、目标、采集/输出/平台、不支持，不得说谎。
- 新能力先加进操作表（含 summary、输入 schema、permission），再接入 CLI 与 MCP；入口不得绕过操作表直接调平台后端。
- `windows/`、`macos-host/` 及对应平台后端由对应平台机器独占修改；跨平台待办只走 issue。
- 第一期不做标注和贴图；热键框选属第二期，先在 `design/` 出契约与预览再实现。

## 当前决策与发版

- 当前有效决策：第一期 = 采集核心 + agent 接口，Windows 先行；第二期热键框选见 issue #3，macOS 后端见 issue #2。
- 发版：按 `tlai-product`「发布」执行；本仓触发条件为 `release.yml`（待建，依赖更新签名密钥，见 issue #4）。
- 详细说明：`docs/OPERATIONS.md`。
- 公共文档英文默认，中文路径 `*.zh-CN.md` 对等。
