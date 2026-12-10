# 阿龍学习输入法 · Omarchy Linux 版 (`fcitx5-arong-study`)

面向 **Arch Linux / Omarchy 4（Quattro）与 Hyprland Wayland** 的原生 C++20 Fcitx5 输入法引擎、零轮询控制工具 `arong-studyctl` 以及 Omarchy 状态栏插件。

完整保留 Windows 端核心体验：**拼音输入（全拼 / 双拼）→ 整句积累 → `Enter` 自动等待英文译文上屏 / `Ctrl+Enter` 上屏中文 → `Shift` 空闲切换 `EN译 / 中 ↔ EN` 或把未选纯小写拼音上屏/并入句中 → 本地 CET-4/6 词汇释义**，同时做到极致轻量化与零后台轮询。

---

## 运行结构

Fcitx5 与 LibIME 提供本地拼音候选。翻译在单个工作线程执行，采用 200 ms 防抖、协作取消和有界内存缓存。Enter 的自动提交授权在 5 秒后过期。

Quickshell 状态栏通过 `arong-studyctl watch` 订阅 Fcitx5 的 D-Bus 状态。候选窗使用 Fcitx5 classicui，跟随 Omarchy 主题和用户的 Fcitx5 配置。

## 安装方式（两条一键路径）

所有二进制包均由 GitHub Actions 在官方 `archlinux:base-devel` 容器中云端编译、运行完整单元测试与 `namcap` 检查，并随 `.sha256` 校验文件发布在 [GitHub Releases](https://github.com/daodeqing/Arong-Study-IME/releases)。

### 方式一：Arch / Omarchy 原生包安装（推荐，~400 KB，免本地编译）

1. 从 [GitHub Releases](https://github.com/daodeqing/Arong-Study-IME/releases) 下载最新版 `fcitx5-arong-study-<版本>-1-x86_64.pkg.tar.zst` 与对应的 `.sha256` 文件。
2. 校验并安装（所有依赖均来自 Arch 官方 `extra` 仓库，无需 AUR）：

```bash
sha256sum -c fcitx5-arong-study-*-x86_64.pkg.tar.zst.sha256
sudo pacman -U fcitx5-arong-study-*-x86_64.pkg.tar.zst
```

3. 一键启用输入法与 Omarchy 4 状态栏插件（自动原子备份原有 Fcitx5 配置）：

```bash
arong-studyctl --enable
```

4. 打开图形设置应用（应用启动器搜索「阿龍学习输入法」、状态栏面板点击「打开设置应用」，或终端运行 `arong-study-app` / `arong-studyctl --app`），输入接口网址与密钥即可拉取并选择模型、测试连通性并保存配置：

```bash
arong-study-app        # 启动图形设置窗口（也可通过终端向导：arong-studyctl --config）
arong-studyctl --doctor
```

### 从独立插件压缩包启用状态栏

安装原生包后，可以用发布的插件压缩包替换包内插件源。

```bash
plugin_dir="$(mktemp -d)"
tar -xzf arong-study-omarchy-plugin-v*.tar.gz -C "$plugin_dir"
arong-studyctl --enable --plugin-dir "$plugin_dir"
```

`--enable` 保留 Fcitx5 的全局快捷键和启动设置，安装插件后请求 Omarchy 重新扫描。升级后可再次运行。卸载前在当前桌面会话执行 `arong-studyctl --disable`。

> **提示**：Releases 同时提供便携压缩包 `arong-study-ime-omarchy-v<版本>-x86_64.tar.gz`，便于非 `pacman` 环境的手动前缀部署或排障测试。

---

## 快捷键与输入行为

与 Windows 端保持一致，所有输入法弹窗（预编辑、英文预览、候选列表、CET-4/6 释义）通过 Fcitx5 原生 Wayland `classicui` 绘制。

| 按键 | 行为 |
|---|---|
| `Shift`（空闲单击） | 在 `EN译 ↔ EN`（或普通模式下 `中 ↔ EN`）之间切换直通状态，并同步中英文标点；待选纯小写拼音时直接上屏或并入句中（句中未选拼音为空时保护整句不被意外清退） |
| `CapsLock`（从关切开） | 若当前有未选纯小写拼音，直接将对应全大写英文上屏或并入句中，同时正常开启系统大写锁定 |
| `Space` / `1`–`9` | 选择中文候选并积累到整句缓冲区（上限 80 个 UTF-8 字符），不在选词中途提前上屏 |
| `Enter` | 自动补选剩余拼音；若英文译文已就绪则立即上屏，否则进入异步等待并在译文到达后自动上屏 |
| `Ctrl+Enter` | 立即上屏当前积累的中文原句 |
| `Backspace` | 撤销最后一个拼音字母，或撤销上一条已选中文词段 |
| `Esc` | 先撤销译文和自动上屏许可，保留中文。再次取消可结束组合 |
| `Tab` | 在整句译文就绪后展开或收起预览 |

### 状态栏插件手势（Omarchy 4）

- **左键**：打开 / 关闭快捷面板（支持 `j`/`k`/方向键/数字键与完整多语言）
- **右键**：输入法处于中文 / `EN译` 时快捷切到 `EN` 直通；处于 `EN` 时一键切回
- **中键**：快速开关整句英文翻译
- **内置键盘指示器共存**：启用 `arongstudy` 后，Omarchy 内置的 `omarchy.keyboard-layout` 会默认与本插件共存；如需隐藏重复指示器，可按需运行 `omarchy plugin disable omarchy.keyboard-layout`（本包不会擅自修改 Omarchy 内置插件配置）。

### 设置应用快捷键（`arong-study-app`）

| 快捷键 | 行为 |
|---|---|
| `Ctrl+1` .. `Ctrl+4` | 切换设置分区（API 与模型 / 输入与翻译 / 提示词 / 网络与系统） |
| `Ctrl+S` / `Ctrl+R` | 保存并热重载 / 从磁盘重新加载 |
| `Ctrl+M` / `Ctrl+T` | 获取可用模型 / 测试翻译连通性 |
| `Ctrl+F` | 聚焦模型筛选输入框 |
| `F1` / `Ctrl+?` | 显示或隐藏快捷键帮助浮层 |
| `Ctrl+Q` / `Ctrl+W` | 关闭设置窗口（有未保存修改时安全提示） |

---

## 命令行工具 (`arong-studyctl`)

| 命令 | 说明 |
|---|---|
| `arong-studyctl --enable` | 原子备份 `~/.config/fcitx5/{config,profile}` 到 `~/.local/state/community.arong-study-ime/backups/<时间戳>/`，将 `arongstudy` 加入当前 Fcitx5 输入法组，写入 `0600` 权限默认配置 `~/.config/arong-study-ime/config.toml`，并自动执行 `arong-studyctl copies the package plugin into ~/.config/omarchy/plugins and rescans it` |
| `arong-studyctl --disable` | 停用 Omarchy 插件并从当前 Fcitx5 组移除 `arongstudy`（保留用户配置与历史备份） |
| `arong-studyctl --rollback` | 原子恢复最近一次 Fcitx5 配置备份 |
| `arong-studyctl --app` | 打开原生 Qt6 桌面设置应用（支持输入网址、密钥、获取/搜索/选择模型、测试连通性与热重载） |
| `arong-studyctl --config` | 交互式配置 Base URL、API Key、Model、翻译场景（`daily`/`casual`/`academic`/`creative`）和双拼方案，以 `0600` 权限原子落盘并通过 D-Bus 热重载 |
| `arong-studyctl --list-models` | 请求 `/models` 接口列出当前配置（或 `--endpoint` 指定地址）的可用模型（支持 `--json`） |
| `arong-studyctl --test-api` | 测试 `/chat/completions` 连通性与响应延迟（支持 `--endpoint`/`--model` 覆盖，不打印密钥） |
| `arong-studyctl --doctor` | 全面诊断 `omarchy-fcitx5.service`、Fcitx5 D-Bus、`arongstudy` 注册状态、`libime` 词库、`cet.bin` 完整性、Wayland/XWayland 环境变量、Chromium/Electron 参数与配置权限 |
| `arong-studyctl --status` | 输出当前状态 JSON |
| `arong-studyctl --toggle` | 切换 Fcitx5 输入法激活状态 |
| `arong-studyctl --toggle-output` | 在 `EN译 / 中` 与 `EN` 直通模式间切换 |
| `arong-studyctl --toggle-sentence` | 开关整句英文翻译 |
| `arong-studyctl --set-mode en\|cn` | 显式设置输出语言 |
| `arong-studyctl --set-startup en\|cn` | 设置启动默认输出语言 |
| `arong-studyctl --set-prompt daily\|casual\|academic\|creative` | 切换内置翻译场景提示词 |
| `arong-studyctl --set-cet on\|off` | 开关 CET-4/6 词汇释义 |
| `arong-studyctl watch` | 面向 Omarchy 4 Quickshell 插件的事件驱动 NDJSON 流（零轮询） |
| `arong-studyctl watch --waybar` | 面向 Omarchy 3 / Waybar 的事件驱动 JSON 流（零轮询） |

---

## Omarchy 3 / Waybar 兼容配置

如果你使用 Omarchy 3 或独立 Waybar，可直接加入 `~/.config/waybar/config.jsonc`：

```jsonc
"custom/arong-study": {
  "exec": "arong-studyctl watch --waybar",
  "return-type": "json",
  "on-click": "arong-studyctl --toggle",
  "on-click-right": "arong-studyctl --toggle-output",
  "on-click-middle": "arong-studyctl --toggle-sentence",
  "tooltip": true
}
```

---

## Wayland / XWayland / Electron / Chromium 环境说明

- **Omarchy 4** 默认托管 `omarchy-fcitx5.service` 并配置好 Wayland IM 环境变量，无需修改 `/etc/security/pam_env.conf`。
- 若在非 Omarchy 的 Hyprland / Sway 环境下使用，建议在用户会话环境中配置：
  - `XMODIFIERS=@im=fcitx`（XWayland 应用需要）
  - 原生 Wayland（`text-input-v3`）下建议保持 `GTK_IM_MODULE` 与 `QT_IM_MODULE` 未设置（如需兼容旧版 XWayland GTK/Qt 程序再按需设置）
- 对于 Chromium / Electron 应用，如发现 Wayland 下无法唤起候选窗，请在 `~/.config/chromium-flags.conf` 或 `~/.config/electron-flags.conf` 中添加 `--enable-wayland-ime`（也可运行 `arong-studyctl --doctor` 自动检查）。

---

## 从源码构建与云端 CI

### Arch Linux 完整构建（含 Fcitx5 插件、CLI、Qt6 设置应用、CET 词典与单元测试）

```bash
sudo pacman -S --needed cmake ninja extra-cmake-modules fcitx5 libime boost curl nlohmann-json python systemd-libs qt6-base qt6-declarative qt6-svg qt6-wayland hicolor-icon-theme
cmake -S omarchy -B omarchy/build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/usr \
  -DARONG_BUILD_ADDON=ON \
  -DARONG_BUILD_CTL=ON \
  -DARONG_BUILD_APP=ON \
  -DBUILD_TESTING=ON \
  -DARONG_CET_JSON_PATH="$PWD/server/assets/vocabulary/cet.json"
cmake --build omarchy/build --parallel
QT_QPA_PLATFORM=offscreen ctest --test-dir omarchy/build --output-on-failure
```

### Ubuntu / CI 无 Fcitx5 便携核心 + ASan/UBSan 单元测试

```bash
cmake -S omarchy -B omarchy/build-sanitizers -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DARONG_BUILD_ADDON=OFF \
  -DARONG_BUILD_CTL=ON \
  -DARONG_BUILD_APP=ON \
  -DBUILD_TESTING=ON \
  -DARONG_ENABLE_SANITIZERS=ON \
  -DARONG_CET_JSON_PATH="$PWD/server/assets/vocabulary/cet.json"
cmake --build omarchy/build-sanitizers --parallel
QT_QPA_PLATFORM=offscreen ctest --test-dir omarchy/build-sanitizers --output-on-failure
```

云端工作流位于 [`.github/workflows/omarchy.yml`](../.github/workflows/omarchy.yml)，自动执行 `clang-format 18.1.8`、`shellcheck`、`desktop-file-validate`、`manifest.json` 校验、ASan/UBSan 单元测试、Arch 容器 `qmllint`、`makepkg`、`namcap` 及三类发布产物打包。

---

## English Quick Start

**Arong Study IME — Omarchy Edition (`fcitx5-arong-study`)** is a native C++20 Fcitx5 `InputMethodEngineV3` powered by Arch `extra`'s `libime`, paired with an event-driven `sd-bus` controller (`arong-studyctl`), a native Qt6 desktop settings app (`arong-study-app`), and an Omarchy 4 Quickshell bar widget (`community.arong-study-ime`).

1. **Install the Arch package** from [GitHub Releases](https://github.com/daodeqing/Arong-Study-IME/releases):
   ```bash
   sha256sum -c fcitx5-arong-study-*-x86_64.pkg.tar.zst.sha256
   sudo pacman -U fcitx5-arong-study-*-x86_64.pkg.tar.zst
   ```
2. **Enable Fcitx5 + Omarchy 4 bar widget** (backs up your existing Fcitx5 config atomically):
   ```bash
   arong-studyctl --enable
   ```
3. **Open the settings app to enter your Base URL & API key, pick a model, and test connectivity**:
   ```bash
   arong-study-app        # or: arong-studyctl --app / terminal wizard: arong-studyctl --config
   arong-studyctl --doctor
   ```
4. **Keybindings**: `Shift` toggles English/Chinese output & punctuation; `Space`/`1-9` accumulates Chinese clauses; `Enter` commits English translation (waiting asynchronously if still in flight); `Ctrl+Enter` commits Chinese; `Backspace` undoes; `Esc` cancels.
5. **Rollback / Disable**: Run `arong-studyctl --disable` or `arong-studyctl --rollback` at any time.
