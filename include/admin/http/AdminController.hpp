/// @file AdminController.hpp
/// @brief 管理后台 REST API 控制器

#pragma once

#include <drogon/HttpController.h>
#include <drogon/utils/coroutine.h>

#include <infrastructure/logging/LogBuffer.hpp>

namespace insoulforge {
    /// @brief 管理后台 REST API 控制器
    /// @details 提供管理后台的认证、配置、会话、工具、用量和运行诊断接口。
    class AdminController : public drogon::HttpController<AdminController> {
    public:
        /// @brief 查看 Executor system 六部分Token 估算，不返回提示词原文。
        auto getSystemTokens(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        METHOD_LIST_BEGIN
        // 管理后台认证
        ADD_METHOD_TO(AdminController::getAuthStatus, "/admin/api/auth/status", drogon::Get);

        ADD_METHOD_TO(AdminController::login, "/admin/api/auth/login", drogon::Post);

        ADD_METHOD_TO(AdminController::logout, "/admin/api/auth/logout", drogon::Post);

        // LLM 配置与请求稳定性统计
        ADD_METHOD_TO(AdminController::getLLMConfigs, "/admin/api/llm-configs", drogon::Get);

        ADD_METHOD_TO(AdminController::saveLLMConfig, "/admin/api/llm-config", drogon::Post);

        ADD_METHOD_TO(AdminController::fetchLLMModels, "/admin/api/llm-models", drogon::Post);

        ADD_METHOD_TO(AdminController::testLLMConfig, "/admin/api/llm-test", drogon::Post);

        ADD_METHOD_TO(AdminController::getLLMRequestStats, "/admin/api/llm-request-stats", drogon::Get);

        ADD_METHOD_TO(AdminController::clearLLMRequestStats, "/admin/api/llm-request-stats", drogon::Delete);

        // 提示词
        ADD_METHOD_TO(AdminController::getPrompts, "/admin/api/prompts", drogon::Get);

        ADD_METHOD_TO(AdminController::savePrompt, "/admin/api/prompt", drogon::Post);

        // AI 角色形象参考图
        ADD_METHOD_TO(AdminController::getCharacterImage, "/admin/api/character-image", drogon::Get);

        ADD_METHOD_TO(AdminController::saveCharacterImage, "/admin/api/character-image", drogon::Post);

        ADD_METHOD_TO(AdminController::deleteCharacterImage, "/admin/api/character-image", drogon::Delete);

        // 表情包库（QQ 收藏表情）
        ADD_METHOD_TO(AdminController::getEmojis, "/admin/api/emojis", drogon::Get);

        ADD_METHOD_TO(AdminController::addEmoji, "/admin/api/emoji/add", drogon::Post);
        ADD_METHOD_TO(AdminController::deleteEmoji, "/admin/api/emoji/delete", drogon::Post);
        ADD_METHOD_TO(AdminController::updateEmojiDesc, "/admin/api/emoji/desc", drogon::Post);

        ADD_METHOD_TO(AdminController::getSystemTokens, "/admin/api/system-tokens", drogon::Get);

        // 用量统计
        ADD_METHOD_TO(AdminController::getUsage, "/admin/api/usage", drogon::Get);

        // 运行日志
        ADD_METHOD_TO(AdminController::getLogs, "/admin/api/logs", drogon::Get);

        // HTTP 请求调试（最近请求/响应；图片数据会被省略）
        ADD_METHOD_TO(AdminController::getHttpTraces, "/admin/api/http-traces", drogon::Get);

        ADD_METHOD_TO(AdminController::downloadHttpTrace, "/admin/api/http-traces/download", drogon::Get);

        ADD_METHOD_TO(AdminController::clearHttpTraces, "/admin/api/http-traces", drogon::Delete);

        // 运行信息（启动时间/运行时长）
        ADD_METHOD_TO(AdminController::getSystemInfo, "/admin/api/system-info", drogon::Get);
        ADD_METHOD_TO(AdminController::getProcessMetrics, "/admin/api/process-metrics", drogon::Get);
        ADD_METHOD_TO(AdminController::getCurrentProcessMetrics, "/admin/api/process-metrics/current", drogon::Get);

        // 机器人运行状态
        ADD_METHOD_TO(AdminController::getBotStatus, "/admin/api/bot-status", drogon::Get);

        ADD_METHOD_TO(AdminController::setBotStatus, "/admin/api/bot-status", drogon::Post);

        // OneBot 运行状态
        ADD_METHOD_TO(AdminController::getOneBotStatus, "/admin/api/onebot-status", drogon::Get);

        // 管理员
        ADD_METHOD_TO(AdminController::getAdmins, "/admin/api/admins", drogon::Get);

        ADD_METHOD_TO(AdminController::addAdmin, "/admin/api/admin", drogon::Post);

        ADD_METHOD_TO(AdminController::removeAdmin, "/admin/api/admin/{userId}", drogon::Delete);

        // 黑名单
        ADD_METHOD_TO(AdminController::getBlacklist, "/admin/api/blacklist", drogon::Get);

        ADD_METHOD_TO(AdminController::addBlacklistEntry, "/admin/api/blacklist", drogon::Post);

        ADD_METHOD_TO(AdminController::removeBlacklistEntry, "/admin/api/blacklist/{userId}", drogon::Delete);

        // 启用群
        ADD_METHOD_TO(AdminController::getGroups, "/admin/api/groups", drogon::Get);

        ADD_METHOD_TO(AdminController::enableSession, "/admin/api/group", drogon::Post);

        ADD_METHOD_TO(AdminController::toggleSession, "/admin/api/group/{groupId}/toggle", drogon::Post);
        ADD_METHOD_TO(AdminController::saveGroupCard, "/admin/api/group/{groupId}/card", drogon::Post);
        ADD_METHOD_TO(AdminController::saveGroupAutoReply, "/admin/api/group/{groupId}/auto-reply", drogon::Post);
        ADD_METHOD_TO(
          AdminController::saveGroupCommandEnabled, "/admin/api/group/{groupId}/command-enabled", drogon::Post);
        ADD_METHOD_TO(AdminController::saveSessionSharing, "/admin/api/group/{groupId}/sharing", drogon::Post);
        ADD_METHOD_TO(AdminController::getGroupPrompt, "/admin/api/group/{groupId}/prompt", drogon::Get);
        ADD_METHOD_TO(AdminController::saveGroupPrompt, "/admin/api/group/{groupId}/prompt", drogon::Post);

        ADD_METHOD_TO(AdminController::removeSession, "/admin/api/group/{groupId}", drogon::Delete);

        ADD_METHOD_TO(AdminController::refreshSessionName, "/admin/api/group/{groupId}/refresh-name", drogon::Post);

        // 批量刷新群名
        ADD_METHOD_TO(AdminController::refreshAllSessionNames, "/admin/api/groups/refresh-names", drogon::Post);

        // 聊天记录
        ADD_METHOD_TO(AdminController::getChatSessions, "/admin/api/chat-groups", drogon::Get);

        ADD_METHOD_TO(AdminController::getChatRecords, "/admin/api/chat-records/{groupId}", drogon::Get);

        ADD_METHOD_TO(AdminController::updateChatRecord, "/admin/api/chat-record/{recordId}", drogon::Put);

        ADD_METHOD_TO(AdminController::deleteChatRecord, "/admin/api/chat-record/{recordId}", drogon::Delete);

        ADD_METHOD_TO(
          AdminController::clearSessionChatRecords, "/admin/api/chat-records/{groupId}/clear", drogon::Delete);

        // 群记忆
        ADD_METHOD_TO(AdminController::getSessionMemory, "/admin/api/memory/{groupId}", drogon::Get);

        ADD_METHOD_TO(AdminController::updateSessionMemory, "/admin/api/memory/{groupId}", drogon::Put);

        // 好感度
        ADD_METHOD_TO(AdminController::getSessionAffinity, "/admin/api/affinity/{sessionId}", drogon::Get);
        ADD_METHOD_TO(AdminController::getPeople, "/admin/api/people", drogon::Get);
        ADD_METHOD_TO(AdminController::getPerson, "/admin/api/people/{userId}", drogon::Get);
        ADD_METHOD_TO(AdminController::compressPerson, "/admin/api/people/{userId}/compress", drogon::Post);
        ADD_METHOD_TO(AdminController::consolidatePerson, "/admin/api/people/{userId}/consolidate", drogon::Post);
        ADD_METHOD_TO(AdminController::updatePerson, "/admin/api/people/{userId}", drogon::Put);
        ADD_METHOD_TO(AdminController::deletePerson, "/admin/api/people/{userId}", drogon::Delete);

        // 定时任务
        ADD_METHOD_TO(AdminController::getScheduledTasks, "/admin/api/scheduled-tasks/{sessionId}", drogon::Get);

        ADD_METHOD_TO(AdminController::cancelScheduledTask, "/admin/api/scheduled-task/{id}", drogon::Delete);

        // 记忆配置
        ADD_METHOD_TO(AdminController::getMemoryConfig, "/admin/api/memory-config", drogon::Get);

        ADD_METHOD_TO(AdminController::saveMemoryConfig, "/admin/api/memory-config", drogon::Post);

        // 执行流程配置
        ADD_METHOD_TO(AdminController::getExecutionConfig, "/admin/api/execution-config", drogon::Get);

        ADD_METHOD_TO(AdminController::saveExecutionConfig, "/admin/api/execution-config", drogon::Post);
        ADD_METHOD_TO(AdminController::getMcpConfig, "/admin/api/mcp-config", drogon::Get);
        ADD_METHOD_TO(AdminController::saveMcpConfig, "/admin/api/mcp-config", drogon::Post);
        ADD_METHOD_TO(AdminController::refreshMcpTools, "/admin/api/mcp-config/refresh", drogon::Post);

        // 长期记忆
        ADD_METHOD_TO(AdminController::getLongTermMemories, "/admin/api/long-term-memory", drogon::Get);

        ADD_METHOD_TO(AdminController::deleteLongTermMemory, "/admin/api/long-term-memory/{id}", drogon::Delete);

        // QQ Bot 配置
        ADD_METHOD_TO(AdminController::getQQConfig, "/admin/api/qq-config", drogon::Get);

        ADD_METHOD_TO(AdminController::saveQQConfig, "/admin/api/qq-config", drogon::Post);

        // 自定义工具
        ADD_METHOD_TO(AdminController::getBuiltinTools, "/admin/api/builtin-tools", drogon::Get);
        ADD_METHOD_TO(AdminController::saveBuiltinTool, "/admin/api/builtin-tools", drogon::Put);
        ADD_METHOD_TO(AdminController::getCustomTools, "/admin/api/custom-tools", drogon::Get);

        ADD_METHOD_TO(AdminController::addCustomTool, "/admin/api/custom-tool", drogon::Post);

        ADD_METHOD_TO(AdminController::updateCustomTool, "/admin/api/custom-tool/{id}", drogon::Put);

        ADD_METHOD_TO(AdminController::deleteCustomTool, "/admin/api/custom-tool/{id}", drogon::Delete);

        ADD_METHOD_TO(AdminController::toggleCustomTool, "/admin/api/custom-tool/{id}/toggle", drogon::Post);

        ADD_METHOD_TO(AdminController::reloadCustomTools, "/admin/api/custom-tools/reload", drogon::Post);

        ADD_METHOD_TO(AdminController::testCustomTool, "/admin/api/custom-tool/test", drogon::Post);

        // 自定义工具导入导出
        ADD_METHOD_TO(AdminController::exportCustomTool, "/admin/api/custom-tool/{id}/export", drogon::Get);

        ADD_METHOD_TO(AdminController::importCustomTool, "/admin/api/custom-tool/import", drogon::Post);

        METHOD_LIST_END

        /// @brief 获取当前浏览器的管理后台登录状态。
        auto getAuthStatus(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 使用本次启动生成的令牌创建管理后台会话。
        auto login(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;

        /// @brief 清除当前浏览器的管理后台会话。
        auto logout(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;

        // ============== LLM 配置 ==============

        /// @brief 获取所有 LLM 配置
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto getLLMConfigs(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 保存指定角色的 LLM 优先级数组配置
        /// @param req HTTP 请求，body 包含 name、models 数组（以及 routerJev 的可选 enabled）
        /// @param callback HTTP 响应回调
        auto saveLLMConfig(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 按请求体中的接口连接信息向上游获取可用模型名称列表
        /// @param req HTTP 请求，body 包含 baseUrl 及可选的 apiKey、path、proxyEnabled、proxyUrl
        /// @param callback HTTP 响应回调
        auto fetchLLMModels(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 使用请求体中的当前模型配置发起一次测试请求，并将报文记录到请求调试（HttpTrace）。
        /// @param req HTTP 请求，body 包含 role、model 对象及 routerJev 所需的 actionCriteria
        /// @param callback HTTP 响应回调
        auto testLLMConfig(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 查询各模型槽位累计与近 24 小时的请求数、失败数和成功率
        auto getLLMRequestStats(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 手动清空指定槽位、指定角色或全局的模型请求稳定性统计
        auto clearLLMRequestStats(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        // ============== 提示词 ==============

        /// @brief 获取所有提示词
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto getPrompts(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;

        /// @brief 保存提示词
        /// @param req HTTP 请求，body 包含 key 和 content
        /// @param callback HTTP 响应回调
        auto savePrompt(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;

        /// @brief 读取、上传或删除 AI 绘制自身形象时使用的参考图。
        auto getCharacterImage(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        auto saveCharacterImage(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        auto deleteCharacterImage(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        // ============== 表情库 ==============

        /// @brief 获取表情包库（QQ 收藏表情列表，含预览图 URL）
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto getEmojis(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;

        auto addEmoji(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;
        auto deleteEmoji(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 修改收藏表情描述（调用 NapCat set_custom_face_desc）
        /// @param req body: {emoji_id, res_id, md5, desc}
        /// @param callback HTTP 响应回调
        auto updateEmojiDesc(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 获取 Token 用量统计
        /// @param req HTTP 请求，days 查询参数可选，默认 30 天
        /// @param callback HTTP 响应回调
        auto getUsage(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;

        /// @brief 查询运行日志
        auto getLogs(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;

        /// @brief 查询最近的 HTTP 请求记录（含完整请求/响应体）
        /// @param req HTTP 请求，可选 afterId 和 limit 查询参数
        /// @param callback HTTP 响应回调
        auto getHttpTraces(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 下载指定记录的原始请求体和响应体（JSON 字符串字段，不重新格式化报文）。
        auto downloadHttpTrace(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 清空 HTTP 请求记录
        auto clearHttpTraces(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 获取运行信息（启动时间、运行时长）
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto getSystemInfo(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 查询每分钟采样的进程资源与最近 24 小时历史；重启后清空。
        auto getProcessMetrics(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 实时读取进程资源，不修改历史采样、不返回历史数据。
        auto getCurrentProcessMetrics(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 获取机器人运行状态
        auto getBotStatus(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 设置机器人运行状态
        auto setBotStatus(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 获取当前生效的 OneBot 传输方式及连接状态
        auto getOneBotStatus(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        // ============== 管理员 ==============

        /// @brief 获取管理员列表
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto getAdmins(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;

        /// @brief 添加管理员
        /// @param req HTTP 请求，body 包含 user_id
        /// @param callback HTTP 响应回调
        auto addAdmin(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;

        /// @brief 删除管理员
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param userId 管理员 用户 ID
        auto removeAdmin(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &userId) const -> drogon::Task<>;

        /// @brief 获取全局用户黑名单。
        auto getBlacklist(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 添加全局用户黑名单项。
        /// @param req HTTP 请求，body 包含 user_id。
        /// @param callback HTTP 响应回调
        auto addBlacklistEntry(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 移除全局用户黑名单项。
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param userId 要移除的用户 ID。
        auto removeBlacklistEntry(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &userId) const
          -> drogon::Task<>;

        // ============== 会话启用状态 ==============

        /// @brief 获取已登记的会话及其启用状态
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto getGroups(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;

        /// @brief 登记并启用会话
        /// @param req HTTP 请求，body 包含 sessionId
        /// @param callback HTTP 响应回调
        auto enableSession(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 切换会话启用状态
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param sessionId 带类型的会话 ID
        auto toggleSession(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &sessionId) const -> drogon::Task<>;
        /// @brief 保存单个群向模型发送群名片的开关，拒绝私聊和无效参数。
        auto saveGroupCard(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &sessionId) const -> drogon::Task<>;
        /// @brief 读取本群附加提示词，拒绝私聊及无效群号。
        auto getGroupPrompt(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &sessionId) const -> drogon::Task<>;
        /// @brief 保存本群附加提示词，空字符串表示清空。
        auto saveGroupPrompt(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &sessionId) const -> drogon::Task<>;
        /// @brief 保存单个群的普通消息自动回复开关，拒绝私聊和无效参数。
        auto saveGroupAutoReply(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &sessionId) const
          -> drogon::Task<>;

        /// @brief 保存单个群的命令解析开关，拒绝私聊和无效参数。
        auto saveGroupCommandEnabled(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &sessionId) const
          -> drogon::Task<>;

        /// @brief 保存群聊或私聊的双向共享开关。
        auto saveSessionSharing(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &sessionId) const
          -> drogon::Task<>;

        /// @brief 从启用列表移除会话
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param sessionId 带类型的会话 ID
        auto removeSession(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &sessionId) const -> drogon::Task<>;

        /// @brief 刷新会话名称
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param sessionId 带类型的会话 ID
        auto refreshSessionName(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &sessionId) const
          -> drogon::Task<>;

        /// @brief 批量刷新已登记会话的名称
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto refreshAllSessionNames(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        // ============== 聊天记录 ==============

        /// @brief 获取有聊天记录的会话列表
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto getChatSessions(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 获取指定会话的聊天记录
        /// @param req HTTP 请求，可选 limit 参数
        /// @param callback HTTP 响应回调
        /// @param sessionId 带类型的会话 ID
        auto getChatRecords(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &sessionId) const -> drogon::Task<>;

        /// @brief 更新聊天记录
        /// @param req HTTP 请求，body 包含 content
        /// @param callback HTTP 响应回调
        /// @param recordId 记录ID
        auto updateChatRecord(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &recordId) const -> drogon::Task<>;

        /// @brief 删除聊天记录
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param recordId 记录ID
        auto deleteChatRecord(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &recordId) const -> drogon::Task<>;

        /// @brief 清空指定会话的聊天记录
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param sessionId 带类型的会话 ID
        auto clearSessionChatRecords(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &sessionId) const
          -> drogon::Task<>;

        // ============== 会话记忆 ==============

        /// @brief 获取会话短期记忆
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param sessionId 带类型的会话 ID
        auto getSessionMemory(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &sessionId) const -> drogon::Task<>;

        /// @brief 更新会话短期记忆
        /// @param req HTTP 请求，body 包含 memory
        /// @param callback HTTP 响应回调
        /// @param sessionId 带类型的会话 ID
        auto updateSessionMemory(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &sessionId) const
          -> drogon::Task<>;

        // ============== 好感度 ==============

        /// @brief 获取全局好感度列表（按分数降序），保留会话路径以兼容现有入口。
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param sessionId 带类型的会话 ID
        auto getSessionAffinity(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &sessionId) const
          -> drogon::Task<>;

        auto getPeople(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback) const
          -> drogon::Task<>;
        auto getPerson(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &userId) const -> drogon::Task<>;
        auto updatePerson(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &userId) const -> drogon::Task<>;
        /// @brief 手动压缩人物，忽略每日触发阈值。
        auto compressPerson(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &userId) const -> drogon::Task<>;
        auto consolidatePerson(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &userId) const
          -> drogon::Task<>;
        auto deletePerson(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &userId) const -> drogon::Task<>;

        // ============== 定时任务 ==============

        /// @brief 获取指定会话待触发的定时任务（按触发时间升序）
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param sessionId 带类型的会话 ID
        auto getScheduledTasks(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &sessionId) const
          -> drogon::Task<>;

        /// @brief 取消待触发的定时任务
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param id 任务 ID
        auto cancelScheduledTask(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &id) const -> drogon::Task<>;

        // ============== 记忆配置 ==============

        /// @brief 获取记忆系统配置
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto getMemoryConfig(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 保存记忆系统配置
        /// @param req HTTP 请求，body 包含配置 JSON
        /// @param callback HTTP 响应回调
        auto saveMemoryConfig(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 获取回复执行流程配置。
        auto getExecutionConfig(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 保存执行配置；无效参数不会改变配置文件或运行时值。
        auto saveExecutionConfig(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 获取 MCP 服务配置与加载状态，受后台访问认证保护。
        auto getMcpConfig(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;
        /// @brief 保存服务列表并立即卸载删除或修改的服务工具。
        auto saveMcpConfig(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;
        /// @brief 重新发现启用服务的工具，响应中返回各服务状态。
        auto refreshMcpTools(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 分页查询长期记忆
        /// @param req HTTP 请求，可选 sessionId / limit / offset 参数
        /// @param callback HTTP 响应回调
        auto getLongTermMemories(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 删除一条长期记忆
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param id 记录 ID
        auto deleteLongTermMemory(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback, const std::string &id) const -> drogon::Task<>;

        // ============== QQ Bot 配置 ==============

        /// @brief 获取 QQ Bot 配置
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto getQQConfig(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 保存 QQ Bot 配置
        /// @param req HTTP 请求，body 包含配置 JSON
        /// @param callback HTTP 响应回调
        auto saveQQConfig(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        // ============== 自定义工具 ==============
        auto getBuiltinTools(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;
        auto saveBuiltinTool(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 获取所有自定义工具
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto getCustomTools(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 添加自定义工具
        /// @param req HTTP 请求，body 包含工具配置 JSON
        /// @param callback HTTP 响应回调
        auto addCustomTool(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 更新自定义工具
        /// @param req HTTP 请求，body 包含工具配置 JSON
        /// @param callback HTTP 响应回调
        /// @param id 工具ID
        auto updateCustomTool(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &id) const -> drogon::Task<>;

        /// @brief 删除自定义工具
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param id 工具ID
        auto deleteCustomTool(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &id) const -> drogon::Task<>;

        /// @brief 切换自定义工具启用状态
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param id 工具ID
        auto toggleCustomTool(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &id) const -> drogon::Task<>;

        /// @brief 重载自定义工具（从数据库重新加载到 ToolRegistry）
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        auto reloadCustomTools(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        /// @brief 测试自定义工具
        /// @param req HTTP 请求，body 包含 toolId 和 testArgs
        /// @param callback HTTP 响应回调
        auto testCustomTool(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;

        // ============== 自定义工具导入导出 ==============

        /// @brief 导出工具为 JSON 文件
        /// @param req HTTP 请求
        /// @param callback HTTP 响应回调
        /// @param id 工具ID
        auto exportCustomTool(drogon::HttpRequestPtr req, std::function<void(const drogon::HttpResponsePtr &)> callback,
          const std::string &id) const -> drogon::Task<>;

        /// @brief 导入工具 JSON 文件
        /// @param req HTTP 请求，body 包含工具 JSON
        /// @param callback HTTP 响应回调
        auto importCustomTool(drogon::HttpRequestPtr req,
          std::function<void(const drogon::HttpResponsePtr &)> callback) const -> drogon::Task<>;
    };
} // namespace insoulforge
