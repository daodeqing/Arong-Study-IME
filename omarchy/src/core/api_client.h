#pragma once

#include "core/config.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace arong_study {

struct ModelListResult {
    bool ok = false;
    long http_code = 0;
    long long latency_ms = 0;
    std::string endpoint;
    std::vector<std::string> models;
    std::string error;
    bool cancelled = false;
};

struct ApiConnectionResult {
    bool ok = false;
    long http_code = 0;
    long long latency_ms = 0;
    std::string endpoint;
    std::string model;
    std::string sample;
    std::string error;
    bool cancelled = false;
};

void EnsureCurlGlobalInit();

std::vector<std::string> ParseModelListJson(std::string_view response_body);
std::string ExtractApiErrorMessage(long http_code, std::string_view response_body);

ModelListResult FetchModels(const Config &config, const std::function<bool()> &is_cancelled = {});
ApiConnectionResult TestChatConnection(const Config &config, const std::function<bool()> &is_cancelled = {});

} // namespace arong_study
