# 阿龍学习输入法 · Omarchy Linux 版 (`fcitx5-arong-study`)

面向 **Arch Linux / Omarchy 4（Quattro）与 Hyprland Wayland** 的原生 C++20 Fcitx5 输入法引擎、零轮询控制工具 `arong-studyctl` 以及 Omarchy 状态栏插件。

完整保留 Windows 端核心体验：**拼音输入（全拼 / 双拼）→ 整句积累 → `Enter` 自动等待英文译文上屏 / `Ctrl+Enter` 上屏中文 → `Shift` 切换输出语言与标点 → 本地 CET-4/6 词汇释义**，同时做到极致轻量化与零后台轮询。

---

## 架构与性能优势（对比 `omarchy-cn-input-plugin`）

| 维度 | `omarchy-cn-input-plugin` | 阿龍学习输入法 Omarchy 版 (`fcitx5-arong-study`) |
|---|---|---|
| 核心引擎 | 外部 AUR 编译 `rime-ice-pinyin-git` + `rime_deployer` | **原生 C++20 `fcitx::InputMethodEngineV3` + Arch `extra` `libime`**（免 AUR、免本地编译） |
| 内存占用（私有 RSS） | ~80–150 MiB | **~5–10 MiB**（直接复用 `libime` mmap 语言模型与 `ACET` 二进制词典） |
| 状态栏刷新机制 | 1 Hz `Timer` 轮询 bash（每秒 ~10 次子进程 fork） | **单进程 `arong-studyctl watch` 阻塞 `sd-bus` 信号（0.00% 空闲 CPU、0 fork/秒）** |
| Wayland 栏位焦点闪烁 | 点击/悬停栏位时 `fcitx5-remote` 返回 `0` 误判为 `en` | 直接订阅 `org.fcitx.Fcitx5.ArongStudy1.StateChanged`，不因栏位抢焦点误闪 |
| 整句翻译引擎 | 无 | 单线程有界 `libcurl` 工作者：200 ms 防抖、原子 revision 取消、32 条 / 64 KiB LRU 缓存、1 MiB 响应上限，网络异常绝不阻塞打字 |
| CET-4/6 词汇释义 | 无 | 零拷贝 `mmap` flat binary (`cet.bin`，CRC32 校验)，二分查找零堆分配，不发起额外网络请求 |
| Omarchy 3 / Waybar | 硬阻断退出 | 内置 `arong-studyctl watch --waybar` 原生 JSON 协议支持 |

---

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

4. 配置 OpenAI 兼容翻译接口并检查环境健康度：

```bash
arong-studyctl --config
arong-studyctl --doctor
```

### 方式二：Omarchy 4 插件优先安装（对齐 `omarchy-cn-input-plugin`）

如果你习惯先通过 `omarchy plugin add` 安装状态栏小组件：

- **使用发布包中的独立插件压缩包**（根目录即含 `manifest.json`）：

```bash
mkdir -p /tmp/arong-plugin && tar -xzf arong-study-omarchy-plugin-v*.tar.gz -C /tmp/arong-plugin
omarchy plugin add /tmp/arong-plugin --enable
rm -rf /tmp/arong-plugin
```

- **或从独立插件分支直接添加**（启用 `publish_plugin_branch` 后可用）：

```bash
omarchy plugin add https://github.com/daodeqing/Arong-Study-IME.git#omarchy-plugin --enable
```

添加后，状态栏会显示 `--`（提示安装后端）；点击面板中的 **Install / Repair** 按钮会运行插件自带的 `scripts/setup --from-ui`，自动从 GitHub Releases 下载 `.pkg.tar.zst` 与 `.sha256`，**先执行 `sha256sum -c` 校验**，再安装并运行 `arong-studyctl --enable`。

> **提示**：Releases 同时提供便携压缩包 `arong-study-ime-omarchy-v<版本>-x86_64.tar.gz`，便于非 `pacman` 环境的手动前缀部署或排障测试。

---

## 快捷键与输入行为

与 Windows 端保持一致，所有输入法弹窗（预编辑、英文预览、候选列表、CET-4/6 释义）通过 Fcitx5 原生 Wayland `classicui` 绘制，完美跟随 Hyprland 光标与分数缩放：

| 按键 | 行为 |
|---|---|
| `Shift`（空闲单击） | 切换英文翻译输出 / 中文输出模式（`EN译` ↔ `CN`），并同步中英文标点 |
| `Space` / `1`–`9` | 选择中文候选并积累到整句缓冲区（上限 80 个 UTF-8 字符），不在选词中途提前上屏 |
| `Enter` | 自动补选剩余拼音；若英文译文已就绪则立即上屏，否则进入异步等待并在译文到达后自动上屏 |
| `Ctrl+Enter` | 立即上屏当前积累的中文原句 |
| `Backspace` | 撤销最后一个拼音字母，或撤销上一条已选中文词段 |
| `Esc` | 取消当前组合与等待中的自动上屏 |

---

## 命令行工具 (`arong-studyctl`)

| 命令 | 说明 |
|---|---|
| `arong-studyctl --enable` | 原子备份 `~/.config/fcitx5/{config,profile}` 到 `~/.local/state/community.arong-study-ime/backups/<时间戳>/`，将 `arongstudy` 加入当前 Fcitx5 输入法组，写入 `0600` 权限默认配置 `~/.config/arong-study-ime/config.toml`，并自动执行 `omarchy plugin add /usr/share/arong-study-ime/omarchy-plugin --enable` |
| `arong-studyctl --disable` | 停用 Omarchy 插件并从当前 Fcitx5 组移除 `arongstudy`（保留用户配置与历史备份） |
| `arong-studyctl --rollback` | 原子恢复最近一次 Fcitx5 配置备份 |
| `arong-studyctl --config` | 交互式配置 Base URL、API Key、Model、翻译场景（`daily`/`casual`/`academic`/`creative`）和双拼方案，以 `0600` 权限原子落盘并通过 D-Bus 热重载 |
| `arong-studyctl --test-api` | 测试 `/v1/chat/completions` 连通性与响应延迟（不打印密钥） |
| `arong-studyctl --doctor` | 全面诊断 `omarchy-fcitx5.service`、Fcitx5 D-Bus、`arongstudy` 注册状态、`libime` 词库、`cet.bin` 完整性、Wayland/XWayland 环境变量、Chromium/Electron 参数与配置权限 |
| `arong-studyctl --status` | 输出当前状态 JSON |
| `arong-studyctl --toggle` | 切换 Fcitx5 输入法激活状态 |
| `arong-studyctl --toggle-output` | 切换中英文输出模式 |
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

### Arch Linux 完整构建（含 Fcitx5 插件、CLI、CET 词典与单元测试）

```bash
sudo pacman -S --needed cmake ninja extra-cmake-modules fcitx5 libime boost curl nlohmann-json python systemd-libs
cmake -S omarchy -B omarchy/build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/usr \
  -DARONG_BUILD_ADDON=ON \
  -DARONG_BUILD_CTL=ON \
  -DBUILD_TESTING=ON \
  -DARONG_CET_JSON_PATH="$PWD/server/assets/vocabulary/cet.json"
cmake --build omarchy/build --parallel
ctest --test-dir omarchy/build --output-on-failure
```

### Ubuntu / CI 无 Fcitx5 便携核心 + ASan/UBSan 单元测试

```bash
cmake -S omarchy -B omarchy/build-sanitizers -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DARONG_BUILD_ADDON=OFF \
  -DARONG_BUILD_CTL=ON \
  -DBUILD_TESTING=ON \
  -DARONG_ENABLE_SANITIZERS=ON \
  -DARONG_CET_JSON_PATH="$PWD/server/assets/vocabulary/cet.json"
cmake --build omarchy/build-sanitizers --parallel
ctest --test-dir omarchy/build-sanitizers --output-on-failure
```

云端工作流位于 [`.github/workflows/omarchy.yml`](../.github/workflows/omarchy.yml)，自动执行 `clang-format 18.1.8`、`shellcheck`、`manifest.json` 校验、ASan/UBSan 单元测试、Arch 容器 `qmllint`、`makepkg`、`namcap` 及三类发布产物打包。

---

## English Quick Start

**Arong Study IME — Omarchy Edition (`fcitx5-arong-study`)** is a native C++20 Fcitx5 `InputMethodEngineV3` powered by Arch `extra`'s `libime`, paired with an event-driven `sd-bus` controller (`arong-studyctl`) and an Omarchy 4 Quickshell bar widget (`community.arong-study-ime`).

1. **Install the Arch package** from [GitHub Releases](https://github.com/daodeqing/Arong-Study-IME/releases):
   ```bash
   sha256sum -c fcitx5-arong-study-*-x86_64.pkg.tar.zst.sha256
   sudo pacman -U fcitx5-arong-study-*-x86_64.pkg.tar.zst
   ```
2. **Enable Fcitx5 + Omarchy 4 bar widget** (backs up your existing Fcitx5 config atomically):
   ```bash
   arong-studyctl --enable
   ```
3. **Configure your OpenAI-compatible API endpoint & verify health**:
   ```bash
   arong-studyctl --config
   arong-studyctl --doctor
   ```
4. **Keybindings**: `Shift` toggles English/Chinese output & punctuation; `Space`/`1-9` accumulates Chinese clauses; `Enter` commits English translation (waiting asynchronously if still in flight); `Ctrl+Enter` commits Chinese; `Backspace` undoes; `Esc` cancels.
5. **Rollback / Disable**: Run `arong-studyctl --disable` or `arong-studyctl --rollback` at any time.
