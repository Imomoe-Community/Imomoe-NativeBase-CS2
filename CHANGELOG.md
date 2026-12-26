# Changelog / 更新日志

All notable changes to this project will be documented in this file.
本项目的所有重要变更均记录在此文件中。

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

---

## [0.9.5] - 2026-12-27

- **按玩家槽位换弹传染 / Per-slot reload sync targets:** 新增 `SetReloadSyncTargetsCallback`（原型 `ReloadSyncTargetsCallback`），支持按触发玩家槽位返回目标槽位 64 位掩码（自动过滤自身），并与现有全局 `UpdateReloadPolicy` 共存。 / Adds `SetReloadSyncTargetsCallback` (`ReloadSyncTargetsCallback`) returning a 64-bit target slot mask per reloading player (self bit cleared), coexisting with global `UpdateReloadPolicy`.
- **非 CT 拾取拆弹钳与人质图包点作用域 / Non-CT defuser pickup access & hostage bomb-target scope:** 新增 `HasDefuserPickupAccessSupport` 与 `SetDefuserPickupAccess`（原型 `DefuserPickupCallback`），通过 `CItemDefuser::DefuserTouch` 与 `CCSPlayer_ItemServices::GiveDefuser` 的纯 PolyHook Detour 放行回调批准的 `item_defuser`/`item_cutters` 拾取（含双拾取去重与回调后实体重检）；并在 `C4DefuseSelect` 作用域内为已追踪 `planted_c4` 临时置位 `CCSGameRules::m_bMapHasBombTarget`。 / Adds `HasDefuserPickupAccessSupport` and `SetDefuserPickupAccess` (`DefuserPickupCallback`) using pure PolyHook detours on `DefuserTouch` and native `GiveDefuser` accepting both `item_defuser` and `item_cutters` with double-pickup deduplication and post-callback handle revalidation; scopes `CCSGameRules::m_bMapHasBombTarget` inside `C4DefuseSelect` for tracked `planted_c4` entities on hostage maps.
- **逐玩家武器散布缩放 / Per-player weapon spread scale:** 新增 `HasPlayerWeaponSpreadScaleSupport` 与 `SetPlayerWeaponSpreadScale`（原型 `PlayerWeaponSpreadScaleQuery`），复用现有 `WeaponGunFire` / `WeaponShotgunFire` Detour 在开火作用域内缩放并还原 `CCSWeaponBaseVData::m_flSpread`（覆盖霰弹枪与 R8 副模式聚点）。 / Adds `HasPlayerWeaponSpreadScaleSupport` and `SetPlayerWeaponSpreadScale` (`PlayerWeaponSpreadScaleQuery`), scaling and restoring `CCSWeaponBaseVData::m_flSpread` inside the shared fire detours (zero new signatures).
- **世界弹着点射线与动态物品定义解析 / World shot-contact trace & dynamic world-item definitions:** 新增 `HasWorldShotContactSupport` 与 `TraceWorldShotContact` 导出，支持自定义武器沿射线检测世界表面命中点与法线；重构 `world_item.cpp` 改为经 econ/VData 动态解析刀具与手雷定义。 / Exports `HasWorldShotContactSupport` and `TraceWorldShotContact` for world-surface shot-contact tracing (hit position, normal, entity, and surface property), and refactors `world_item.cpp` to resolve knife and grenade definitions dynamically via econ/VData.
- **合成开火作用域重置与 CheckTransmit 待删实体防护 / Synthesized attack-scope reset & CheckTransmit deletion guards:** 在 `target_attack` 启停时重置 `SynthesizedAttackScopeStack` 避免多杀回合后静音；将 `custom_hud` 迁移至直连 `ISource2GameEntities::CheckTransmit` Post 钩子并统一在 `custom_hud` 与 `silhouette_glow` 中防护 `EF_MARKED_FOR_DELETE` 待删实体与跨 PVS 传输资格。 / Resets `SynthesizedAttackScopeStack` on attach/detach in `target_attack` to prevent suppressed weapon sound after multi-kill rounds, migrates `custom_hud` to direct `ISource2GameEntities::CheckTransmit` Post filtering, and guards both `custom_hud` and `silhouette_glow` against `EF_MARKED_FOR_DELETE` entities and invalid cross-PVS forcing.
- **钩子重入卸载、传输过滤、HUD 跨图租约与边界加固 / Reentrant detach guards, transmit filtering, cross-map HUD leases & boundary hardening:** 为 `target_attack`、`reload_sync`、`player_movement_policy`、`airmove`、`pose_move`、`suicide` 与 `interactions` 补齐 RAII `dispatchDepth`/Pre-Post 在途守卫与 `OnPluginUpdate` 延迟卸载；加固 `private_volume` `FilterTransmit` 空指针检查并同步清除 `m_pTransmitEntity`/`m_pTransmitAlways`/`m_pTransmitOutOfPVS`；在启停与换图时重置 `HudLeases::issuedWires_` 消除跨图线号冲突（保留同图迟到点击防护）；将 4 处按键读取升级为 `states[0] | states[2]` 子 Tick 合并；收紧 ConVar 句柄校验、描边类型检查、`PLUGIN_API`/回调 `try/catch`、锁内 `notify_all()`、实体 `m_pEntity` 空检、`ghost_visibility` `OnMapEnd` 注册、`interactions` 失败安装所有权不锁死及 `third_person` 卸载强制清场。 / Adds RAII `dispatchDepth` and in-flight Pre/Post deferred-detach guards flushed from `OnPluginUpdate` across `target_attack`, `reload_sync`, `player_movement_policy`, `airmove`, `pose_move`, `suicide`, and `interactions`; adds null/bounds checks and clears `m_pTransmitEntity`, `m_pTransmitAlways`, and `m_pTransmitOutOfPVS` in `private_volume`; resets `HudLeases::issuedWires_` across start/shutdown and map transitions while preserving same-map late-click protection; ORs subtick button word 2 (`states[0] | states[2]`) across input checks; tightens ConVar handle validation, glow class checks, `PLUGIN_API`/callback `try/catch` guards, mutex-guarded `notify_all()`, `m_pEntity` null checks, `ghost_visibility` `OnMapEnd` cleanup, failed-install owner rollback in `interactions`, and forced target teardown in `third_person`.

## [0.9.4] - 2026-12-18

- **玩家阵营 / Player factions:** 新增 `HasPlayerFactionRelationSupport`、`SetPlayerFactionTable` 和 `ClearPlayerFactionTable`。按完整 Pawn 句柄覆盖敌友关系，无需更改原生队伍或友伤设置。 / Override combat and BOT relations by full pawn handle without changing teams or friendly-fire settings. Unassigned pairs and self-damage retain native rules.
- **CS2 `2000955` 双端适配与 Win64 按名链接 `tier0.dll` / CS2 `2000955` Win64/Linux gamedata & named `tier0.dll` linking:** 更新 Windows x64 与 Linux x64 的 CS2 `2000955` Gamedata 特征码并对可唯一匹配的 `rel32`/RIP 偏移脱敏；Windows 构建与打包链路改为离线解析 `tier0.dll` 导出表并生成全按名导入库（`tier0-named.lib`，强制零 ordinal 导入校验），避免游戏更新重排导出序号导致加载崩溃。 / Updated Win64 and Linux x64 signatures for CS2 `2000955`, wildcarded rel32/RIP displacements where unique, and switched Windows builds and packaging to an offline by-name `tier0-named.lib` import library with zero-ordinal PE validation.
- **动态网络消息号与清理 / Dynamic net message lookup & cleanup:** 将 `target_attack.cpp` 中硬编码的 `CMsgTEFireBullets` 消息号改为通过 `INetworkMessages` 按原型名动态解析，并移除已退役的 `tests/*_minimal` 历史诊断探针。 / Replaced the hardcoded `CMsgTEFireBullets` message ID in `target_attack.cpp` with dynamic `INetworkMessages` lookup and retired the obsolete `tests/*_minimal` diagnostic probes.

## [0.9.2] - 2026-12-13

- **电击枪 VData 射程覆写 / Zeus VData range overrides:** `SetWeaponVDataOverrideCallback` 现覆盖 `WEAPONTYPE_TASER`（`CWeaponTaser`），支持不新增 Hook 实现远距/无限射程电击枪（保留原有后坐力冲量仅作用于实弹枪械的边界）。 / `SetWeaponVDataOverrideCallback` now also dispatches for `WEAPONTYPE_TASER` (`CWeaponTaser`), enabling extended and infinite Zeus range without adding new hooks while keeping `RecoilImpulse` firearm-only.
- **带物品句柄的拾取拦截 / Item-aware pickup hook:** 新增 `HasPlayerCanAcquireItemSupport`、`HookPlayerCanAcquireItem` 与 `UnhookPlayerCanAcquireItem`（原型 `PlayerCanAcquireItemCallback`），基于 Schema 动态推导 `CEconEntity::m_AttributeManager` + `CAttributeContainer::m_Item` 偏移安全还原地面武器实体句柄，与现有 `HookPlayerCanAcquire` 共享单 Detour 共存。 / Adds `HasPlayerCanAcquireItemSupport`, `HookPlayerCanAcquireItem`, and `UnhookPlayerCanAcquireItem` (`PlayerCanAcquireItemCallback`), recovering the exact acquired entity handle via schema-resolved `CEconEntity::m_AttributeManager` + `CAttributeContainer::m_Item` offsets while sharing the single `CanAcquire` detour with `HookPlayerCanAcquire`.
- **逐玩家失聪（脚步声与枪声静音）/ Per-player deafness (footsteps & gunshots):** 新增 `HasPlayerDeafnessSupport` 与 `SetPlayerDeafness`，按接收者槽位与实时 `userid` 屏蔽 `CMsgSosStartSoundEvent` 中的脚步声和枪声事件，并在 `CMsgTEFireBullets` 克隆副本中将 `sound_type` 设为 `255` 以静音枪声同时完整保留曳光弹与弹着效果；语音、C4 与非枪声提示保持原样。 / Adds `HasPlayerDeafnessSupport` and `SetPlayerDeafness`, filtering footstep and gunfire `CMsgSosStartSoundEvent` packets and setting `CMsgTEFireBullets.sound_type = 255` on cloned messages per `(slot, userid)` recipient so gunshot audio is muted while preserving tracers and impacts; voice, C4, and other cues stay audible.
- **Gamedata 脱敏与 C++ 硬编码清理 / Gamedata desensitization & C++ debt cleanup:** 脱敏 `DecoyDetonateThink`、`RecoilImpulse::Callsite`、`CreateWorldItem` 中的相对位移，并将 `WorldItemEconomy` 改为调用点 `E8` 解码加目标字节校验；将 4 处 `m_nSubclassID + 4` 替换为 `s2sdk::GetWeaponVData`；将手雷工厂裸物品 ID 替换为 `WeaponDefIndex`；将 `ghost_radar` 硬编码消息号替换为按原型名动态查询；为 `sv_autobunnyhopping` 偏移 `0x58` 增加运行时机器码校验。 / Masks rel32 displacements in `DecoyDetonateThink`, `RecoilImpulse::Callsite`, and `CreateWorldItem`, resolves `WorldItemEconomy` via verified `E8` callsite decoding, replaces four `m_nSubclassID + 4` VData reads with `s2sdk::GetWeaponVData`, replaces bare grenade item IDs with `WeaponDefIndex`, resolves network message IDs dynamically by proto name in `ghost_radar`, and asserts the `0x58` compare displacement at runtime in `player_movement_policy`.

## [0.9.1] - 2026-12-10

- **逐玩家自动连跳 / Per-player auto-bunnyhop:** 移动 ConVar 掩码的第 7 位可在当前玩家的移动模拟期间强制关闭 `sv_autobunnyhopping`。 / Movement ConVar mask bit 7 forces `sv_autobunnyhopping` off during that player's movement simulation.
- **仅修正俯仰角 / Pitch-only command assist:** 通过 `SetCommandAssistCallback` 注册的回调可在 `ApplyAngles` 上加设 `kAssistPitchOnly`（`1 << 3`），让 `ApplyAssistAngles` 只更新俯仰角并清除子 Tick 俯仰增量，保留偏航角、滚转角和移动输入。 / A command assist callback can now return `ApplyAngles | kAssistPitchOnly` (bit 3) to update only pitch and clear subtick pitch deltas, preserving yaw, roll and movement.
- **单次开火的武器 VData 覆写 / Scoped weapon VData overrides:** 新增 `HasWeaponVDataOverrideSupport` 与 `SetWeaponVDataOverrideCallback`，可在当前枪械开火时临时调整弹丸数（1–16）、伤害、爆头倍率、护甲比率、穿透、射程和射程衰减，开火结束后恢复原值。 / The new probe and callback let consumers override pellet count (1–16), damage, headshot multiplier, armor ratio, penetration, range and range modifier for the equipped firearm. Original values are restored when the fire call returns.

## [0.9.0] - 2026-12-09

- **逐玩家武器无扩散 / Per-player weapon spread override:** 新增 `HasPlayerWeaponNoSpreadSupport()` 与 `SetPlayerWeaponNoSpread(...)`，通过虚拟函数 Hook 按持枪玩家独立覆写武器散射判定（保持服务端全局 `weapon_accuracy_nospread` 不变）。 / Adds `HasPlayerWeaponNoSpreadSupport()` and `SetPlayerWeaponNoSpread(...)` to override weapon spread per shooter without mutating global `weapon_accuracy_nospread`.
- **逐玩家移动 ConVar 视图与门控共存 / Per-player movement ConVar view & gate coexistence:** 新增 `HasPlayerMovementConVarSupport()` 与 `SetPlayerMovementConVars(...)`，在 `ProcessMovement` 期间按当前玩家作用域切换连跳、耐力、武器加速与移动参数（`sv_enablebunnyhopping`、`sv_autobunnyhopping`、`sv_accelerate_use_weapon_speed`、`sv_staminamax`、`sv_staminajumpcost`、`sv_staminalandcost`、`sv_accelerate`、`sv_friction`），并为 `FreezeGate` 与 `MovementConVarGate` 启用 `joinExisting = true` 共存。 / Adds `HasPlayerMovementConVarSupport()` and `SetPlayerMovementConVars(...)` to swap scoped bunnyhop, stamina, weapon-speed acceleration, `sv_accelerate`, and `sv_friction` ConVar views per player during `ProcessMovement`, and enables `joinExisting = true` coexistence on `FreezeGate` and `MovementConVarGate`.

## [0.8.0] - 2026-12-08

- **投射物爆头射线 / Projectile head trace:** 新增 `HasProjectileHeadTrace()` 与 `TraceProjectileHeadHit(...)`，支持飞刀直击等非子弹实体的头部射线命中判定。 / Adds `HasProjectileHeadTrace()` and `TraceProjectileHeadHit(...)` for projectile head-hit ray tracing.
- **轮廓描边与逐观者跨 PVS 传输隔离 / Silhouette glow & per-viewer cross-PVS transmit filtering:** 新增 `HasEntityGlowSupport()`、`SetEntityGlow(...)`、`HasEntityViewerTransmitSupport()`、`SetEntityViewerTransmitTable(...)` 与 `RetireEntityViewerTransmit(...)`，在 `CheckTransmit` 后同步 `unionTransmitEdicts` 以稳定跨 PVS 强制传输，并在实体已销毁时清理过期传输规则。 / Adds outline glow and per-viewer cross-PVS transmit filtering (`unionTransmitEdicts` sync, `RetireEntityViewerTransmit` stale-handle cleanup).
- **指令辅助与视线/烟雾探测 / Command assist, eye-target & smoke LOS probes:** 新增 `HasCommandAssistSupport()`、`SetCommandAssistCallback(...)`、`HasEyeTargetTraceSupport()`、`TraceEyeTarget(...)`、`HasSmokeLineOfSightSupport()` 与 `IsLineBlockedBySmoke(...)`；支持基于 `RunPlayerCommand` 的视角修正（含双轴子 Tick 模拟移动旋转）与自动击发合成，并在 `PostEventAbstract`（`GE_FireBullets`）补全第一人称枪声接收者以还原合成开火声效。 / Adds command assist callbacks (with two-axis subtick analog movement rotation and `GE_FireBullets` first-person gunshot restoration), eye-target ray tracing, and smoke line-of-sight checks.

## [0.7.2] - 2026-12-07

- **全员自定义 HUD / Connection-scoped HUD:** 新增 `HudOpenConnection(owner, slot, layoutResource)`，创建按连接与地图隔离、跨越死亡/重生/换队和接管 BOT 保留的非捕获 HUD 布局，供全员回合信息卡等面板使用。 / Adds `HudOpenConnection(owner, slot, layoutResource)` for uncaptured connection-scoped layouts that survive death, respawn, team switches, and bot takeover.
- **HUD 捕获探测 / Capture probe:** 新增 `HasHudCapture(slot)` 查询玩家当前是否持有 NativeBase 输入捕获，便于消费插件区分「被其他 HUD 占用」与「后端未就绪」。 / Adds `HasHudCapture(slot)` so consumers can distinguish active capture contention from an unavailable backend.
- **菜单超时、被动提示与根类 / Menu timeout, passive hint & root classes:** 新增 `SetCustomHudMenuTimeout`（插件声明秒数由 NativeBase 统一驱动 1 Hz 倒计时、交互续期并在到期后以 `MenuCancelReason::Timeout` 取消）、`SetCustomHudMenuPassiveHint` 与 `SetCustomHudMenuRootClass`；`menu.xml` 控制栏将 `#Back` 从 `#Close` 解耦，允许有返回的页面同时提供一键关闭。 / Adds `SetCustomHudMenuTimeout` (provider-driven 1 Hz countdown, interactive renewal, and `MenuCancelReason::Timeout` expiry), `SetCustomHudMenuPassiveHint`, and `SetCustomHudMenuRootClass`, and decouples `#Back` from `#Close` so nested subpages retain a 1-click Close button.

## [0.7.1] - 2026-12-06

- **菜单副标题 / Menu subtitle:** 新增 `SetCustomHudMenuSubtitle(menuId, subtitle)`，在 `custom_hud` 与 `custom_hud_passive` 菜单页码指示后原位追加可选后缀（如 `1 / 2 · 28s`），不重绘条目、不改变输入捕获状态，并在最后一份显示关闭时自动清理。 / Adds `SetCustomHudMenuSubtitle(menuId, subtitle)` to append an optional suffix after the page indicator in `custom_hud` and `custom_hud_passive` menus, updating active displays in place without redrawing rows or changing capture, and clearing when the last display closes.

## [0.7.0] - 2026-12-02

- **菜单生命周期 / Menu lifetime:** S2SDK 鼠标菜单跨死亡、重生、换队和接管 BOT 保留；`HudOpen` 的玩法 HUD 生命周期不变。 / S2SDK mouse menus survive death, respawn, team switches and bot takeover. The gameplay `HudOpen` lifetime is unchanged.
- **被动投票 / Passive votes:** 新增 `custom_hud_passive` 和 `SetCustomHudMenuCapture`，原位捕获或释放鼠标。模板使用 `MenuRoot.passive` 和 `PassiveHint`。 / Adds `custom_hud_passive` and in-place capture and release via `SetCustomHudMenuCapture`. The template uses `MenuRoot.passive` and `PassiveHint`.
- **页脚复选框 / Footer checkbox:** 新增 `SetCustomHudMenuToggle` 和 `CustomHudMenuToggleCallback`，复选框面板为 `FooterToggle`（`checked` 类），文本面板为 `FooterToggleText`。 / Adds `SetCustomHudMenuToggle` and `CustomHudMenuToggleCallback`. The template uses `FooterToggle` (class `checked`) and `FooterToggleText`.

## [0.6.1] - 2026-12-02

- **鼠标菜单 / Mouse menus:** 同一菜单同一页内，保持打开的点击和 `RefreshCustomHudMenu` 原位重绘，不重置鼠标光标；较短页面会清空并隐藏多余行。翻页或切换菜单会创建新一代 HUD，拒绝旧页面的迟到点击。 / Stay-open clicks and `RefreshCustomHudMenu` redraw the same menu and page in place without resetting the mouse cursor, clearing and hiding any unused rows. Page turns and menu changes open a new HUD generation to reject late clicks from the previous view.

## [0.6.0] - 2026-12-01

- **私有自定义 HUD / Private custom HUD:** 新增薄引擎桥接，按连接隔离布局、写入逐玩家覆盖、管理本插件的输入捕获租约，并派发受租约约束的点击。 / Adds a thin bridge for connection-private layouts, per-player overrides, input capture leases and lease-scoped click delivery.
- **鼠标菜单 / Mouse menus:** 注册 S2SDK `custom_hud` 后端。动态布局使用 `.vxml_c`，按页更新点击代际。 / Registers the S2SDK `custom_hud` backend with compiled `.vxml_c` layouts and page-scoped clicks.

## [0.5.1] - 2026-11-30

- **私有后处理卷 / Private post-processing volumes:** `SetPrivateVolumeRecipient` 限定接收者，`RetirePrivateVolume` 立即停止发送并请求删除；消费插件可在一次卸载通知内退场。 / Restricts a volume to one recipient and keeps it hidden during deferred deletion, so the consumer can unload without another frame.

## [0.5.0] - 2026-11-28

- **攻击输入 / Attack input:** 新增命令模拟前的选择性攻击过滤，可独立屏蔽主攻击或副攻击，识别子 Tick 点按，并兼容原有攻击策略。 / Adds a pre-command filter that suppresses primary and secondary attack independently, recognizes subtick taps, and composes with the existing attack policy.
- **原生投射物 / Native projectiles:** 支持烟雾、燃烧瓶、燃烧弹、高爆、闪光和诱饵的玩家或世界归属；仅玩家归属的燃烧瓶和燃烧弹可启用火雨自伤。 / Supports pawn or world attribution for smoke, Molotov, incendiary, HE, flashbang, and decoy. Rain self-damage is opt-in for pawn-attributed Molotov and incendiary projectiles.

## [0.4.0] - 2026-11-27

- **ABI 变更 / Breaking ABI:** 用 `CreateGrenadeProjectile` 和按类型分派的 `CanCreateGrenadeProjectile` 替代 0.1.0 的火雨弹体工厂，支持原生 Molotov、HE 和烟雾。火雨自伤隔离仍按精确 inferno 来源显式启用。 / The typed Molotov, HE and smoke factory replaces the 0.1.0 rain factory; the opt-in rain self-damage policy retains its exact inferno lineage.
- **原生实弹 / Native shots:** 原生武器命令窗口内的霰弹保持多弹丸入射墙面效果，不重复发送穿透出口。 / In the native weapon command window, shotgun shots keep their stock entry impacts without adding exit impacts.
- **客户端 / Clients:** 新增 `ForceRespawnClient` 和 `SnapPlayerViewAngles`，保留 Admin 的 `GetClientUserID`。 / Adds full engine respawn and view-angle updates; retains Admin's engine user ID export.
- **构建 / Build:** 为 CS2 `26879581 / 2000950` 固定 S2SDK 3.5.2 与上游 SourceSDK `e4e7260`，S2SDK 保持官方导出 ABI。 / Pins S2SDK 3.5.2 and upstream SourceSDK `e4e7260` for this CS2 build, with the official S2SDK export ABI.
- **后坐力冲击 / Recoil impulse:** 允许后坐力冲击回调返回任意有限缩放因子（含负值反向与零值）。 / Accepts any finite recoil impulse scale from callbacks (including negative and zero multipliers).
- **鸡群交互 / Chicken follow:** 新增 `SetChickenUseBlocked`，按完整实体句柄阻断原生对鸡按 E 交互，供玩法模式接管按 E 行为。 / Adds `SetChickenUseBlocked` to block native USE interaction per exact chicken handle so gameplay modes can intercept E presses.
- **防闪光队友 / Teammate flash:** 新增 `HasTeamFlashProtectionSupport` 与 `SetTeamFlashProtection` 原生 Detour，在防闪队友模式下屏蔽同阵营闪光致盲。 / Adds `HasTeamFlashProtectionSupport` and `SetTeamFlashProtection` native detour to block teammate flashbang blinding.
- **同步换弹 / Reload sync:** 修复子 Tick 点按 R、空弹匣自动换弹及切枪 / 切刀冷却窗口内的同步换弹漏触发，保留全员跨武器同步换弹语义。 / Fixes missed `reload_sync` broadcasts on sub-tick R taps, empty-magazine auto-reloads, and weapon/knife switch deploy cooldowns while preserving cross-weapon full-server reload sync.

## [0.1.0] - 2026-11-22

### 简体中文

- **共享原生 C++ 提供者架构**：整合下游玩法插件与 `Imomoe-Admin` 共用的引擎 Hook、内存补丁与 Gamedata（[gamedata/imomoe-native-base.jsonc](gamedata/imomoe-native-base.jsonc)），由单一插件统一持有原生边界。
- **完整 Plugify ABI 导出**：在 [imomoe_native_base.pplugin](imomoe_native_base.pplugin) 导出 88 个方法（28 个能力域）与 13 个回调原型，包括面向 `Imomoe-Admin` 的独立 `GetClientUserID(slot)` 与面向玩法插件的原生桥接。
- **固定基线打包与双端验证**：基于 [runtime/s2sdk.json](runtime/s2sdk.json)（S2SDK `3.4.3@e2b88d3`、SourceSDK `92f0494`）提供 Windows MSVC（C++23 / MASM）与 Linux Steam Runtime Sniper（GCC 14.2）自动化构建、Gamedata 校验与双 CTest 套件。

### English

- **Shared Native C++ Provider Architecture**: Consolidated engine hooks, memory patches, and gamedata ([gamedata/imomoe-native-base.jsonc](gamedata/imomoe-native-base.jsonc)) shared by downstream gameplay plugins and `Imomoe-Admin` under one native hook owner.
- **Full Plugify ABI Surface**: Exported 88 methods across 28 capability groups and 13 callback prototypes in [imomoe_native_base.pplugin](imomoe_native_base.pplugin), including standalone `GetClientUserID(slot)` for `Imomoe-Admin` and native bridges for gameplay consumers.
- **Pinned Dual-Platform Build & Tests**: Added `scripts/build-sdk.py` and CI workflows against [runtime/s2sdk.json](runtime/s2sdk.json) (`S2SDK 3.4.3@e2b88d3`, `SourceSDK 92f0494`) producing separate NativeBase and S2SDK fork ZIPs for Windows x64 (MSVC C++23 / MASM) and Linux x64 (SteamRT Sniper GCC 14.2) with gamedata validation and CTest suites.
