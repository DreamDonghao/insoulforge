/// @file ModelTestService.cpp
/// @brief 使用草稿配置发起单次模型测试，不进入重试、用量和稳定性统计流程。
#include <chrono>
#include <cmath>
#include <format>

#include <infrastructure/CommonUtil.hpp>
#include <infrastructure/http/HttpUtil.hpp>
#include <workflow/agent/llm/JevClient.hpp>
#include <workflow/agent/llm/ModelTestService.hpp>
#include <workflow/agent/tools/image/ImageGenerationService.hpp>

namespace insoulforge::ModelTestService {
    namespace {
        // 64 × 64 纯色 RGB PNG，测试覆盖完整像素解码。
        constexpr std::string_view kTestPngDataUrl =
          "data:image/png;base64,"
          "iVBORw0KGgoAAAANSUhEUgAAAEAAAABACAIAAAAlC+aJAAAAeklEQVR4nO3PUQkAIBTAwJfKfAY0lCH8OITBAtxm7f"
          "N1wwUNaEEDWtCAFjSgBQ1oQQNa0IAWNKAFDWhBA1rQgBY0oAUNaEEDWtCAFjSgBQ1oQQNa0IAWNKAFDWhBA1rQgBY0"
          "oAUNaEEDWtCAFjSgBQ1oQQNa0IAWPHYB6+QhaXYW92IAAAAASUVORK5CYII=";
        auto buildSilentTestWav() -> std::string {
            constexpr u32 kSampleRate = 16000;
            constexpr u16 kChannels = 1;
            constexpr u16 kBitsPerSample = 16;
            constexpr u32 kDataBytes = kSampleRate * kChannels * (kBitsPerSample / 8) / 5; // 0.2s
            constexpr u32 kByteRate = kSampleRate * kChannels * (kBitsPerSample / 8);
            constexpr u16 kBlockAlign = kChannels * (kBitsPerSample / 8);

            std::string wav;
            wav.reserve(44 + kDataBytes);
            const auto appendLe32 = [&](const u32 value) -> void {
                for (int shift = 0; shift < 32; shift += 8) {
                    wav.push_back(static_cast<char>((value >> shift) & 0xFFU));
                }
            };
            const auto appendLe16 = [&](const u16 value) -> void {
                wav.push_back(static_cast<char>(value & 0xFFU));
                wav.push_back(static_cast<char>((value >> 8) & 0xFFU));
            };

            wav.append("RIFF");
            appendLe32(36 + kDataBytes);
            wav.append("WAVE");
            wav.append("fmt ");
            appendLe32(16);
            appendLe16(1);
            appendLe16(kChannels);
            appendLe32(kSampleRate);
            appendLe32(kByteRate);
            appendLe16(kBlockAlign);
            appendLe16(kBitsPerSample);
            wav.append("data");
            appendLe32(kDataBytes);
            wav.append(kDataBytes, '\0');
            return wav;
        }

        auto sendAudio(const LLMApiConfig api, std::optional<std::string> proxyUrl)
          -> drogon::Task<HttpUtil::TracedResponse> {
            HttpTraceEntry trace;
            trace.tag = "ModelTest:asr";
            trace.method = "POST";
            trace.url = HttpUtil::traceUrl(api.baseUrl, api.path, api.apiKey, proxyUrl);
            trace.requestBody = "[WAV 测试音频：16kHz 单声道 0.2s 静音]";
            auto wav = buildSilentTestWav();
            const auto [id, started] = HttpTrace::instance().begin(trace);
            trace.id = id;
            auto resp = co_await HttpUtil::uploadWav(
              api.baseUrl, api.path, std::move(wav), api.apiKey, api.timeoutSeconds, proxyUrl);
            trace.duration =
              std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
            trace.status = resp ? static_cast<i32>(resp->getStatusCode()) : 0;
            trace.responseBody = resp ? HttpUtil::redactCredentials(std::string(resp->body()), api.apiKey, proxyUrl)
                                      : "语音识别接口未返回 HTTP 响应";
            co_return HttpUtil::TracedResponse{std::move(resp), std::move(trace)};
        }
    } // namespace

    auto buildBody(const ModelTestRequest &request) -> json {
        if (request.role == "embedding") {
            return {{"model", request.api.model}, {"input", "connectivity test"}};
        }
        if (request.role == "imageGeneration") {
            return {{"model", request.api.model}, {"prompt", "a simple blue circle on white background"},
              {"size", "1024x1024"}};
        }
        if (request.role == "routerJev") {
            json criteria = request.actionCriteria.is_object() && request.actionCriteria.size() == 3
                              ? request.actionCriteria
                              : json{{"skip", "无需回复"}, {"reply", "需要回复"}, {"unclear", "无法确定"}};
            const std::string botName = Config::instance().botNameSnapshot();
            constexpr std::string_view kPlaceholder = "{botName}";
            for (auto &value: criteria) {
                if (!value.is_string()) {
                    continue;
                }
                auto &text = value.get_ref<std::string &>();
                size_t pos = 0;
                while ((pos = text.find(kPlaceholder, pos)) != std::string::npos) {
                    text.replace(pos, kPlaceholder.size(), botName);
                    pos += botName.size();
                }
            }
            json state = {{"chat_records", json::array()},
              {"new_messages", json::array({{{"message_id", "test"}, {"sender", "tester"}, {"text", "hello"}}})},
              {"sent_messages", json::array()},
              {"bot_silence", {{"spoke_in_window", false}, {"messages_since_last_speak", 1}}}};
            json questions = {
              {"action", {{"type", "choice"}, {"instructions", "判断群聊中的机器人接下来是否需要回复。"},
                           {"criteria", std::move(criteria)}}}};
            return {{"state", std::move(state)}, {"model", request.api.model}, {"questions", std::move(questions)}};
        }
        // 对话类角色（routerLlm / executor / executorThinking / memory / image）
        json messages;
        if (request.role == "image") {
            messages = json::array({{{"role", "user"},
              {"content", json::array({{{"type", "image_url"}, {"image_url", {{"url", std::string(kTestPngDataUrl)}}}},
                            {{"type", "text"}, {"text", "Reply with OK."}}})}}});
        } else {
            messages = json::array({{{"role", "system"}, {"content", "You are a helpful assistant."}},
              {{"role", "user"}, {"content", "Reply with OK."}}});
        }
        const auto sessionId = request.role == "executor" ? std::optional{SessionId::group("0")} : std::nullopt;
        return LlmClient::buildChatRequestBody(request.api, request.params, std::move(messages), {}, sessionId);
    }

    auto validateResponse(const std::string_view role, const drogon::HttpResponsePtr &response)
      -> std::expected<void, std::string> {
        if (role != "asr" && role != "embedding" && role != "routerJev" && role != "imageGeneration") {
            const auto parsed = LlmClient::validChatJson(response);
            if (!parsed) {
                return std::unexpected(parsed.error());
            }
            const auto &message = atOrNull((*parsed)["choices"][0], "message");
            const auto &content = atOrNull(message, "content");
            if (!content.is_string() || trim(content.get_ref<const std::string &>()).empty()) {
                return std::unexpected("模型响应缺少非空的 message.content 文本");
            }
            return {};
        }
        if (!response) {
            return std::unexpected("未收到 HTTP 响应");
        }
        if (response->getStatusCode() != drogon::k200OK) {
            return std::unexpected(
              std::format("模型 HTTP 请求失败: status={}", static_cast<i32>(response->getStatusCode())));
        }
        json parsed;
        if (!tryParseJson(response->body(), parsed)) {
            return std::unexpected("模型响应 JSON 解析失败");
        }
        if (role == "asr") {
            // 静音允许返回空文本。
            if (!atOrNull(parsed, "text").is_string()) {
                return std::unexpected("语音识别响应缺少 text 字符串");
            }
        } else if (role == "routerJev") {
            if (!JevClient::readChoice(parsed, "action", {"skip", "reply", "unclear"}) ||
                !JevClient::readConfidence(parsed, "action")) {
                return std::unexpected("Router Jev 响应缺少有效的 action.choice 或 confidence");
            }
        } else if (role == "imageGeneration") {
            if (!ImageGenerationService::imageCode(parsed)) {
                return std::unexpected("图片生成响应缺少可用图片数据");
            }
        } else if (!LlmClient::parseEmbedding(parsed)) {
            return std::unexpected("向量化响应缺少有效向量");
        }
        return {};
    }

    auto testModelRequest(ModelTestRequest request) -> drogon::Task<std::expected<ModelTestSuccess, ModelTestError>> {
        const auto &api = request.api;
        const auto proxyUrl = api.proxyEnabled ? std::optional{api.proxyUrl} : std::nullopt;
        HttpUtil::TracedResponse result;
        if (request.role == "asr") {
            result = co_await sendAudio(api, proxyUrl);
        } else {
            result = co_await HttpUtil::sendWithTrace("ModelTest:" + request.role, api.baseUrl, api.path, drogon::Post,
              buildBody(request), api.apiKey, api.timeoutSeconds, std::nullopt, request.role != "imageGeneration",
              proxyUrl);
        }
        auto &entry = result.trace;
        const auto duration = entry.duration.value_or(std::chrono::milliseconds{}).count();
        ModelTestTrace trace{.method = entry.method,
          .url = entry.url,
          .proxyUrl = HttpUtil::traceUrl(proxyUrl.value_or(""), "", api.apiKey, proxyUrl),
          .status = entry.status,
          .durationMs = duration,
          .requestBody = entry.requestBody,
          .responseBody = entry.responseBody};
        HttpTrace::instance().complete(std::move(entry));
        if (!result.response) {
            co_return std::unexpected(
              ModelTestError{.message = trace.responseBody, .durationMs = duration, .trace = std::move(trace)});
        }
        if (auto valid = validateResponse(request.role, result.response); !valid) {
            co_return std::unexpected(
              ModelTestError{.message = valid.error(), .durationMs = duration, .trace = std::move(trace)});
        }
        co_return ModelTestSuccess{.durationMs = duration, .trace = std::move(trace)};
    }
} // namespace insoulforge::ModelTestService
