#pragma once

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ApiCredentialTest
{
struct Request
{
    std::string service;
    std::unordered_map<std::string, std::string> config;
};

struct Result
{
    bool ok = false;
    std::string message;
};

struct ModelListResult
{
    bool ok = false;
    std::string message;
    std::vector<std::string> models;
};

Result Run(const Request &request, std::function<bool()> is_cancelled = {});
ModelListResult FetchModels(const Request &request, std::function<bool()> is_cancelled = {});
} // namespace ApiCredentialTest
