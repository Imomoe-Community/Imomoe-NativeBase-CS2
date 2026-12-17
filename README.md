<div align="center">

# Imomoe NativeBase (`imomoe_native_base`)

[![License: AGPL v3](https://img.shields.io/badge/License-AGPL_v3-blue.svg)](LICENSE)
[![C++: C++23](https://img.shields.io/badge/C%2B%2B-C%2B%2B23-orange.svg)](CMakeLists.txt)
[![CS2: Compatible](https://img.shields.io/badge/CS2-Dedicated%20Server-black.svg)](https://www.counter-strike.net/)
[![Platform: Plugify](https://img.shields.io/badge/Plugify-v3.1.0%2B-purple.svg)](https://github.com/untrustedmodders/plugify)
[![CI](https://github.com/Imomoe-Community/Imomoe-NativeBase-CS2/actions/workflows/ci.yml/badge.svg)](https://github.com/Imomoe-Community/Imomoe-NativeBase-CS2/actions/workflows/ci.yml)

**面向 Counter-Strike 2 专用服务端的 FunRounds 与 Imomoe Admin 共享 C++ Plugify 底层提供者**<br>
<sub><sup>The shared Plugify C++ provider for FunRounds and Imomoe Admin on Counter-Strike 2 dedicated servers.</sup></sub>

**双语 / Bilingual** · [English](README.en.md)

</div>

---

### 项目简介 / Overview

**imomoe_native_base** 0.9.3 是由 `FunRounds` 与 `Imomoe-Admin` 共用的原生 C++23 [Plugify](https://github.com/untrustedmodders/plugify) 底层插件，统一维护全部引擎 Hook、内存补丁与 Gamedata（[imomoe-native-base.jsonc](gamedata/imomoe-native-base.jsonc)）。`FunRounds` 将玩法逻辑与配置保留在 Rust；`Imomoe-Admin` 无需依赖 `FunRounds` 即可直接调用 `GetClientUserID(slot)`（返回当前引擎 userid，无效或未连接槽位返回 `-1`）。
<sub><sup>**imomoe_native_base** is the shared native C++23 [Plugify](https://github.com/untrustedmodders/plugify) provider used by `FunRounds` and `Imomoe-Admin`. It owns the engine hooks and gamedata ([imomoe-native-base.jsonc](gamedata/imomoe-native-base.jsonc)). `FunRounds` keeps gameplay and configuration in Rust, while `Imomoe-Admin` can call `GetClientUserID(slot)` (returning the current engine userid, or `-1` for an invalid or disconnected slot) without `FunRounds`.</sup></sub>

---

### 导出能力概览 / Exported Capabilities

[imomoe_native_base.pplugin](imomoe_native_base.pplugin) 列出完整的导出方法与回调签名。主要能力如下：<br>
<sub><sup>The manifest lists all exported methods and callback signatures. The main capabilities are:</sup></sub>

| 能力域 / <sub><sup>Groups</sup></sub> | 涵盖接口与用途 / <sub><sup>Capabilities & Scope</sup></sub> |
| :--- | :--- |
| **客户端**<br><sub><sup>`Clients`</sup></sub> | `GetClientUserID` 查询真实引擎 userid；`SnapPlayerViewAngles` 对单个完整 Pawn 句柄发出原生视角更新；`ForceRespawnClient` 按槽位执行完整引擎重生。<br><sub><sup>`GetClientUserID` resolves engine user IDs; `SnapPlayerViewAngles` issues a native view-angle update for one complete pawn handle; `ForceRespawnClient` performs a full engine respawn by slot.</sup></sub> |
| **玩家阵营**<br><sub><sup>`PlayerFaction`</sup></sub> | 用 `HasPlayerFactionRelationSupport` 检查支持情况，在游戏线程调用 `SetPlayerFactionTable(pawnHandles, factions)` 整表替换。双方均未指定阵营时沿用原生规则；否则相同正数 ID 为友方，不同 ID 为敌方。重生后更新完整 Pawn 句柄。调用 `ClearPlayerFactionTable` 或地图结束时恢复原生关系。<br><sub><sup>Replace the full pawn-to-faction table on the game thread. Unassigned pairs use native rules; otherwise equal positive IDs are allies and different IDs are enemies. Refresh handles after respawn. Clear or map end restores native relations.</sup></sub> |
| **原生实弹与武器覆写**<br><sub><sup>`Weapons`, `WeaponVData`, `WeaponNoSpread`</sup></sub> | 通过 `SetNativeWeaponCommandCallback` 在命令窗口内调用 `FireNativeWeaponShot` 发射原版枪械实弹；`SetWeaponVDataOverrideCallback` 在开火作用域内临时覆写实弹枪械与电击枪的 VData 数值（`m_nNumBullets` 1–16、伤害、穿透、射程等）并即时还原；`SetPlayerWeaponNoSpread` 按射手独立覆写无扩散判定。<br><sub><sup>Fires stock hitscan shots inside the pawn's weapon command callback, applies scoped per-shot firearm/Zeus VData overrides (`m_nNumBullets` 1–16, damage, penetration, range), and overrides weapon spread per shooter.</sup></sub> |
| **伤害、碰撞与实体**<br><sub><sup>`Damage`, `Entities`, `ProjectileTrace`</sup></sub> | 玩家与非玩家伤害拦截/改写、直接近战/枪械命中部位与来源方位、实体伤害注入、`TraceProjectileHeadHit` 投射物头部射线、`Touch` 拦截及标准碰撞组重置。<br><sub><sup>Player/entity `TakeDamage` hooks, direct knife/firearm contact and bearing inspection, projectile head-hit ray traces, `Touch` pre-hooks, and collision group reset.</sup></sub> |
| **回合与武器投掷物**<br><sub><sup>`RoundScore`, `C4Access`, `MolotovRain`, `Grenades`, `ReloadSync`, `WorldItems`, `RandomSpawn`, `Afterburn`, `Suicide`, `Healthshot`, `TeamFlash`</sup></sub> | 原生回合结算、C4 安放/拆弹控制、原生 HE／烟雾／燃烧瓶／闪光／诱饵弹体工厂、火雨自伤隔离、全投掷物引爆状态与滞留控制、换弹同步与满弹夹换弹、无主道具生成、死亡竞赛随机出生点、点燃、自爆与按物品句柄拾取拦截（`HookPlayerCanAcquireItem`）、治疗针上限控制与友方闪光判定拦截。<br><sub><sup>Native round win completion, C4 plant/defuse gating, native grenade projectile creation, rain self-damage filtering, grenade detonation holds/duds, reload sync, world items, random spawns, ignite, suicide & item-aware pickup gating (`HookPlayerCanAcquireItem`), healthshot caps, and team-flash judging veto.</sup></sub> |
| **视觉、辅助、音频与移动**<br><sub><sup>`SilhouetteGlow`, `CommandAssist`, `EyeTarget`, `SmokeLOS`, `Deafness`, `PlayerMovementConVar`, `GhostVisibility`, `GhostRadar`, `PoseGraph`, `PoseMove`, `PlayerFreeze`, `AirMove`, `GroundReverse`, `WallHang`, `ThirdPerson`, `BigHead`, `ChickenEating`, `ChickenFollow`, `TargetAttack`, `Chrono`, `RecoilImpulse`</sup></sub> | 轮廓发光与跨 PVS 逐观者传输过滤、指令视角/按键辅助与视线/烟雾探测、逐玩家脚步与枪声失聪（`SetPlayerDeafness`）、逐玩家移动与连跳 ConVar 作用域切换（`SetPlayerMovementConVars`）、BOT 视野/雷达/被动脚步声隔离、AnimGraph2 姿态、冻结/空中辅助/反向地面移动、碰撞盒扫掠、第三人称相机眼位、大头缩放、小鸡交互与跟随屏蔽、武器攻击/后坐力干预。<br><sub><sup>Outline glow and per-viewer cross-PVS transmit filtering, command assist & eye-target/smoke LOS probes, per-player footstep/gunshot deafness, per-player movement/bunnyhop ConVar views, BOT visibility/radar/footstep filtering, AnimGraph2 poses, movement/hull/camera/big-head/chicken/recoil hooks.</sup></sub> |
| **私有 HUD 与鼠标菜单**<br><sub><sup>`CustomHud`, `CustomHudMenu`, `PrivateVolume`</sup></sub> | 连接级与 Pawn 级私有 Panorama HUD（`HudOpen` / `HudOpenConnection` / `HasHudCapture`）、S2SDK `custom_hud` / `custom_hud_passive` 鼠标菜单（含原位刷新、副标题、超时倒计时、被动提示、根类与页脚复选框），以及逐接收者私有后处理卷。<br><sub><sup>Connection- and pawn-scoped private Panorama HUDs (`HudOpen`, `HudOpenConnection`, `HasHudCapture`), S2SDK mouse menus with in-place refresh, subtitles, timeouts, passive hints, root classes and footer toggles, plus private post-processing volumes.</sup></sub> |

---

### 私有 Panorama HUD / Private Panorama HUD

消费插件在游戏线程调用 `HudRegisterOwner`，再用返回的 owner 和已挂载的编译资源名调用 `HudOpen`（例如 `panorama/layout/custom_game/my_addon/menu.vxml_c`；返回 0 表示打开失败）。布局最初不发送给客户端。先用 `HudSetText` 写入初始文案，再用 `HudSetClass` 设置显示样式；首次写 class 或开启捕获时，仅向目标连接发送该布局。

只在界面需要鼠标时开启 `HudSetCapture`。关闭捕获会保留布局；另一自有布局开始捕获时，原租约的布局被关闭，被动布局可继续显示。在同一 HUD 上关闭再开启捕获不会更换线上点击代际；如果下一轮确认必须拒绝旧点击，请关闭旧 HUD，再打开一个新 HUD。点击回调里的 `buttonId` 来自客户端，消费插件必须用当前界面的可用按钮和权限校验后再执行操作。关闭回调收到的是已经失效的 HUD ID。消费插件卸载时在游戏线程调用 `HudUnregisterOwner`，待它返回再释放回调所用的状态。

#### S2SDK 鼠标菜单

在服务端和使用鼠标菜单的客户端挂载模板的 `panorama/layout/custom_game/imomoe_ui/menu.vxml_c` 与 `panorama/styles/custom_game/imomoe_ui/menu.vcss_c`。服务端只能核对自己的资源；未确认客户端挂载时，使用数字菜单。

- `custom_hud` 打开即捕获鼠标，适合管理菜单和目标选择。
- `custom_hud_passive` 打开时不捕获鼠标，适合广播投票。消费插件可在 `!vote` 中调用 `SetCustomHudMenuCapture(slot, menuId, true)` 原位捕获鼠标。点击 **收起鼠标** 只释放捕获，保留投票；**返回** 仍执行返回，点击选项仍遵循 SDK 的选择后关闭设置。

两种菜单在连接和 S2SDK 会话有效期间，都能跨死亡、重生、换队和接管 BOT 保持显示。`HudOpen` 打开的玩法 HUD 仍在死亡、换队或 Pawn 更换时关闭。未捕获的菜单不争用捕获租约；显式开启捕获会替换当前持有者。如果被替换的是已捕获的鼠标菜单，其 SDK 会话以 `Interrupted` 结束。S2SDK 仍只允许每个槽位同时打开一个菜单会话。

用 S2SDK 管理标题、选项、分页（每页最多八行）和会话回调。同页的保留菜单点击和 `RefreshCustomHudMenu(slot, menuId)` 会原位重绘，保留当前页、翻页历史、超时和捕获状态，鼠标不会回中。翻页或切换菜单会创建新一代 HUD，拒绝旧页面的迟到点击。同页刷新时，保留按钮的操作应保持一致。打开捕获式菜单不会抢占其他 HUD；无法显示时以 `Interrupted` 结束 SDK 会话。调用 `DisplayMenu` 后检查 `GetClientMenu`，需要时再打开数字菜单。

需要在导航按钮上方显示复选框时，在显示每个需要它的菜单或子菜单之前，从游戏线程调用 `SetCustomHudMenuToggle(menuId, label, checked, onToggle)`。回调收到 `(slot, menuId)`；更新状态后，对每个正在显示的槽位调用 `RefreshCustomHudMenu`。空标签或空回调会清除配置。同一菜单 ID 的多个显示实例共享配置，最后一个实例关闭时清除；释放回调前先清除配置或销毁菜单。

0.7.2+ 的 `menu.xml` 模板约定（还支持 `SetCustomHudMenuSubtitle`、`SetCustomHudMenuTimeout`、`SetCustomHudMenuPassiveHint` 与 `SetCustomHudMenuRootClass`）：

- 未捕获时为 `MenuRoot` 添加 `passive`，并隐藏 `Previous`、`Next`、`Close`。
- `PassiveHint` 使用对话变量 `passive_hint` 和 `hidden` 类，未捕获时显示“输入 !vote 捕获鼠标投票”。
- `FooterToggle` 是导航上方的按钮，使用 `checked` 和 `hidden` 类；标签面板 `FooterToggleText` 使用对话变量 `footer_toggle`。复选框只在已配置且捕获鼠标时显示。

旧编译布局仍可显示已有选项和导航；提示和复选框需要挂载新版模板。

### 构建与 CI 产物 / Building & CI Outputs

Windows 使用 Python 3.11+、`plugify-gen 1.2.15` 和 Visual Studio x64 / C++23（含 MASM）；Linux 使用下文固定的 Steam Runtime Sniper SDK（GCC 14.2）。[源码锁](runtime/s2sdk.json) 指定 S2SDK 仓库及 SDK、SourceSDK 的精确提交。两种来源都构建提供者、校验完整 SDK 描述符并运行 NativeBase CTest；选择 Imomoe fork 时，还须通过它的两项 ConVar 回归测试。<br>
<sub><sup>Use Python 3.11+, `plugify-gen 1.2.15`, and Visual Studio x64/C++23 with MASM on Windows, or the pinned Steam Runtime Sniper SDK (GCC 14.2) on Linux. The [source lock](runtime/s2sdk.json) selects the repository and both commits. Both sources require the full SDK descriptor and NativeBase tests; the maintained fork also requires its two ConVar tests.</sup></sub>

```powershell
# Windows (PowerShell)
python scripts/build-sdk.py --generator PATH/plugify-gen.exe --resume-source PATH/pinned-sdk --dist dist
```

```bash
# Linux (Steam Runtime Sniper Docker)
python3 scripts/build-sdk.py --generator PATH/plugify-gen \
  --container-image registry.gitlab.steamos.cloud/steamrt/sniper/sdk@sha256:bb30053d3cd19d35c76ae69b2790dbaa1430448006f8240cb6d7e723f2d1940e \
  --resume-source .work/pinned-sdk --dist dist
```

若已设置 `IMOMOE_WORK_ROOT`，默认构建目录为 `IMOMOE_WORK_ROOT/sessions/nativebase-{windows,linux}`；未设置则用本仓库下的 `.work/nativebase-{windows,linux}`。可用 `--work-dir` 在共享根目录或本仓库 `.work/` 下指定其他尚未使用的目录。<br>
<sub><sup>The build workspace defaults to `IMOMOE_WORK_ROOT/sessions/nativebase-{windows,linux}` when `IMOMOE_WORK_ROOT` is set, or `.work/nativebase-{windows,linux}` in a standalone checkout. Pass `--work-dir` to choose a different unused directory under either root.</sup></sub>

- **复用与校验 / Reuse & Validation**：传 `--resume-source` 可复用已检出的干净源码；修改 Hook 键后运行 `python scripts/validate-native-gamedata.py` 校验。[imomoe_native_base.pplugin](imomoe_native_base.pplugin) 是方法与回调 ABI 的唯一真源。<br><sub><sup>Pass `--resume-source` to reuse a clean checkout at both pins. Validate gamedata edits with `python scripts/validate-native-gamedata.py`, and treat [imomoe_native_base.pplugin](imomoe_native_base.pplugin) as the ABI source of truth.</sup></sub>

#### CI 产物 / CI Outputs

[ci.yml](.github/workflows/ci.yml) 在推送 `main`、针对 `main` 的 PR 或手动触发时构建并验证 Windows 与 Linux Release，按平台上传两份 Actions Artifact：<br>
<sub><sup>[ci.yml](.github/workflows/ci.yml) builds and verifies Windows and Linux Release candidates and uploads two Actions artifacts per platform:</sup></sub>

| Actions Artifact | 内含安装压缩包 / <sub><sup>Install ZIP Inside</sup></sub> |
| :--- | :--- |
| `imomoe-native-base-<platform>` | `imomoe-native-base-<version>-<platform>.zip` |
| `s2sdk-fork-<platform>` | `s2sdk-fork-3.5.2-86efb99-<platform>.zip` |

> [!NOTE]
> 当前验收配对使用维护中的 fork：导出与官方 3.5.2 一致，仍含服务器所需的内部修复。仅有相同的 ABI 不足以替换这组运行时。<br><sub><sup>The accepted fork exposes the official 3.5.2 ABI and carries additional server fixes. Keep those behavior checks when evaluating an upstream replacement.</sup></sub>

---

### 安装与回退 / Installation & Rollback

1. 按服务端平台准备两个安装压缩包 / Obtain both ZIPs for your platform:
   - `imomoe-native-base-<version>-<platform>.zip`：仅包含 `envs/imomoe_native_base/`。
   - `s2sdk-fork-3.5.2-86efb99-<platform>.zip`：仅包含 `envs/plugify-plugin-s2sdk/`（内含 `s2sdk-fork.json` 标识 fork 与 SourceSDK 提交）。

2. 首次安装前，请先准备基础运行时，再仅从每个压缩包中复制 `game/` 目录：<br>
   <sub><sup>For a first installation, prepare the base runtime and copy only the `game/` tree from each ZIP:</sup></sub>
   - [S2-Launcher 2.5.8](https://github.com/untrustedmodders/plugify-source2-launcher/releases/tag/v2.5.8) / [Plugify](https://github.com/untrustedmodders/plugify)
   - [Rust module 1.3.0](https://github.com/untrustedmodders/plugify-module-rust/releases/tag/v1.3.0) & [C++ module 2.4.5](https://github.com/untrustedmodders/plugify-module-cpp/releases/tag/v2.4.5)
   - [PolyHook 2.5.9](https://github.com/untrustedmodders/plugify-plugin-polyhook/releases/tag/v2.5.9) & [Configs 2.1.2](https://github.com/untrustedmodders/plugify-plugin-configs/releases/tag/v2.1.2)
   - 再依次安装 S2SDK fork、NativeBase 与目标消费插件；接入第二个消费插件时保留两份共享包，仅追加该消费插件及缺失依赖。<br><sub><sup>Install the S2SDK fork, NativeBase, and your chosen consumer; when adding a second consumer, keep both shared packages in place.</sup></sub>

> [!WARNING]
> 固定版本的 S2SDK fork 会替换同名的官方 `s2sdk` 提供者，**切勿同时加载两者**。切换前先正常停服并备份旧整套目录，将官方 `s2sdk` 与旧版 `funrounds_native` 移出插件发现路径；不要在覆盖官方文件后运行 `mamba update --all`。<br><sub><sup>Never load the S2SDK fork alongside official `s2sdk` or legacy `funrounds_native`. Stop and back up before switching; running `mamba update --all` over the fork is unsupported.</sup></sub>

3. **回退与卸载 / Rollback**：若仅移除单个消费插件，正常停服后删除该插件并保留仍在使用的共享依赖；若要回退到旧版提供者布局，请停服并恢复完整的旧版 SDK、提供者、消费插件与配置。<br>
   <sub><sup>To remove one consumer, stop the server and remove only that consumer while keeping shared dependencies; to revert to an older provider layout, stop and restore the complete prior SDK, provider, consumer, and config snapshot.</sup></sub>

---

### 维护边界 / Maintenance Boundary

- 运行所需的最低版本见 [插件清单](imomoe_native_base.pplugin)；复现双端候选用 [SDK 源码锁](runtime/s2sdk.json) 的精确提交和对应游戏构建。验证过的新配对仍满足现有导入与行为时，不改最低版本。消费端需要新增接口或旧版缺少必需修复时才提高下限。<br><sub><sup>The plugin manifest declares runtime floors; the SDK lock records the exact build inputs. Raise a floor when an older provider lacks a required interface or fix, not whenever a newer pair passes acceptance.</sup></sub>
- `FunRounds` 与 `Imomoe-Admin` 各自只发布自身插件；`NativeBase` 统一拥有 Imomoe 的底层原生能力。<br><sub><sup>`FunRounds` and `Imomoe-Admin` release only their own plugins; `NativeBase` owns Imomoe's shared native capabilities.</sup></sub>
- S2SDK fork 保持官方导出 ABI，仅保留必要的内部修复。<br><sub><sup>Keep the official S2SDK export ABI and carry only necessary internal fixes in the fork.</sup></sub>
- 通用 SDK 修复优先向上游提交并在合入正式版后移除本地补丁；若上游拒绝某项 Imomoe 仍需的能力，再依据作用域决定放在 `NativeBase` 还是消费端。<br><sub><sup>Send generic SDK fixes upstream and drop local patches once released; place upstream-declined changes in `NativeBase` or the consumer according to scope.</sup></sub>

---

### 相关文档与开源协议 / Documentation & License

- [贡献指南 / Contributing](CONTRIBUTING.md) · [安全通告 / Security](SECURITY.md) · [版本记录 / Changelog](CHANGELOG.md)
- **作者 / Author**：Mai Ooizumi ([@Mai-Ooizumi](https://github.com/Mai-Ooizumi))
- **开源协议 / License**：GNU Affero General Public License v3.0 or later ([AGPL-3.0-or-later](LICENSE))
