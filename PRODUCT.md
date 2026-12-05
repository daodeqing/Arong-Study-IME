# 阿龍学习输入法

<!-- impeccable:product-schema 1 -->

## Platform

Windows（TSF、Direct2D、DirectWrite）和 Omarchy（Fcitx5、LibIME、Hyprland Wayland、Quickshell）。

## Users

用户在文本编辑器、浏览器和终端中键入拼音，选好中文后提交整句英文或中文原句。现有缩写和中英混排继续可用。

## Product Purpose

以本地拼音候选和整句英文输出为主线。基础中文输入可独立使用。四六级词卡作为可选学习功能。

## Operating Context

TSF DLL 与常驻后端通过版本化命名管道通信。设置窗口为独立进程；候选窗、悬浮工具栏和托盘菜单由后端的 Direct2D presenter 展示。项目运行独立于开发工具。

## Capabilities and Constraints

- Space 或数字选词，Enter 确认英文，Ctrl+Enter 提交中文。等待自动上屏最多 5 秒，失败或超时可用中文原句继续编辑、提交或重试。Shift 切换输出。Esc 先撤销译文。Tab 可展开长译文预览。
- 翻译使用现有 API 连接；不得恢复先前移除的 HY-MT / llama.cpp 本地翻译方案。
- 保留已保存的用户配置、词库和外部皮肤。原生候选窗和设置继续由各平台绘制。
- 内存结论必须区分工作集、私有提交内存和可复现基准；编译通过不代表输入框实测通过。
- 本地新增文件仅放在本项目目录，临时内容移入回收站；不自动替换本机安装版本。

## Brand Commitments

保留产品名“阿龍学习输入法”和已有事实性功能说明。中文优先，英文术语在必要时保留。

## Evidence on Hand

`server/src/settings/native/`、`server/src/window/`、`ui/` 为现有界面实现。`docs/images/` 包含旧界面截图，旧截图中的品牌与当前代码已不同，不能当作当前构建的截图。`dist/github-build/c34876206b4f/` 保存上一轮测试安装包。

## Product Principles

- 输入反馈清晰，输入不中断。
- 译文与学习说明分开呈现，提交只包含用户选择的文本。
- 对长时间运行的缓存设可解释的资源边界。
- 深浅主题、高 DPI 和原生窗口操作保持可用。

## Open Decisions

“内核”包括输入引擎和独立的 ECPA / CLIProxyAPI 本地代理。ECPA 的进程级软内存预算启动器保存在本项目内。用户已选择空闲后自行通过新快捷方式启动；本轮不重启正在运行的代理，真实降幅仍需重启后测量。
