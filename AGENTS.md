# Iris

## 家族入口

- 使用 `{skills_root}/tlai-product/SKILL.md` 定位当前任务规则。设计/UI 同时读取该技能的 `references/design-standard.md` 与仓内设计、行为和 token 真源。产品方向和商业化资格查产品总仓 `turlamai.github.io` 的 `PORTFOLIO.md`。

## 这是什么

截图工具：列出显示器和窗口，把窗口、显示器、区域或整个桌面截成 PNG，并返回精确几何；人还能在选区里画标注、取色、把结果贴到屏幕上。给人和 agent 同时用：命令行与 MCP 共用一个引擎。Windows 可用，macOS 规划中，Linux 暂不做。

## 平台与入口

| 入口 | 技术栈 | 目录 | 状态 |
| --- | --- | --- | --- |
| Windows 采集后端 | Racket FFI（user32/gdi32/dwmapi） | `racket/iris/platform/windows.rkt` | 可用 |
| macOS 采集后端 | Racket FFI（ScreenCaptureKit） | `racket/iris/platform/macos.rkt` | 规划（当前为占位，返回 `unsupported`） |
| Windows 桌面宿主（热键框选、标注、取色、贴图） | Rivet / WinUI 3 | `app/`（后端 RPC）、`windows/`（界面） | 可用（Debug 构建，未发版） |
| macOS 桌面宿主 | Rivet | `macos-host/` | 规划（需 Mac 机器，见 issue #2） |
| CLI | Racket | `racket/cli.rkt` | 可用 |
| agent 入口（MCP） | Racket + mcp-stdio | `racket/mcp.rkt` | 可用 |

核心用例在 `racket/iris/ops.rkt` 的操作表上，CLI、MCP 和桌面宿主都只是适配层；做法见 `policy.md`「核心能力可被 agent 调用」。

## 结构

- `racket/iris/` — 引擎：`geometry.rkt` 矩形运算，`platform.rkt` 适配器接口，`platform/` 各平台后端，`png.rkt` 编码，`annotate.rkt` 标注解析与渲染（racket/draw），`ops.rkt` 操作表
- `racket/cli.rkt`、`racket/mcp.rkt` — 两个入口
- `racket/tests/` — 用假适配器测操作表，不需要桌面会话；`update-test.rkt` 离线测更新信任链
- `app/backend.rkt` — 桌面宿主的 Racket 后端：`capture-region` RPC 调同一个操作表（带 `shapes` JSON）；`color-at` 取一个像素；`update-check` / `update-download` / `update-state` 三个更新 RPC 薄壳接 `racket/iris/update.rkt`
- `racket/iris/update.rkt`、`racket/iris/paths.rkt` — 在线更新引擎：走 `rivet/distribution`（传输与摘要校验由 Waybill 负责），内置公钥验签清单、按平台选包、下载到数据目录；安装由宿主做。`IRIS_UPDATE_MANIFEST`（必须 https）覆盖清单地址供测试
- `windows/` — Windows 宿主：主窗口、全局热键、透明覆盖层拖框、标注工具栏与实时预览、取色、复制到剪贴板；`pin_window` 是贴图窗口（置顶、可拖、滚轮缩放）；`scripts/make-icon.rkt` 生成 `assets/branding/app.ico`
- `tests/smoke.rkt` — 宿主后端冒烟：真实截一小块并读回结果
- `scripts/` — `mcp-smoke.rkt` 真实 MCP 冒烟，`check-release-version.sh` 版本门禁；发布六件套：`update-keys.sh` 换签名钥，`check-update-signing-key.rkt` 签名钥与内置公钥对账，`make-update-manifest.sh` 签更新清单，`verify-update-feed.rkt` 发布前复核清单
- `design/` — 设计契约与静态预览（先于界面实现）
- `site/` — 产品站 iris.jrtx.site，按 site-kit 骨架；改站点先读 `turlamai-labs/site-kit` 的 README，资产用 `sync.sh` 同步、`check-site.py` 检查
- `docs/OPERATIONS.md` — 操作、错误码与坐标约定

## 完成门禁

```sh
raco test racket/tests
racket scripts/mcp-smoke.rkt      # 需要桌面会话
raco rivet schema check rivet-schema.json
raco test tests/                  # Windows：真实截图一次
raco rivet build                  # Windows：构建宿主
bash scripts/check-release-version.sh
```

## 本仓不变式

- 像素一律物理像素，坐标一律虚拟桌面坐标（主屏左上为原点，允许负值）；每个截图结果都带回实际 bounds、所在显示器和缩放比例。
- 每个命令只输出一个 JSON 对象；退出码 0/2/3/4/5 分别表示成功、用法、目标、采集/输出/平台、不支持，不得说谎。
- 新能力先加进操作表（含 summary、输入 schema、permission），再接入 CLI、MCP 与宿主；入口不得绕过操作表直接调平台后端。
- 采集后端在编译期按平台选用（`platform/current.rkt`），运行时不得再从源码文件加载任何模块：打包后的宿主只有一份编译好的引擎。
- `racket.exe` 的清单把它声明为“系统 DPI 感知”，进程级再设 DPI 感知会被拒绝；引擎靠线程级 per-monitor 上下文拿到物理坐标，改动 `ensure-dpi-awareness!` 前先在多缩放显示器上验证 `iris monitors`。
- `windows/`、`macos-host/` 及对应平台后端由对应平台机器独占修改；跨平台待办只走 issue。
- 宿主负责框选、标注预览、取色、贴图与复制保存。标注只由引擎渲染：宿主把图形按引擎 `shapes` JSON 原样交给 `capture-region`，自己从不改像素，这样人画的和 agent `--shapes` 画的是同一张图。宿主工程文件名与 exe 名由 Rivet 固定为 `RivetHost`，不要改名（改法要等 Rivet 支持产品自定义 exe 名）。
- RPC 契约变更（改参数或返回类型）后用 `raco rivet schema --output rivet-schema.json` 更新基线并在 PR 里说明；新增 RPC 不算破坏性变更。
- 更新只信 `racket/iris/update.rkt` 内置的公钥；清单地址必须 https，验签失败一律当"暂时无法验证更新"处理，不得降级为未签名的 JSON。签名私钥只在密钥库与仓库 secret `UPDATE_ED25519_PRIVATE_KEY_B64`，换钥先发信任新公钥的版本（`scripts/update-keys.sh`）。
- Rivet 钉版 `cb4ce9b5`（更新传输走 Waybill 的提交）在 `native.yml`、`ci.yml`、`release.yml` 三处同值，升级一起改。

## 当前决策与发版

- 当前有效决策：第一期 = 采集核心 + agent 接口，Windows 先行；第二期 Windows 桌面宿主（热键框选）已实现，见 issue #3；第三期（2026-12-25）把产品扩成人和 agent 共用的截图工具：引擎加 `annotate`、`color` 操作与 `capture --shapes`，宿主加标注工具栏、取色和贴图；macOS 后端见 issue #2。
- 发版：按 `tlai-product`「发布」执行；本仓触发条件为推 `v*` 标签，`release.yml` 先校验签名钥，再构建 MSI 与免安装 zip，签 `update-manifest.json` 并复核后发布；缺签名密钥终止发布。宿主的更新入口（按钮/横幅）随下一轮原型设计落地，引擎 RPC 已就绪。
- 详细说明：`docs/OPERATIONS.md`。
- 公共文档英文默认，中文路径 `*.zh-CN.md` 对等。
