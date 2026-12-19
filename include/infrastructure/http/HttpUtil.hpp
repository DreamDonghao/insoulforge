/// @file HttpUtil.hpp
/// @brief 出站 HTTP 请求与调试记录
/// @details send() 将请求与响应写入内存调试记录。常规运行日志只记录错误或异常，
///          不记录 Authorization 头；图片数据会被替换为占位文本。

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include <drogon/utils/coroutine.h>
#include <expected>

#include <infrastructure/JsonUtil.hpp>
#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/SessionId.hpp>
#include <infrastructure/http/HttpTrace.hpp>

namespace insoulforge::HttpUtil {
    /// @brief 检查 HTTP(S) 前缀及非空主机部分，不验证网络可达性。
    [[nodiscard]] auto isValidHttpBaseUrl(std::string_view url) -> bool;

    /// @brief 省略 URL 中的用户信息、查询串与片段，供请求调试和日志使用。
    [[nodiscard]] auto displayUrl(std::string url) -> std::string;

    /// @brief 按实际请求的路径规则拼接调试地址，并隐藏已知认证凭据。
    [[nodiscard]] auto traceUrl(std::string baseUrl, std::string path, std::string_view bearerToken,
      const std::optional<std::string> &proxyUrl) -> std::string;

    /// @brief 从调试文本移除已知的认证凭据。
    [[nodiscard]] auto redactCredentials(
      std::string text, std::string_view bearerToken, const std::optional<std::string> &proxyUrl) -> std::string;

    struct TracedResponse {
        drogon::HttpResponsePtr response;
        HttpTraceEntry trace;
    };

    /// @brief 发送一次请求并返回调试快照；调用方须将结果快照交给 HttpTrace::complete。
    auto sendWithTrace(std::string tag, std::string baseUrl, std::string path, drogon::HttpMethod method, json body,
      std::string bearerToken, f64 timeout, std::optional<SessionId> sessionId, bool traceResponse,
      std::optional<std::string> proxyUrl) -> drogon::Task<TracedResponse>;

    /// @brief 复制 JSON 并省略其中的 base64 图片，保留提示词和其他可读参数。
    [[nodiscard]] auto redactImagePayloads(const json &value) -> json;

    /// @brief 发送 HTTP 请求，记录请求内容与异常
    /// @param tag 日志来源和调试记录标签，如 Router、Executor
    /// @param baseUrl 服务 Base URL，可包含路径前缀，如 https://api.example.com/v1
    /// @param path 请求路径，如 /chat/completions；会与 Base URL 中的路径前缀合并
    /// @param method HTTP 方法
    /// @param body JSON 请求体（null 表示无 body，例如 GET；按值接管，协程帧持有）
    /// @param bearerToken Bearer 认证 token（空串则不添加 Authorization 头）
    /// @param timeout 超时秒数
    /// @param sessionId 关联的会话 ID；缺省时视为全局请求
    /// @param traceResponse 是否保留原始响应体；为 false 时只记录脱敏后的 JSON 响应
    /// @param proxyUrl 已启用的出站 HTTP 代理地址；缺省时直连
    /// @return 成功时为 HTTP 响应（含 4xx/5xx），建连或发送失败时为错误说明
    auto send(std::string_view tag, std::string baseUrl, std::string path, drogon::HttpMethod method, json body,
      std::string bearerToken, f64 timeout, std::optional<SessionId> sessionId = std::nullopt,
      bool traceResponse = true, std::optional<std::string> proxyUrl = std::nullopt)
      -> drogon::Task<std::expected<drogon::HttpResponsePtr, std::string>>;
    /// @brief 发送内存中的 WAV 文件，避免将上传内容或响应体写入请求调试记录。
    auto uploadWav(std::string baseUrl, std::string path, std::string bytes, std::string bearerToken, f64 timeout,
      std::optional<std::string> proxyUrl = std::nullopt) -> drogon::Task<drogon::HttpResponsePtr>;
} // namespace insoulforge::HttpUtil
