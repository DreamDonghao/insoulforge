/// @file ModelDiscovery.cpp
/// @brief 获取 OpenAI 兼容接口的模型列表。
#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <unordered_set>

#include <infrastructure/CommonUtil.hpp>
#include <infrastructure/http/HttpUtil.hpp>
#include <workflow/agent/llm/ModelDiscovery.hpp>

namespace insoulforge::ModelDiscovery {
    namespace {
        constexpr f64 kFetchModelsTimeoutSeconds = 15.0;
        auto baseUrlHasNonRootPath(const std::string_view url) -> bool {
            const auto schemeEnd = url.find("://");
            if (schemeEnd == std::string_view::npos) {
                return false;
            }
            const auto pathStart = url.find('/', schemeEnd + 3);
            if (pathStart == std::string_view::npos) {
                return false;
            }
            auto pathPart = url.substr(pathStart);
            while (!pathPart.empty() && pathPart.back() == '/') {
                pathPart.remove_suffix(1);
            }
            return !pathPart.empty();
        }

        auto deriveModelsPath(std::string rawPath) -> std::string {
            if (const auto end = rawPath.find_first_of("?#"); end != std::string::npos) {
                rawPath.erase(end);
            }
            auto normalized = trim(std::move(rawPath));
            if (normalized.empty()) {
                return "/models";
            }
            if (normalized.front() != '/') {
                normalized.insert(normalized.begin(), '/');
            }
            while (normalized.size() > 1 && normalized.back() == '/') {
                normalized.pop_back();
            }
            if (normalized.ends_with("/models")) {
                return normalized;
            }
            constexpr std::array<std::string_view, 8> kKnownSuffixes{
              "/chat/completions",
              "/embeddings",
              "/images/generations",
              "/images/edits",
              "/images",
              "/responses",
              "/completions",
              "/decisions",
            };
            for (const auto suffix: kKnownSuffixes) {
                if (normalized.ends_with(suffix)) {
                    return normalized.substr(0, normalized.size() - suffix.size()) + "/models";
                }
            }
            return "/models";
        }

        auto caseInsensitiveLess(const std::string_view left, const std::string_view right) -> bool {
            const auto minLen = std::min(left.size(), right.size());
            for (size_t index = 0; index < minLen; ++index) {
                const auto a = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(left[index])));
                const auto b = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(right[index])));
                if (a != b) {
                    return a < b;
                }
            }
            if (left.size() != right.size()) {
                return left.size() < right.size();
            }
            return left < right;
        }

        auto formatModelsHttpError(const i32 status) -> std::string {
            switch (status) {
                case 401:
                    return "上游接口认证失败（HTTP 401），请检查 API 密钥，或该接口不支持获取模型列表（可手动填写）";
                case 403:
                    return "无权访问模型列表（HTTP 403），请检查 API "
                           "密钥权限，或该接口不支持获取模型列表（可手动填写）";
                case 404:
                    return "接口不支持获取模型列表（HTTP 404），请检查接口地址或手动填写模型名称";
                case 429:
                    return "上游接口请求过于频繁（HTTP 429），请稍后重试";
                default:
                    return std::format("上游接口返回 HTTP {}", status);
            }
        }

        auto parseModelList(const drogon::HttpResponsePtr &resp)
          -> std::expected<std::vector<std::string>, std::string> {
            if (!resp) {
                return std::unexpected("未收到上游接口响应");
            }
            const auto status = static_cast<i32>(resp->getStatusCode());
            if (status != static_cast<i32>(drogon::k200OK)) {
                return std::unexpected(formatModelsHttpError(status));
            }
            json parsed;
            if (!tryParseJson(resp->body(), parsed)) {
                return std::unexpected("上游接口返回的不是有效的 JSON，请检查接口地址");
            }
            const json *entries = nullptr;
            if (parsed.is_object()) {
                if (parsed.contains("data") && parsed.at("data").is_array()) {
                    entries = &parsed.at("data");
                } else if (parsed.contains("models") && parsed.at("models").is_array()) {
                    entries = &parsed.at("models");
                } else {
                    return std::unexpected("上游接口响应格式无法识别（缺少 data 或 models 列表）");
                }
            } else if (parsed.is_array()) {
                entries = &parsed;
            } else {
                return std::unexpected("上游接口响应格式无法识别");
            }

            auto seen = std::unordered_set<std::string>{};
            auto models = std::vector<std::string>{};
            models.reserve(entries->size());
            for (const auto &entry: *entries) {
                std::string modelId;
                if (entry.is_string()) {
                    modelId = trim(entry.get<std::string>());
                } else if (entry.is_object()) {
                    modelId = trim(getStr(entry, "id"));
                    if (modelId.empty()) {
                        modelId = trim(getStr(entry, "name"));
                    }
                }
                if (!modelId.empty() && seen.insert(modelId).second) {
                    models.push_back(std::move(modelId));
                }
            }
            std::ranges::sort(models, caseInsensitiveLess);
            return models;
        }

    } // namespace
    auto fetchModels(LLMApiConfig api) -> drogon::Task<std::expected<std::vector<std::string>, std::string>> {
        api.baseUrl = trim(api.baseUrl);
        api.path = trim(api.path);
        api.apiKey = trim(api.apiKey);
        api.proxyUrl = trim(api.proxyUrl);

        if (!HttpUtil::isValidHttpBaseUrl(api.baseUrl)) {
            co_return std::unexpected("请输入有效的 HTTP 或 HTTPS 接口地址");
        }

        const auto modelsPath = deriveModelsPath(api.path);
        const auto proxyUrl = api.proxyEnabled ? std::optional{api.proxyUrl} : std::nullopt;
        const auto canFallbackToV1 = !baseUrlHasNonRootPath(api.baseUrl) && modelsPath == "/models";

        auto response = co_await HttpUtil::send("LLMModels", api.baseUrl, modelsPath, drogon::Get, json(nullptr),
          api.apiKey, kFetchModelsTimeoutSeconds, std::nullopt, false, proxyUrl);
        if (!response) {
            co_return std::unexpected(response.error());
        }

        const auto status = static_cast<i32>((*response)->getStatusCode());
        if ((status == 401 || status == 404 || status == 405) && canFallbackToV1) {
            auto fallback = co_await HttpUtil::send("LLMModels", api.baseUrl, "/v1/models", drogon::Get, json(nullptr),
              api.apiKey, kFetchModelsTimeoutSeconds, std::nullopt, false, proxyUrl);
            if (fallback && (status != 401 || (*fallback)->getStatusCode() == drogon::k200OK)) {
                response = std::move(fallback);
            }
        }

        co_return parseModelList(*response);
    }

} // namespace insoulforge::ModelDiscovery
