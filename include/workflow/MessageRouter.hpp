/// @file MessageRouter.hpp
/// @brief 基于完整消息快照的 Router（包含硬规则、群聊可选 Router Jev 及通用 Router LLM 决策通道）

#pragma once

#include <optional>

#include <drogon/utils/coroutine.h>

#include <infrastructure/JsonUtil.hpp>
#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/SessionId.hpp>
#include <workflow/agent/runtime/AgentTypes.hpp>

namespace insoulforge::MessageRouter {
    /// @brief 结合历史、新入站消息及末尾已发送内容，判断当前是否还需回复。
    /// @param sessionId 所属会话 ID
    /// @param snapshot 本次判断的冻结消息窗口；调用方须持有至协程完成。
    /// @return 回复策略；空快照跳过，群自动回复关闭时仅允许必须回复的消息。
    /// @note 不修改消息处理标记；仅有 silent 或没有未处理入站消息时跳过；其他消息先应用硬规则，群聊再按需经 Router
    /// Jev、Router LLM 判断上下文。
    [[nodiscard]] auto route(SessionId sessionId, const json &snapshot) -> drogon::Task<RouterDecision>;

    /// @brief 把 Router Jev action choice 的胜出 label 映射为路由动作
    /// @param label Router Jev choice 答案的胜出 label（skip / reply / unclear）
    /// @param confidence Router Jev 返回的有效置信度；缺失时不采纳 Router Jev 决策
    /// @param minConfidence 配置的最低置信度
    /// @return 达到阈值的 skip/reply 返回对应动作；否则转交 Router LLM 判断
    [[nodiscard]] auto classifyJevChoice(std::string_view label, std::optional<double> confidence, f64 minConfidence)
      -> std::optional<RouterDecision::Action>;
} // namespace insoulforge::MessageRouter
