/// @file HttpUtil.cpp
/// @brief HTTP 请求工具 - 实现

#include <algorithm>
#include <chrono>
#include <format>

#include <drogon/UploadFile.h>

#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/SessionId.hpp>
#include <infrastructure/http/HttpTrace.hpp>
#include <infrastructure/http/HttpUtil.hpp>
#include <infrastructure/logging/Logger.hpp>

namespace insoulforge::HttpUtil {
    namespace {
        constexpr size_t kBodyLogMax = 400; // 日志中请求体截断长度
        constexpr std::string_view kImageOmitted = "[图片数据已省略]";

        auto methodName(const drogon::HttpMethod m) -> const char * {
            switch (m) {
                case drogon::Get:
                    return "GET";
                case drogon::Post:
                    return "POST";
                case drogon::Put:
                    return "PUT";
                case drogon::Delete:
                    return "DELETE";
                case drogon::Options:
                    return "OPTIONS";
                case drogon::Patch:
                    return "PATCH";
                case drogon::Head:
                    return "HEAD";
                default:
                    return "?";
            }
        }

        auto truncate(std::string s, const size_t max) -> std::string {
            if (s.size() <= max) {
                return s;
            }
            return s.substr(0, max) + "…(截断)";
        }

        /// @brief 将带路径前缀的 Base URL 拆为 Drogon 所需的主机地址和完整请求路径。
        /// @details HttpClient::newHttpClient() 不接受路径；例如将
        ///          https://api.example.com/v1 与 /chat/completions 转为
        ///          https://api.example.com 和 /v1/chat/completions。
        void normalizeTarget(std::string &baseUrl, std::string &path) {
            if (!path.empty() && path.front() != '/') {
                path.insert(path.begin(), '/');
            }
            const size_t schemeEnd = baseUrl.find("://");
            if (schemeEnd == std::string::npos) {
                return;
            }

            const size_t prefixStart = baseUrl.find('/', schemeEnd + 3);
            if (prefixStart == std::string::npos) {
                return;
            }

            std::string prefix = baseUrl.substr(prefixStart);
            baseUrl.erase(prefixStart);
            if (path.empty()) {
                path = std::move(prefix);
                return;
            }
            while (prefix.size() > 1 && prefix.back() == '/') {
                prefix.pop_back();
            }
            if (prefix != "/") {
                path = std::move(prefix) + path;
            }
        }

        auto makeClient(const std::string &baseUrl, const std::optional<std::string> &proxyUrl)
          -> drogon::HttpClientPtr {
            if (proxyUrl) {
                return drogon::HttpClient::newHttpClientWithProxy(baseUrl, *proxyUrl);
            }
            return drogon::HttpClient::newHttpClient(baseUrl);
        }
    } // namespace

    auto isValidHttpBaseUrl(const std::string_view url) -> bool {
        if ((!url.starts_with("https://") && !url.starts_with("http://")) ||
            url.find_first_of(" \t\r\n") != std::string_view::npos) {
            return false;
        }
        const auto start = url.find("://") + 3;
        const auto authority = url.substr(start, url.find_first_of("/?#", start) - start);
        return !authority.empty() && !authority.starts_with(':') && !authority.contains('@');
    }

    auto displayUrl(std::string url) -> std::string {
        if (const auto query = url.find_first_of("?#"); query != std::string::npos) {
            url.erase(query);
        }
        const auto scheme = url.find("://");
        const auto start = scheme == std::string::npos ? 0 : scheme + 3;
        const auto end = url.find('/', start);
        if (const auto at = url.rfind('@', end); at != std::string::npos && at >= start) {
            url.erase(start, at - start + 1);
        }
        return url;
    }

    auto traceUrl(std::string baseUrl, std::string path, const std::string_view bearerToken,
      const std::optional<std::string> &proxyUrl) -> std::string {
        normalizeTarget(baseUrl, path);
        return redactCredentials(displayUrl(baseUrl + path), bearerToken, proxyUrl);
    }

    auto redactCredentials(
      std::string text, const std::string_view bearerToken, const std::optional<std::string> &proxyUrl) -> std::string {
        std::string_view userInfo;
        std::string_view password;
        if (proxyUrl && proxyUrl->contains('@')) {
            const auto start = proxyUrl->find("://");
            const auto credentials = std::string_view(*proxyUrl).substr(start == std::string::npos ? 0 : start + 3);
            userInfo = credentials.substr(0, credentials.rfind('@'));
            if (const auto colon = userInfo.find(':'); colon != std::string_view::npos) {
                password = userInfo.substr(colon + 1);
            }
        }
        const auto secrets = {userInfo, password, bearerToken};
        const auto mayContainSecret = [&](const std::string_view secret) {
            return !secret.empty() &&
                   (text.contains(secret) || secret.find_first_of("\\\"/") != std::string_view::npos ||
                     text.contains("\\u"));
        };
        if (!std::ranges::any_of(secrets, mayContainSecret)) {
            return text;
        }
        const auto hide = [&](std::string &value) {
            constexpr std::string_view mask = "[已隐藏]";
            for (const auto secret: secrets) {
                if (secret.empty()) {
                    continue;
                }
                size_t pos = 0;
                while ((pos = value.find(secret, pos)) != std::string::npos) {
                    value.replace(pos, secret.size(), mask);
                    pos += mask.size();
                }
            }
        };
        // 只替换 JSON 字符串值，避免短密钥破坏字段名、数字或布尔值。
        json parsed;
        if (tryParseJson(text, parsed)) {
            const auto visit = [&](const auto &self, json &value) -> void {
                if (value.is_string()) {
                    hide(value.get_ref<std::string &>());
                } else if (value.is_structured()) {
                    for (auto &child: value) {
                        self(self, child);
                    }
                }
            };
            visit(visit, parsed);
            return dumpJson(parsed);
        }
        hide(text);
        return text;
    }

    auto redactImagePayloads(const json &value) -> json {
        if (value.is_object()) {
            auto result = json::object();
            for (const auto &[key, item]: value.items()) {
                if ((key == "b64_json" || key == "base64") && item.is_string()) {
                    result[key] = std::string(kImageOmitted);
                } else {
                    result[key] = redactImagePayloads(item);
                }
            }
            return result;
        }
        if (value.is_array()) {
            auto result = json::array();
            for (const auto &item: value) {
                result.push_back(redactImagePayloads(item));
            }
            return result;
        }
        if (value.is_string()) {
            if (const auto &content = value.get_ref<const std::string &>();
              content.find(";base64,") != std::string::npos || content.starts_with("base64://") ||
              (content.size() > 1024 && content.size() % 4 == 0 &&
                content.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") ==
                  std::string::npos)) {
                return std::string(kImageOmitted);
            }
        }
        return value;
    }

    auto send(const std::string_view tag, std::string baseUrl, std::string path, const drogon::HttpMethod method,
      json body, std::string bearerToken, const f64 timeout, std::optional<SessionId> sessionId,
      const bool traceResponse, std::optional<std::string> proxyUrl)
      -> drogon::Task<std::expected<drogon::HttpResponsePtr, std::string>> {
        auto result = co_await sendWithTrace(std::string(tag), std::move(baseUrl), std::move(path), method,
          std::move(body), std::move(bearerToken), timeout, sessionId, traceResponse, std::move(proxyUrl));
        const auto error = result.response ? std::string{} : result.trace.responseBody;
        auto &entry = result.trace;
        HttpTrace::instance().complete(std::move(entry));
        if (!result.response) {
            co_return std::unexpected(error);
        }
        co_return std::move(result.response);
    }

    auto sendWithTrace(std::string tag, std::string baseUrl, std::string path, const drogon::HttpMethod method,
      json body, std::string bearerToken, const f64 timeout, const std::optional<SessionId> sessionId,
      const bool traceResponse, std::optional<std::string> proxyUrl) -> drogon::Task<TracedResponse> {
        const auto redact = [&](std::string text) { return redactCredentials(std::move(text), bearerToken, proxyUrl); };
        normalizeTarget(baseUrl, path);
        // 实际请求保留原始 JSON；调试快照省略图片数据并隐藏已知凭据。
        auto bodyText = body.is_null() ? std::string{} : dumpJson(body);
        const bool containsImageData = body.contains("base64") || bodyText.find(";base64,") != std::string::npos ||
                                       bodyText.find("base64://") != std::string::npos;
        auto traceBodyText = redact(containsImageData ? dumpJson(redactImagePayloads(body)) : bodyText);
        const auto bodyLog = truncate(traceBodyText, kBodyLogMax);

        HttpTraceEntry trace;
        trace.tag = tag;
        trace.method = methodName(method);
        trace.url = traceUrl(baseUrl, path, bearerToken, proxyUrl);
        trace.sessionId = sessionId;
        trace.requestBody = std::move(traceBodyText);

        drogon::HttpClientPtr client;
        try {
            client = makeClient(baseUrl, proxyUrl);
        } catch (const std::exception &e) {
            trace.responseBody = redact(e.what());
            Logger::error(sessionId, tag,
              std::format(
                "HTTP 创建客户端失败: {} ({} {}) body={}", trace.responseBody, trace.method, trace.url, bodyLog));
            co_return TracedResponse{nullptr, std::move(trace)};
        }

        const auto req = drogon::HttpRequest::newHttpRequest();
        req->setMethod(method);
        req->setPath(path);
        if (!bodyText.empty()) {
            req->setContentTypeCode(drogon::CT_APPLICATION_JSON);
            req->setBody(bodyText);
        }
        if (!bearerToken.empty()) {
            req->addHeader("Authorization", "Bearer " + bearerToken);
        }
        drogon::HttpResponsePtr resp;
        const auto [id, started] = HttpTrace::instance().begin(trace);
        trace.id = id;
        const auto requestDuration = [&] {
            const auto elapsed = std::chrono::steady_clock::now() - started;
            return std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
        };
        try {
            resp = co_await client->sendRequestCoro(req, timeout);
            trace.duration = requestDuration();
        } catch (const std::exception &e) {
            trace.duration = requestDuration();
            trace.responseBody = redact(e.what());
            Logger::error(sessionId, tag,
              std::format("HTTP 请求异常: {} ({} {}) body={}", trace.responseBody, trace.method, trace.url, bodyLog));
            co_return TracedResponse{nullptr, std::move(trace)};
        }
        if (!resp) {
            trace.responseBody = "未收到 HTTP 响应";
            co_return TracedResponse{nullptr, std::move(trace)};
        }
        trace.status = static_cast<i32>(resp->getStatusCode());
        if (resp->getStatusCode() >= drogon::k400BadRequest) {
            Logger::warn(
              sessionId, tag, std::format("HTTP 响应异常: status={} ({} {})", trace.status, trace.method, trace.url));
        }
        if (traceResponse) {
            trace.responseBody = redact(std::string{resp->body()});
        } else {
            json responseJson;
            trace.responseBody = tryParseJson(resp->body(), responseJson)
                                   ? redact(dumpJson(redactImagePayloads(responseJson)))
                                   : "[非 JSON 响应已省略]";
        }
        co_return TracedResponse{std::move(resp), std::move(trace)};
    }

    auto uploadWav(std::string baseUrl, std::string path, std::string bytes, std::string bearerToken, const f64 timeout,
      std::optional<std::string> proxyUrl) -> drogon::Task<drogon::HttpResponsePtr> {
        normalizeTarget(baseUrl, path);
        if (path.empty()) {
            path = "/";
        }
        try {
            const auto client = makeClient(baseUrl, proxyUrl);
            const auto request = drogon::HttpRequest::newFileUploadRequest(
              {drogon::UploadFile(bytes.data(), bytes.size(), "voice.wav", "file", drogon::CT_AUDIO_WAVE)});
            request->setPath(path);
            request->addHeader("Authorization", "Bearer " + bearerToken);
            co_return co_await client->sendRequestCoro(request, timeout);
        } catch (const std::exception &) {
            co_return nullptr;
        }
    }
} // namespace insoulforge::HttpUtil
