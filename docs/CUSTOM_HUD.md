# Private Panorama HUD & S2SDK Mouse Menu Contract

[English](#english) · [简体中文](#简体中文)

## English

### Private Panorama HUD (`CustomHud`)

1. Register an owner handle on the game thread via `HudRegisterOwner`, then call `HudOpen` (pawn-scoped) or `HudOpenConnection` (connection-scoped) with that owner and a mounted compiled layout resource (for example `panorama/layout/custom_game/my_addon/menu.vxml_c`; returns `0` on failure).
2. A newly opened layout is not transmitted immediately. Populate initial dialog variables via `HudSetText` and styling via `HudSetClass`. The layout is transmitted to the target client alone on the first class write or when input capture is enabled.
3. Enable `HudSetCapture` only while mouse input is needed. Releasing capture keeps the layout visible; when another owned layout acquires capture, the previous captured layout closes while passive layouts remain visible.
4. Toggling capture off and back on for the same HUD ID does not rotate its click generation. When a subsequent confirmation must reject stale clicks, close the old HUD and open a new one.
5. `buttonId` in click callbacks comes from the client. Consumers must validate that the button is active in the current state and verify player permissions before acting. Close callbacks receive an already-invalidated HUD ID.
6. During plugin unload, call `HudUnregisterOwner` on the game thread and wait for it to return before freeing callback state.

### S2SDK Mouse Menus (`custom_hud` / `custom_hud_passive`)

Mount the compiled template files `panorama/layout/custom_game/imomoe_ui/menu.vxml_c` and `panorama/styles/custom_game/imomoe_ui/menu.vcss_c` on both the server and clients that use mouse menus. The server can verify only its own mounted files; fall back to numeric menus if client mounting is unconfirmed.

- **`custom_hud`**: Captures the mouse immediately (suited for admin menus and target pickers).
- **`custom_hud_passive`**: Opens without capturing the mouse (suited for broadcast votes). Consumers can call `SetCustomHudMenuCapture(slot, menuId, true)` in `!vote` to capture in place. Clicking **Release mouse** releases capture while keeping the menu open; **Back** navigates back; clicking an option follows S2SDK's close-on-select setting.
- **Persistence & leases**: Both menu backends survive death, respawn, team switches, and bot takeover while the connection and S2SDK session stay active (`HudOpen` gameplay HUDs still close on death, team switch, or pawn replacement). Uncaptured menus do not contend for capture; explicitly enabling capture replaces the current lease holder (terminating a displaced captured menu with `Interrupted`). S2SDK allows at most one open menu session per slot.
- **In-place refresh**: Stay-open clicks on the same page and `RefreshCustomHudMenu(slot, menuId)` redraw in place without resetting cursor position, preserving page history, timeout, and capture state. Turning pages or switching menus creates a new HUD generation so late clicks from the previous page are rejected. After calling `DisplayMenu`, check `GetClientMenu` to fall back if another HUD already holds capture.
- **Footer toggle & metadata**: Call `SetCustomHudMenuToggle(menuId, label, checked, onToggle)` on the game thread before displaying a menu or submenu that needs a footer checkbox. The callback receives `(slot, menuId)`; after updating state, call `RefreshCustomHudMenu` for each displaying slot. Passing an empty label or null callback clears the toggle, and the configuration clears automatically when the last instance closes (always clear or destroy menus before freeing callbacks). NativeBase `0.7.2+` also supports `SetCustomHudMenuSubtitle`, `SetCustomHudMenuTimeout`, `SetCustomHudMenuPassiveHint`, and `SetCustomHudMenuRootClass`.

#### Template Panel Contract (`menu.xml`, `0.7.2+`)

- When uncaptured, `MenuRoot` receives the `passive` class and `Previous`, `Next`, and `Close` are hidden.
- `PassiveHint` binds dialog variable `passive_hint` and uses the `hidden` class.
- `FooterToggle` sits above navigation controls with `checked` and `hidden` classes; `FooterToggleText` binds `footer_toggle` and displays only while configured and captured.

---

## 简体中文

### 私有 Panorama HUD（`CustomHud`）

1. 消费插件在游戏主线程调用 `HudRegisterOwner`，再用返回的 owner 和已挂载的编译资源路径调用 `HudOpen`（Pawn 级）或 `HudOpenConnection`（连接级，如 `panorama/layout/custom_game/my_addon/menu.vxml_c`，返回 `0` 表示打开失败）。
2. 新建布局不会立刻下发给客户端。先用 `HudSetText` 写入初始文案，再用 `HudSetClass` 设置显示样式；首次写 class 或开启捕获时，仅向目标连接发送该布局。
3. 仅在界面需要鼠标交互时开启 `HudSetCapture`。关闭捕获保留布局；另一自有布局开始捕获时，原捕获布局会被关闭，被动布局可继续显示。
4. 在同一 HUD ID 上关闭再开启捕获不会刷新线上点击代际；若下一轮确认必须拒绝旧点击，请关闭旧 HUD 并打开新 HUD。
5. 点击回调中的 `buttonId` 来自客户端，消费插件必须校验该按钮在当前界面有效且玩家具备权限后再执行操作。关闭回调收到的是已失效的 HUD ID。
6. 消费插件卸载时，先在游戏主线程调用 `HudUnregisterOwner`，待返回后再释放回调状态。

### S2SDK 鼠标菜单（`custom_hud` / `custom_hud_passive`）

在服务端与使用鼠标菜单的客户端挂载模板编译产物 `panorama/layout/custom_game/imomoe_ui/menu.vxml_c` 与 `panorama/styles/custom_game/imomoe_ui/menu.vcss_c`。服务端只能确认自身挂载状态，未确认客户端挂载时请回退数字菜单。

- **`custom_hud`**：打开即捕获鼠标，适合管理菜单与目标选择。
- **`custom_hud_passive`**：打开时不捕获鼠标，适合广播投票。消费插件可在 `!vote` 中调用 `SetCustomHudMenuCapture(slot, menuId, true)` 原位捕获鼠标。点击**收起鼠标**仅释放捕获并保留菜单，**返回**退回上一级，点击选项遵循 S2SDK 的选择后关闭设置。
- **生命周期与租约**：两种菜单在连接与 S2SDK 会话有效期间可跨死亡、重生、换队与接管 BOT 保持显示（`HudOpen` 玩法 HUD 仍在死亡、换队或更换 Pawn 时关闭）。未捕获菜单不争用捕获租约；显式开启捕获会替换原持有者（被替换的已捕获菜单以 `Interrupted` 结束）。S2SDK 每槽位同时只允许一个活动菜单会话。
- **原位刷新**：同页保留打开点击与 `RefreshCustomHudMenu(slot, menuId)` 会原位重绘，保留页码、翻页历史、超时与捕获状态，鼠标不会回中。翻页或切菜单会生成新 HUD 代际以拒绝旧页面迟到点击。调用 `DisplayMenu` 后检查 `GetClientMenu`，需要时再回退数字菜单。
- **页脚复选框与扩展元信息**：显示菜单或子菜单前在游戏主线程调用 `SetCustomHudMenuToggle(menuId, label, checked, onToggle)`。回调收到 `(slot, menuId)`；更新状态后对每个正在显示的槽位调用 `RefreshCustomHudMenu`。空标签或空回调清除配置，最后一份实例关闭时自动清理（释放回调前务必先清理配置或销毁菜单）。`0.7.2+` 同时支持 `SetCustomHudMenuSubtitle`、`SetCustomHudMenuTimeout`、`SetCustomHudMenuPassiveHint` 与 `SetCustomHudMenuRootClass`。

#### `menu.xml` 模板约定（`0.7.2+`）

- 未捕获时为 `MenuRoot` 添加 `passive` 类，并隐藏 `Previous`、`Next`、`Close`。
- `PassiveHint` 使用对话变量 `passive_hint` 与 `hidden` 类。
- `FooterToggle` 位于导航按钮上方，使用 `checked` 与 `hidden` 类；`FooterToggleText` 绑定 `footer_toggle`，仅在已配置且处于捕获态时显示。
