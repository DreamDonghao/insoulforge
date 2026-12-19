/// @file Config.hpp
/// @brief 全局配置管理
#pragma once

#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <expected>

#include <infrastructure/JsonUtil.hpp>
#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/config/ConfigError.hpp>

namespace insoulforge {
    /// @brief 单个模型服务的连接与身份信息
    struct LLMApiConfig {
        std::string apiKey;
        std::string baseUrl;
        std::string path;
        std::string model;
        std::string reasoningEffort; // 原样发送 reasoning_effort，由服务端校验模型支持的取值；空串表示不发送
        i32 timeoutSeconds = 90; // 单次请求超时，不发送给模型服务
        i32 maxRetries = 0; // 首次请求之外的重试次数
        bool proxyEnabled = false;
        std::string proxyUrl;
    };

    /// @brief Chat 模型的生成参数；向量模型、Router Jev、图片生成与语音识别不使用这些字段
    struct LLMModelParams {
        i32 maxTokens = 1024;
        // 用 f64 保证 JSON 序列化输出 0.7 而非 0.699999988079071
        f64 temperature = 0.7;
        f64 topP = 0.9;
        bool promptCacheKeyEnabled = false; ///< 仅回复生成模型使用；按会话发送 prompt_cache_key。
        bool sessionMarkerEnabled = false; ///< 仅回复生成模型使用；将会话标识作为独立的首条 user 消息发送。
    };

    /// @brief 单个 Chat 角色候选节点的连接与采样配置
    struct ChatModelConfig {
        LLMApiConfig api;
        LLMModelParams params;
    };

    /// @brief 单个 Router Jev 候选节点的请求配置与采纳置信度阈值
    struct JevModelConfig {
        LLMApiConfig api;
        f64 minConfidence = 0.6;
    };

    struct RouterJevSettings {
        std::vector<JevModelConfig> models;
        json actionCriteria;
        std::string botName;
    };

    /// @brief 生图协议及独立编辑路径；旧配置保留 OpenRouter 协议。
    struct ImageGenerationConfig : LLMApiConfig {
        std::string apiType = "openrouter";
        std::string editPath = "/images/edits";
    };

    /// @brief 单个语音识别（ASR）候选节点的连接与代理配置
    struct AsrModelConfig {
        std::string apiKey;
        std::string baseUrl;
        std::string path;
        i32 timeoutSeconds = 90;
        bool proxyEnabled = false;
        std::string proxyUrl;
    };

    /// @brief 回复执行流程的参数；后台保存与工作流读取可并发进行。
    struct ExecutionSettings {
        static constexpr i32 kDefaultMaxToolRounds = 8;
        static constexpr i32 kMinToolRounds = 1;
        static constexpr i32 kMaxToolRounds = 100;
        static constexpr f64 kMaxReplyDelaySeconds = 3600.0;

        std::atomic<i32> maxToolRounds{kDefaultMaxToolRounds};
        std::atomic<f64> replyDelaySeconds{0.0};
    };

    /// @brief 进程内生效的全局配置
    /// @details 启动时从 config.json 加载。管理后台保存配置时会更新对应字段。
    class Config {
    public:
        /// @brief 校验并解析已展开预设的模型草稿；role 为空时仅用于获取模型列表。
        [[nodiscard]] static auto parseModelDraft(const json &model, std::string_view role = {})
          -> std::expected<ChatModelConfig, ConfigError>;

        /// @brief 校验 Router Jev 三条判定文案的键名、类型和非空内容。
        [[nodiscard]] static auto validateActionCriteria(const json &criteria) -> std::expected<void, ConfigError>;

        /// @brief 获取当前机器人名称，供未启用 Jev 时测试判定文案。
        [[nodiscard]] auto botNameSnapshot() const -> std::string;

        static constexpr size_t kMaxModelsPerRole = 10;

        ExecutionSettings execution;

        // 模型优先级数组配置（按索引顺序依次尝试：首项失败后尝试下一项）
        std::vector<ChatModelConfig> routerLlm; // Router 的通用 LLM 决策通道
        std::vector<JevModelConfig> routerJev; // Router 的群聊快速决策通道（Jev），不接受采样参数
        bool routerJevEnabled = false;
        std::vector<ChatModelConfig> executor;
        std::vector<ChatModelConfig> executorThinking;
        std::vector<ChatModelConfig> image;
        std::vector<AsrModelConfig> asr;
        std::vector<ImageGenerationConfig> imageGeneration;
        std::vector<ChatModelConfig> memory;
        std::vector<LLMApiConfig> embedding;

        // 记忆与路由上下文配置
        std::atomic<bool> affinityEnabled{true}; // 关闭时保留历史分数，停止评分和使用好感度
        i32 contextWindowLimit = 100; // Router（含 Router Jev 与 Router LLM）和 Executor 实际可见的最近消息上限
        std::atomic<i32> sharedConversationMessageCount{10}; // 每个其他共享会话提供的最近消息数
        i32 memorySummaryTriggerCount = 100; // 达到该条数时创建一批记忆总结任务
        i32 memorySummaryBatchSize = 50; // 每批实际总结并在成功后删除的最旧消息数
        i32 memorySummaryContextCount = 10; // 仅供总结理解上下文、不参与提取的后续消息数
        std::atomic<i32> conversationSummaryMaxChars{100}; // 会话聊天摘要目标字数
        std::atomic<i32> conversationSummaryMaxCount{10}; // 每会话保留的最新摘要数
        std::atomic<i32> personMemoryEntryMaxChars{30}; // 人物记忆提取单条目标字数
        std::atomic<i32> longTermMemoryEntryMaxChars{100}; // 长期记忆单条目标字数
        std::atomic<i32> personProfileEntryMaxChars{50}; // 人物档案单条目标字数
        std::atomic<i32> personCompressionTriggerTokens{0}; ///< 人物压缩触发 Token，0 关闭。
        std::atomic<i32> personCompressionTargetTokens{1500}; ///< 人物压缩目标 Token。
        std::atomic<i32> personProfileMaxChars{300}; // 人物档案合计目标字数
        std::atomic<i32> personRelationshipEntryMaxChars{60}; // 机器人关系单条目标字数
        std::atomic<i32> personRelationshipMaxChars{150}; // 机器人关系合计目标字数
        std::atomic<i32> personInteractionEntryMaxChars{60}; // 近期互动单条目标字数
        std::atomic<i32> personInteractionMaxChars{250}; // 近期互动合计目标字数
        std::atomic<i32> routerWindowSize{10}; // Router（Router Jev 与 Router LLM 共用）的最近消息窗口条数
        f64 longTermRecallThreshold = 0.65; // 长期记忆召回合并的相似度阈值（独立于 recall_memory 的 0.3）
        f64 longTermInjectThreshold = 0.45; // 长期记忆被动注入提示词的相似度阈值（消息入库时逐条召回）

        // QQ Bot 配置
        std::string accessToken;
        u64 selfQQNumber = 0;
        std::atomic<bool> defaultPrivateEnabled{false}; // 仅用于首次收到消息的新私聊
        std::string oneBotImplementation = "napcat"; ///< NapCat 或 SnowLuma 扩展接口。
        std::string oneBotTransport = "http"; // http、websocket 或 reverse_websocket；同一时刻只使用一种
        std::string qqHttpHost;
        std::string qqWebSocketHost;
        std::string botName{"机器人"};

        static auto instance() -> Config &;

        /// @brief 读取、迁移和校验指定文件，成功后统一应用运行时配置。
        /// @return 读取或转换失败时返回原因，保留已有配置。
        [[nodiscard]] auto initialize(std::string_view path) -> std::expected<void, ConfigError>;

        /// @brief 获取持久化配置的独立副本；要求初始化已成功。
        [[nodiscard]] auto getLLMConfig(const std::string &name) const -> json;
        [[nodiscard]] auto getAllLLMConfigs() const -> json;
        [[nodiscard]] auto getQQConfig() const -> json;
        [[nodiscard]] auto getMemoryConfig() const -> json;
        [[nodiscard]] auto getExecutionConfig() const -> json;
        /// @brief 已配置的全局 Activity 服务；密钥仅供网络边界使用。
        [[nodiscard]] auto getActivitiesConfig() const -> json;
        [[nodiscard]] auto saveActivitiesConfig(const json &value) -> std::expected<void, ConfigError>;
        /// @brief 获取 MCP 服务配置快照。
        [[nodiscard]] auto getMcpConfig() const -> json;
        [[nodiscard]] auto getBuiltinToolsConfig() const -> json;
        [[nodiscard]] auto saveBuiltinToolsConfig(const json &value) -> std::expected<void, ConfigError>;
        /// @brief 持久化 MCP 配置；动态服务更新由 McpTools 协调。
        [[nodiscard]] auto saveMcpConfig(const json &value) -> std::expected<void, ConfigError>;

        /// @brief 校验并保存配置，写入成功后更新运行时值；失败不应用新配置。
        [[nodiscard]] auto saveLLMConfig(const std::string &name, const json &value)
          -> std::expected<void, ConfigError>;
        [[nodiscard]] auto saveQQConfig(const json &value) -> std::expected<void, ConfigError>;
        [[nodiscard]] auto saveMemoryConfig(const json &value) -> std::expected<void, ConfigError>;
        [[nodiscard]] auto saveExecutionConfig(const json &value) -> std::expected<void, ConfigError>;

        /// @brief 原子读取 OneBot 操作所需的连接与实现配置；revision 防止切换后复用旧操作。
        [[nodiscard]] auto oneBotSnapshot() const -> json;

        /// @brief 线程安全获取各角色当前生效的模型优先级列表快照。
        [[nodiscard]] auto routerLlmConfigs() const -> std::vector<ChatModelConfig>;
        [[nodiscard]] auto routerJevConfigs() const -> std::vector<JevModelConfig>;
        /// @brief 获取同一配置快照中的 Jev 候选节点、回复判定文案和机器人名称；关闭时无候选节点。
        [[nodiscard]] auto enabledRouterJevSettings() const -> RouterJevSettings;
        [[nodiscard]] auto isRouterJevEnabled() const -> bool;
        [[nodiscard]] auto executorConfigs() const -> std::vector<ChatModelConfig>;
        [[nodiscard]] auto executorThinkingConfigs() const -> std::vector<ChatModelConfig>;
        [[nodiscard]] auto imageConfigs() const -> std::vector<ChatModelConfig>;
        [[nodiscard]] auto asrConfigs() const -> std::vector<AsrModelConfig>;
        [[nodiscard]] auto imageGenerationConfigs() const -> std::vector<ImageGenerationConfig>;
        [[nodiscard]] auto memoryConfigs() const -> std::vector<ChatModelConfig>;
        [[nodiscard]] auto embeddingConfigs() const -> std::vector<LLMApiConfig>;

    private:
        Config() = default;
        auto loadValues(const json &value) -> std::expected<void, ConfigError>;
        void applyValues(Config &value);
        void applyLLMValues(std::string_view name, Config &value);
        void applyQQValues(Config &value);
        void applyMemoryValues(const Config &value);
        json m_routerJevActionCriteria;
        u64 m_oneBotRevision = 0;
        mutable std::mutex m_updateMutex; ///< 串行化读取、保存和运行时更新，防止并发保存使状态回退。
    };
} // namespace insoulforge
