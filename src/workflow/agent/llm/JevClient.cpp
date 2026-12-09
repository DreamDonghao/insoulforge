/// @file JevClient.cpp
/// @brief Router Jev（TypeSafe AI System One）客户端 - 实现

#include <algorithm>
#include <format>

#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/SessionId.hpp>
#include <infrastructure/config/Config.hpp>
#include <infrastructure/logging/Logger.hpp>
#include <workflow/agent/llm/JevClient.hpp>
#include <workflow/agent/llm/LlmClient.hpp>
#include <workflow/agent/llm/usage/ModelStatsStore.hpp>

namespace insoulforge::JevClient {
    namespace {
        /// @brief 日志中错误响应体的截断长度
        constexpr size_t kErrorBodyMaxChars = 500;

        [[nodiscard]] auto findAnswer(const json &response, const std::string &questionName) -> const json & {
            return atOrNull(atOrNull(response, "answers"), questionName.c_str());
        }
    } // namespace

    auto isConfigured(const LLMApiConfig &api) -> bool {
        return !api.baseUrl.empty() && !api.path.empty() && !api.model.empty() && !api.apiKey.empty();
    }

    auto requestSystemOne(LLMApiConfig api, json state, json questions, const std::optional<SessionId> sessionId,
      const std::optional<LlmClient::ModelSlot> slot) -> drogon::Task<std::expected<json, std::string>> {
        if (!isConfigured(api)) {
            Logger::warn(sessionId, "RouterJev", "未配置服务地址、请求路径、模型名或密钥，跳过请求");
            co_return std::unexpected("Router Jev 模型配置不完整");
        }

        json body{{"state", std::move(state)}, {"model", api.model}, {"questions", std::move(questions)}};

        const auto resp =
          co_await LlmClient::sendModelRequest("RouterJev", api, std::move(body), sessionId, true, {}, slot);
        if (!resp) {
            if (slot) {
                ModelStatsStore::recordAttempt(slot->role, slot->index, false);
            }
            Logger::warn(sessionId, "RouterJev", "网络异常");
            co_return std::unexpected(resp.error());
        }

        if ((*resp)->getStatusCode() != drogon::k200OK) {
            if (slot) {
                ModelStatsStore::recordAttempt(slot->role, slot->index, false);
            }
            const i32 status = static_cast<i32>((*resp)->getStatusCode());
            const std::string respBody = std::string((*resp)->getBody()).substr(0, kErrorBodyMaxChars);
            Logger::error(sessionId, "RouterJev", std::format("请求失败: status={} body={}", status, respBody));
            co_return std::unexpected(std::format("Router Jev HTTP 请求失败: status={}", status));
        }

        json parsed;
        if (!tryParseJson((*resp)->body(), parsed)) {
            if (slot) {
                ModelStatsStore::recordAttempt(slot->role, slot->index, false);
            }
            Logger::error(sessionId, "RouterJev", "响应 JSON 解析失败");
            co_return std::unexpected("Router Jev 响应 JSON 解析失败");
        }

        if (const json &answers = atOrNull(parsed, "answers"); !answers.is_object() || answers.empty()) {
            if (slot) {
                ModelStatsStore::recordAttempt(slot->role, slot->index, false);
            }
            Logger::error(sessionId, "RouterJev", "响应缺少 answers 或为空对象");
            co_return std::unexpected("Router Jev 响应缺少非空 answers 对象");
        }

        // Jev 与聊天模型的用量字段不同，只转换记账所需的字段。
        const i32 inputTokens = getInt(atOrNull(parsed, "usage"), "input_tokens");
        const i32 outputTokens = getInt(atOrNull(parsed, "usage"), "output_tokens");
        const json usageForAccounting = {{"usage", {{"prompt_tokens", inputTokens}, {"completion_tokens", outputTokens},
                                                     {"total_tokens", inputTokens + outputTokens}}}};
        LlmClient::logUsage(usageForAccounting, getStr(parsed, "model", api.model), "routerJev", sessionId);
        if (slot) {
            ModelStatsStore::recordAttempt(slot->role, slot->index, true);
        }

        co_return parsed;
    }

    auto readChoice(const json &response, const std::string &questionName,
      const std::vector<std::string_view> &validLabels) -> std::optional<std::string> {
        const json &answer = findAnswer(response, questionName);
        const json &choiceValue = atOrNull(answer, "choice");
        if (!choiceValue.is_string()) {
            return std::nullopt;
        }
        auto label = choiceValue.get<std::string>();
        const bool isValid =
          std::ranges::any_of(validLabels, [&label](const std::string_view valid) -> bool { return valid == label; });
        if (!isValid) {
            return std::nullopt;
        }
        return label;
    }

    auto readConfidence(const json &response, const std::string &questionName) -> std::optional<double> {
        const json &answer = findAnswer(response, questionName);
        const json &confidenceValue = atOrNull(answer, "confidence");
        if (!confidenceValue.is_number()) {
            return std::nullopt;
        }
        const f64 confidence = confidenceValue.get<double>();
        if (!std::isfinite(confidence) || confidence < 0.0 || confidence > 1.0) {
            return std::nullopt;
        }
        return confidence;
    }
} // namespace insoulforge::JevClient
