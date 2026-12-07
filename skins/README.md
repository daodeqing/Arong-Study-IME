# msime-skins

阿龍学习输入法（Arong Study IME）皮肤清单，收敛为两套内置原生皮肤（`fluent`、`graphite`）及外部皮肤兼容加载接口。

## 内置皮肤（`default/`）

| 目录 | 名称 | 说明 |
| --- | --- | --- |
| [`fluent`](default/fluent/) | Fluent 现代双色 | 默认内置皮肤，支持浅色 / 深色主题与横排 / 竖排布局 |
| [`graphite`](default/graphite/) | Graphite 紧凑极简 | 紧凑几何与高对比配色，适合高频整句翻译预览 |

[`default/`](default/) 中的两份 `skin.toml` 在构建时编入程序，同时随安装包分发到数据目录的 `skins\default\<id>\skin.toml`（升级时覆盖）；外部皮肤可通过 `base = "fluent"` 或 `base = "graphite"` 继承并只覆写需要调整的键值。

## 外部皮肤安装与结构

手动安装外部皮肤时，可将第三方皮肤目录（至少包含 `skin.toml` 与可选 `assets/`）放置于：

```
%LOCALAPPDATA%\ArongStudyIme\skins\<id>\skin.toml
```

主要配置表与字段：
- 基本信息：`schema_version = 1`、`id`、`name`、`version`、`author`、`description`、`base`（`fluent` 或 `graphite`）
- `[supports]`：`layouts`（`horizontal` / `vertical`）、`themes`（`dark` / `light`）
- `[candidate_window]`：`min_width_dip`、`corner_radius_dip`、`border_width_dip`、`item_corner_radius_dip`、`shadow`、`font_family`、`page_arrows`、`fit_content` 等版式参数
- `[candidate.dark]` / `[candidate.light]`：`accent`、`selected`、`hover`、`surface`、`border`、`text`、`number`、`translation`、`show_selected_bar` 等颜色键（支持 `#RGB`、`#RGBA`、`#RRGGBB`、`#RRGGBBAA`、`rgb()`、`rgba()`、`transparent`）
- `[toolbar]` / `[toolbar.dark]` / `[toolbar.light]`：悬浮工具栏配色与圆角

## 授权说明

本目录以 [GNU General Public License v3.0](LICENSE) 开源；单个外部皮肤如在 `skin.toml` 的 `[license]` 中另有声明，以该声明为准。
