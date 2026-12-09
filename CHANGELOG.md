# Changelog

## 0.9.3（2026-12-09）

- **Omarchy / Linux 全面性能与资源优化**：分离 `arong_study_core` 与 `libcurl`（常驻监听进程 `arong-studyctl watch` 共享库从 30 降至 7、PSS 降至 ~1.1 MiB、空闲 CPU 0%）；翻译器改用 `curl_multi_wakeup` 毫秒级抢占与精简提示词；`cet.bin` 采用 `MADV_DONTNEED`/`MADV_RANDOM` 降低常驻内存；禁止中文拼音未上屏时触发自动防抖翻译；用户词库保存移至空闲后台线程，确保按键选词零阻塞。
- **双端安全与 Omarchy 商店上架合规加固**：
  - Qt Quick 设置应用与 Quickshell 插件全部文本渲染强制 `Text.PlainText`，杜绝外部响应富文本注入，补齐三语（`en` / `zh-CN` / `zh-TW`）100% 键对齐。
  - 双端默认关闭整句翻译（`sentence_translation = false`，显式 Opt-in），在设置页与顶栏面板清晰披露外发目标主机与外发字段，强制公网远程接口使用 `https://`，全面脱敏错误日志中的 API Key 与 `Bearer` 令牌，重写双端 `PRIVACY.md`。
  - 移除静态 `PKGBUILD` 中的 `SKIP`，改为 `PKGBUILD.in` 模板 + `render-pkgbuild.sh`（锁定 40 位 Commit SHA 与 64 位 SHA-256）；加固 `plugin/scripts/setup`（移除 `|| true`、默认校验插件内置固定清单 `checksums.sha256`、`--version`/`--local-pkg` 强制 `--sha256`、限制 `curl` 超时与文件上限）。
  - 为双端所有配置、词库、皮肤、i18n、HTTP `/models` 响应与子进程输出施加读前字节与条目硬上限。

## 0.9.2（2026-12-08）

- **新增 Linux 原生图形设置应用 (`arong-study-app`)**：基于 C++20 与 Qt6 Widgets 打造，附带 `.desktop` 启动器条目与应用图标（可通过应用启动器搜索「阿龍学习输入法」、Omarchy 状态栏面板或 `arong-studyctl --app` 打开），支持输入 OpenAI 兼容接口网址与可选 API 密钥，实时规范化接口预览，一键拉取并搜索选择模型列表，使用当前表单配置异步测试 `/chat/completions` 连通性并原子写入 `0600` 配置且热重载 Fcitx5。
- **对齐 Linux 端自定义 API 与代理绕过规则**：支持 `custom` 及局域网/单标签主机名/Tailscale（`100.64.0.0/10`、`.ts.net`、`.local` 等）可选 API Key 与自动绕过系统代理直连；`arong-studyctl` 新增 `--list-models`、`--app` 及 `--endpoint`/`--model`/`--provider` 参数覆盖，并增强 `--config` 交互向导中的模型获取选择体验。

## 0.9.1（2026-12-07）

- **修复 Windows 候选窗置顶与显示异常**：创建候选窗时直接携带 `WS_EX_TOPMOST`，并在可见态置顶失效时自动执行隐藏态置顶恢复与前景窗口相对 Z-order 回退；补充 DXGI 设备丢失自动重建保护。
- **增强自定义 OpenAI 兼容 API 配置**：设置页支持「+ 新增 API」与删除多组自定义接口，支持自定义备注、任意 `http://`/`https://` `Base URL`、可选 API Key（带明文切换）与一键获取模型；局域网、单标签主机名与 Tailscale 地址自动直连绕过系统代理。

## 0.9.0（2026-12-07）

- **主线收敛与词库瘦身**：移除非核心输入模式、语音、面板、历史云服务与重型解码器，Windows 收敛为精简 `msime.db`（`dict-v2.0.0`，覆盖索引 + SQLite `mmap_size`/语句缓存）+ `sc.lm`，全端统一零拷贝 mmap `cet.bin`。
- **整句翻译默认化与交互打磨**：默认开启整句英文输出（未配置 API 时无感回退中文拼音），引入 2 字自动预览阈值、128 条规范化 LRU 缓存、2 次连续失败 20 秒断路器（Enter 重试直通）、4+ 音节投机预热、CURL 连接复用与零布局偏移候选区。
- **Omarchy 一等桌面集成**：编译内置日常口语/开发补充词表 `arong_dev_spoken.dict`，新增全拼/双拼与模糊音控制（`--set-schema` / `--set-fuzzy`）、Omarchy 主题联动（`--sync-theme`）、Panel 面板内一键 API 测试（`--test-api --json`）、中文渐进式披露面板、`--doctor` 严格诊断与远程一键验证脚本。

## 0.8.21（Windows 修复预发布）

- 修复 Windows 设置页切换左侧菜单时的文本框解绑崩溃，返回原页面时保留文本框内容。
- Windows 完整安装包构建后会实际安装，验证已安装的后端、全拼候选与上屏，以及设置页切换。

## 0.8.20（2026-12-05，预发布）

- 整句翻译区分超时、离线与失败。Enter 最多等待 5 秒自动上屏，Ctrl+Enter 随时提交中文，Esc 可先撤销译文，Tab 可展开预览。
- 全拼首次启动延后双拼、五笔和日语 provider 的初始化，新增口语和开发词的固定评测集及候选延迟基准。
- CET 词卡和独立输入工具默认关闭。安装包仅附带内置主题，用户外部皮肤继续可用。
- Omarchy 版改进 Fcitx5 焦点隔离、快捷键保留和 Quickshell 插件安装。

## 0.8.19（2026-11-30）

### Omarchy Linux 适配版（PR #26）

- 新增原生 C++20 Omarchy / Arch Linux 版本（`omarchy/`）：Fcitx5 + LibIME 输入引擎插件（`libarongstudy.so`）、零轮询 `sd-bus` 控制端 `arong-studyctl`（`--enable` / `--disable` / `--rollback` / `watch` / `--waybar` / `--config` / `--test-api` / `--doctor`）、内存映射 `ACET v1` CET-4/6 词库、防抖整句翻译与 Omarchy 4 Quattro 顶栏插件（含 SHA-256 校验安装脚本与 Arch `PKGBUILD` / 云端 CI 打包）。

### 核心全链路加固与低开销优化（PR #27）

- **Windows TSF DLL**：消除候选列表悬空内存访问、COM 引用计数与句柄泄漏、`/Zc:threadSafeInit-` 静态初始化竞态与不安全卸载顺序；改进能力感知的 Shift 标点同步、`SwitchToEnglish` 先上屏后切英文及有界非阻塞命名管道读写。
- **Server 与设置**：以原子不可变快照替代多线程配置热重载裸指针，消除竞争导致的崩溃；彻底淘汰 50Hz×2N 每客户端管道轮询线程，收敛为单线程事件监控；300ms 定时检查改用文件 `mtime` 短路；完善 TOML 注释与多行字符串感知解析、四处配置键全对齐、线程局部 `CURL` 连接复用与只读共享 `cet.json` 词库；修复设置页定时器 UAF 与优雅退出/重启链路。
- **Engine 与 Direct2D UI**：加固 `RescoreWorker`、`UserDict`（`SRWLOCK`）、`GramDb`（边界校验与 POSIX `mmap`）、`SentenceModel`（`.safetensors`/JSON 校验）、无异常 UTF-8/UTF-16 解码与 SQLite 参数化访问；修复 `msimeui` 悬空 `Visual*` 指针、字体/排版缓存锁与设备丢失重绘。

## 未发布

- 输入英文候选时，在下方显示中文释义、音标、词性及 CET-4/CET-6 说明；沿用本地词库，不增加在线请求。
- Server 命名管道握手的非阻塞轮询统一使用 5 ms 退避，降低空闲客户端的 CPU 占用；保留原有 2 秒握手超时和关闭唤醒行为。
- 精简 ui/README.md 的逐条历史微调记录，保留当前控件、布局、缓存和弹层能力说明，详细历史统一由本文件维护。

## 0.8.11（2026-10-26）

- 合并 v0.8.10 的既有输入修复及日常交流、学术科研、写作创作和自定义翻译场景，保留界面更新与四六级词卡。
- 放大设置窗口标题栏按钮，直接绘制最小化、最大化、还原和关闭符号，修复最小化不可见及图标过小。
- 修复悬浮工具栏中英、全半角、标点、简繁和最小化按钮空白；最小化后完全隐藏，可通过托盘菜单或设置恢复。
- 设置窗口最小化后从桌面和任务栏隐藏；隐藏后再释放闲置绘图资源。
- 重复配置快照不再刷新页面；切换选中皮肤时复用原有预览，字体、主题和皮肤清单变化后才重建。
- 保留已发布的异步整句确认协议，为长文本提交分配独立能力位和消息编号，避免分支合并后的冲突。
- 版本号统一为 0.8.11；手动构建默认通过 Actions Artifact 提供完整测试安装包。

## 0.8.5（2026-10-22）

- 相同候选页复用排版测量，减少重复布局工作；内容和样式变化仍及时刷新。
- 输入法重新激活时预先发起焦点会话，窗口与延迟按键队列不阻塞等待焦点回显。
- 整句模式未选词字母支持 Shift 原样提交、Caps Lock 大写提交，空闲 Shift 继续切换中英文输出。
- 拒绝显式未完成、截断或过滤的模型响应，失败时保留中文原句。
- 保留 120 秒整句请求、125 秒确认等待与 4096 UTF-16 码元长译文分帧提交。
- 增加 76 次翻译预设对照评测与逐条质量复核；本次未发现明显速度收益，产品提示词保持原样。
- 真实宿主卡顿和 CPU 改善仍待安装后人工验收，不以策略测试替代实机测量。

## 0.8.3（候选版，2026-10-21）

- 空格只选择中文并积累整句，后续拼音继续同一组合。
- Enter 一次确认整句英文，异步等待后自动上屏；Ctrl+Enter 提交中文。
- 显示中英文整句对照和状态，编辑、Shift、失焦或超时撤销自动提交。
- 翻译使用 200 ms 防抖、可取消请求及有界内存缓存，减少无关请求与配置广播。
- 使用用户配置的 API 模型；候选构建不代表真实宿主已验收。

## [0.8.2](https://github.com/daodeqing/Arong-Study-IME/compare/v0.8.1...v0.8.2) (2026-10-20)

- 发布现有密钥/API 接口测试版，同步版本资源并补充配置、当前按键与限制说明。
- 输入与翻译实现沿用 0.8.1；本版未加入单次 Enter 自动等待提交或本机翻译组件。


## [0.6.7](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.6.6...v0.6.7) (2026-09-08)


### Bug Fixes

* **ci:** stop the self-hosted jobs racing on the global git config ([f7cd4e6](https://github.com/metasequoiaime/MSIME-Windows/commit/f7cd4e6174893f05c7733cb1abf31bdee7a36a89))
* **ci:** stop the self-hosted jobs racing on the global git config ([d7e7b3f](https://github.com/metasequoiaime/MSIME-Windows/commit/d7e7b3f0d961372fa25d76523d743bfc9262c1fb))

## [0.6.6](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.6.5...v0.6.6) (2026-09-08)


### Bug Fixes

* **ci:** unblock packaging on the self-hosted runners ([7e9f0cd](https://github.com/metasequoiaime/MSIME-Windows/commit/7e9f0cd8927edece437f26408c62ae4eb5be2e44))
* **ci:** unblock packaging on the self-hosted runners ([2868936](https://github.com/metasequoiaime/MSIME-Windows/commit/28689361add8f510d1f2103cafe74957e88fc02e))

## [0.6.5](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.6.4...v0.6.5) (2026-09-08)


### Bug Fixes

* **ci:** stop the pipe probe from handshaking with a leftover Server ([1c4643b](https://github.com/metasequoiaime/MSIME-Windows/commit/1c4643b0e4c16204421306d6e44e46f37f76fadc))
* **ci:** stop the pipe probe from handshaking with a leftover Server ([f91dae7](https://github.com/metasequoiaime/MSIME-Windows/commit/f91dae76449ab7c75f265a9a2e8c36944a13d21d))

## [0.6.4](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.6.3...v0.6.4) (2026-09-08)


### Bug Fixes

* **server:** only grace-delay a candidate hide the worker delivered late ([bb53763](https://github.com/metasequoiaime/MSIME-Windows/commit/bb53763e663629ecb94211e6a2b2e369a5ebeea3))
* **server:** stop candidate strobing when the worker queue backs up ([cc81f79](https://github.com/metasequoiaime/MSIME-Windows/commit/cc81f794bb8566d06411c18fb8d3a212a4d46d97))
* stop candidate-window flicker and dropped commits when the machine is loaded ([a763580](https://github.com/metasequoiaime/MSIME-Windows/commit/a763580a0ce1bb106aa1808588d67006761114fb))
* **tsf:** stop the candidate window flickering when the host lags ([58fa715](https://github.com/metasequoiaime/MSIME-Windows/commit/58fa71592122087d3b590efa32f51ccb30e58657))


### Performance Improvements

* **deps:** pick up the cached user-dictionary journal connection ([0bf0928](https://github.com/metasequoiaime/MSIME-Windows/commit/0bf0928fef636586c40aefbb4e08b374717620dd))
* **server:** time each segment of the per-keystroke candidate build ([0e003fa](https://github.com/metasequoiaime/MSIME-Windows/commit/0e003fa0957e793b9d71e59a025a61cd4d245093))

## [0.6.3](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.6.2...v0.6.3) (2026-09-08)


### Bug Fixes

* **config:** handle non-ASCII (e.g. Chinese) user profile paths ([0ef8b70](https://github.com/metasequoiaime/MSIME-Windows/commit/0ef8b70e9b0d69fe649ac348500216f54171f1c5))
* **config:** handle non-ASCII (e.g. Chinese) user profile paths ([de4d3ac](https://github.com/metasequoiaime/MSIME-Windows/commit/de4d3acf453d2efe0ad1463ed1744c475e6180a9))
* **emoji-panel:** use Chinese nav titles to match the tab labels ([4b3da57](https://github.com/metasequoiaime/MSIME-Windows/commit/4b3da57134625d3c472d597cb903e373a6dc4d65))
* **release:** use beta tags for automatic builds ([#252](https://github.com/metasequoiaime/MSIME-Windows/issues/252)) ([2fb4560](https://github.com/metasequoiaime/MSIME-Windows/commit/2fb4560d994043219f4702dbcacce1d34be87020))
* **scripts:** keep automatic releases as prereleases ([560b730](https://github.com/metasequoiaime/MSIME-Windows/commit/560b730ea1e1d27e7e767df5ccae515e9e4fa86d))
* **scripts:** keep automatic releases as prereleases ([b777008](https://github.com/metasequoiaime/MSIME-Windows/commit/b777008abb15773ae4dc7ab27cdc0e90c4432e30))
* **server:** fall back to text when the icon font lacks the glyph ([880c04f](https://github.com/metasequoiaime/MSIME-Windows/commit/880c04f6bbda0d03c0c37652c18b8ceefb757297))
* **server:** fall back to text when the icon font lacks the glyph ([4355546](https://github.com/metasequoiaime/MSIME-Windows/commit/43555460dbb8289e3ec05236d0cb4dafcd79da39))
* **ui:** make the icon font resolver recover from DirectWrite failures ([43576b7](https://github.com/metasequoiaime/MSIME-Windows/commit/43576b75cac8d9b645a6f8cee252896a7063704c))

## [0.6.2](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.6.1...v0.6.2) (2026-09-07)


### Bug Fixes

* **ci:** align release matrix with selected vcpkg ([#244](https://github.com/metasequoiaime/MSIME-Windows/issues/244)) ([fbd6b39](https://github.com/metasequoiaime/MSIME-Windows/commit/fbd6b390f111e2ad390be494d3cca901b1b0c7e4))
* **ci:** guard the release vcpkg selection ([#247](https://github.com/metasequoiaime/MSIME-Windows/issues/247)) ([d1ac527](https://github.com/metasequoiaime/MSIME-Windows/commit/d1ac5273e46ab9c2623d64b1ca2aff0551d7758b))
* **installer:** test server before embedding uiAccess manifest ([#243](https://github.com/metasequoiaime/MSIME-Windows/issues/243)) ([f62e8e5](https://github.com/metasequoiaime/MSIME-Windows/commit/f62e8e5fc8c7e724e1fbbe95d33b76070c1a25f1))

## [0.6.1](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.6.0...v0.6.1) (2026-09-07)


### Bug Fixes

* **server:** make release probes non-interactive ([ba62a6a](https://github.com/metasequoiaime/MSIME-Windows/commit/ba62a6a720b88250f7703f208116119735ec3939))
* **server:** make release probes non-interactive ([818069f](https://github.com/metasequoiaime/MSIME-Windows/commit/818069f9c3ffd44a1993295d5c923c6b35eabd85))
* **server:** test valid escaped CSS URLs ([84ef90c](https://github.com/metasequoiaime/MSIME-Windows/commit/84ef90cc8d09a600c35e799897ea9d104987b6eb))

## [0.6.0](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.5.4...v0.6.0) (2026-09-07)


### Features

* **contracts:** sync engine product lock contract ([9bd309e](https://github.com/metasequoiaime/MSIME-Windows/commit/9bd309e7735147d2816beae6d89cec847d43d2a6))
* **contracts:** verify shared product lock primitives ([2ff0509](https://github.com/metasequoiaime/MSIME-Windows/commit/2ff0509e679fe17dae7aafe0b66562a457200ae3))
* **installer:** include release PDB symbols ([4b95c90](https://github.com/metasequoiaime/MSIME-Windows/commit/4b95c90fde0ce35247fd75e676d63c8f5ad118f0))
* **installer:** include release PDB symbols ([e9a2c91](https://github.com/metasequoiaime/MSIME-Windows/commit/e9a2c91214e699e9d026a390364ddc13dab9db6f))


### Bug Fixes

* **product-lock:** update engine commit ([f1aefec](https://github.com/metasequoiaime/MSIME-Windows/commit/f1aefec3190f4ebd9b7cb7dc1433d2ff2eca891a))
* **server:** embed uiAccess manifest before signing ([ad48153](https://github.com/metasequoiaime/MSIME-Windows/commit/ad48153c8e4e1697f1eca45dcbed3a1a472df0a9))
* **server:** embed uiAccess manifest before signing ([84de68f](https://github.com/metasequoiaime/MSIME-Windows/commit/84de68fd1b0467e726226e7b52703489d0963455))
* **server:** save custom translation settings ([5a0b4dc](https://github.com/metasequoiaime/MSIME-Windows/commit/5a0b4dc4c27c0af24723703dd41dd8fa68b067e7))

## [0.5.4](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.5.3...v0.5.4) (2026-09-06)


### Bug Fixes

* **release:** publish automatic builds as stable releases ([7ad9de8](https://github.com/metasequoiaime/MSIME-Windows/commit/7ad9de84dd175eb26c670f94c1dc8560fab4cbf8))
* **release:** publish automatic builds as stable releases ([d55a0b1](https://github.com/metasequoiaime/MSIME-Windows/commit/d55a0b17a98bbc2c3cc2a4c65dd931a83cec24a3))

## [0.5.3](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.5.2...v0.5.3) (2026-09-06)


### Bug Fixes

* **installer:** fail when configured signing key is unavailable ([f3a34cf](https://github.com/metasequoiaime/MSIME-Windows/commit/f3a34cfb5684e2c5118ec57d997325b2a09af8ed))
* **installer:** fail when configured signing key is unavailable ([a45a8cb](https://github.com/metasequoiaime/MSIME-Windows/commit/a45a8cbd3442e2703a83d092b23eb70878039be4))
* **server:** avoid showing raw preedit for sentence candidates ([2098206](https://github.com/metasequoiaime/MSIME-Windows/commit/2098206019c067b9ffa9fb30c1a16290b525aa39))
* 改进长句候选展示与候选排序，本地联想的长句后面不应跟着 raw preedit ([ec29a5b](https://github.com/metasequoiaime/MSIME-Windows/commit/ec29a5bc6043c3ef44b7191657e0303a245a4381))

## [0.5.2](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.5.1...v0.5.2) (2026-09-06)


### Bug Fixes

* **ci:** defer next release PR after publish ([3784d7f](https://github.com/metasequoiaime/MSIME-Windows/commit/3784d7f00684abf4b9f022aaf41388fe78895d3a))
* **ci:** defer next release PR after publish ([0973d3d](https://github.com/metasequoiaime/MSIME-Windows/commit/0973d3d4ef190d35bbc417aa39fcc32386c1e603))

## [0.5.1](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.5.0...v0.5.1) (2026-09-06)


### Bug Fixes

* **ci:** correct isolated vcpkg command syntax ([5b5960e](https://github.com/metasequoiaime/MSIME-Windows/commit/5b5960e5a048679e95d42ad677d04fd82d3930ae))
* **ci:** isolate release vcpkg installations ([5c85d29](https://github.com/metasequoiaime/MSIME-Windows/commit/5c85d297cde9cdaca865b7881492e9aabf474bee))
* **ci:** serialize release builds sharing vcpkg ([82452f7](https://github.com/metasequoiaime/MSIME-Windows/commit/82452f7f02095c4654caf9dd22bd1a288aa1e04b))
* **ci:** serialize release builds sharing vcpkg ([b827bbe](https://github.com/metasequoiaime/MSIME-Windows/commit/b827bbee3c7c73a43075aeab4ac3c6935140b2b4))
* **installer:** sign releases from runner certificate store ([e895d14](https://github.com/metasequoiaime/MSIME-Windows/commit/e895d14b6074cdefb4f05679ce71925e945e6799))
* **installer:** sign releases from runner certificate store ([7dc68ff](https://github.com/metasequoiaime/MSIME-Windows/commit/7dc68ff498f9ab30c9ee5c1c557ff05464fdf5bd))

## [0.5.0](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.4.0...v0.5.0) (2026-09-06)


### Features

* **server:** show translations in horizontal candidate windows ([8f19010](https://github.com/metasequoiaime/MSIME-Windows/commit/8f190102d0dc8ceafc36f95ac2a1f3acd2dec931))
* **server:** show translations in horizontal candidate windows ([3fc7ba2](https://github.com/metasequoiaime/MSIME-Windows/commit/3fc7ba295fc721425be8babe4e98c39c403bcb20))


### Bug Fixes

* **skin:** [@import](https://github.com/import) 剥离只匹配真正的 at-rule；补转义绕过的不变量说明与用例 ([205cafa](https://github.com/metasequoiaime/MSIME-Windows/commit/205cafa4f5e4a446f0fdb2fc80b915d17c18bca4))
* **windows:** include Chinese in IME display names ([40862b1](https://github.com/metasequoiaime/MSIME-Windows/commit/40862b13ee5b89022b963a0f0a3d80bed6dc71c7))
* **windows:** include Chinese in IME display names ([f90c5c3](https://github.com/metasequoiaime/MSIME-Windows/commit/f90c5c39b7e4fbbcd98354c94f0454cbd6589247))

## [0.4.0](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.3.2...v0.4.0) (2026-09-06)


### Features

* **installer:** 首次安装时询问云候选，不再默认静默联网 ([e24913e](https://github.com/metasequoiaime/MSIME-Windows/commit/e24913e9e33008f14bb26b77f6bfcdd1f4501dc2))


### Bug Fixes

* **ci:** separate automatic and manual release locks ([39c94b0](https://github.com/metasequoiaime/MSIME-Windows/commit/39c94b092d80b46f7d4e594eebd0ed054d04049f))
* **ci:** separate automatic and manual release locks ([276625f](https://github.com/metasequoiaime/MSIME-Windows/commit/276625fe319eec7a9fb44fe9dd828548c2efcec6))
* **ci:** 修复引擎 bump 自动合并的守卫，并补回 Issue 模板的脱敏警告 ([88720a8](https://github.com/metasequoiaime/MSIME-Windows/commit/88720a80dff6273fe5ae6347b7ddd7047ea9f2e5))
* **settings:** 检查更新时消费 update.json 的校验值与签名状态 ([1ec7bdd](https://github.com/metasequoiaime/MSIME-Windows/commit/1ec7bdd690d89a5efeda7e1bf9b7c2a2031c7894))
* **skin:** 丢弃第三方皮肤 CSS 里的远程引用，不再原样注入候选窗 ([680fdfa](https://github.com/metasequoiaime/MSIME-Windows/commit/680fdfa64891b24ad19b0c9059c38a8ca1428da2))
* **skin:** 修复 GCC 下的符号比较告警与 clang-format ([e645c9a](https://github.com/metasequoiaime/MSIME-Windows/commit/e645c9abaa45d99afa9b970dcd11adb832c801bf))
* **ui:** 给候选窗、悬浮工具栏与托盘菜单加 Content-Security-Policy ([5d5b661](https://github.com/metasequoiaime/MSIME-Windows/commit/5d5b661e140ed7192aeedbaea687f545b268815f))

## [0.3.2](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.3.1...v0.3.2) (2026-09-06)


### Bug Fixes

* **installer:** document uiAccess signing requirements ([23c62e4](https://github.com/metasequoiaime/MSIME-Windows/commit/23c62e4e96e2ff29d4d2736f51503d1b12eb5278))
* **installer:** document uiAccess signing requirements ([0a9b912](https://github.com/metasequoiaime/MSIME-Windows/commit/0a9b912a97eb0805f5b060daa22fa7175d01bd71))

## [0.3.1](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.3.0...v0.3.1) (2026-09-06)


### Bug Fixes

* **server:** revalidate queued online candidate generations on apply ([9785ecd](https://github.com/metasequoiaime/MSIME-Windows/commit/9785ecd4bf1a2c8f1056682d18fd184ff6aad733))

## [0.3.0](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.2.1...v0.3.0) (2026-09-06)


### Features

* **release:** separate the automatic build channel from the release channel ([2d51c53](https://github.com/metasequoiaime/MSIME-Windows/commit/2d51c5383925ce8174a60f5527cbda5ff03b7d9f))
* **release:** separate the automatic build channel from the release channel ([d0e7cfd](https://github.com/metasequoiaime/MSIME-Windows/commit/d0e7cfdbdfaae9e5c296c83e58707932128c9b71))

## [0.2.1](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.2.0...v0.2.1) (2026-09-06)


### Bug Fixes

* **server:** adopt isolated engine sessions and helpcode annotations ([#178](https://github.com/metasequoiaime/MSIME-Windows/issues/178)) ([2b8bf93](https://github.com/metasequoiaime/MSIME-Windows/commit/2b8bf937d96e5ff80e19f97de5be594802d90b5d))

## [0.2.0](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.1.4...v0.2.0) (2026-09-06)


### Features

* **release:** mark automatically built releases in the title and notes ([fd9236f](https://github.com/metasequoiaime/MSIME-Windows/commit/fd9236f175a629a33d611b3748781d3623e1c497))
* **release:** mark automatically built releases in the title and notes ([568fd37](https://github.com/metasequoiaime/MSIME-Windows/commit/568fd3742cdbbb6c466f16fb3c4a9707e3590f52))


### Bug Fixes

* **ci:** attach automatic release checks to the pull request ([#175](https://github.com/metasequoiaime/MSIME-Windows/issues/175)) ([ee4334d](https://github.com/metasequoiaime/MSIME-Windows/commit/ee4334dddd29b0ab6bd4ff6c887e41a716000f5f))
* **ci:** stop the dependency review from skipping the release pull request ([cc5af53](https://github.com/metasequoiaime/MSIME-Windows/commit/cc5af5356d084255170fd67e88d674a8de3a933f))
* **ci:** stop the engine bump triage from executing engine file names ([#174](https://github.com/metasequoiaime/MSIME-Windows/issues/174)) ([5a4484f](https://github.com/metasequoiaime/MSIME-Windows/commit/5a4484feea2cd735eae061472983905897863892))
* 修复审计发现的候选页竞态、管道权限、TSF 空指针与皮肤 CSS 逃逸等八项缺陷 ([#169](https://github.com/metasequoiaime/MSIME-Windows/issues/169)) ([2562026](https://github.com/metasequoiaime/MSIME-Windows/commit/2562026a2a1c393e387fcd8ccd2dc30024a44463))

## [0.1.4](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.1.3...v0.1.4) (2026-09-06)


### Bug Fixes

* **server:** 将本地测试入口接回合仓后的主工程 ([0baaf9a](https://github.com/metasequoiaime/MSIME-Windows/commit/0baaf9a1d0e572fd9a7fa63db934fc365df65f46))
* **server:** 补齐合仓后的本地测试和开发入口 ([2297ef4](https://github.com/metasequoiaime/MSIME-Windows/commit/2297ef421a2205148afc2d1ef4a3b3f8b8dcf351))

## [0.1.3](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.1.2...v0.1.3) (2026-09-06)


### Bug Fixes

* **build:** finish local tooling migration to the monorepo ([8155380](https://github.com/metasequoiaime/MSIME-Windows/commit/81553802ba3f6e0e0ef1e4768fbb94398d2f3658))
* **build:** finish local tooling migration to the monorepo ([b2d736c](https://github.com/metasequoiaime/MSIME-Windows/commit/b2d736cd797d5ebce0a8c5e14b4c7c690d77275f))

## [0.1.2](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.1.1...v0.1.2) (2026-09-05)


### Bug Fixes

* **ci:** match native Windows job names to the required checks ([1e7632b](https://github.com/metasequoiaime/MSIME-Windows/commit/1e7632b564f272c7b1e356fbe4b15fb53c73e42c))
* connect Windows monorepo to consolidated Engine voice and data ([b690980](https://github.com/metasequoiaime/MSIME-Windows/commit/b690980ab80e3f8619f15546c95276dc9205b964))
* finish local monorepo packaging and required Windows checks ([e1946bb](https://github.com/metasequoiaime/MSIME-Windows/commit/e1946bbec8c9ad2003ba3a64a7f8777f967be08a))
* **installer:** use Engine tables in the local monorepo layout ([5f8d75d](https://github.com/metasequoiaime/MSIME-Windows/commit/5f8d75d79e3d6fd3ae2e2cb4008594fa91b6e705))
* **server:** include the shared voice error declaration ([eca353d](https://github.com/metasequoiaime/MSIME-Windows/commit/eca353daed983386e01198b36fae144ab277583f))

## [0.1.1](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.1.0...v0.1.1) (2026-09-05)


### Bug Fixes

* **ci:** check out the engine submodule in the product inputs job ([6bb0c1e](https://github.com/metasequoiaime/MSIME-Windows/commit/6bb0c1e10ec9fdf5a59f5793f0392c506641dba9))
* **ci:** persist vcpkg binaries before application builds ([947aa16](https://github.com/metasequoiaime/MSIME-Windows/commit/947aa16fcbd7f13d171bbd459c0a73e9471c4eeb))
* **ci:** resolve the pipe probe contracts from the repository, not the server ([b48dc82](https://github.com/metasequoiaime/MSIME-Windows/commit/b48dc826526fdb41e268f92d60bf49530d00291d))
* **server:** always answer explicit settings snapshot requests ([9a9c6f3](https://github.com/metasequoiaime/MSIME-Windows/commit/9a9c6f328f7e05949bfda35ab7f9e70e479ee6da))
* **server:** keep settings I/O off UI thread and bound dictionary rendering ([06bba15](https://github.com/metasequoiaime/MSIME-Windows/commit/06bba15d4f2738d3e93c34819c7bad8813a137c5))
* **server:** point the panel resources at the ui component ([ecc1bf4](https://github.com/metasequoiaime/MSIME-Windows/commit/ecc1bf4f6bae9b7e9e385af67743c153bf12f7f3))
* **server:** reduce WebView message and first-paint overhead ([b5d07f1](https://github.com/metasequoiaime/MSIME-Windows/commit/b5d07f11eb4fe3e98aec48c84f7e0870f24ea42f))

## [0.1.0](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.0.17...v0.1.0) (2026-09-05)


### Features

* also sync double/single char status when switch windows ([7890e81](https://github.com/metasequoiaime/MSIME-Windows/commit/7890e815de1370a8cb969c32cf400a2cf6a00cbf))
* **langbar:** switch IME mode icons by system light/dark theme ([0b00c00](https://github.com/metasequoiaime/MSIME-Windows/commit/0b00c0042b6664b17e1d05a46128c7051b449b14))
* notify UI process on punctuation mode change ([d299f53](https://github.com/metasequoiaime/MSIME-Windows/commit/d299f5328661be7c998163b622d979b732b2c4bc))
* **product:** keep WebView and native contracts in one locked combination ([9b28445](https://github.com/metasequoiaime/MSIME-Windows/commit/9b2844534ef796cfaf90cbc4b62e7c2849e4275f))
* **product:** lock release inputs and share negotiated IPC contracts ([487011c](https://github.com/metasequoiaime/MSIME-Windows/commit/487011c80269322127629c6e878653ee61726431))
* **product:** lock the shared-session stack and validate dictionary formats ([1c6c956](https://github.com/metasequoiaime/MSIME-Windows/commit/1c6c95653070c931e00783dd87e63b0a1d5ed5b5))
* **product:** require locked commits to be on their default branch at release ([a81bc47](https://github.com/metasequoiaime/MSIME-Windows/commit/a81bc47c719228c93bf2dfcad1d1c55511e06346))
* **product:** validate and lock the shared-session release combination ([e08f434](https://github.com/metasequoiaime/MSIME-Windows/commit/e08f434e311b55668c5dcd7951563a01a65c102a))
* set max len limit for pinyin input ([bde777f](https://github.com/metasequoiaime/MSIME-Windows/commit/bde777f359c22bbc9f000dc1d1760d23029b5aa2))
* support exact candidate character commits ([5e36ba1](https://github.com/metasequoiaime/MSIME-Windows/commit/5e36ba1d01f229214be543c1d35a4748275868ed))
* sync IME status to UI on thread focus and punctuation switch ([55dae98](https://github.com/metasequoiaime/MSIME-Windows/commit/55dae980691b5754ba56acfe61a5591ab94e9bb9))
* synchronous tsf and server double/single char status via ipc ([25ea1ef](https://github.com/metasequoiaime/MSIME-Windows/commit/25ea1efe39f5b90015e036df4532f10fb260fa53))


### Bug Fixes

* **ci:** build the Server in build/, the only directory name it links in ([ca0a20b](https://github.com/metasequoiaime/MSIME-Windows/commit/ca0a20b50e9f65bb43be97940a334a5944322ec5))
* **ci:** build the Server in build/, the only directory name it links in ([053c987](https://github.com/metasequoiaime/MSIME-Windows/commit/053c987af3b629a6d91d97c9ccd0f5d1e85236f4))
* **ci:** find the release pull request by branch, not by prs_created ([0b9b272](https://github.com/metasequoiaime/MSIME-Windows/commit/0b9b2728befbfe5afe08668944b31c8e6fd5504b))
* **ci:** find the release pull request by branch, not by prs_created ([550e0a1](https://github.com/metasequoiaime/MSIME-Windows/commit/550e0a1c70b675184efab104942c1c4bcf1e7ab6))
* **ci:** install the Chinese language file Inno Setup needs ([22a132e](https://github.com/metasequoiaime/MSIME-Windows/commit/22a132e3bd4d48c6185176c0855debdc3a1cfd73))
* **ci:** supply the Inno Setup language file, and move release shell into scripts/ci ([0761b41](https://github.com/metasequoiaime/MSIME-Windows/commit/0761b410e378ac71ab1c6239b5c2cd7db81dab61))
* **ci:** take the release scripts from the default branch, not the built commit ([ca87304](https://github.com/metasequoiaime/MSIME-Windows/commit/ca87304f0df71f0aacde4c0ff4a3ab6db6547669))
* **ci:** take the release scripts from the default branch, not the built commit ([e90ac18](https://github.com/metasequoiaime/MSIME-Windows/commit/e90ac18723a119ff7217f3ce84f2902b0ca7a89d))
* **ci:** verify the version resource at the source, not on the built DLL ([aca9c8a](https://github.com/metasequoiaime/MSIME-Windows/commit/aca9c8a31debde83bd50583c054cefd7f0914148))
* **ci:** verify the version resource at the source, not on the built DLL ([2b17384](https://github.com/metasequoiaime/MSIME-Windows/commit/2b173841f59402b1d3f5abdfb818369bd72537a3))
* **composition:** deduplicate consecutive pinyin separators ([ccedf77](https://github.com/metasequoiaime/MSIME-Windows/commit/ccedf777602f567ac88cfd750bb7ebcc7f77fe49))
* **image:** add small icon frames to msime.ico ([facfe60](https://github.com/metasequoiaime/MSIME-Windows/commit/facfe60761c4f3b23e2ab58cbfa66d25385dcee0))
* **image:** add small icon frames to msime.ico ([f6a4567](https://github.com/metasequoiaime/MSIME-Windows/commit/f6a4567b5e7fcf58454d394a12aed9ba3a20e9ae))
* **ime:** defer CN→EN close until after Shift composition commit ([79b3155](https://github.com/metasequoiaime/MSIME-Windows/commit/79b31550994965144093740c3faf5aee9ae8c787))
* **ime:** keep first-key candidate window when entering Excel cell edit, do not suspend client on transient focus loss during Excel cell edit. ([0c95aa2](https://github.com/metasequoiaime/MSIME-Windows/commit/0c95aa272a46fe86270ef7f8c0072e89a3e233c7))
* **ime:** keep numpad decimal as '.' in Chinese punctuation mode ([4ea2386](https://github.com/metasequoiaime/MSIME-Windows/commit/4ea238661128e913a64c5164167860d7e92f980a))
* **ime:** launch Server off the UI thread and wake it on TIP activation ([881dba5](https://github.com/metasequoiaime/MSIME-Windows/commit/881dba501f2d1bb0ebf7cac836c9952c3e4497e4))
* **langbar:** refresh theme icons immediately on system theme change ([34ff194](https://github.com/metasequoiaime/MSIME-Windows/commit/34ff19482d8991c0a175d4a82d94c5d46d1f334f))
* make debugview-like 32-bit apps get proper coordinates for caret ([315f202](https://github.com/metasequoiaime/MSIME-Windows/commit/315f202195da0dca60bf6cd5436cf976e6c9474a))
* **product:** pin Server with corrected subproject test registration ([1f126a1](https://github.com/metasequoiaime/MSIME-Windows/commit/1f126a193a428c393c6f06bb1d7325b622098fff))
* **punctuation:** let the book title nest pair actually run ([b2d5c55](https://github.com/metasequoiaime/MSIME-Windows/commit/b2d5c55971b0a9635a44d60ea6ff104c8257cab0))
* **release:** install the Inno Setup language file where ISCC looks ([7c6dc8b](https://github.com/metasequoiaime/MSIME-Windows/commit/7c6dc8b6a06b170282aeff4e4e37f754171e3b31))
* **release:** 语言文件装到真正的 Inno Setup 目录,修掉八个版本都卡住的打包失败 ([a3610b7](https://github.com/metasequoiaime/MSIME-Windows/commit/a3610b7180f856246db94932613574ca8109ed25))
* reliably notify server when switching away from IME ([87ba31f](https://github.com/metasequoiaime/MSIME-Windows/commit/87ba31f2ec0d7c71947b5f033242beaacb93a60a))
* reset pipe handle in some cases, to ensure reconnect ([9512ee4](https://github.com/metasequoiaime/MSIME-Windows/commit/9512ee4a7ece3c4e18226010b4ca148a62a2573b))
* **scripts:** read the vcpkg root from the environment ([0259f7a](https://github.com/metasequoiaime/MSIME-Windows/commit/0259f7a9c57d29445f91896662c31f616e0ab7b0))
* **scripts:** read vcpkg and boost roots from the environment ([f9e52d9](https://github.com/metasequoiaime/MSIME-Windows/commit/f9e52d98a84b99b36800aff6ff55ecd71b2b26b9))
* show langbar menu via session-less Aux pipe ([30c0942](https://github.com/metasequoiaime/MSIME-Windows/commit/30c09425c520170d594c62758d4717503a5881df))
* **tsf:** commit the create-word prefix when Enter finalizes the composition ([75d8366](https://github.com/metasequoiaime/MSIME-Windows/commit/75d83660cd5b41be32e3089936fd22f5bd3a91b8))
* **tsf:** commit the create-word prefix when Enter finalizes the composition ([634b6ce](https://github.com/metasequoiaime/MSIME-Windows/commit/634b6ceaef48e87fd46349bcf371801fa2f5e340))
* **tsf:** convert candidate anchors to physical coordinates ([089e47b](https://github.com/metasequoiaime/MSIME-Windows/commit/089e47b60cd12cf3f876cd89dd1f19fdf81612ee))
* **tsf:** let the host see the bare Ctrl release that toggles input mode ([a13ae2f](https://github.com/metasequoiaime/MSIME-Windows/commit/a13ae2fdbee620f2280e0d21cae3bb632d87b16a))
* **tsf:** let the host see the bare Ctrl release that toggles input mode ([3854331](https://github.com/metasequoiaime/MSIME-Windows/commit/38543317a2aadd94f15f8ee68e95b1e83f203976))
* **tsf:** pass application modifier shortcuts through ([4b1696c](https://github.com/metasequoiaime/MSIME-Windows/commit/4b1696ced320360c8490d453ca407145b4ed0f4e))
* **tsf:** pass application modifier shortcuts through in Chinese mode ([469aefe](https://github.com/metasequoiaime/MSIME-Windows/commit/469aefed86c9cdf203217bccc69c91abcd26762d))
* **tsf:** place candidate window with per-monitor DPI coordinates ([a6f94de](https://github.com/metasequoiaime/MSIME-Windows/commit/a6f94debbaf3ffc7c18419f620a6c8c2156be669))
* **tsf:** support Shift language switching in mintty (refs [#32](https://github.com/metasequoiaime/MSIME-Windows/issues/32)) ([99cbc17](https://github.com/metasequoiaime/MSIME-Windows/commit/99cbc172e1555bc616627797258a7e3fa1d6c9ee))
* Wrong interface conversion (ITfcompositionSink) ([27e7110](https://github.com/metasequoiaime/MSIME-Windows/commit/27e7110f047b9eb859a8ad2c956c6700a70aa844))


### Reverts

* leave the unused boost_path alone ([a7a3fc4](https://github.com/metasequoiaime/MSIME-Windows/commit/a7a3fc42b53d852910640fdd21e1cd5b4dfae812))
* move back off calendar versioning ([07d9ce9](https://github.com/metasequoiaime/MSIME-Windows/commit/07d9ce91e5d04d9db91e22bd7eaa80070f6d37ef))

## [0.0.17](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.0.16...v0.0.17) (2026-09-05)


### Bug Fixes

* **ci:** find the release pull request by branch, not by prs_created ([0b9b272](https://github.com/metasequoiaime/MSIME-Windows/commit/0b9b2728befbfe5afe08668944b31c8e6fd5504b))
* **ci:** find the release pull request by branch, not by prs_created ([550e0a1](https://github.com/metasequoiaime/MSIME-Windows/commit/550e0a1c70b675184efab104942c1c4bcf1e7ab6))

## [0.0.16](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.0.15...v0.0.16) (2026-09-05)


### Bug Fixes

* **tsf:** commit the create-word prefix when Enter finalizes the composition ([75d8366](https://github.com/metasequoiaime/MSIME-Windows/commit/75d83660cd5b41be32e3089936fd22f5bd3a91b8))

## [0.0.15](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.0.14...v0.0.15) (2026-09-05)


### Bug Fixes

* **ci:** take the release scripts from the default branch, not the built commit ([ca87304](https://github.com/metasequoiaime/MSIME-Windows/commit/ca87304f0df71f0aacde4c0ff4a3ab6db6547669))

## [0.0.14](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.0.13...v0.0.14) (2026-09-05)


### Bug Fixes

* **image:** add small icon frames to msime.ico ([facfe60](https://github.com/metasequoiaime/MSIME-Windows/commit/facfe60761c4f3b23e2ab58cbfa66d25385dcee0))
* **image:** add small icon frames to msime.ico ([f6a4567](https://github.com/metasequoiaime/MSIME-Windows/commit/f6a4567b5e7fcf58454d394a12aed9ba3a20e9ae))

## [0.0.13](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.0.12...v0.0.13) (2026-09-05)


### Bug Fixes

* **ci:** install the Chinese language file Inno Setup needs ([22a132e](https://github.com/metasequoiaime/MSIME-Windows/commit/22a132e3bd4d48c6185176c0855debdc3a1cfd73))
* **ci:** supply the Inno Setup language file, and move release shell into scripts/ci ([0761b41](https://github.com/metasequoiaime/MSIME-Windows/commit/0761b410e378ac71ab1c6239b5c2cd7db81dab61))

## [0.0.12](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.0.11...v0.0.12) (2026-09-05)


### Bug Fixes

* **scripts:** read the vcpkg root from the environment ([0259f7a](https://github.com/metasequoiaime/MSIME-Windows/commit/0259f7a9c57d29445f91896662c31f616e0ab7b0))

## [0.0.11](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.0.10...v0.0.11) (2026-09-05)


### Bug Fixes

* **ci:** build the Server in build/, the only directory name it links in ([ca0a20b](https://github.com/metasequoiaime/MSIME-Windows/commit/ca0a20b50e9f65bb43be97940a334a5944322ec5))
* **ci:** build the Server in build/, the only directory name it links in ([053c987](https://github.com/metasequoiaime/MSIME-Windows/commit/053c987af3b629a6d91d97c9ccd0f5d1e85236f4))
* **ci:** verify the version resource at the source, not on the built DLL ([aca9c8a](https://github.com/metasequoiaime/MSIME-Windows/commit/aca9c8a31debde83bd50583c054cefd7f0914148))
* **ci:** verify the version resource at the source, not on the built DLL ([2b17384](https://github.com/metasequoiaime/MSIME-Windows/commit/2b173841f59402b1d3f5abdfb818369bd72537a3))

## [0.0.10](https://github.com/metasequoiaime/MSIME-Windows/compare/v0.0.9...v0.0.10) (2026-09-05)


### Bug Fixes

* **tsf:** convert candidate anchors to physical coordinates ([089e47b](https://github.com/metasequoiaime/MSIME-Windows/commit/089e47b60cd12cf3f876cd89dd1f19fdf81612ee))
* **tsf:** pass application modifier shortcuts through ([4b1696c](https://github.com/metasequoiaime/MSIME-Windows/commit/4b1696ced320360c8490d453ca407145b4ed0f4e))
* **tsf:** pass application modifier shortcuts through in Chinese mode ([469aefe](https://github.com/metasequoiaime/MSIME-Windows/commit/469aefed86c9cdf203217bccc69c91abcd26762d))
* **tsf:** place candidate window with per-monitor DPI coordinates ([a6f94de](https://github.com/metasequoiaime/MSIME-Windows/commit/a6f94debbaf3ffc7c18419f620a6c8c2156be669))
