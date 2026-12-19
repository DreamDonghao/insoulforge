/// @file LlmClient.hpp
/// @brief 大模型与向量模型的 API 请求
/// @details 封装 OpenAI 兼容接口的请求、响应校验、稳定性记录和用量记录。

#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <drogon/utils/coroutine.h>
#include <expected>

#include <infrastructure/JsonUtil.hpp>
#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/SessionId.hpp>
#include <infrastructure/config/Config.hpp>

/// @brief 发起模型请求并记录用量与稳定性统计
namespace insoulforge::LlmClient {
    /// @brief 用于关联请求稳定性统计的角色名与数组槽位序号
    struct ModelSlot {
        std::string role;
        size_t index = 0;
    };

    /// @brief 取消维护请求的后续副作用；取消和用量入库互斥，不等待网络结束。
    class MaintenanceRequestControl {
    public:
        void cancel();
        [[nodiscard]] auto isCancelled() const -> bool;
        auto recordUsage(const json &response, const std::string &model, const std::string &role,
          std::optional<SessionId> sessionId) -> bool;

    private:
        mutable std::mutex m_mutex;
        bool m_cancelled = false;
    };

    /// @brief 判断 API 配置是否具备发起请求所需的地址、路径和模型名。
    [[nodiscard]] auto isConfigured(const LLMApiConfig &api) -> bool;

    /// @brief 判断当前配置中是否存在至少一项已配置完整的向量化模型。
    [[nodiscard]] auto hasConfiguredEmbedding() -> bool;

    /// @brief 按模型配置快照发送 POST 请求；仅网络失败及 HTTP 429/500/503 重试，间隔 1 秒。
    /// @note 若传入 slot，触发重试的中间失败尝试将逐次记入稳定性统计；末次尝试结果由调用方结合业务校验后记录。
    auto sendModelRequest(std::string label, LLMApiConfig api, json body,
      std::optional<SessionId> sessionId = std::nullopt, bool traceResponse = true,
      std::shared_ptr<MaintenanceRequestControl> control = {}, std::optional<ModelSlot> slot = std::nullopt)
      -> drogon::Task<std::expected<drogon::HttpResponsePtr, std::string>>;

    /// @brief 构建 OpenAI 兼容 chat 请求体（model/messages/采样参数；reasoningEffort 非空才附带）
    /// @param tools 工具定义；非 null 时附带 tools 字段
    /// @param sessionId 用于生成缓存键和首条 user 会话标识；缺省时省略两者。
    auto buildChatRequestBody(const LLMApiConfig &api, const LLMModelParams &params, json messages, json tools = {},
      std::optional<SessionId> sessionId = std::nullopt) -> json;

    /// @brief 校验 chat 响应：200 + JSON body + choices 为非空数组
    /// @return 合法时返回完整响应 JSON；否则返回 HTTP 或响应结构错误
    auto validChatJson(const drogon::HttpResponsePtr &resp) -> std::expected<json, std::string>;

    /// @brief 请求单个候选节点的 chat completion（网络异常或临时性 HTTP 错误 503/429/500 时按该节点配置重试）
    /// @param label 日志与请求标签
    /// @param usageRole 用量记录中的角色标识（routerLlm / executor / executorThinking / memory 等）
    /// @param apiConfig LLM API 配置
    /// @param params 采样参数
    /// @param messages 消息列表
    /// @param tools 工具定义；null 表示不附带
    /// @param sessionId 会话 ID
    /// @param slot 可选统计槽位；请求层失败时自动记失败，deferSuccessRecord 为 false 时校验通过自动记成功
    /// @param deferSuccessRecord 为 true 时由上层完成业务内容解析后自行记录末次成功或失败
    /// @return 校验通过的完整响应 JSON；失败时返回配置、传输或响应错误
    auto requestChat(std::string label, std::string usageRole, LLMApiConfig apiConfig, LLMModelParams params,
      json messages, json tools = {}, std::optional<SessionId> sessionId = std::nullopt,
      std::optional<ModelSlot> slot = std::nullopt, bool deferSuccessRecord = false)
      -> drogon::Task<std::expected<json, std::string>>;

    /// @brief 按 Memory 模型优先级列表执行记忆或好感度维护请求，当前节点请求或业务校验失败时自动切换下一节点。
    /// @param usageRole 用量记录中的角色（memory）。
    /// @param maxTokens 单次请求的输出上限；未指定时使用对应 Memory 节点配置。
    /// @param control 可选取消状态，取消后不继续降级、丢弃迟到响应且不记录用量与失败。
    /// @param validate 可选业务文本校验器；返回空表示通过，返回错误原因表示该节点业务解析失败并尝试下一节点。
    /// @return 维护模型生成的文本；请求取消或所有节点均失败时返回原因。
    auto requestMaintenance(json messages, std::optional<SessionId> sessionId, std::string usageRole = "memory",
      std::optional<i32> maxTokens = std::nullopt, std::shared_ptr<MaintenanceRequestControl> control = {},
      std::function<std::optional<std::string>(const std::string &)> validate = {})
      -> drogon::Task<std::expected<std::string, std::string>>;

    /// @brief 从 API 响应中提取 usage 信息并输出缓存命中率日志
    /// @param responseJson API 返回的完整 JSON
    /// @param model 模型名
    /// @param role 角色名（routerLlm/routerJev/executor/executorThinking/memory/image/embedding）
    /// @param sessionId 关联日志的会话 ID；缺省时按全局请求记录
    void logUsage(const json &responseJson, const std::string &model, const std::string &role,
      std::optional<SessionId> sessionId = std::nullopt);

    /// @brief 按 Embedding 模型优先级列表请求向量化，前序节点失败时自动切换下一节点。
    /// @param text 待向量化的文本
    /// @param sessionId 关联日志的会话 ID；缺省时按全局请求记录
    /// @return 向量；未配置或所有节点均请求失败时返回原因
    auto requestEmbedding(std::string text, std::optional<SessionId> sessionId = std::nullopt)
      -> drogon::Task<std::expected<std::vector<f32>, std::string>>;

    /// @brief 从首个向量化结果提取非空且转换为 f32 后仍有限的向量。
    [[nodiscard]] auto parseEmbedding(const json &response) -> std::optional<std::vector<f32>>;
} // namespace insoulforge::LlmClient
