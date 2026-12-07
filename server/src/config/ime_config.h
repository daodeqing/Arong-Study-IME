#pragma once

#include "ai/ai_provider_store.h"
#include "engine/contracts/input_state_shortcuts.h"
#include "engine/core/fuzzy_pinyin_options.h"
#include "engine/core/scheme_type.h"
#include "engine/shuangpin/shuangpin_profile.h"
#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <toml++/toml.h>
#include <vector>

struct AiAssistantConfig
{
    // Active provider id (built-in slot id or registry id in ai_providers.json).
    std::string provider = "local";
    std::string token;
    std::map<std::string, std::string> tokens;
    std::string endpoint = "http://127.0.0.1:8317/v1/chat/completions";
    std::string model;
    std::vector<AiAssistant::AiProvider> providers;
    AiAssistant::AiProvider active;
    std::map<std::string, std::string> endpoints{
        {"deepseek", "https://api.deepseek.com/chat/completions"},
        {"local", "http://127.0.0.1:8317/v1/chat/completions"},
        {"openai", "https://api.openai.com/v1/chat/completions"},
        {"siliconflow", "https://api.siliconflow.cn/v1/chat/completions"},
        {"groq", "https://api.groq.com/openai/v1/chat/completions"},
        {"minimax", "https://api.minimax.cn/v1/chat/completions"},
        {"moonshot", "https://api.moonshot.cn/v1/chat/completions"},
        {"zhipu", "https://open.bigmodel.cn/api/paas/v4/chat/completions"},
        {"dashscope", "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions"},
        {"volcengine", "https://ark.cn-beijing.volces.com/api/v3/chat/completions"},
        {"openrouter", "https://openrouter.ai/api/v1/chat/completions"},
        {"custom", ""}};
    // custom 槽位不预设接口地址和模型，全部由用户填写并单独保存。
    std::map<std::string, std::string> models{{"deepseek", "deepseek-v4-flash"},
                                              {"local", ""},
                                              {"openai", "gpt-4o-mini"},
                                              {"siliconflow", "Qwen/Qwen3-8B"},
                                              {"groq", "qwen/qwen3.8-27b"},
                                              {"minimax", "MiniMax-M3.1-Flash-Preview"},
                                              {"moonshot", "kimi-k2-0905-preview"},
                                              {"zhipu", "glm-4-flash"},
                                              {"dashscope", "qwen-plus"},
                                              {"volcengine", "doubao-seed-1.6-flash"},
                                              {"openrouter", "openrouter/auto"},
                                              {"custom", ""}};
    // DeepSeek reasoning effort: disabled | low | high | max. Other providers ignore it.
    std::string thinking = "disabled";
    // daily | casual | academic | creative | custom_1 | custom_2 | custom_3
    std::string prompt_id = "daily";
    std::string prompt_custom_1;
    std::string prompt_custom_2;
    std::string prompt_custom_3;
    std::string prompt;
    int connect_timeout_ms = 2500;
    int request_timeout_ms = 15000;
};

// 候选词翻译与整句翻译读取的整份配置快照（OpenAI 兼容接口）。
struct TranslationConfig
{
    std::string provider = "ai";
    std::string target_language = "en";
    struct Ai
    {
        std::string provider;
        std::string endpoint;
        std::string token;
        std::string model;
        std::string prompt_id;
        std::string prompt;
        int connect_timeout_ms = 2500;
        int request_timeout_ms = 15000;
    } ai;
};

// [network] 段：翻译等出站请求共用的代理设置。
struct NetworkProxyConfig
{
    std::string mode = "system"; // system（跟随系统）| none（直连）| custom（自定义 HTTP 代理）
    std::string server;          // custom 模式的 HTTP 代理，已规范化为 host:port
};

struct FrequencyAdjustmentConfig
{
    std::string mode = "promote"; // disabled | pin | halve | linear | promote
    int trigger_count = 1;
    int linear_step = 1;
};

void InitImeConfig();
void InvalidateImeConfigWriteTime();
void NotifyImeServerConfigChanged();
void NotifyImeServerCandidateSkinRefresh();
void NotifyImeServerInputSchemeChanged();
// 请求输入法后台进程重启（由 Watchdog 拉起）。返回是否成功送达。
bool NotifyImeServerRestart();
// 升级用：以新版模板为骨架重建配置。用户改过的值（与 baseline 中的旧默认值不同）保留，
// 其余跟随新默认值；模板里没有的旧键被丢弃。baseline 为空时一律保留用户值。
std::string MergeConfigIntoTemplate(const std::string &template_text, const std::string &user_text,
                                    const std::string &baseline_text);
bool HasImeConfigChangedOnDisk();
bool ReloadImeConfigIfChanged();
const std::filesystem::path &GetImeConfigPath();
std::string GetConfiguredSessionBackend();
int GetConfiguredCandidatePageSize();
bool SetConfiguredCandidatePageSize(int page_size);
std::string GetConfiguredCandidateFont();
bool SetConfiguredCandidateFont(const std::string &font);
std::string GetConfiguredCandidateEnglishFont();
bool SetConfiguredCandidateEnglishFont(const std::string &font);
std::string GetConfiguredCandidateDefaultFont();
std::vector<std::string> GetConfiguredCandidateFallbackFonts();
bool SetConfiguredCandidateFallbackFonts(const std::vector<std::string> &fonts);
std::vector<std::string> GetConfiguredCandidateFallbackFontFamilies();
bool SetConfiguredCandidateDefaultFont(const std::string &font);
int GetConfiguredCandidateFontSize();
bool SetConfiguredCandidateFontSize(int font_size);
int GetConfiguredCandidateWindowPreeditFontSize();
bool SetConfiguredCandidateWindowPreeditFontSize(int font_size);
bool GetConfiguredDiagnosticLogEnabled();
bool SetConfiguredDiagnosticLogEnabled(bool enabled);
bool GetConfiguredTsfDiagnosticLogEnabled();
bool SetConfiguredTsfDiagnosticLogEnabled(bool enabled);
std::string GetConfiguredCandidateTextColor();
bool SetConfiguredCandidateTextColor(const std::string &color);
// Installed font family names for settings dropdowns (cached after first call).
const std::vector<std::string> &GetSystemFontFamilies();
// Resolve a GDI/legacy face name (for example "Family W03") to the
// typographic family name. Returns the input on failure.
std::string ResolveSystemFontFamilyForCss(const std::string &font);
SchemeType GetConfiguredInputScheme();
SchemeType GetConfiguredActiveInputScheme();
std::string GetConfiguredInputSchemeName();
bool SetConfiguredInputScheme(const std::string &scheme);
// "chinese" | "english" — default CN/EN when activating this IME.
std::string GetConfiguredDefaultImeMode();
bool SetConfiguredDefaultImeMode(const std::string &mode);
// "app" | "global" — per-app memory vs unified CN/EN across apps.
std::string GetConfiguredImeModeScope();
bool SetConfiguredImeModeScope(const std::string &scope);
bool IsConfiguredImeModeScopeGlobal();
bool GetConfiguredSwitchLanguageShiftEnabled();
bool SetConfiguredSwitchLanguageShiftEnabled(bool enabled);
bool GetConfiguredSwitchLanguageCtrlEnabled();
bool SetConfiguredSwitchLanguageCtrlEnabled(bool enabled);
bool GetConfiguredSwitchLanguageCtrlAltSpaceEnabled();
bool SetConfiguredSwitchLanguageCtrlAltSpaceEnabled(bool enabled);
using InputStateShortcutValues = std::array<std::string, FanyImeInputStateShortcuts::Definitions.size()>;
// Views over values for the contract's Validate/Resolve; valid while values lives.
inline FanyImeInputStateShortcuts::Values InputStateShortcutViews(const InputStateShortcutValues &values)
{
    FanyImeInputStateShortcuts::Values views;
    for (std::size_t i = 0; i < views.size(); ++i)
        views[i] = values[i];
    return views;
}
InputStateShortcutValues GetConfiguredInputStateShortcuts();
bool SetConfiguredInputStateShortcut(std::size_t index, const std::string &binding);
std::string GetConfiguredShuangpinSchema();
// 当前双拼方案是否把 ing 放在分号键上（微软、搜狗、紫光），此时分号在音节第二位是输入键。
bool IsConfiguredShuangpinSemicolonFinal();
// 内置方案名，或 custom/<文件名> 形式的自定义方案；自定义方案要能解析通过才会写入。
bool SetConfiguredShuangpinSchema(const std::string &schema);
// 用户放在 <数据目录>/shuangpin/custom/*.toml 的自定义双拼，每次调用都重新扫描和解析。
// 解析失败的文件也列出来，error 写明原因，设置页据此把它显示成不可选。
struct CustomShuangpinSchemaInfo
{
    std::string schema;
    std::string name;
    std::string name_en;
    std::string error;
};
std::vector<CustomShuangpinSchemaInfo> GetCustomShuangpinSchemas();
// UTF-8 path of the folder GetCustomShuangpinSchemas scans.
std::string GetCustomShuangpinDirectory();
// 把一份自定义双拼 TOML 文本解析成 profile（profile.name 取 schema）。errors 为空才算成功。
struct ParsedCustomShuangpin
{
    std::string name;
    std::string name_en;
    ShuangpinProfile profile;
    std::vector<std::string> errors;
};
ParsedCustomShuangpin ParseCustomShuangpinSchema(const std::string &toml_text, const std::string &schema);
// 造词时 Esc 只清未选拼音、保留已选词（小狼毫风格）；关闭时 Esc 直接整体取消。
bool GetConfiguredEscapeKeepsSelectedWord();
bool SetConfiguredEscapeKeepsSelectedWord(bool enabled);
bool GetConfiguredEnterLearnsEnglishWord();
bool SetConfiguredEnterLearnsEnglishWord(bool enabled);
std::string GetConfiguredShuangpinPreeditMode();
std::string GetConfiguredTsfPreeditStyle();
bool SetConfiguredTsfPreeditStyle(const std::string &style);
// 双拼方案下行内预编辑显示转换后的全拼：原始按键样式不带分词符号，拼音分词样式带。
// 开启后原始按键样式在双拼下由 Server 回包驱动，TSF 实际收到的样式见 GlobalSettings。
bool GetConfiguredTsfPreeditShuangpinQuanpin();
bool SetConfiguredTsfPreeditShuangpinQuanpin(bool enabled);
bool GetConfiguredQuanpinAutocorrectTransposition();
bool SetConfiguredQuanpinAutocorrectTransposition(bool enabled);
bool GetConfiguredQuanpinAutocorrectNeighbor();
bool SetConfiguredQuanpinAutocorrectNeighbor(bool enabled);
bool GetConfiguredQuanpinAutocorrectMarker();
bool SetConfiguredQuanpinAutocorrectMarker(bool enabled);
// Fuzzy pinyin rules are flat [input] booleans ("fuzzy_z_zh", ...) so the settings page can
// bind them per key and the upgrade merge keeps user choices per key. Callers get the
// synthesized engine options and never touch the bitmask themselves.
bool GetConfiguredFuzzyPinyinEnabled();
bool SetConfiguredFuzzyPinyinEnabled(bool enabled);
metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinOptions();
// Rule bits without the master gate, for the settings snapshot: checkboxes must show the
// stored choices even while the master switch is off.
metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinRuleStates();
// key is the config key without section, e.g. "fuzzy_n_l"; unknown keys return false.
bool SetConfiguredFuzzyPinyinRule(const std::string &key, bool enabled);
bool GetConfiguredFloatingToolbarEnabled();
bool SetConfiguredFloatingToolbarEnabled(bool enabled);
bool GetConfiguredCaretStateIndicatorEnabled();
bool SetConfiguredCaretStateIndicatorEnabled(bool enabled);
// Also announce the current mode when focus moves into another text field,
// in the same window or another one. Only meaningful while the indicator
// itself is enabled.
bool GetConfiguredCaretStateIndicatorOnFocus();
bool SetConfiguredCaretStateIndicatorOnFocus(bool enabled);
std::string GetConfiguredCaretStateIndicatorPosition();
bool SetConfiguredCaretStateIndicatorPosition(const std::string &position);
struct FloatingToolbarItemsConfig
{
    bool fullwidth = true;
    bool punctuation = true;
    bool settings = true;
};
FloatingToolbarItemsConfig GetConfiguredFloatingToolbarItems();
bool SetConfiguredFloatingToolbarItemEnabled(const std::string &item, bool enabled);
// User scale independent of system DPI (0.75 / 1.0 / 1.25 / 1.5).
double GetConfiguredFloatingToolbarScale();
bool SetConfiguredFloatingToolbarScale(double scale);
// Icon box size in CSS px before user scale (16–28, default 24).
int GetConfiguredFloatingToolbarFontSize();
bool SetConfiguredFloatingToolbarFontSize(int font_size);
// Fade the toolbar out after it has been shown this many seconds (1–60,
// default 5) without hover; a CN/EN-style state change shows it again.
bool GetConfiguredFloatingToolbarAutoHide();
bool SetConfiguredFloatingToolbarAutoHide(bool enabled);
int GetConfiguredFloatingToolbarAutoHideDelay();
bool SetConfiguredFloatingToolbarAutoHideDelay(int seconds);
// Draw the toolbar's drop shadow (default on). Either way the bar itself can
// sit flush with a screen edge; the shadow margin may hang off the screen.
bool GetConfiguredFloatingToolbarShadow();
bool SetConfiguredFloatingToolbarShadow(bool enabled);
bool GetConfiguredSentenceTranslationEnabled();
bool GetConfiguredSentenceVocabularyEnabled();
bool SetConfiguredSentenceVocabularyEnabled(bool enabled);
bool SetConfiguredSentenceTranslationEnabled(bool enabled);
bool GetConfiguredEnglishCandidatesEnabled();
bool SetConfiguredEnglishCandidatesEnabled(bool enabled);
bool GetConfiguredCandidateTranslationsEnabled();
bool SetConfiguredCandidateTranslationsEnabled(bool enabled);
bool GetConfiguredCandidateTranslationShowPos();
bool SetConfiguredCandidateTranslationShowPos(bool show);
bool GetConfiguredCandidateTranslationSingleSense();
bool SetConfiguredCandidateTranslationSingleSense(bool single);
int GetConfiguredEnglishMixedInputMinChars();
bool SetConfiguredEnglishMixedInputMinChars(int min_chars);
int GetConfiguredEnglishMixedInputFirstPageCount();
bool SetConfiguredEnglishMixedInputFirstPageCount(int count);
// 整句候选来源与去重补位开关（[association] 段）。
bool GetConfiguredAssocSentenceWordLattice();
bool SetConfiguredAssocSentenceWordLattice(bool enabled);
bool GetConfiguredAssocSentenceShowNextOnDuplicate();
bool SetConfiguredAssocSentenceShowNextOnDuplicate(bool enabled);
bool GetConfiguredAssocSentenceSourceBadge();
bool SetConfiguredAssocSentenceSourceBadge(bool enabled);
bool GetConfiguredLanguageBarEnabled();
bool SetConfiguredLanguageBarEnabled(bool enabled);
bool GetConfiguredLanguageBarShowImeMode();
bool SetConfiguredLanguageBarShowImeMode(bool enabled);
bool GetConfiguredLanguageBarShowDoubleSingleByte();
bool SetConfiguredLanguageBarShowDoubleSingleByte(bool enabled);
bool GetConfiguredLanguageBarShowPunctuation();
bool SetConfiguredLanguageBarShowPunctuation(bool enabled);
bool GetConfiguredPagingMinusEqualEnabled();
bool SetConfiguredPagingMinusEqualEnabled(bool enabled);
bool GetConfiguredPagingCommaPeriodEnabled();
bool SetConfiguredPagingCommaPeriodEnabled(bool enabled);
bool GetConfiguredPagingBracketsEnabled();
bool SetConfiguredPagingBracketsEnabled(bool enabled);
// Worker payload for PagingCommaPeriodChanged: "0|raw" / "1|pinyin" / "0|empty".
// Legacy TSF only reads data[0] as the paging flag and ignores the rest.
std::wstring FormatPagingCommaPeriodWorkerPayload();
bool GetConfiguredPagingTabEnabled();
bool SetConfiguredPagingTabEnabled(bool enabled);
bool GetConfiguredPagingPageUpDownEnabled();
bool SetConfiguredPagingPageUpDownEnabled(bool enabled);
// Mouse wheel over the candidate window. Default off: the wheel only reaches a
// never-focused NOACTIVATE host when Windows' "scroll inactive windows when I
// hover over them" is enabled, so this cannot be promised unconditionally.
bool GetConfiguredPagingMouseWheelEnabled();
bool SetConfiguredPagingMouseWheelEnabled(bool enabled);
bool GetConfiguredCandidateArrowNavigationEnabled();
bool SetConfiguredCandidateArrowNavigationEnabled(bool enabled);
// 横排候选时左右方向键移动高亮（general.candidate_horizontal_arrow_navigation），默认关；
// 只在候选窗布局为 horizontal 时生效，生效与否经 HorizontalArrowSelectionChanged 发给 TSF。
bool GetConfiguredCandidateHorizontalArrowNavigationEnabled();
bool SetConfiguredCandidateHorizontalArrowNavigationEnabled(bool enabled);
// Worker payload for HorizontalArrowSelectionChanged: "1" when the setting is on and the layout is horizontal.
std::wstring FormatHorizontalArrowSelectionWorkerPayload();
bool GetConfiguredWordToCharacterEnabled();
bool SetConfiguredWordToCharacterEnabled(bool enabled);
std::string GetConfiguredWordToCharacterKeys();
bool SetConfiguredWordToCharacterKeys(const std::string &keys);
bool GetConfiguredSmartPunctuationEnabled();
bool SetConfiguredSmartPunctuationEnabled(bool enabled);
bool GetConfiguredSmartPunctuationSpaceConvertEnabled();
bool SetConfiguredSmartPunctuationSpaceConvertEnabled(bool enabled);
bool GetConfiguredSmartPunctuationDirectDigitEnabled();
bool SetConfiguredSmartPunctuationDirectDigitEnabled(bool enabled);
bool GetConfiguredSmartPunctuationDirectLetterEnabled();
bool SetConfiguredSmartPunctuationDirectLetterEnabled(bool enabled);
bool GetConfiguredSmartPunctuationRepeatToChineseEnabled();
bool SetConfiguredSmartPunctuationRepeatToChineseEnabled(bool enabled);
bool GetConfiguredPairedPunctuationEnabled();
bool SetConfiguredPairedPunctuationEnabled(bool enabled);
// 顿号自定义：中文标点下 \（input.enumeration_comma_backslash）和 /（input.enumeration_comma_slash）是否出「、」，
// 新装默认都开（升级用户的 / 由模板合并补成关），至少留一个，关掉最后一个的写入不收。
bool GetConfiguredEnumerationCommaBackslashEnabled();
bool SetConfiguredEnumerationCommaBackslashEnabled(bool enabled);
bool GetConfiguredEnumerationCommaSlashEnabled();
bool SetConfiguredEnumerationCommaSlashEnabled(bool enabled);
// Worker payload for EnumerationCommaKeysChanged (FanyImeEnumerationComma::PayloadFor).
std::wstring FormatEnumerationCommaWorkerPayload();
// "follow" | "chinese" | "english" — punctuation stays put when switching CN/EN.
std::string GetConfiguredPunctuationLock();
bool SetConfiguredPunctuationLock(const std::string &lock);
// Worker payload for PunctuationLockChanged: "0" follow / "1" Chinese / "2" English.
std::wstring FormatPunctuationLockWorkerPayload();
std::string GetConfiguredCandidateWindowLayout();
bool SetConfiguredCandidateWindowLayout(const std::string &layout);
bool GetConfiguredCandidateWindowFollowCursor();
bool SetConfiguredCandidateWindowFollowCursor(bool enabled);
// 候选框严格按文字宽度收紧；与皮肤 skin.toml 的 fit_content 取或，任一打开即生效。
bool GetConfiguredCandidateWindowFitContent();
bool SetConfiguredCandidateWindowFitContent(bool enabled);
// 横排强制单行：候选框最宽放开到当前屏幕宽度（默认半屏），超出才换行；竖排不受影响。
bool GetConfiguredCandidateWindowSingleLine();
bool SetConfiguredCandidateWindowSingleLine(bool enabled);
// 固定排位候选词徽标：总开关 + 样式枚举（"paperclip" | "pushpin" | "dot"）。
bool GetConfiguredCandidateFixedBadge();
bool SetConfiguredCandidateFixedBadge(bool enabled);
std::string GetConfiguredCandidateFixedBadgeStyle();
bool SetConfiguredCandidateFixedBadgeStyle(const std::string &style);
// 设置窗口关闭后隐藏驻留多久再退出进程：
// "off" | "1m" | "5m" | "10m" | "30m" | "60m" | "forever"，默认 "off"。
std::string GetConfiguredSettingsWindowLinger();
bool SetConfiguredSettingsWindowLinger(const std::string &linger);
// "fluent" | "graphite" or external skin id — candidate-window and floating-toolbar skin.
std::string GetConfiguredCandidateSkin();
bool SetConfiguredCandidateSkin(const std::string &skin);
std::string GetConfiguredCandidateWindowPreeditStyle();
bool SetConfiguredCandidateWindowPreeditStyle(const std::string &style);
// 双拼方案下候选窗预编辑显示转换后的全拼分词。
bool GetConfiguredCandidateWindowPreeditShuangpinQuanpin();
bool SetConfiguredCandidateWindowPreeditShuangpinQuanpin(bool enabled);
std::string GetConfiguredThemeMode();
bool SetConfiguredThemeMode(const std::string &mode);
std::string GetConfiguredThemeSettings();
bool SetConfiguredThemeSettings(const std::string &theme);
std::string GetConfiguredThemeCand();
bool SetConfiguredThemeCand(const std::string &theme);
std::string GetConfiguredThemeFtb();
bool SetConfiguredThemeFtb(const std::string &theme);
std::string GetConfiguredThemeMenu();
bool SetConfiguredThemeMenu(const std::string &theme);
// Resolve effective "dark" / "light" for a surface override ("follow" | "dark" | "light").
std::string ResolveConfiguredTheme(const std::string &surface_theme);
bool IsSystemAppsLightTheme();
AiAssistantConfig GetConfiguredAiAssistant();
// Replaces the whole provider registry (settings page "save providers"). Persists the store,
// keeps the active provider valid (falls back to the first entry when it disappeared) and
// re-resolves the active endpoint/model/token.
bool SetAiAssistantProviders(const std::vector<AiAssistant::AiProvider> &entries);
bool IsValidTranslationProvider(const std::string &provider);
std::shared_ptr<const TranslationConfig> GetConfiguredTranslation();
bool SetConfiguredTranslationString(const std::string &key, const std::string &value);
// Snapshot by value: download threads and the worker read it while the settings host rewrites it.
NetworkProxyConfig GetConfiguredNetworkProxy();
bool SetConfiguredNetworkString(const std::string &key, const std::string &value);
// Accepts "host:port" or "http://host:port[/]"; returns the normalized "host:port", or an empty string when the
// value is not a usable HTTP proxy (other schemes such as socks5:// are rejected: WinHTTP cannot speak them).
std::string NormalizeNetworkProxyServer(const std::string &value);
FrequencyAdjustmentConfig GetConfiguredFrequencyAdjustment();
bool SetConfiguredFrequencyAdjustmentString(const std::string &key, const std::string &value);
bool SetConfiguredFrequencyAdjustmentInt(const std::string &key, int value);
bool SetConfiguredAiAssistantString(const std::string &key, const std::string &value);
bool SetConfiguredAiAssistantInt(const std::string &key, int value);
