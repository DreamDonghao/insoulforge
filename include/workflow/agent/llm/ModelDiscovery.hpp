/// @file ModelDiscovery.hpp
/// @brief 查询模型列表
#pragma once

#include <drogon/utils/coroutine.h>
#include <expected>

#include <infrastructure/config/Config.hpp>

namespace insoulforge::ModelDiscovery {
    /// @brief 向 OpenAI 兼容接口请求可用模型 ID 列表（GET /models）。
    /// @param api 连接配置；使用 baseUrl、path、apiKey、proxyEnabled 与 proxyUrl。
    /// @return 去重并按名称排序后的模型 ID 列表；地址无效、网络异常或响应格式无法识别时返回错误说明。
    auto fetchModels(LLMApiConfig api) -> drogon::Task<std::expected<std::vector<std::string>, std::string>>;

} // namespace insoulforge::ModelDiscovery
