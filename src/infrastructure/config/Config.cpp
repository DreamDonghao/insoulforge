/// @file Config.cpp
/// @brief 全局配置管理 - 实现

#include <array>
#include <format>
#include <limits>
#include <stdexcept>

#include <drogon/HttpClient.h>

#include <infrastructure/CommonUtil.hpp>
#include <infrastructure/config/Config.hpp>
#include <infrastructure/config/ConfigStore.hpp>
#include <infrastructure/logging/Logger.hpp>

namespace insoulforge {
    namespace {

        /// @brief 检查已知字段，避免类型转换静默截断小数、溢出或使用空字符串。
        auto validateFields(const json &value) -> std::expected<void, ConfigError> {
            if (!value.is_object()) {
                return std::unexpected(
                  ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "配置必须是 JSON 对象"});
            }
            for (const auto &[key, field]: value.items()) {
                constexpr std::array floatFields{
                  "temperature", "topP", "minConfidence", "longTermRecallThreshold", "longTermInjectThreshold"};
                constexpr std::array stringFields{"apiKey", "baseUrl", "path", "model", "reasoningEffort",
                  "accessToken", "oneBotTransport", "qqHttpHost", "qqWebSocketHost", "botName", "proxyUrl"};
                constexpr std::array integerFields{"maxTokens", "contextWindowLimit", "memorySummaryTriggerCount",
                  "memorySummaryBatchSize", "memorySummaryContextCount", "conversationSummaryMaxChars",
                  "conversationSummaryMaxCount", "personMemoryEntryMaxChars", "longTermMemoryEntryMaxChars",
                  "personProfileEntryMaxChars", "personProfileMaxChars", "personRelationshipEntryMaxChars",
                  "personRelationshipMaxChars", "personInteractionEntryMaxChars", "personInteractionMaxChars",
                  "jevWindowSize", "maxToolRounds", "sharedConversationMessageCount", "timeoutSeconds", "maxRetries",
                  "personCompressionTriggerTokens", "personCompressionTargetTokens"};
                if (std::ranges::find(integerFields, key) != integerFields.end()) {
                    if (!field.is_number_integer() ||
                        (field.is_number_unsigned()
                            ? field.get<u64>() > static_cast<u64>(std::numeric_limits<i32>::max())
                            : field.get<i64>() < std::numeric_limits<i32>::min() ||
                                field.get<i64>() > std::numeric_limits<i32>::max())) {
                        return std::unexpected(ConfigError{
                          .type = ConfigErrorType::InvalidArgument, .message = key + " 必须是 i32 范围内的整数"});
                    }
                    if (((key == "personCompressionTriggerTokens" || key == "personCompressionTargetTokens") &&
                          field < 0) ||
                        (key == "timeoutSeconds" && (field < 1 || field > 3600)) ||
                        (key == "maxRetries" && (field < 0 || field > 10)) ||
                        ((key == "jevWindowSize" || key == "conversationSummaryMaxChars" ||
                           key == "conversationSummaryMaxCount" || key == "personMemoryEntryMaxChars" ||
                           key == "longTermMemoryEntryMaxChars" || key == "personProfileEntryMaxChars" ||
                           key == "personProfileMaxChars" || key == "personRelationshipEntryMaxChars" ||
                           key == "personRelationshipMaxChars" || key == "personInteractionEntryMaxChars" ||
                           key == "personInteractionMaxChars") &&
                          field < 1)) {
                        return std::unexpected(
                          ConfigError{.type = ConfigErrorType::InvalidArgument, .message = key + " 超出允许范围"});
                    }
                } else if (key == "oneBotImplementation") {
                    if (!field.is_string() || (field != "napcat" && field != "snowluma")) {
                        return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
                          .message = "oneBotImplementation 必须为 napcat 或 snowluma"});
                    }
                } else if (key == "apiType") {
                    if (!field.is_string() || (field != "openai" && field != "openrouter")) {
                        return std::unexpected(ConfigError{
                          .type = ConfigErrorType::InvalidArgument, .message = "apiType 必须为 openai 或 openrouter"});
                    }
                } else if (key == "editPath") {
                    if (!field.is_string() || trim(field.get<std::string>()).empty()) {
                        return std::unexpected(ConfigError{
                          .type = ConfigErrorType::InvalidArgument, .message = "editPath 必须是非空字符串"});
                    }
                } else if (key == "defaultPrivateEnabled" || key == "affinityEnabled" ||
                           key == "promptCacheKeyEnabled" || key == "sessionMarkerEnabled" || key == "enabled" ||
                           key == "proxyEnabled") {
                    if (!field.is_boolean()) {
                        return std::unexpected(
                          ConfigError{.type = ConfigErrorType::InvalidArgument, .message = key + " 必须是布尔值"});
                    }
                } else if (key == "selfQQNumber") {
                    if (!field.is_number_integer() || (!field.is_number_unsigned() && field.get<i64>() < 0)) {
                        return std::unexpected(ConfigError{
                          .type = ConfigErrorType::InvalidArgument, .message = "selfQQNumber 必须是非负整数"});
                    }
                } else if (std::ranges::find(floatFields, key) != floatFields.end()) {
                    if (!field.is_number() || !std::isfinite(field.get<f64>())) {
                        return std::unexpected(
                          ConfigError{.type = ConfigErrorType::InvalidArgument, .message = key + " 必须是有限数值"});
                    }
                    if (const auto number = field.get<f64>();
                      (key == "temperature" && (number < 0.0 || number > 2.0)) ||
                      ((key == "topP" || key == "minConfidence") && (number < 0.0 || number > 1.0))) {
                        return std::unexpected(
                          ConfigError{.type = ConfigErrorType::InvalidArgument, .message = key + " 超出允许范围"});
                    }
                } else if (std::ranges::find(stringFields, key) != stringFields.end()) {
                    if (!field.is_string()) {
                        return std::unexpected(
                          ConfigError{.type = ConfigErrorType::InvalidArgument, .message = key + " 必须是字符串"});
                    }
                }
            }
            if (value.contains("personCompressionTriggerTokens") && value.contains("personCompressionTargetTokens")) {
                const auto trigger = getInt(value, "personCompressionTriggerTokens");
                if (const auto target = getInt(value, "personCompressionTargetTokens");
                  trigger > 0 && (target <= 0 || target >= trigger)) {
                    return std::unexpected(ConfigError{
                      .type = ConfigErrorType::InvalidArgument, .message = "人物压缩目标必须大于 0 且小于触发 Token"});
                }
            }
            return {};
        }
        /// @brief 从已经校验的模型配置 JSON 加载单个角色。
        /// @param llm 已校验的完整模型配置对象。
        /// @param name 配置名（router/executor/executorThinking/image/memory 等）
        /// @param apiConfig 输出的 API 配置
        /// @param modelParams 模型参数（可为 nullptr，表示不加载）
        void loadLLMConfig(const json &llm, const std::string_view name, LLMApiConfig &apiConfig,
          LLMModelParams *modelParams = nullptr) {
            const auto &cfg = llm.at(std::string(name));
            if (cfg.is_null()) {
                return;
            }

            apiConfig.apiKey = trim(getStr(cfg, "apiKey"));
            apiConfig.baseUrl = trim(getStr(cfg, "baseUrl"));
            apiConfig.path = trim(getStr(cfg, "path"));
            apiConfig.model = trim(getStr(cfg, "model"));
            apiConfig.timeoutSeconds = getInt(cfg, "timeoutSeconds");
            apiConfig.maxRetries = getInt(cfg, "maxRetries");
            apiConfig.proxyEnabled = getBool(cfg, "proxyEnabled");
            apiConfig.proxyUrl = trim(getStr(cfg, "proxyUrl"));
            if (cfg.contains("reasoningEffort")) {
                apiConfig.reasoningEffort = getStr(cfg, "reasoningEffort");
            }

            if (modelParams) {
                modelParams->maxTokens = getInt(cfg, "maxTokens");
                modelParams->temperature = getDouble(cfg, "temperature");
                modelParams->topP = getDouble(cfg, "topP");
                const bool isReplyModel = name == "executor" || name == "executorFallback";
                modelParams->promptCacheKeyEnabled = isReplyModel && getBool(cfg, "promptCacheKeyEnabled", false);
                modelParams->sessionMarkerEnabled = isReplyModel && getBool(cfg, "sessionMarkerEnabled", false);
            }
        }
    } // namespace

    auto Config::instance() -> Config & {
        static Config config{};
        return config;
    }


    auto Config::loadValues(const json &value) -> std::expected<void, ConfigError> {
        const auto &llm = value.at("llm");
        for (const auto *role: {"router", "executor", "executorFallback", "executorThinking", "image",
               "imageGeneration", "memory", "embedding", "jev", "asr"}) {
            const auto &model = llm.at(role);
            if (auto result = validateFields(model); !result) {
                return result;
            }
            if (getBool(model, "proxyEnabled")) {
                try {
                    // Drogon 在构造时解析代理地址，发送请求时才建立连接。
                    drogon::HttpClient::newHttpClientWithProxy("http://localhost", trim(getStr(model, "proxyUrl")));
                } catch (const std::invalid_argument &) {
                    return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
                      .message = std::format("{} 的代理地址必须为 http://主机[:端口]", role)});
                }
            }
        }
        const auto &asr = llm.at("asr");
        if (!trim(getStr(asr, "apiKey")).empty()) {
            const auto url = trim(getStr(asr, "baseUrl"));
            const auto path = trim(getStr(asr, "path"));
            if ((!url.starts_with("https://") && !url.starts_with("http://")) || path.empty()) {
                return std::unexpected(ConfigError{
                  .type = ConfigErrorType::InvalidArgument, .message = "语音识别需要 HTTP(S) 接口地址和请求路径"});
            }
        }
        for (const auto *section: {"qq", "memory", "execution"}) {
            if (auto result = validateFields(value.at(section)); !result) {
                return result;
            }
        }
        loadLLMConfig(llm, "router", router, &routerParams);
        loadLLMConfig(llm, "executor", executor, &executorParams);
        loadLLMConfig(llm, "executorFallback", executorFallback, &executorFallbackParams);
        loadLLMConfig(llm, "executorThinking", executorThinking, &executorThinkingParams);
        loadLLMConfig(llm, "image", image, &imageParams);
        loadLLMConfig(llm, "imageGeneration", imageGeneration);
        imageGeneration.apiType = getStr(llm.at("imageGeneration"), "apiType", "openrouter");
        imageGeneration.editPath = trim(getStr(llm.at("imageGeneration"), "editPath", "/images/edits"));
        loadLLMConfig(llm, "memory", memory, &memoryParams);
        loadLLMConfig(llm, "embedding", embedding);
        loadLLMConfig(llm, "jev", jev);
        jevEnabled = getBool(llm.at("jev"), "enabled", false);
        const f64 configuredJevConfidence = getDouble(llm.at("jev"), "minConfidence", 0.6);
        jevMinConfidence =
          std::isfinite(configuredJevConfidence) && configuredJevConfidence >= 0.0 && configuredJevConfidence <= 1.0
            ? configuredJevConfidence
            : 0.6;

        execution.maxToolRounds.store(
          getInt(value.at("execution"), "maxToolRounds", ExecutionSettings::kDefaultMaxToolRounds),
          std::memory_order_relaxed);
        execution.replyDelaySeconds.store(
          getDouble(value.at("execution"), "replyDelaySeconds", 0.0), std::memory_order_relaxed);

        // 加载记忆配置
        if (const auto &memCfg = value.at("memory"); !memCfg.is_null()) {
            affinityEnabled.store(memCfg.value("affinityEnabled", true), std::memory_order_relaxed);
            contextWindowLimit = getInt(memCfg, "contextWindowLimit");
            sharedConversationMessageCount = std::max(getInt(memCfg, "sharedConversationMessageCount", 10), 1);
            memorySummaryTriggerCount = getInt(memCfg, "memorySummaryTriggerCount");
            memorySummaryBatchSize = getInt(memCfg, "memorySummaryBatchSize");
            memorySummaryContextCount = getInt(memCfg, "memorySummaryContextCount");
            conversationSummaryMaxChars.store(
              getInt(memCfg, "conversationSummaryMaxChars", 100), std::memory_order_relaxed);
            conversationSummaryMaxCount.store(
              getInt(memCfg, "conversationSummaryMaxCount", 10), std::memory_order_relaxed);
            personMemoryEntryMaxChars.store(getInt(memCfg, "personMemoryEntryMaxChars", 30), std::memory_order_relaxed);
            longTermMemoryEntryMaxChars.store(
              getInt(memCfg, "longTermMemoryEntryMaxChars", 100), std::memory_order_relaxed);
            personProfileEntryMaxChars.store(
              getInt(memCfg, "personProfileEntryMaxChars", 50), std::memory_order_relaxed);
            personCompressionTriggerTokens.store(
              getInt(memCfg, "personCompressionTriggerTokens", 0), std::memory_order_relaxed);
            personCompressionTargetTokens.store(
              getInt(memCfg, "personCompressionTargetTokens", 1500), std::memory_order_relaxed);
            personProfileMaxChars.store(getInt(memCfg, "personProfileMaxChars", 300), std::memory_order_relaxed);
            personRelationshipEntryMaxChars.store(
              getInt(memCfg, "personRelationshipEntryMaxChars", 60), std::memory_order_relaxed);
            personRelationshipMaxChars.store(
              getInt(memCfg, "personRelationshipMaxChars", 150), std::memory_order_relaxed);
            personInteractionEntryMaxChars.store(
              getInt(memCfg, "personInteractionEntryMaxChars", 60), std::memory_order_relaxed);
            personInteractionMaxChars.store(
              getInt(memCfg, "personInteractionMaxChars", 250), std::memory_order_relaxed);
            jevWindowSize.store(getInt(memCfg, "jevWindowSize", 10), std::memory_order_relaxed);
            longTermRecallThreshold = getDouble(memCfg, "longTermRecallThreshold");
            longTermInjectThreshold = getDouble(memCfg, "longTermInjectThreshold");
            if (contextWindowLimit <= 0) {
                contextWindowLimit = 100;
            }
            if (memorySummaryTriggerCount <= 0) {
                memorySummaryTriggerCount = 100;
            }
            if (memorySummaryBatchSize <= 0 || memorySummaryBatchSize > memorySummaryTriggerCount) {
                memorySummaryBatchSize = std::max(memorySummaryTriggerCount / 2, 1);
            }
            if (memorySummaryContextCount < 0) {
                memorySummaryContextCount = 0;
            }
            if (longTermRecallThreshold <= 0.0 || longTermRecallThreshold >= 1.0) {
                longTermRecallThreshold = 0.65;
            }
            if (longTermInjectThreshold <= 0.0 || longTermInjectThreshold >= 1.0) {
                longTermInjectThreshold = 0.45;
            }
        }

        // 加载 QQ Bot 配置
        if (const auto &qqCfg = value.at("qq"); !qqCfg.is_null()) {
            accessToken = trim(getStr(qqCfg, "accessToken"));
            selfQQNumber = qqCfg.at("selfQQNumber").get<u64>();
            defaultPrivateEnabled.store(getBool(qqCfg, "defaultPrivateEnabled", false), std::memory_order_relaxed);
            oneBotImplementation = getStr(qqCfg, "oneBotImplementation", "napcat");
            oneBotTransport = getStr(qqCfg, "oneBotTransport", "http");
            qqHttpHost = trim(getStr(qqCfg, "qqHttpHost"));
            qqWebSocketHost = trim(getStr(qqCfg, "qqWebSocketHost"));
            if (qqCfg.contains("botName")) {
                botName = getStr(qqCfg, "botName");
            }
            if (oneBotTransport != "http" && oneBotTransport != "websocket" && oneBotTransport != "reverse_websocket") {
                oneBotTransport = "http";
            }
        }

        return {};
    }


    void Config::applyValues(Config &value) {
        for (const auto *role: {"router", "executor", "executorFallback", "executorThinking", "image",
               "imageGeneration", "memory", "embedding", "jev"}) {
            applyLLMValues(role, value);
        }
        applyQQValues(value);
        applyMemoryValues(value);
        execution.maxToolRounds.store(
          value.execution.maxToolRounds.load(std::memory_order_relaxed), std::memory_order_relaxed);
        execution.replyDelaySeconds.store(
          value.execution.replyDelaySeconds.load(std::memory_order_relaxed), std::memory_order_relaxed);
    }

    void Config::applyLLMValues(const std::string_view name, Config &value) {
        if (name == "router") {
            router = std::move(value.router);
            routerParams = value.routerParams;
        } else if (name == "executor") {
            executor = std::move(value.executor);
            executorParams = value.executorParams;
        } else if (name == "executorFallback") {
            executorFallback = std::move(value.executorFallback);
            executorFallbackParams = value.executorFallbackParams;
        } else if (name == "executorThinking") {
            executorThinking = std::move(value.executorThinking);
            executorThinkingParams = value.executorThinkingParams;
        } else if (name == "image") {
            image = std::move(value.image);
            imageParams = value.imageParams;
        } else if (name == "imageGeneration") {
            imageGeneration = std::move(value.imageGeneration);
        } else if (name == "memory") {
            memory = std::move(value.memory);
            memoryParams = value.memoryParams;
        } else if (name == "embedding") {
            embedding = std::move(value.embedding);
        } else if (name == "jev") {
            jev = std::move(value.jev);
            jevEnabled = value.jevEnabled;
            jevMinConfidence = value.jevMinConfidence;
        }
    }

    auto Config::enabledJevRoutingConfig() const -> std::optional<JevRoutingConfig> {
        std::scoped_lock lock(m_updateMutex);
        if (!jevEnabled) {
            return std::nullopt;
        }
        return JevRoutingConfig{.api = jev, .minConfidence = jevMinConfidence};
    }

    auto Config::oneBotSnapshot() const -> json {
        std::scoped_lock lock(m_updateMutex);
        return {{"oneBotImplementation", oneBotImplementation}, {"oneBotTransport", oneBotTransport},
          {"qqHttpHost", qqHttpHost}, {"qqWebSocketHost", qqWebSocketHost}, {"accessToken", accessToken},
          {"selfQQNumber", selfQQNumber}, {"revision", m_oneBotRevision}};
    }

    void Config::applyQQValues(Config &value) {
        if (oneBotImplementation != value.oneBotImplementation || oneBotTransport != value.oneBotTransport ||
            qqHttpHost != value.qqHttpHost || qqWebSocketHost != value.qqWebSocketHost ||
            accessToken != value.accessToken || selfQQNumber != value.selfQQNumber) {
            ++m_oneBotRevision;
        }
        oneBotImplementation = std::move(value.oneBotImplementation);
        accessToken = std::move(value.accessToken);
        selfQQNumber = value.selfQQNumber;
        defaultPrivateEnabled.store(
          value.defaultPrivateEnabled.load(std::memory_order_relaxed), std::memory_order_relaxed);
        oneBotTransport = std::move(value.oneBotTransport);
        qqHttpHost = std::move(value.qqHttpHost);
        qqWebSocketHost = std::move(value.qqWebSocketHost);
        botName = std::move(value.botName);
    }

    void Config::applyMemoryValues(const Config &value) {
        affinityEnabled.store(value.affinityEnabled.load(std::memory_order_relaxed), std::memory_order_relaxed);
        contextWindowLimit = value.contextWindowLimit;
        sharedConversationMessageCount.store(
          value.sharedConversationMessageCount.load(std::memory_order_relaxed), std::memory_order_relaxed);
        memorySummaryTriggerCount = value.memorySummaryTriggerCount;
        memorySummaryBatchSize = value.memorySummaryBatchSize;
        memorySummaryContextCount = value.memorySummaryContextCount;
        conversationSummaryMaxChars.store(
          value.conversationSummaryMaxChars.load(std::memory_order_relaxed), std::memory_order_relaxed);
        conversationSummaryMaxCount.store(
          value.conversationSummaryMaxCount.load(std::memory_order_relaxed), std::memory_order_relaxed);
        personMemoryEntryMaxChars.store(
          value.personMemoryEntryMaxChars.load(std::memory_order_relaxed), std::memory_order_relaxed);
        longTermMemoryEntryMaxChars.store(
          value.longTermMemoryEntryMaxChars.load(std::memory_order_relaxed), std::memory_order_relaxed);
        personProfileEntryMaxChars.store(
          value.personProfileEntryMaxChars.load(std::memory_order_relaxed), std::memory_order_relaxed);
        personCompressionTriggerTokens.store(
          value.personCompressionTriggerTokens.load(std::memory_order_relaxed), std::memory_order_relaxed);
        personCompressionTargetTokens.store(
          value.personCompressionTargetTokens.load(std::memory_order_relaxed), std::memory_order_relaxed);
        personProfileMaxChars.store(
          value.personProfileMaxChars.load(std::memory_order_relaxed), std::memory_order_relaxed);
        personRelationshipEntryMaxChars.store(
          value.personRelationshipEntryMaxChars.load(std::memory_order_relaxed), std::memory_order_relaxed);
        personRelationshipMaxChars.store(
          value.personRelationshipMaxChars.load(std::memory_order_relaxed), std::memory_order_relaxed);
        personInteractionEntryMaxChars.store(
          value.personInteractionEntryMaxChars.load(std::memory_order_relaxed), std::memory_order_relaxed);
        personInteractionMaxChars.store(
          value.personInteractionMaxChars.load(std::memory_order_relaxed), std::memory_order_relaxed);
        jevWindowSize.store(value.jevWindowSize.load(std::memory_order_relaxed), std::memory_order_relaxed);
        longTermRecallThreshold = value.longTermRecallThreshold;
        longTermInjectThreshold = value.longTermInjectThreshold;
    }

    auto Config::initialize(const std::string_view path) -> std::expected<void, ConfigError> {
        std::scoped_lock lock(m_updateMutex);
        Config next;
        return ConfigStore::initialize(path, [&next](const json &value) -> std::expected<void, ConfigError> {
            return next.loadValues(value);
        }).transform([this, &next] -> void {
            applyValues(next);
            Logger::info(std::nullopt, "Config", "配置读取和运行时加载完成");
        });
    }

    auto Config::getLLMConfig(const std::string &name) const -> json { return ConfigStore::getLLMConfig(name); }
    auto Config::getAllLLMConfigs() const -> json { return ConfigStore::getAllLLMConfigs(); }
    auto Config::getQQConfig() const -> json { return ConfigStore::getQQConfig(); }
    auto Config::getMemoryConfig() const -> json { return ConfigStore::getMemoryConfig(); }
    auto Config::getExecutionConfig() const -> json {
        std::scoped_lock lock(m_updateMutex);
        auto result = ConfigStore::getExecutionConfig();
        result["defaultPrivateEnabled"] = defaultPrivateEnabled.load(std::memory_order_relaxed);
        return result;
    }
    auto Config::getMcpConfig() const -> json { return ConfigStore::getMcpConfig(); }
    auto Config::getActivitiesConfig() const -> json { return ConfigStore::getActivitiesConfig(); }
    auto Config::saveActivitiesConfig(const json &value) -> std::expected<void, ConfigError> {
        std::scoped_lock lock(m_updateMutex);
        Config next;
        return ConfigStore::saveActivitiesConfig(
          value, [&next](const json &stored) -> std::expected<void, ConfigError> { return next.loadValues(stored); });
    }
    auto Config::getBuiltinToolsConfig() const -> json { return ConfigStore::getBuiltinToolsConfig(); }
    auto Config::saveBuiltinToolsConfig(const json &value) -> std::expected<void, ConfigError> {
        std::scoped_lock lock(m_updateMutex);
        Config next;
        return ConfigStore::saveBuiltinToolsConfig(
          value, [&next](const json &stored) -> std::expected<void, ConfigError> { return next.loadValues(stored); });
    }
    auto Config::saveMcpConfig(const json &value) -> std::expected<void, ConfigError> {
        std::scoped_lock lock(m_updateMutex);
        Config next;
        return ConfigStore::saveMcpConfig(
          value, [&next](const json &stored) -> std::expected<void, ConfigError> { return next.loadValues(stored); });
    }

    auto Config::saveLLMConfig(const std::string &name, const json &value) -> std::expected<void, ConfigError> {
        std::scoped_lock lock(m_updateMutex);
        if (auto result = validateFields(value); !result) {
            return result;
        }
        Config next;
        return ConfigStore::saveLLMConfig(name, value, [&next](const json &stored) -> std::expected<void, ConfigError> {
            return next.loadValues(stored);
        }).transform([this, &next, &name] -> void { applyLLMValues(name, next); });
    }

    auto Config::saveQQConfig(const json &value) -> std::expected<void, ConfigError> {
        std::scoped_lock lock(m_updateMutex);
        auto normalized = value;
        if (normalized.is_object() && !normalized.contains("oneBotImplementation")) {
            normalized["oneBotImplementation"] = oneBotImplementation;
        }
        // 管理界面以十进制字符串提交 用户 ID，存储与运行时继续使用 u64。
        if (normalized.is_object() && normalized.contains("selfQQNumber") && normalized["selfQQNumber"].is_string()) {
            const auto number = tryParseUInt64(normalized["selfQQNumber"].get<std::string>());
            if (!number) {
                return std::unexpected(ConfigError{
                  .type = ConfigErrorType::InvalidArgument, .message = "selfQQNumber 必须是 u64 范围内的非负整数"});
            }
            normalized["selfQQNumber"] = *number;
        }
        if (auto result = validateFields(normalized); !result) {
            return result;
        }
        const auto transport = getStr(value, "oneBotTransport", "http");
        normalized["oneBotTransport"] =
          (transport == "websocket" || transport == "reverse_websocket") ? transport : "http";
        if (transport == "reverse_websocket" && trim(getStr(normalized, "accessToken")).empty()) {
            return std::unexpected(
              ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "反向 WebSocket 必须配置 Access Token"});
        }
        Config next;
        return ConfigStore::saveQQConfig(normalized, [&next](const json &stored) -> std::expected<void, ConfigError> {
            return next.loadValues(stored);
        }).transform([this, &next] -> void { applyQQValues(next); });
    }

    auto Config::saveMemoryConfig(const json &value) -> std::expected<void, ConfigError> {
        std::scoped_lock lock(m_updateMutex);
        if (auto result = validateFields(value); !result) {
            return result;
        }
        json normalized = value;
        if (!normalized.contains("personCompressionTriggerTokens")) {
            normalized["personCompressionTriggerTokens"] =
              personCompressionTriggerTokens.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("personCompressionTargetTokens")) {
            normalized["personCompressionTargetTokens"] = personCompressionTargetTokens.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("conversationSummaryMaxChars")) {
            normalized["conversationSummaryMaxChars"] = conversationSummaryMaxChars.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("conversationSummaryMaxCount")) {
            normalized["conversationSummaryMaxCount"] = conversationSummaryMaxCount.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("personMemoryEntryMaxChars")) {
            normalized["personMemoryEntryMaxChars"] = personMemoryEntryMaxChars.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("longTermMemoryEntryMaxChars")) {
            normalized["longTermMemoryEntryMaxChars"] = longTermMemoryEntryMaxChars.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("personProfileEntryMaxChars")) {
            normalized["personProfileEntryMaxChars"] = personProfileEntryMaxChars.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("personProfileMaxChars")) {
            normalized["personProfileMaxChars"] = personProfileMaxChars.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("personRelationshipEntryMaxChars")) {
            normalized["personRelationshipEntryMaxChars"] =
              personRelationshipEntryMaxChars.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("personRelationshipMaxChars")) {
            normalized["personRelationshipMaxChars"] = personRelationshipMaxChars.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("personInteractionEntryMaxChars")) {
            normalized["personInteractionEntryMaxChars"] =
              personInteractionEntryMaxChars.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("personInteractionMaxChars")) {
            normalized["personInteractionMaxChars"] = personInteractionMaxChars.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("jevWindowSize")) {
            normalized["jevWindowSize"] = jevWindowSize.load(std::memory_order_relaxed);
        }
        if (!normalized.contains("affinityEnabled")) {
            normalized["affinityEnabled"] = affinityEnabled.load(std::memory_order_relaxed);
        }
        normalized.erase("routerWindowTriggerCount");
        normalized.erase("routerWindowKeepCount");
        if (auto result = validateFields(normalized); !result) {
            return result;
        }
        if (normalized.contains("sharedConversationMessageCount") &&
            getInt(normalized, "sharedConversationMessageCount") <= 0) {
            return std::unexpected(
              ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "每会话共享消息数必须大于 0"});
        }
        if (getInt(normalized, "contextWindowLimit") <= 0) {
            normalized["contextWindowLimit"] = contextWindowLimit;
        }
        if (getInt(normalized, "memorySummaryTriggerCount") <= 0) {
            normalized["memorySummaryTriggerCount"] = memorySummaryTriggerCount;
        }
        if (getInt(normalized, "memorySummaryBatchSize") <= 0 ||
            getInt(normalized, "memorySummaryBatchSize") > getInt(normalized, "memorySummaryTriggerCount")) {
            normalized["memorySummaryBatchSize"] = getInt(normalized, "memorySummaryTriggerCount") / 2;
        }
        if (getInt(normalized, "memorySummaryContextCount") < 0) {
            normalized["memorySummaryContextCount"] = memorySummaryContextCount;
        }
        // 召回阈值: 必须在 (0,1) 开区间内
        if (getDouble(normalized, "longTermRecallThreshold") <= 0.0 ||
            getDouble(normalized, "longTermRecallThreshold") >= 1.0) {
            normalized["longTermRecallThreshold"] = longTermRecallThreshold;
        }
        // 注入阈值: 必须在 (0,1) 开区间内
        if (getDouble(normalized, "longTermInjectThreshold") <= 0.0 ||
            getDouble(normalized, "longTermInjectThreshold") >= 1.0) {
            normalized["longTermInjectThreshold"] = longTermInjectThreshold;
        }

        Config next;
        return ConfigStore::saveMemoryConfig(normalized,
          [&next](const json &stored) -> std::expected<void, ConfigError> { return next.loadValues(stored); })
          .transform([this, &next] -> void { applyMemoryValues(next); });
    }

    auto Config::saveExecutionConfig(const json &value) -> std::expected<void, ConfigError> {
        std::scoped_lock lock(m_updateMutex);
        if (auto result = validateFields(value); !result) {
            return result;
        }
        Config next;
        return ConfigStore::saveExecutionConfig(value, [&next](const json &stored) -> std::expected<void, ConfigError> {
            return next.loadValues(stored);
        }).transform([this, &next] -> void {
            defaultPrivateEnabled.store(
              next.defaultPrivateEnabled.load(std::memory_order_relaxed), std::memory_order_relaxed);
            execution.maxToolRounds.store(
              next.execution.maxToolRounds.load(std::memory_order_relaxed), std::memory_order_relaxed);
            execution.replyDelaySeconds.store(
              next.execution.replyDelaySeconds.load(std::memory_order_relaxed), std::memory_order_relaxed);
        });
    }
} // namespace insoulforge
