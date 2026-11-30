// 在线服务配置：语音输入（识别与润色的提供商、凭证槽位、热键）、AI 助手、翻译服务（腾讯 TMT、自定义翻译、小牛翻译）
// 和这些服务共用的网络代理。
#include "config/ime_config_internal.h"
#include <algorithm>
#include <cctype>
#include <mutex>
#include <shared_mutex>
#include <string>
#include "cloud/sentence_translation.h"
#include "voice-input/voice_providers.h"

using namespace ime_config_detail;

namespace
{
bool IsValidTomlBareKey(std::string_view key)
{
    return !key.empty() && std::all_of(key.begin(), key.end(),
                                       [](unsigned char ch) { return std::isalnum(ch) || ch == '_' || ch == '-'; });
}
} // namespace

VoiceInputConfig GetConfiguredVoiceInput()
{
    return SnapshotVoiceInput();
}

bool SetConfiguredVoiceInputString(const std::string &key, const std::string &value)
{
    if (key == "language" && value != "zh-cn" && value != "en" && value != "auto")
        return false;
    if (key == "commit_mode" && value != "tsf" && value != "sendinput" && value != "ctrl_v")
        return false;
    if (key == "polish_prompt_id" && value != "cleanup" && value != "faithful" && value != "zh2en" &&
        value != "casual" && value != "custom_1" && value != "custom_2" && value != "custom_3")
        return false;

    // Fields are addressed by pointer-to-member rather than by a bare reference because the store has to happen under
    // the writer lock, while WriteConfiguredValue does file I/O and a cross-process wait that must never run with that
    // lock held.
    const auto persist = [](const std::string &toml_key, const std::string &toml_value,
                            std::string VoiceInputConfig::*field) {
        if (!WriteConfiguredValue("voice_input", toml_key, EscapeTomlBasicString(toml_value)))
            return false;
        std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
        g_voice_input.*field = toml_value;
        return true;
    };

    if (key.rfind("asr_token_", 0) == 0)
    {
        const std::string provider = key.substr(std::string("asr_token_").size());
        if (VoiceInput::AsrTokenSlotKey(provider) != key)
            return false;
        const std::string id = VoiceInput::NormalizeProviderId(provider);
        if (!WriteConfiguredValue("voice_input", key, EscapeTomlBasicString(value)))
            return false;
        std::string asr_provider;
        {
            std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
            g_voice_input.asr_tokens[id] = value;
            asr_provider = g_voice_input.asr_provider;
        }
        if (VoiceInput::NormalizeProviderId(asr_provider) == id)
            persist("asr_token", value, &VoiceInputConfig::asr_token);
        return true;
    }
    if (key.rfind("polish_token_", 0) == 0)
    {
        const std::string provider = key.substr(std::string("polish_token_").size());
        if (VoiceInput::PolishTokenSlotKey(provider) != key)
            return false;
        const std::string id = VoiceInput::NormalizeProviderId(provider);
        if (!WriteConfiguredValue("voice_input", key, EscapeTomlBasicString(value)))
            return false;
        std::string polish_provider;
        {
            std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
            g_voice_input.polish_tokens[id] = value;
            polish_provider = g_voice_input.polish_provider;
        }
        if (VoiceInput::NormalizeProviderId(polish_provider) == id)
            persist("polish_token", value, &VoiceInputConfig::polish_token);
        return true;
    }

    std::string VoiceInputConfig::*target = nullptr;
    if (key == "asr_provider")
        target = &VoiceInputConfig::asr_provider;
    else if (key == "asr_app_key")
        target = &VoiceInputConfig::asr_app_key;
    else if (key == "doubao_auth_mode")
        target = &VoiceInputConfig::doubao_auth_mode;
    else if (key == "asr_token")
        target = &VoiceInputConfig::asr_token;
    else if (key == "asr_endpoint")
        target = &VoiceInputConfig::asr_endpoint;
    else if (key == "asr_resource_id")
        target = &VoiceInputConfig::asr_resource_id;
    else if (key == "doubao_boosting_table_id")
        target = &VoiceInputConfig::doubao_boosting_table_id;
    else if (key == "asr_model")
        target = &VoiceInputConfig::asr_model;
    else if (key == "polish_provider")
        target = &VoiceInputConfig::polish_provider;
    else if (key == "polish_token")
        target = &VoiceInputConfig::polish_token;
    else if (key == "polish_endpoint")
        target = &VoiceInputConfig::polish_endpoint;
    else if (key == "polish_model")
        target = &VoiceInputConfig::polish_model;
    else if (key == "polish_thinking" && VoiceInput::IsValidThinkingLevel(value))
        target = &VoiceInputConfig::polish_thinking;
    else if (key == "polish_prompt_id")
        target = &VoiceInputConfig::polish_prompt_id;
    else if (key == "polish_prompt")
        target = &VoiceInputConfig::polish_prompt;
    else if (key == "polish_prompt_custom_1")
        target = &VoiceInputConfig::polish_prompt_custom_1;
    else if (key == "polish_prompt_custom_2")
        target = &VoiceInputConfig::polish_prompt_custom_2;
    else if (key == "polish_prompt_custom_3")
        target = &VoiceInputConfig::polish_prompt_custom_3;
    else if (key == "language")
        target = &VoiceInputConfig::language;
    else if (key == "commit_mode")
        target = &VoiceInputConfig::commit_mode;
    if (!target || !WriteConfiguredValue("voice_input", key, EscapeTomlBasicString(value)))
        return false;
    {
        std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
        g_voice_input.*target = value;
    }
    if (key == "polish_prompt_custom_1")
    {
        WriteConfiguredValue("voice_input", "polish_prompt", EscapeTomlBasicString(""));
        std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
        g_voice_input.polish_prompt.clear();
    }
    if (key == "asr_token")
    {
        const std::string asr_provider = SnapshotVoiceInput().asr_provider;
        const std::string slot = VoiceInput::AsrTokenSlotKey(asr_provider);
        if (!slot.empty())
        {
            const std::string id = VoiceInput::NormalizeProviderId(asr_provider);
            {
                std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
                g_voice_input.asr_tokens[id] = value;
            }
            WriteConfiguredValue("voice_input", slot, EscapeTomlBasicString(value));
        }
    }
    else if (key == "polish_token")
    {
        const std::string polish_provider = SnapshotVoiceInput().polish_provider;
        const std::string slot = VoiceInput::PolishTokenSlotKey(polish_provider);
        if (!slot.empty())
        {
            const std::string id = VoiceInput::NormalizeProviderId(polish_provider);
            {
                std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
                g_voice_input.polish_tokens[id] = value;
            }
            WriteConfiguredValue("voice_input", slot, EscapeTomlBasicString(value));
        }
    }
    else if (key == "asr_provider")
    {
        persist("asr_token", VoiceInput::ResolveAsrToken(SnapshotVoiceInput()), &VoiceInputConfig::asr_token);
    }
    else if (key == "polish_provider")
    {
        persist("polish_token", VoiceInput::ResolvePolishToken(SnapshotVoiceInput()), &VoiceInputConfig::polish_token);
    }
    return true;
}

bool SetConfiguredVoiceInputBool(const std::string &key, bool value)
{
    bool VoiceInputConfig::*target = nullptr;
    if (key == "voice_input")
        target = &VoiceInputConfig::enabled;
    else if (key == "hotkey_ralt")
        target = &VoiceInputConfig::hotkey_ralt;
    else if (key == "hotkey_ctrl_f9")
        target = &VoiceInputConfig::hotkey_ctrl_f9;
    else if (key == "hotkey_ctrl_win")
        target = &VoiceInputConfig::hotkey_ctrl_win;
    else if (key == "hotkey_rctrl_ralt")
        target = &VoiceInputConfig::hotkey_rctrl_ralt;
    else if (key == "hotkey_hold_space_lock")
        target = &VoiceInputConfig::hotkey_hold_space_lock;
    else if (key == "start_sound")
        target = &VoiceInputConfig::start_sound;
    else if (key == "end_sound")
        target = &VoiceInputConfig::end_sound;
    else if (key == "mute_system_audio")
        target = &VoiceInputConfig::mute_system_audio;
    else if (key == "doubao_enable_itn")
        target = &VoiceInputConfig::doubao_enable_itn;
    else if (key == "doubao_enable_punc")
        target = &VoiceInputConfig::doubao_enable_punc;
    else if (key == "doubao_enable_ddc")
        target = &VoiceInputConfig::doubao_enable_ddc;
    else if (key == "notification_sound")
    {
        // Accept settings pages from older installations during a rolling update.
        if (!WriteConfiguredValue("voice_input", key, value ? "true" : "false"))
            return false;
        std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
        g_voice_input.start_sound = value;
        g_voice_input.end_sound = value;
        return true;
    }
    else if (key == "polish_text")
        target = &VoiceInputConfig::polish_text;
    else if (key == "stream_inline_preedit")
        target = &VoiceInputConfig::stream_inline_preedit;
    if (!target || !WriteConfiguredValue("voice_input", key, value ? "true" : "false"))
        return false;
    std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
    g_voice_input.*target = value;
    return true;
}

AiAssistantConfig GetConfiguredAiAssistant()
{
    return CurrentConfigSnapshot()->ai_assistant;
}

static bool SaveAiProviderStore(const std::vector<AiAssistant::AiProvider> &providers)
{
    if (!AiAssistant::ProviderStore::Save(providers))
        return false;
    RememberProviderStoreWriteTime();
    return true;
}

static bool ApplyAiAssistantString(const std::string &key, const std::string &value);

bool SetAiAssistantProviders(const std::vector<AiAssistant::AiProvider> &entries)
{
    if (entries.empty())
        return false;
    for (const auto &entry : entries)
    {
        if (entry.id.empty())
            return false;
    }
    std::vector<AiAssistant::AiProvider> sanitized = entries;
    // Tokens are edited through token_<id> and live in config.toml (DPAPI-protected);
    // whatever the page echoes back here is never written plaintext into ai_providers.json.
    for (auto &entry : sanitized)
        entry.token.clear();
    if (!SaveAiProviderStore(sanitized))
        return false;

    const auto current = CurrentConfigSnapshot();
    const std::string active_provider = current->ai_assistant.provider;
    const auto active = std::find_if(sanitized.begin(), sanitized.end(),
                                     [&active_provider](const auto &entry) { return entry.id == active_provider; });
    auto next_snapshot = UpdateConfigSnapshot([&sanitized](ImeConfigSnapshot &s) {
        s.ai_assistant.providers = sanitized;
        AiAssistant::ProviderStore::ResolveActive(s.ai_assistant.active, s.ai_assistant.endpoint, s.ai_assistant.model,
                                                  s.ai_assistant.provider, s.ai_assistant.providers);
        if (s.ai_assistant.active.id == s.ai_assistant.provider)
        {
            s.ai_assistant.active.endpoint = s.ai_assistant.endpoint;
            s.ai_assistant.active.model = s.ai_assistant.model;
        }
    });
    if (active == sanitized.end())
    {
        // The active provider was deleted: switch to the first entry the same way the settings
        // page would, so its token, endpoint and model replace the deleted provider's.
        ApplyAiAssistantString("provider", sanitized.front().id);
        next_snapshot = CurrentConfigSnapshot();
    }
    PublishTranslationConfig(*next_snapshot);
    return true;
}

TencentTmtConfig GetConfiguredTencentTmt()
{
    return CurrentConfigSnapshot()->tencent_tmt;
}

bool SetConfiguredTencentTmtString(const std::string &key, const std::string &value)
{
    std::string TencentTmtConfig::*target = nullptr;
    if (key == "secret_id")
        target = &TencentTmtConfig::secret_id;
    else if (key == "secret_key")
        target = &TencentTmtConfig::secret_key;
    else if (key == "region")
        target = &TencentTmtConfig::region;
    else if (key == "target_language" && IsValidTranslationTargetLanguage(value))
        target = &TencentTmtConfig::target_language;
    if (!target || !WriteConfiguredValue("tencent_tmt", key, EscapeTomlBasicString(value)))
        return false;
    const auto snapshot =
        UpdateConfigSnapshot([target, &value](ImeConfigSnapshot &s) { s.tencent_tmt.*target = value; });
    PublishTranslationConfig(*snapshot);
    return true;
}

CustomTranslationConfig GetConfiguredCustomTranslation()
{
    return CurrentConfigSnapshot()->custom_translation;
}

// 旧的 enabled 开关不再单独落盘，改成切换 [translation].provider：打开即选中该服务，关掉当前
// 生效的服务回落到腾讯云，和旧版两个布尔都为 false 时的效果一致。
static bool SetTranslationProviderFromLegacyBool(const std::string &provider, bool enabled)
{
    if (enabled)
        return SetConfiguredTranslationString("provider", provider);
    if (CurrentConfigSnapshot()->translation_provider != provider)
        return true;
    return SetConfiguredTranslationString("provider", "tencent");
}

bool SetConfiguredCustomTranslationBool(const std::string &key, bool value)
{
    return key == "enabled" && SetTranslationProviderFromLegacyBool("custom", value);
}

bool SetConfiguredCustomTranslationString(const std::string &key, const std::string &value)
{
    std::string CustomTranslationConfig::*target = nullptr;
    if (key == "endpoint")
        target = &CustomTranslationConfig::endpoint;
    else if (key == "api_key")
        target = &CustomTranslationConfig::api_key;
    if (!target || !WriteConfiguredValue("custom_translation", key, EscapeTomlBasicString(value)))
        return false;
    const auto snapshot =
        UpdateConfigSnapshot([target, &value](ImeConfigSnapshot &s) { s.custom_translation.*target = value; });
    PublishTranslationConfig(*snapshot);
    return true;
}

NiuTransConfig GetConfiguredNiuTrans()
{
    return CurrentConfigSnapshot()->niutrans;
}

bool SetConfiguredNiuTransBool(const std::string &key, bool value)
{
    return key == "enabled" && SetTranslationProviderFromLegacyBool("niutrans", value);
}

bool SetConfiguredNiuTransString(const std::string &key, const std::string &value)
{
    std::string NiuTransConfig::*target = nullptr;
    if (key == "app_id")
        target = &NiuTransConfig::app_id;
    else if (key == "apikey")
        target = &NiuTransConfig::apikey;
    if (!target || !WriteConfiguredValue("niutrans", key, EscapeTomlBasicString(value)))
        return false;
    const auto snapshot = UpdateConfigSnapshot([target, &value](ImeConfigSnapshot &s) { s.niutrans.*target = value; });
    PublishTranslationConfig(*snapshot);
    return true;
}

bool IsValidTranslationProvider(const std::string &provider)
{
    return provider == "tencent" || provider == "niutrans" || provider == "custom" || provider == "ai";
}

namespace
{
std::mutex g_translation_snapshot_mutex;
std::shared_ptr<const TranslationConfig> g_translation_snapshot = std::make_shared<TranslationConfig>();
} // namespace

void ime_config_detail::PublishTranslationConfig(const ImeConfigSnapshot &snapshot_source)
{
    auto snapshot = std::make_shared<TranslationConfig>();
    snapshot->provider = snapshot_source.translation_provider;
    snapshot->tencent = snapshot_source.tencent_tmt;
    snapshot->custom = snapshot_source.custom_translation;
    snapshot->niutrans = snapshot_source.niutrans;
    const AiAssistantConfig &ai = snapshot_source.ai_assistant;
    snapshot->ai = {ai.provider, ai.endpoint,  ai.token,
                    ai.model,    ai.prompt_id, SentenceTranslation::ResolveConfiguredPrompt(ai)};
    std::lock_guard<std::mutex> lock(g_translation_snapshot_mutex);
    g_translation_snapshot = std::move(snapshot);
}

std::shared_ptr<const TranslationConfig> GetConfiguredTranslation()
{
    std::lock_guard<std::mutex> lock(g_translation_snapshot_mutex);
    return g_translation_snapshot;
}

bool SetConfiguredTranslationString(const std::string &key, const std::string &value)
{
    if (key != "provider" || !IsValidTranslationProvider(value))
        return false;
    // 旧布尔与 provider 一次写入，保证降级到旧版时选择不丢；旧版不认识 ai，三个布尔都关，
    // 不会把候选词发给用户没选的服务。
    const bool tencent = value == "tencent";
    const bool niutrans = value == "niutrans";
    const bool custom = value == "custom";
    if (!WriteConfiguredValues({{"translation", key, EscapeTomlBasicString(value)},
                                {"tencent_tmt", "enabled", tencent ? "true" : "false"},
                                {"niutrans", "enabled", niutrans ? "true" : "false"},
                                {"custom_translation", "enabled", custom ? "true" : "false"}}))
        return false;
    const auto snapshot = UpdateConfigSnapshot([&value, tencent, niutrans, custom](ImeConfigSnapshot &s) {
        s.translation_provider = value;
        s.tencent_tmt.enabled = tencent;
        s.niutrans.enabled = niutrans;
        s.custom_translation.enabled = custom;
    });
    PublishTranslationConfig(*snapshot);
    return true;
}

std::string NormalizeNetworkProxyServer(const std::string &value)
{
    const auto not_space = [](unsigned char ch) { return !std::isspace(ch); };
    const auto begin = std::find_if(value.begin(), value.end(), not_space);
    const auto end = std::find_if(value.rbegin(), value.rend(), not_space).base();
    std::string text = begin < end ? std::string(begin, end) : std::string();
    std::string lowered = text;
    for (char &ch : lowered)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (lowered.rfind("http://", 0) == 0)
        text.erase(0, std::string("http://").size());
    else if (lowered.find("://") != std::string::npos)
        return {};
    while (!text.empty() && text.back() == '/')
        text.pop_back();

    const size_t colon = text.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 == text.size())
        return {};
    const std::string host = text.substr(0, colon);
    const std::string port = text.substr(colon + 1);
    if (port.size() > 5 || !std::all_of(port.begin(), port.end(), [](unsigned char ch) { return std::isdigit(ch); }))
        return {};
    const int port_number = std::stoi(port);
    if (port_number < 1 || port_number > 65535)
        return {};
    // 方括号 IPv6 字面量或主机名/IPv4；不收用户名密码（WinHTTP 的命名代理不认 user:pass@）。
    const bool bracketed = host.size() > 2 && host.front() == '[' && host.back() == ']' &&
                           std::all_of(host.begin() + 1, host.end() - 1,
                                       [](unsigned char ch) { return std::isxdigit(ch) || ch == ':' || ch == '.'; });
    const bool plain = std::all_of(host.begin(), host.end(), [](unsigned char ch) {
        return std::isalnum(ch) || ch == '.' || ch == '-' || ch == '_';
    });
    if (!bracketed && !plain)
        return {};
    return host + ":" + std::to_string(port_number);
}

NetworkProxyConfig GetConfiguredNetworkProxy()
{
    std::lock_guard<std::mutex> lock(g_network_proxy_mutex);
    return g_network_proxy;
}

bool SetConfiguredNetworkString(const std::string &key, const std::string &value)
{
    std::string stored;
    if (key == "proxy_mode")
    {
        if (value != "system" && value != "none" && value != "custom")
            return false;
        stored = value;
    }
    else if (key == "proxy_server")
    {
        // 留空是合法的「未填写」；非空但解析不出 host:port 的一律拒绝，不把坏值写进配置。
        const bool blank = value.find_first_not_of(" \t") == std::string::npos;
        stored = blank ? std::string() : NormalizeNetworkProxyServer(value);
        if (!blank && stored.empty())
            return false;
    }
    else
    {
        return false;
    }
    if (!WriteConfiguredValue("network", key, EscapeTomlBasicString(stored)))
        return false;
    std::lock_guard<std::mutex> lock(g_network_proxy_mutex);
    (key == "proxy_mode" ? g_network_proxy.mode : g_network_proxy.server) = stored;
    return true;
}

// endpoint/model 落盘时只记用户改过的值：留空或等于提供商默认值都写空串，读回时再补默认值，
// 这样以后调整默认值，没改过的用户能跟着更新，而不是被切换提供商时顺手写进去的旧默认值钉住。
static std::string AiAssistantDefaultValue(const std::string &key, const std::string &provider)
{
    static const AiAssistantConfig defaults;
    const auto &slots = key == "endpoint" ? defaults.endpoints : defaults.models;
    const auto found = slots.find(provider);
    return found != slots.end() ? found->second : std::string();
}

static std::string AiAssistantStoredValue(const std::string &key, const std::string &provider, const std::string &value)
{
    return value == AiAssistantDefaultValue(key, provider) ? std::string() : value;
}

static std::string AiAssistantEffectiveValue(const std::string &key, const std::string &provider,
                                             const std::string &value)
{
    return value.empty() ? AiAssistantDefaultValue(key, provider) : value;
}

static bool ApplyAiAssistantString(const std::string &key, const std::string &value)
{
    if (key == "prompt_id" && !SentenceTranslation::IsValidPromptId(value))
        return false;
    if (key == "thinking" && !VoiceInput::IsValidThinkingLevel(value))
        return false;

    const auto current = CurrentConfigSnapshot();
    const AiAssistantConfig &ai = current->ai_assistant;

    if (key == "provider")
    {
        const std::string provider = VoiceInput::NormalizeProviderId(value);
        const auto registered =
            std::find_if(ai.providers.begin(), ai.providers.end(),
                         [&provider](const AiAssistant::AiProvider &entry) { return entry.id == provider; });
        // Accept the built-in slot ids plus anything in the provider registry.
        if (AiAssistantTokenSlotKey(provider).empty() && registered == ai.providers.end())
            return false;
        const std::string previous = ai.provider;
        const auto tok_it = ai.tokens.find(provider);
        const std::string token = tok_it != ai.tokens.end() ? tok_it->second : std::string();
        const auto ep_it = ai.endpoints.find(provider);
        const auto md_it = ai.models.find(provider);
        std::string endpoint = AiAssistantEffectiveValue("endpoint", provider,
                                                         ep_it != ai.endpoints.end() ? ep_it->second : std::string());
        std::string model =
            AiAssistantEffectiveValue("model", provider, md_it != ai.models.end() ? md_it->second : std::string());
        // Registry entries only speak for registry-only providers. Built-in ids stay
        // config.toml-authoritative, so a stale store copy cannot shadow fresh slot values.
        if (registered != ai.providers.end() && !AiAssistant::ProviderStore::IsBuiltinProvider(provider))
        {
            endpoint = registered->endpoint.empty() ? endpoint : registered->endpoint;
            model = registered->model.empty() ? model : registered->model;
        }
        const auto stored = [](const std::string &field, const std::string &id, const std::string &text) {
            return EscapeTomlBasicString(AiAssistantStoredValue(field, id, text));
        };
        std::vector<ConfigValueUpdate> updates;
        if (AiAssistant::ProviderStore::IsBuiltinProvider(previous))
        {
            updates.push_back({"ai_assistant", "endpoint_" + previous, stored("endpoint", previous, ai.endpoint)});
            updates.push_back({"ai_assistant", "model_" + previous, stored("model", previous, ai.model)});
        }
        updates.push_back({"ai_assistant", "provider", EscapeTomlBasicString(provider)});
        updates.push_back({"ai_assistant", "token", EscapeTomlBasicString(token)});
        updates.push_back({"ai_assistant", "endpoint", stored("endpoint", provider, endpoint)});
        updates.push_back({"ai_assistant", "model", stored("model", provider, model)});
        if (!WriteConfiguredValues(updates))
            return false;
        UpdateConfigSnapshot([&provider, &token, &endpoint, &model](ImeConfigSnapshot &s) {
            s.ai_assistant.provider = provider;
            s.ai_assistant.token = token;
            s.ai_assistant.endpoint = endpoint;
            s.ai_assistant.model = model;
            AiAssistant::ProviderStore::ResolveActive(s.ai_assistant.active, s.ai_assistant.endpoint,
                                                      s.ai_assistant.model, s.ai_assistant.provider,
                                                      s.ai_assistant.providers);
            if (s.ai_assistant.active.id == s.ai_assistant.provider)
            {
                s.ai_assistant.active.endpoint = s.ai_assistant.endpoint;
                s.ai_assistant.active.model = s.ai_assistant.model;
            }
        });
        return true;
    }
    if (key == "endpoint" || key == "model")
    {
        const std::string provider = ai.provider;
        const std::string effective = AiAssistantEffectiveValue(key, provider, value);
        const std::string escaped = EscapeTomlBasicString(AiAssistantStoredValue(key, provider, effective));
        std::vector<ConfigValueUpdate> updates = {{"ai_assistant", key, escaped}};
        if (AiAssistant::ProviderStore::IsBuiltinProvider(provider))
        {
            updates.push_back({"ai_assistant", key + "_" + provider, escaped});
        }
        if (!WriteConfiguredValues(updates))
            return false;

        std::vector<AiAssistant::AiProvider> providers_to_save;
        bool save_store = false;
        UpdateConfigSnapshot([&key, &provider, &effective, &providers_to_save, &save_store](ImeConfigSnapshot &s) {
            auto &slots = key == "endpoint" ? s.ai_assistant.endpoints : s.ai_assistant.models;
            slots[provider] = effective;
            (key == "endpoint" ? s.ai_assistant.endpoint : s.ai_assistant.model) = effective;
            if (s.ai_assistant.active.id == provider)
            {
                (key == "endpoint" ? s.ai_assistant.active.endpoint : s.ai_assistant.active.model) = effective;
            }
            // A registry-only provider's endpoint/model live in the store (its config.toml slot does
            // not survive an upgrade), so keep that entry in step. Built-in ids are config-authoritative.
            const auto active =
                std::find_if(s.ai_assistant.providers.begin(), s.ai_assistant.providers.end(),
                             [&provider](const AiAssistant::AiProvider &entry) { return entry.id == provider; });
            if (active != s.ai_assistant.providers.end() && !AiAssistant::ProviderStore::IsBuiltinProvider(provider))
            {
                (key == "endpoint" ? active->endpoint : active->model) = effective;
                providers_to_save = s.ai_assistant.providers;
                save_store = true;
            }
        });
        if (save_store)
            SaveAiProviderStore(providers_to_save);
        return true;
    }

    if (key.rfind("token_", 0) == 0)
    {
        const std::string provider = key.substr(std::string("token_").size());
        const std::string id = VoiceInput::NormalizeProviderId(provider);
        // Every provider's token is a config.toml credential (token_<id>, DPAPI-protected), the
        // registry ones included; the store never holds tokens.
        const auto registered = std::find_if(ai.providers.begin(), ai.providers.end(),
                                             [&id](const AiAssistant::AiProvider &entry) { return entry.id == id; });
        if (AiAssistantTokenSlotKey(provider) != key &&
            (registered == ai.providers.end() || provider != id || !IsValidTomlBareKey(key)))
            return false;
        if (!WriteConfiguredValue("ai_assistant", key, EscapeTomlBasicString(value)))
            return false;
        const bool is_active = ai.provider == id;
        if (is_active)
            WriteConfiguredValue("ai_assistant", "token", EscapeTomlBasicString(value));
        UpdateConfigSnapshot([&id, &value, is_active](ImeConfigSnapshot &s) {
            s.ai_assistant.tokens[id] = value;
            if (is_active || s.ai_assistant.provider == id)
                s.ai_assistant.token = value;
        });
        return true;
    }

    std::string AiAssistantConfig::*target = nullptr;
    if (key == "token")
        target = &AiAssistantConfig::token;
    else if (key == "prompt_id")
        target = &AiAssistantConfig::prompt_id;
    else if (key == "thinking")
        target = &AiAssistantConfig::thinking;
    else if (key == "prompt_custom_1")
        target = &AiAssistantConfig::prompt_custom_1;
    else if (key == "prompt_custom_2")
        target = &AiAssistantConfig::prompt_custom_2;
    else if (key == "prompt_custom_3")
        target = &AiAssistantConfig::prompt_custom_3;
    else if (key == "prompt")
        target = &AiAssistantConfig::prompt;
    if (!target || !WriteConfiguredValue("ai_assistant", key, EscapeTomlBasicString(value)))
        return false;

    if (key == "prompt_custom_1")
        WriteConfiguredValue("ai_assistant", "prompt", EscapeTomlBasicString(""));
    if (key == "token")
    {
        const std::string provider = ai.provider;
        std::string slot = AiAssistantTokenSlotKey(provider);
        if (slot.empty() && !provider.empty())
        {
            const auto registered =
                std::find_if(ai.providers.begin(), ai.providers.end(),
                             [&provider](const AiAssistant::AiProvider &entry) { return entry.id == provider; });
            const std::string candidate = "token_" + provider;
            if (registered != ai.providers.end() && IsValidTomlBareKey(candidate))
                slot = candidate;
        }
        if (!slot.empty())
            WriteConfiguredValue("ai_assistant", slot, EscapeTomlBasicString(value));
    }

    UpdateConfigSnapshot([&key, &value, target](ImeConfigSnapshot &s) {
        s.ai_assistant.*target = value;
        if (key == "prompt")
            s.ai_assistant.prompt_custom_1 = value;
        if (key == "prompt" || key == "prompt_id" || key.rfind("prompt_custom_", 0) == 0)
        {
            s.ai_assistant.prompt = s.ai_assistant.prompt_id == "custom_2"   ? s.ai_assistant.prompt_custom_2
                                    : s.ai_assistant.prompt_id == "custom_3" ? s.ai_assistant.prompt_custom_3
                                                                             : s.ai_assistant.prompt_custom_1;
        }
        if (key == "token")
            s.ai_assistant.tokens[s.ai_assistant.provider] = value;
    });
    return true;
}

bool SetConfiguredAiAssistantString(const std::string &key, const std::string &value)
{
    if (!ApplyAiAssistantString(key, value))
        return false;
    // 候选词翻译选了 AI 辅助时复用这里的服务商、地址、Token 与模型。
    PublishTranslationConfig(*CurrentConfigSnapshot());
    return true;
}

bool SetConfiguredAiAssistantBool(const std::string &key, bool value)
{
    if (key != "enabled" || !WriteConfiguredValue("ai_assistant", key, value ? "true" : "false"))
        return false;
    UpdateConfigSnapshot([value](ImeConfigSnapshot &s) { s.ai_assistant.enabled = value; });
    return true;
}

bool SetConfiguredAiAssistantInt(const std::string &key, int value)
{
    if (key != "candidate_limit" || value < 1 || value > 10 ||
        !WriteConfiguredValue("ai_assistant", key, std::to_string(value)))
        return false;
    UpdateConfigSnapshot([value](ImeConfigSnapshot &s) { s.ai_assistant.candidate_limit = value; });
    return true;
}
