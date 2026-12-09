/// @file ImageGenerationService.cpp
/// @brief 调用图片生成接口并解析图片结果

#include <algorithm>
#include <format>
#include <stdexcept>
#include <string_view>

#include <infrastructure/SessionId.hpp>
#include <infrastructure/config/Config.hpp>
#include <infrastructure/logging/Logger.hpp>
#include <workflow/agent/llm/LlmClient.hpp>
#include <workflow/agent/llm/usage/ModelStatsStore.hpp>
#include <workflow/agent/tools/image/ImageGenerationService.hpp>

namespace insoulforge::ImageGenerationService {
    namespace {
        [[nodiscard]] auto isConfigured(const ImageGenerationConfig &config) -> bool {
            return !config.apiKey.empty() && !config.baseUrl.empty() && !config.path.empty() && !config.model.empty();
        }

        auto base64ImageCode(const std::string_view base64) -> std::optional<GeneratedImage> {
            auto image = Image::fromBase64(base64);
            if (!image) {
                return std::nullopt;
            }
            const auto encoded = image->base64();
            if (!encoded) {
                return std::nullopt;
            }
            const auto id = image->id();
            return GeneratedImage{
              .message = "[CQ:image,file=base64://" + *encoded + "]", .image = std::move(*image), .source = id};
        }

        auto escapeCqValue(const std::string &value) -> std::string {
            std::string escaped;
            escaped.reserve(value.size());
            for (const char ch: value) {
                switch (ch) {
                    case '&':
                        escaped += "&amp;";
                        break;
                    case '[':
                        escaped += "&#91;";
                        break;
                    case ']':
                        escaped += "&#93;";
                        break;
                    case ',':
                        escaped += "&#44;";
                        break;
                    default:
                        escaped += ch;
                        break;
                }
            }
            return escaped;
        }
    } // namespace

    auto hasConfiguredModel() -> bool {
        const auto configs = Config::instance().imageGenerationConfigs();
        return std::ranges::any_of(configs, [](const ImageGenerationConfig &cfg) -> bool { return isConfigured(cfg); });
    }

    auto imageCode(const json &response) -> std::optional<GeneratedImage> {
        const json &data = atOrNull(response, "data");
        if (!data.is_array() || data.empty() || !data[0].is_object()) {
            return std::nullopt;
        }

        const auto url = getStr(data[0], "url");
        if (url.starts_with("https://") || url.starts_with("http://")) {
            return GeneratedImage{.message = "[CQ:image,file=" + escapeCqValue(url) + "]", .source = url};
        }

        if (url.starts_with("data:image/")) {
            if (const auto marker = url.find(";base64,"); marker != std::string::npos) {
                return base64ImageCode(std::string_view(url).substr(marker + 8));
            }
        }

        if (!url.empty()) {
            if (const auto image = base64ImageCode(url)) {
                return image;
            }
        }

        const auto base64 = getStr(data[0], "b64_json");
        return base64ImageCode(base64);
    }

    auto generate(std::string prompt, std::string size, const SessionId sessionId,
      std::vector<std::string> referenceDataUrls) -> drogon::Task<GeneratedImage> {
        const auto configs = Config::instance().imageGenerationConfigs();
        bool anyConfigured = false;
        std::string lastError = "图片生成接口尚未配置完整";

        for (size_t index = 0; index < configs.size(); ++index) {
            const auto &config = configs[index];
            if (!isConfigured(config)) {
                continue;
            }
            anyConfigured = true;

            if (config.apiType != "openai" && config.apiType != "openrouter") {
                lastError = "不支持的图片生成接口类型: " + config.apiType;
                continue;
            }
            std::string path = config.path;
            json request = {{"model", config.model}, {"prompt", prompt}, {"size", size}};
            if (!referenceDataUrls.empty()) {
                const bool openai = config.apiType == "openai";
                if (openai) {
                    if (config.editPath.empty()) {
                        lastError = "OpenAI 图片编辑路径尚未配置";
                        continue;
                    }
                    path = config.editPath;
                }
                auto &references = request[openai ? "images" : "input_references"] = json::array();
                for (const auto &url: referenceDataUrls) {
                    if (openai) {
                        references.push_back({{"image_url", url}});
                    } else {
                        references.push_back({{"type", "image_url"}, {"image_url", {{"url", url}}}});
                    }
                }
            }

            // 响应可能包含数十 MB 的图片数据；调试记录只保留非图片字段。
            LLMApiConfig api = config;
            api.path = path;
            const auto response = co_await LlmClient::sendModelRequest("ImageGeneration", api, request, sessionId,
              false, {}, LlmClient::ModelSlot{.role = "imageGeneration", .index = index});
            if (!response) {
                ModelStatsStore::recordAttempt("imageGeneration", index, false);
                lastError = "图片生成接口请求失败: " + response.error().substr(0, 500);
                Logger::warn(sessionId, "ImageGeneration",
                  std::format("模型 #{} 请求失败，尝试下一候选模型: {}", index + 1, lastError));
                continue;
            }
            if ((*response)->getStatusCode() != drogon::k200OK) {
                ModelStatsStore::recordAttempt("imageGeneration", index, false);
                std::string detail;
                if (json errorBody; tryParseJson((*response)->body(), errorBody)) {
                    const auto &error = atOrNull(errorBody, "error");
                    detail = error.is_object() ? getStr(error, "message") : jsonToString(error);
                    if (detail.empty()) {
                        detail = getStr(errorBody, "message");
                    }
                }
                lastError = std::format("图片生成接口请求失败: HTTP {}{}",
                  static_cast<i32>((*response)->getStatusCode()), detail.empty() ? "" : ", " + detail.substr(0, 500));
                Logger::warn(sessionId, "ImageGeneration",
                  std::format("模型 #{} 返回错误，尝试下一候选模型: {}", index + 1, lastError));
                continue;
            }

            json result;
            if (!tryParseJson((*response)->body(), result)) {
                ModelStatsStore::recordAttempt("imageGeneration", index, false);
                lastError = "图片生成接口返回了无效 JSON";
                continue;
            }
            auto image = imageCode(result);
            if (!image) {
                ModelStatsStore::recordAttempt("imageGeneration", index, false);
                lastError = "图片生成接口未返回可发送的图片";
                continue;
            }
            auto cached = co_await Image::load(image->source);
            if (!cached) {
                ModelStatsStore::recordAttempt("imageGeneration", index, false);
                lastError = cached.error();
                continue;
            }
            auto encoded = cached->base64();
            if (!encoded) {
                ModelStatsStore::recordAttempt("imageGeneration", index, false);
                lastError = encoded.error();
                continue;
            }
            ModelStatsStore::recordAttempt("imageGeneration", index, true);
            image->message = "[CQ:image,file=base64://" + *encoded + "]";
            image->source = cached->id();
            image->image = std::move(*cached);
            co_return std::move(*image);
        }

        if (!anyConfigured) {
            throw std::runtime_error("图片生成接口尚未配置完整");
        }
        throw std::runtime_error(lastError);
    }
} // namespace insoulforge::ImageGenerationService
