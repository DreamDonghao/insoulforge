/// @file ModelTestService.hpp
/// @brief 单次模型请求测试
#pragma once

#include <drogon/utils/coroutine.h>
#include <expected>

#include <infrastructure/config/Config.hpp>

namespace insoulforge::ModelTestService {
    /// @brief 单次模型连通性与参数测试请求（使用调用方提供的完整当前配置，不记入稳定性统计与用量）。
    struct ModelTestRequest {
        std::string role;
        LLMApiConfig api;
        LLMModelParams params;
        json actionCriteria;
    };

    /// @brief 模型测试对应的脱敏请求与响应记录（与请求调试一致，不含凭据与原始图片字节）。
    struct ModelTestTrace {
        std::string method = "POST";
        std::string url;
        std::string proxyUrl;
        i32 status = 0;
        i64 durationMs = 0;
        std::string requestBody;
        std::string responseBody;
    };

    /// @brief 模型测试成功结果。
    struct ModelTestSuccess {
        i64 durationMs = 0;
        ModelTestTrace trace;
    };

    /// @brief 模型测试失败原因、耗时及可选请求记录。
    struct ModelTestError {
        std::string message;
        i64 durationMs = 0;
        std::optional<ModelTestTrace> trace;
    };

    /// @brief 按角色协议发送一次最小化测试请求，记录到 HttpTrace（请求调试）并校验响应结构。
    auto testModelRequest(ModelTestRequest request) -> drogon::Task<std::expected<ModelTestSuccess, ModelTestError>>;

    /// @brief 构造非语音用途的测试请求体，语音识别使用独立的 WAV 上传流程。
    [[nodiscard]] auto buildBody(const ModelTestRequest &request) -> json;

    /// @brief 校验测试响应能否提供对应用途的输出；不应用路由采纳阈值。
    [[nodiscard]] auto validateResponse(std::string_view role, const drogon::HttpResponsePtr &response)
      -> std::expected<void, std::string>;
} // namespace insoulforge::ModelTestService
