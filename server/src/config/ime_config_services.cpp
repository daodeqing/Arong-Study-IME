// 在线服务配置：OpenAI 兼容翻译接口（服务商、凭证、模型与提示词）及网络代理。
#include "config/ime_config_internal.h"
#include <algorithm>
#include <cctype>
#include <mutex>
#include <string>
#include "ai/provider_utils.h"
#include "cloud/sentence_translation.h"

using namespace ime_config_detail;

namespace
{
bool IsValidTomlBareKey(std::string_view key)
{
    return !key.empty() && std::all_of(key.begin(), key.end(),
                                       [](unsigned char ch) { return std::isalnum(ch) || ch == '_' || ch == '-'; });
}
} // namespace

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
        ApplyAiAssistantString("provider", sanitized.front().id);
        next_snapshot = CurrentConfigSnapshot();
    }
    PublishTranslationConfig(*next_snapshot);
    return true;
}

bool IsValidTranslationProvider(const std::string &provider)
{
    return provider == "ai";
}

namespace
{
std::mutex g_translation_snapshot_mutex;
std::shared_ptr<const TranslationConfig> g_translation_snapshot = std::make_shared<TranslationConfig>();
} // namespace

void ime_config_detail::PublishTranslationConfig(const ImeConfigSnapshot &snapshot_source)
{
    auto snapshot = std::make_shared<TranslationConfig>();
    snapshot->provider = "ai";
    snapshot->target_language = snapshot_source.translation_target_language;
    const AiAssistantConfig &ai = snapshot_source.ai_assistant;
    snapshot->ai = {ai.provider,
                    ai.endpoint,
                    ai.token,
                    ai.model,
                    ai.prompt_id,
                    SentenceTranslation::ResolveConfiguredPrompt(ai),
                    ai.connect_timeout_ms,
                    ai.request_timeout_ms};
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
    if (key == "provider")
    {
        if (!IsValidTranslationProvider(value))
            return false;
        if (!WriteConfiguredValue("translation", key, EscapeTomlBasicString(value)))
            return false;
        const auto snapshot = UpdateConfigSnapshot([&value](ImeConfigSnapshot &s) { s.translation_provider = value; });
        PublishTranslationConfig(*snapshot);
        return true;
    }
    if (key == "target_language")
    {
        if (!IsValidTranslationTargetLanguage(value))
            return false;
        if (!WriteConfiguredValue("translation", key, EscapeTomlBasicString(value)))
            return false;
        const auto snapshot =
            UpdateConfigSnapshot([&value](ImeConfigSnapshot &s) { s.translation_target_language = value; });
        PublishTranslationConfig(*snapshot);
        return true;
    }
    return false;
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
    if (key == "thinking" && !AiProviderUtils::IsValidThinkingLevel(value))
        return false;

    const auto current = CurrentConfigSnapshot();
    const AiAssistantConfig &ai = current->ai_assistant;

    if (key == "provider")
    {
        const std::string provider = AiProviderUtils::NormalizeProviderId(value);
        const auto registered =
            std::find_if(ai.providers.begin(), ai.providers.end(),
                         [&provider](const AiAssistant::AiProvider &entry) { return entry.id == provider; });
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
        const std::string id = AiProviderUtils::NormalizeProviderId(provider);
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
    PublishTranslationConfig(*CurrentConfigSnapshot());
    return true;
}

bool SetConfiguredAiAssistantInt(const std::string &key, int value)
{
    int clamped = 0;
    int AiAssistantConfig::*target = nullptr;
    if (key == "connect_timeout_ms")
    {
        clamped = (std::clamp)(value, 200, 30000);
        target = &AiAssistantConfig::connect_timeout_ms;
    }
    else if (key == "request_timeout_ms")
    {
        clamped = (std::clamp)(value, 1000, 120000);
        target = &AiAssistantConfig::request_timeout_ms;
    }
    if (!target || !WriteConfiguredValue("ai_assistant", key, std::to_string(clamped)))
        return false;

    const auto snapshot =
        UpdateConfigSnapshot([target, clamped](ImeConfigSnapshot &s) { s.ai_assistant.*target = clamped; });
    PublishTranslationConfig(*snapshot);
    return true;
}
