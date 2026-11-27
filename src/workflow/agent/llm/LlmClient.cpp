/// @file LlmClient.cpp
/// @brief API 客户端 - 实现

#include <format>
#include <optional>

#include <admin/events/WebSocketManager.hpp>
#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/SessionId.hpp>
#include <infrastructure/config/Config.hpp>
#include <infrastructure/http/HttpUtil.hpp>
#include <infrastructure/logging/Logger.hpp>
#include <workflow/agent/llm/LlmClient.hpp>
#include <workflow/agent/llm/usage/UsageStore.hpp>

namespace insoulforge {
    namespace {
        /// @brief 日志中错误响应体的截断长度
        constexpr size_t kErrorBodyMaxChars = 500;

        /// @brief 是否为可重试的临时性 HTTP 状态码
        auto isRetryableStatus(const i32 status) -> bool { return status == 503 || status == 429 || status == 500; }

        /// @brief 通用 API 请求函数
        auto requestStr(json messages, const LLMApiConfig api, const LLMModelParams params, const std::string role,
          const std::optional<SessionId> sessionId, const std::shared_ptr<LlmClient::MaintenanceRequestControl> control)
          -> drogon::Task<std::expected<std::string, std::string>> {
            if (control && control->isCancelled()) {
                co_return std::unexpected("模型请求已取消");
            }
            if (!LlmClient::isConfigured(api)) {
                if (sessionId) {
                    Logger::warn(*sessionId, "LLM", std::format("未配置服务地址、请求路径或模型名，跳过请求"));
                } else {
                    Logger::warn(std::nullopt, "LLM", std::format("未配置服务地址、请求路径或模型名，跳过请求"));
                }
                co_return std::unexpected("维护模型配置不完整");
            }
            json body = LlmClient::buildChatRequestBody(api, params, std::move(messages));
            const auto resp =
              co_await LlmClient::sendModelRequest("LLM", api, std::move(body), sessionId, true, control);
            if (control && control->isCancelled()) {
                co_return std::unexpected("模型请求已取消");
            }
            if (!resp) {
                co_return std::unexpected(resp.error());
            }

            const auto respJson = LlmClient::validChatJson(*resp);
            if (!respJson) {
                if (sessionId) {
                    Logger::error(*sessionId, "LLM",
                      std::format("请求出错: status={}", static_cast<i32>((*resp)->getStatusCode())));
                } else {
                    Logger::error(std::nullopt, "LLM",
                      std::format("请求出错: status={}", static_cast<i32>((*resp)->getStatusCode())));
                }
                co_return std::unexpected(respJson.error());
            }

            if (control) {
                if (!control->recordUsage(*respJson, api.model, role, sessionId)) {
                    co_return std::unexpected("模型请求已取消");
                }
            } else {
                LlmClient::logUsage(*respJson, api.model, role, sessionId);
            }

            // validChatJson 已校验 choices 为非空数组
            const json &message = atOrNull((*respJson)["choices"][0], "message");
            co_return jsonToString(atOrNull(message, "content"));
        }
    } // namespace

    namespace LlmClient {
        void MaintenanceRequestControl::cancel() {
            std::lock_guard lock(m_mutex);
            m_cancelled = true;
        }

        auto MaintenanceRequestControl::isCancelled() const -> bool {
            std::lock_guard lock(m_mutex);
            return m_cancelled;
        }

        auto MaintenanceRequestControl::recordUsage(const json &response, const std::string &model,
          const std::string &role, const std::optional<SessionId> sessionId) -> bool {
            std::lock_guard lock(m_mutex);
            if (m_cancelled) {
                return false;
            }
            logUsage(response, model, role, sessionId);
            return true;
        }

        auto isConfigured(const LLMApiConfig &api) -> bool {
            return !api.baseUrl.empty() && !api.path.empty() && !api.model.empty();
        }

        auto buildChatRequestBody(const LLMApiConfig &api, const LLMModelParams &params, json messages, json tools,
          const std::optional<SessionId> sessionId) -> json {
            json body;
            body["model"] = api.model;
            if (params.promptCacheKeyEnabled && sessionId) {
                body["prompt_cache_key"] = "insoulforge:executor:" + sessionId->toString();
            }
            if (params.sessionMarkerEnabled && sessionId) {
                const bool hasLeadingSystem = !messages.empty() && getStr(messages.front(), "role") == "system";
                messages.insert(messages.begin() + (hasLeadingSystem ? 1 : 0),
                  json{{"role", "user"}, {"content", "insoulforge:executor:" + sessionId->toString()}});
            }
            body["messages"] = std::move(messages);
            if (!tools.is_null()) {
                body["tools"] = std::move(tools);
            }
            body["temperature"] = params.temperature;
            body["max_tokens"] = params.maxTokens;
            body["top_p"] = params.topP;
            if (!api.reasoningEffort.empty()) {
                body["reasoning_effort"] = api.reasoningEffort;
            }
            return body;
        }

        auto validChatJson(const drogon::HttpResponsePtr &resp) -> std::expected<json, std::string> {
            if (!resp) {
                return std::unexpected("模型未返回 HTTP 响应");
            }
            if (resp->getStatusCode() != drogon::k200OK) {
                return std::unexpected(
                  std::format("模型 HTTP 请求失败: status={}", static_cast<i32>(resp->getStatusCode())));
            }
            json parsed;
            if (!tryParseJson(resp->body(), parsed)) {
                return std::unexpected("模型响应 JSON 解析失败");
            }
            // choices 必须为非空数组（调用方直接按 [choices][0] 取 message）
            if (const json &choices = atOrNull(parsed, "choices"); !choices.is_array() || choices.empty()) {
                return std::unexpected("模型响应缺少非空 choices 数组");
            }
            return parsed;
        }

        auto sendModelRequest(std::string label, LLMApiConfig api, json body, const std::optional<SessionId> sessionId,
          const bool traceResponse, std::shared_ptr<MaintenanceRequestControl> control)
          -> drogon::Task<std::expected<drogon::HttpResponsePtr, std::string>> {
            const auto proxyUrl = api.proxyEnabled ? std::optional{api.proxyUrl} : std::nullopt;
            for (i32 attempt = 0;; ++attempt) {
                if (control && control->isCancelled()) {
                    co_return std::unexpected("模型请求已取消");
                }
                auto response = co_await HttpUtil::send(label, api.baseUrl, api.path, drogon::Post, body, api.apiKey,
                  api.timeoutSeconds, sessionId, traceResponse, proxyUrl);
                if (control && control->isCancelled()) {
                    co_return std::unexpected("模型请求已取消");
                }
                if (attempt >= api.maxRetries ||
                    (response && !isRetryableStatus(static_cast<i32>((*response)->getStatusCode())))) {
                    co_return response;
                }
                Logger::warn(sessionId, label, std::format("请求失败，第 {}/{} 次重试", attempt + 1, api.maxRetries));
                co_await drogon::sleepCoro(drogon::app().getLoop(), std::chrono::seconds{1});
            }
        }

        auto requestChat(std::string label, std::string usageRole, LLMApiConfig apiConfig, LLMModelParams params,
          json messages, json tools, const std::optional<SessionId> sessionId)
          -> drogon::Task<std::expected<json, std::string>> {
            if (!isConfigured(apiConfig)) {
                Logger::warn(sessionId, label, "未配置服务地址、请求路径或模型名，跳过请求");
                co_return std::unexpected("聊天模型配置不完整");
            }
            const json body = buildChatRequestBody(apiConfig, params, std::move(messages), std::move(tools),
              usageRole == "executor" || usageRole == "executorFallback" ? sessionId : std::nullopt);
            const auto resp = co_await sendModelRequest(label, apiConfig, body, sessionId);
            if (!resp) {
                Logger::warn(sessionId, label, "网络异常");
                co_return std::unexpected(resp.error());
            }
            const auto respJson = validChatJson(*resp);
            if (respJson) {
                logUsage(*respJson, apiConfig.model, usageRole, sessionId);
                co_return respJson;
            }
            Logger::error(sessionId, label,
              std::format("请求失败: status={} body={}", static_cast<i32>((*resp)->getStatusCode()),
                std::string((*resp)->getBody()).substr(0, kErrorBodyMaxChars)));
            co_return std::unexpected(respJson.error());
        }
    } // namespace LlmClient

    auto LlmClient::requestMaintenance(json messages, const std::optional<SessionId> sessionId, std::string usageRole,
      const std::optional<i32> maxTokens, std::shared_ptr<MaintenanceRequestControl> control)
      -> drogon::Task<std::expected<std::string, std::string>> {
        const auto &config = Config::instance();
        auto params = config.memoryParams;
        if (maxTokens) {
            params.maxTokens = *maxTokens;
        }
        co_return co_await requestStr(
          std::move(messages), config.memory, params, std::move(usageRole), sessionId, std::move(control));
    }

    auto LlmClient::requestEmbedding(std::string text, const std::optional<SessionId> sessionId)
      -> drogon::Task<std::expected<std::vector<f32>, std::string>> {
        const auto config = Config::instance().embedding;
        if (!isConfigured(config)) {
            Logger::debug(std::nullopt, "LLM", std::format("Embedding 未配置，跳过向量化"));
            co_return std::unexpected("Embedding 模型配置不完整");
        }

        json body;
        body["model"] = config.model;
        body["input"].push_back(std::move(text));

        const auto resp = co_await LlmClient::sendModelRequest("Embedding", config, std::move(body), sessionId);
        if (!resp) {
            co_return std::unexpected(resp.error());
        }

        json respJson;
        const bool requestOk = (*resp)->getStatusCode() == drogon::k200OK && tryParseJson((*resp)->body(), respJson);
        const json &data = atOrNull(respJson, "data");
        if (!requestOk || !data.is_array() || data.empty()) {
            if (sessionId) {
                Logger::error(*sessionId, "Embedding",
                  std::format("请求出错: status={}", static_cast<i32>((*resp)->getStatusCode())));
            } else {
                Logger::error(std::nullopt, "Embedding",
                  std::format("请求出错: status={}", static_cast<i32>((*resp)->getStatusCode())));
            }
            co_return std::unexpected(
              std::format("Embedding 模型响应无效: status={}", static_cast<i32>((*resp)->getStatusCode())));
        }

        logUsage(respJson, config.model, "embedding", sessionId);

        std::vector<f32> embedding;
        for (const auto &value: atOrNull(data[0], "embedding")) {
            embedding.push_back(static_cast<f32>(jsonToDouble(value)));
        }
        if (embedding.empty()) {
            co_return std::unexpected("Embedding 模型响应缺少向量");
        }
        co_return embedding;
    }

    void LlmClient::logUsage(const json &responseJson, const std::string &model, const std::string &role,
      const std::optional<SessionId> sessionId) {
        if (!responseJson.contains("usage")) {
            return;
        }
        const json &usage = responseJson["usage"];
        i32 promptTokens = getInt(usage, "prompt_tokens");
        i32 completionTokens = getInt(usage, "completion_tokens");
        i32 totalTokens = getInt(usage, "total_tokens");

        i32 cachedTokens = 0;
        // OpenAI-compatible: prompt_tokens_details.cached_tokens（0 命中也是有效数据，不能当作缺失）
        if (usage.contains("prompt_tokens_details")) {
            const json &details = usage["prompt_tokens_details"];
            cachedTokens = getInt(details, "cached_tokens");
        } else {
            // 部分网关用 prompt_cache_hit_tokens / prompt_cache_miss_tokens 表达
            const i32 hitTokens = getInt(usage, "prompt_cache_hit_tokens");
            const i32 missTokens = getInt(usage, "prompt_cache_miss_tokens");
            cachedTokens = hitTokens;
            if (promptTokens == 0) {
                promptTokens = hitTokens + missTokens;
            }
        }

        const auto logSessionId = sessionId;
        if (promptTokens > 0) {
            f32 hitRate = static_cast<f32>(cachedTokens) / static_cast<f32>(promptTokens) * 100.0f;
            Logger::info(logSessionId, "Usage",
              std::format("role={} | model={} | prompt={} | completion={} | total={} | cached={} | hit_rate={:.1f}%",
                role, model, promptTokens, completionTokens, totalTokens, cachedTokens, hitRate));
        } else if (totalTokens > 0) {
            // 网关偶尔不返回 prompt 分解，用 total - completion 兜底，避免用量统计缺 prompt 数据
            promptTokens = std::max(0, totalTokens - completionTokens);
            const auto usageText = dumpJson(usage, false);
            Logger::info(logSessionId, "Usage",
              std::format("role={} | model={} | prompt={} (no breakdown) | completion={} | total={} | cached=N/A | "
                          "hit_rate=N/A | usage={}",
                role, model, promptTokens, completionTokens, totalTokens, usageText));
        }

        UsageStore::addUsageRecord(role, model, promptTokens, completionTokens, totalTokens, cachedTokens);

        json evt;
        evt["role"] = role;
        evt["model"] = model;
        if (sessionId.has_value()) {
            evt["sessionId"] = *sessionId;
        }
        WebSocketManager::instance().broadcastEvent("usage_updated", evt);
    }
} // namespace insoulforge
