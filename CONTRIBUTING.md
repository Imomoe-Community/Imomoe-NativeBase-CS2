# Contributing Guide / 贡献指南

在提交代码或 Pull Request 之前，请先确认以下开发与安全边界。
Review these scope and verification rules before opening a Pull Request.

## 1. Scope & Safety / 职责边界与安全原则

- **Shared native capabilities only / 专注共享原生能力**：本仓库仅维护消费插件共用的 C++23 引擎桥接、Hook 与 Gamedata；具体玩法规则与管理逻辑留在各消费仓库。
  Own shared C++23 engine bridges, hooks, and gamedata; keep gameplay rules and moderation logic in consumer repositories.
- **Game thread & handle safety / 主线程与句柄校验**：所有实体、Schema 与回调交互必须在游戏主线程执行，并严守完整实体句柄与地图代次校验。
  Run engine entity and Schema operations on the game thread and revalidate full entity handles and map generation.
- **Manifest alignment / 清单对齐**：保持 [imomoe_native_base.pplugin](imomoe_native_base.pplugin)、[runtime/s2sdk.json](runtime/s2sdk.json) 与 [bindings/s2sdk.pplugin](bindings/s2sdk.pplugin) 一致，不在发布产物中保留诊断探针。
  Keep `imomoe_native_base.pplugin`, `runtime/s2sdk.json`, and `bindings/s2sdk.pplugin` aligned, and keep diagnostic probes out of release binaries.

## 2. Verification & Builds / 校验与构建

修改 Gamedata 后运行 `python scripts/validate-native-gamedata.py`，并按 [README](README.md#building--ci-outputs) 中的 `scripts/build-sdk.py` 入口完成目标平台构建与 CTest 回归。

Validate gamedata changes with `python scripts/validate-native-gamedata.py`, then run the platform build and CTest suite using `scripts/build-sdk.py` as documented in [README](README.md#building--ci-outputs).

## 3. Formatting & Workflow / 代码风格与提交流程

- 遵守 [.editorconfig](.editorconfig) 与 [.gitattributes](.gitattributes) 的缩进与 LF 行尾约定。
  Follow [.editorconfig](.editorconfig) and [.gitattributes](.gitattributes).
- 基于 `main` 分支创建聚焦单一主题的提交，切勿提交本机路径、SteamID、RCON 密码或本地临时构建目录（如 `dist/`）。
  Branch from `main`, keep commits focused, and never commit local paths, credentials, or build output directories (`dist/`).
