<div align="center">

# Imomoe NativeBase (`imomoe_native_base`)

[![License: AGPL v3](https://img.shields.io/badge/License-AGPL_v3-blue.svg)](LICENSE)
[![C++: C++23](https://img.shields.io/badge/C%2B%2B-C%2B%2B23-orange.svg)](CMakeLists.txt)
[![CS2: Compatible](https://img.shields.io/badge/CS2-Dedicated%20Server-black.svg)](https://www.counter-strike.net/)
[![Platform: Plugify](https://img.shields.io/badge/Plugify-v3.1.0%2B-purple.svg)](https://github.com/untrustedmodders/plugify)
[![CI](https://github.com/Imomoe-Community/Imomoe-NativeBase-CS2/actions/workflows/ci.yml/badge.svg)](https://github.com/Imomoe-Community/Imomoe-NativeBase-CS2/actions/workflows/ci.yml)

**The shared Plugify C++ provider for FunRounds and Imomoe Admin on Counter-Strike 2 dedicated servers.**

[双语 / Bilingual](README.md) · **English**

</div>

---

### Overview

`imomoe_native_base` 0.9.3 is the shared native C++23 [Plugify](https://github.com/untrustedmodders/plugify) provider used by FunRounds and Imomoe Admin. It owns the existing engine hooks and gamedata ([imomoe-native-base.jsonc](gamedata/imomoe-native-base.jsonc)). FunRounds keeps its gameplay and configuration in Rust; Imomoe Admin can call `GetClientUserID(slot)` without FunRounds. The return value is the current engine userid, or `-1` for an invalid or disconnected slot.

---

### Exported Capabilities

[imomoe_native_base.pplugin](imomoe_native_base.pplugin) lists every exported method and callback signature. The main capabilities are:

| Groups | Capabilities & Scope |
| :--- | :--- |
| `Clients` | `GetClientUserID` resolves engine user IDs; `SnapPlayerViewAngles` updates view angles for one complete pawn handle; `ForceRespawnClient` performs a full engine respawn by slot. |
| `PlayerFaction` | Check `HasPlayerFactionRelationSupport`, then call `SetPlayerFactionTable(pawnHandles, factions)` on the game thread. Each call replaces the table. Two unassigned pawns use native rules; otherwise matching positive IDs are allies and different IDs are enemies. Refresh handles after respawn. `ClearPlayerFactionTable` or map end restores native relations. |
| `Damage`, `Entities`, `ProjectileTrace` | Player and non-player `TakeDamage` hooks, direct knife/firearm hitbox and source-bearing inspection, `TakeEntityDamageWithWeapon`, `TraceProjectileHeadHit` ray traces, `Touch` pre-hooks, and collision group reset. |
| `RoundScore`, `C4Access`, `MolotovRain`, `Grenades`, `ReloadSync`, `WorldItems`, `RandomSpawn`, `Afterburn`, `Suicide`, `Healthshot`, `TeamFlash` | Native team round completion, C4 plant/defuse gating, native grenade projectile creation, rain self-damage filtering, grenade detonation state/holds/duds, reload sync & full-magazine reload, ownerless world items, random deathmatch spawns, player ignition, suicide & item-aware pickup gating (`HookPlayerCanAcquireItem`), healthshot caps, and team-flash judging veto. |
| `Weapons`, `WeaponVData`, `WeaponNoSpread` | Fires stock hitscan shots inside the pawn's `SetNativeWeaponCommandCallback`, applies scoped per-shot firearm/Zeus VData overrides (`m_nNumBullets` 1–16, damage, penetration, range) via `SetWeaponVDataOverrideCallback`, and overrides weapon spread per shooter via `SetPlayerWeaponNoSpread`. |
| `SilhouetteGlow`, `CommandAssist`, `EyeTarget`, `SmokeLOS`, `Deafness`, `PlayerMovementConVar`, `GhostVisibility`, `GhostRadar`, `PoseGraph`, `PoseMove`, `PlayerFreeze`, `AirMove`, `GroundReverse`, `WallHang`, `ThirdPerson`, `BigHead`, `ChickenEating`, `ChickenFollow`, `TargetAttack`, `Chrono`, `RecoilImpulse` | Outline glow & per-viewer cross-PVS transmit filtering, command assist & eye-target/smoke LOS probes, per-player footstep/gunshot deafness (`SetPlayerDeafness`), per-player movement/bunnyhop ConVar views (`SetPlayerMovementConVars`), BOT visibility/radar/footstep filtering, AnimGraph2 poses, movement/hull/camera/big-head/chicken/recoil hooks. |
| `CustomHud`, `CustomHudMenu`, `PrivateVolume` | Connection- and pawn-scoped private Panorama HUDs (`HudOpen`, `HudOpenConnection`, `HasHudCapture`), S2SDK `custom_hud` / `custom_hud_passive` mouse menus (in-place refresh, subtitles, timeouts, passive hints, root classes, footer toggles), and recipient-private post-processing volumes. |

---

### Private Panorama HUD

On the game thread, call `HudRegisterOwner`, then pass its owner ID and a mounted compiled resource name, such as `panorama/layout/custom_game/my_addon/menu.vxml_c`, to `HudOpen`. Zero means opening failed. The layout starts hidden from every recipient. Write initial dialog variables with `HudSetText`, then use `HudSetClass` to reveal the authored view. The first class write or capture enable publishes the layout to its intended connection only.

Enable `HudSetCapture` when the layout needs the mouse. Disabling capture leaves the layout in place. If another NativeBase layout takes capture, the previous holder closes; passive layouts can remain open. Re-enabling capture on the same HUD does not start a new wire click generation. If a new confirmation must reject clicks from the previous one, close the old HUD and open a new one. Check the client-supplied `buttonId` against the active view and the player's permissions before acting. The close callback receives a retired HUD ID. On consumer unload, call `HudUnregisterOwner` on the game thread and wait for it to return before freeing callback state.

#### S2SDK mouse menus

Mount the template's `panorama/layout/custom_game/imomoe_ui/menu.vxml_c` and `panorama/styles/custom_game/imomoe_ui/menu.vcss_c` on the server and on clients using mouse menus. The server can only verify its own mount. Use the digit menu if the client's mount is unconfirmed.

- Use `custom_hud` for a menu that starts with mouse capture, such as an admin picker.
- Use `custom_hud_passive` for an overlay that leaves the mouse alone, such as a vote. In the consumer's `!vote` handler, call `SetCustomHudMenuCapture(slot, menuId, true)` to capture in place. The **Release** button returns the vote to passive mode; **Back** still goes back, and selecting an item follows the SDK's close-on-select setting.

Both menu types survive death, respawn, team changes and bot takeover while the connection and S2SDK session remain active. Gameplay layouts opened through `HudOpen` still close on death, team change or pawn replacement. An uncaptured menu does not compete for the capture lease. Explicit capture replaces the previous holder; if that holder was a captured mouse menu, its SDK session ends with `Interrupted`. S2SDK still has one active menu session per slot.

Use S2SDK to manage the title, items, pagination (up to eight rows per page) and session callbacks. Stay-open clicks and `RefreshCustomHudMenu(slot, menuId)` redraw the same menu and page in place, retaining the page, navigation history, timeout and capture state without recentering the cursor. Page turns and menu changes open a new HUD generation to reject late clicks. Keep the actions of retained buttons stable during a same-page refresh. Opening a captured menu does not take another HUD's lease; if display fails, the backend ends its session with `Interrupted`. Check `GetClientMenu` after `DisplayMenu` before falling back to a digit menu.

For a checkbox above the navigation buttons, call `SetCustomHudMenuToggle(menuId, label, checked, onToggle)` on the game thread before displaying each menu or submenu that needs it. The callback receives `(slot, menuId)`. To change the checkbox while open, set its new state and call `RefreshCustomHudMenu` for each open slot. An empty label or null callback clears it. The configuration is shared by displays of the same menu ID and cleared when the last display ends. Clear it or destroy the consumer-owned menu before unloading its callback.

The 0.7.2+ `menu.xml` template contract (also supporting `SetCustomHudMenuSubtitle`, `SetCustomHudMenuTimeout`, `SetCustomHudMenuPassiveHint`, and `SetCustomHudMenuRootClass`):

- `MenuRoot` gets class `passive` while uncaptured; `Previous`, `Next` and `Close` are hidden.
- `PassiveHint` uses dialog variable `passive_hint` and class `hidden`; it shows “Type !vote to vote” while uncaptured.
- `FooterToggle` is a button above navigation with classes `checked` and `hidden`. Its label panel `FooterToggleText` uses dialog variable `footer_toggle`. The checkbox is visible only when configured and captured.

Older compiled layouts still render existing menu rows and navigation. Mount an updated template to show the hint and checkbox.

### Building & CI Outputs

Use Python 3.11+, `plugify-gen 1.2.15`, and Visual Studio x64/C++23 (with MASM) on Windows. Linux uses Docker and the Steam Runtime Sniper SDK pinned below, with GCC 14.2. The [source lock](runtime/s2sdk.json) selects the repository and the exact SDK and SourceSDK commits. Both sources require the full SDK descriptor and NativeBase tests; the maintained fork also requires its two ConVar regression tests. The builder produces separate NativeBase and S2SDK ZIPs.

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

The build workspace defaults to `IMOMOE_WORK_ROOT/sessions/nativebase-{windows,linux}` when `IMOMOE_WORK_ROOT` is set, or `.work/nativebase-{windows,linux}` in a standalone checkout. Pass `--work-dir` to choose a different unused directory under either root.

Pass `--resume-source` to reuse a clean checkout at both pins. Check changes to hook keys with `python scripts/validate-native-gamedata.py`. [`imomoe_native_base.pplugin`](imomoe_native_base.pplugin) is the method and callback ABI source.

#### CI Outputs

[`ci.yml`](.github/workflows/ci.yml) builds and verifies Windows and Linux Release candidates on pushes to `main`, PRs targeting `main`, or a manual run. Each platform uploads two Actions artifacts:

| Actions artifact | Install ZIP inside |
| :--- | :--- |
| `imomoe-native-base-<platform>` | `imomoe-native-base-<version>-<platform>.zip` |
| `s2sdk-fork-<platform>` | `s2sdk-fork-3.5.2-86efb99-<platform>.zip` |

> [!NOTE]
> The accepted fork exposes the official 3.5.2 ABI and carries additional server fixes. Keep those behavior checks when evaluating an upstream replacement.

---

### Installation & Rollback

1. Use the two files for your server's platform:
   - `imomoe-native-base-<version>-<platform>.zip` installs `envs/imomoe_native_base/` only.
   - `s2sdk-fork-3.5.2-86efb99-<platform>.zip` installs `envs/plugify-plugin-s2sdk/` only. Its `s2sdk-fork.json` identifies the fork and SourceSDK commits.

2. For a first installation, prepare:
   - [S2-Launcher 2.5.8](https://github.com/untrustedmodders/plugify-source2-launcher/releases/tag/v2.5.8) / [Plugify](https://github.com/untrustedmodders/plugify)
   - [Rust module 1.3.0](https://github.com/untrustedmodders/plugify-module-rust/releases/tag/v1.3.0) & [C++ module 2.4.5](https://github.com/untrustedmodders/plugify-module-cpp/releases/tag/v2.4.5)
   - [PolyHook 2.5.9](https://github.com/untrustedmodders/plugify-plugin-polyhook/releases/tag/v2.5.9) & [Configs 2.1.2](https://github.com/untrustedmodders/plugify-plugin-configs/releases/tag/v2.1.2)
   - Then install the fork, NativeBase, and the chosen consumer, copying only the `game/` tree from each ZIP. When adding the second consumer, keep both shared packages in place and install only that consumer and any missing dependencies.

> [!WARNING]
> The pinned fork replaces the official provider with the same name; **never load both**. Stop the server and back up the old set before switching. Move official `s2sdk` and legacy `funrounds_native` out of discovery if installed. Keep the existing package-management setup; overwriting the official files and then running `mamba update --all` is not supported.

3. **Rollback**: To undo an add-on installation, remove that consumer after a normal stop and keep dependencies still in use. To return to the old provider layout, stop and restore the complete previous SDK, provider, consumers, and configuration.

---

### Maintenance Boundary

- The [plugin manifest](imomoe_native_base.pplugin) declares minimum runtime versions. To reproduce an accepted pair, use the exact commits in the [SDK lock](runtime/s2sdk.json) and the matching game build. Raise a floor only when an older provider lacks an interface or fix the consumer needs.
- FunRounds and Admin release only their own plugins. NativeBase owns Imomoe's native capabilities.
- Keep the official S2SDK export ABI and carry only necessary internal fixes in the fork.
- Send generic SDK fixes upstream. When adopting an official release that contains an accepted fix, remove its local patch. If upstream declines a change that Imomoe still needs, decide whether it belongs in NativeBase or in the consumer based on why it is needed.

---

### Documentation & License

- [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md) · [Changelog](CHANGELOG.md)
- **Author**: Mai Ooizumi ([@Mai-Ooizumi](https://github.com/Mai-Ooizumi))
- **License**: GNU Affero General Public License v3.0 or later ([AGPL-3.0-or-later](LICENSE))
