/// @file Config.cpp
/// @brief 全局配置管理 - 实现

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <set>
#include <stdexcept>

#include <drogon/HttpClient.h>

#include <infrastructure/CommonUtil.hpp>
#include <infrastructure/config/Config.hpp>
#include <infrastructure/config/ConfigStore.hpp>
#include <infrastructure/logging/Logger.hpp>

namespace insoulforge {
    namespace {
        constexpr std::array kLlmRoles{"routerLlm", "routerJev", "executor", "executorThinking", "image", "asr",
          "imageGeneration", "memory", "embedding"};

        /// @brief 检查已知字段，避免类型转换静默截断小数、溢出或使用空字符串。
        auto validateFields(const json &value) -> std::expected<void, ConfigError> {
            if (!value.is_object()) {
                return std::unexpected(
                  ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "配置必须是 JSON 对象"});
            }
            for (const auto &[key, field]: value.items()) {
                constexpr std::array floatFields{
                  "temperature", "topP", "minConfidence", "longTermRecallThreshold", "longTermInjectThreshold"};
                constexpr std::array stringFields{"presetId", "apiKey", "baseUrl", "path", "model", "reasoningEffort",
                  "accessToken", "oneBotTransport", "qqHttpHost", "qqWebSocketHost", "botName", "proxyUrl"};
                constexpr std::array integerFields{"maxTokens", "contextWindowLimit", "memorySummaryTriggerCount",
                  "memorySummaryBatchSize", "memorySummaryContextCount", "conversationSummaryMaxChars",
                  "conversationSummaryMaxCount", "personMemoryEntryMaxChars", "longTermMemoryEntryMaxChars",
                  "personProfileEntryMaxChars", "personProfileMaxChars", "personRelationshipEntryMaxChars",
                  "personRelationshipMaxChars", "personInteractionEntryMaxChars", "personInteractionMaxChars",
                  "routerWindowSize", "maxToolRounds", "sharedConversationMessageCount", "timeoutSeconds", "maxRetries",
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
                        ((key == "routerWindowSize" || key == "conversationSummaryMaxChars" ||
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
                           key == "routerJevEnabled" || key == "proxyEnabled") {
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

        // 新提交的草稿与保存请求遵循表单下限，保留旧配置文件的加载兼容性。
        auto validateModelInput(const json &value) -> std::expected<void, ConfigError> {
            if (auto result = validateFields(value); !result) {
                return result;
            }
            if (value.contains("maxTokens") && value.at("maxTokens") < 1) {
                return std::unexpected(
                  ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "maxTokens 必须是大于 0 的整数"});
            }
            return {};
        }

        auto validateProxy(const json &model, std::string_view label) -> std::expected<void, ConfigError> {
            if (getBool(model, "proxyEnabled")) {
                try {
                    // Drogon 在构造时解析代理地址，发送请求时才建立连接。
                    drogon::HttpClient::newHttpClientWithProxy("http://localhost", trim(getStr(model, "proxyUrl")));
                } catch (const std::invalid_argument &) {
                    return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
                      .message = std::format("{} 的代理地址必须为 http://主机[:端口]", label)});
                }
            }
            return {};
        }

        void loadApiFields(const json &cfg, LLMApiConfig &apiConfig) {
            apiConfig.apiKey = trim(getStr(cfg, "apiKey"));
            apiConfig.baseUrl = trim(getStr(cfg, "baseUrl"));
            apiConfig.path = trim(getStr(cfg, "path"));
            apiConfig.model = trim(getStr(cfg, "model"));
            apiConfig.timeoutSeconds = getInt(cfg, "timeoutSeconds", apiConfig.timeoutSeconds);
            apiConfig.maxRetries = getInt(cfg, "maxRetries");
            apiConfig.proxyEnabled = getBool(cfg, "proxyEnabled");
            apiConfig.proxyUrl = trim(getStr(cfg, "proxyUrl"));
            if (cfg.contains("reasoningEffort")) {
                apiConfig.reasoningEffort = getStr(cfg, "reasoningEffort");
            }
        }

        auto parseModelFields(const json &cfg, const bool isReplyModel) -> ChatModelConfig {
            ChatModelConfig item;
            loadApiFields(cfg, item.api);
            item.params.maxTokens = getInt(cfg, "maxTokens", item.params.maxTokens);
            item.params.temperature = getDouble(cfg, "temperature", item.params.temperature);
            item.params.topP = getDouble(cfg, "topP", item.params.topP);
            item.params.promptCacheKeyEnabled = isReplyModel && getBool(cfg, "promptCacheKeyEnabled", false);
            item.params.sessionMarkerEnabled = isReplyModel && getBool(cfg, "sessionMarkerEnabled", false);
            return item;
        }

        auto loadChatList(const json &list, const bool isReplyModel) -> std::vector<ChatModelConfig> {
            std::vector<ChatModelConfig> result;
            result.reserve(list.size());
            for (const auto &cfg: list) {
                result.push_back(parseModelFields(cfg, isReplyModel));
            }
            return result;
        }
    } // namespace

    auto Config::validateActionCriteria(const json &criteria) -> std::expected<void, ConfigError> {
        if (!criteria.is_object() || criteria.size() != 3) {
            return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
              .message = "Router Jev 回复判定文案必须包含 skip、reply 和 unclear"});
        }
        for (const auto *choice: {"skip", "reply", "unclear"}) {
            const auto &text = atOrNull(criteria, choice);
            if (!text.is_string() || trim(text.get<std::string>()).empty()) {
                return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
                  .message = std::format("Router Jev 的 {} 判定文案必须是非空字符串", choice)});
            }
        }
        return {};
    }

    auto Config::parseModelDraft(const json &model, const std::string_view role)
      -> std::expected<ChatModelConfig, ConfigError> {
        if (!role.empty() && std::ranges::find(kLlmRoles, role) == kLlmRoles.end()) {
            return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "未知的模型用途"});
        }
        if (auto result = validateModelInput(model); !result) {
            return std::unexpected(result.error());
        }
        if (auto result = validateProxy(model, "模型"); !result) {
            return std::unexpected(result.error());
        }
        return parseModelFields(model, role == "executor");
    }

    auto Config::instance() -> Config & {
        static Config config{};
        return config;
    }

    auto Config::loadValues(const json &value) -> std::expected<void, ConfigError> {
        auto llm = value.at("llm");
        if (!llm.is_object()) {
            return std::unexpected(
              ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "llm 配置必须是 JSON 对象"});
        }
        const auto &presets = llm.at("presets");
        if (!presets.is_array()) {
            return std::unexpected(
              ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "模型预设必须为数组"});
        }
        std::set<std::string> ids, names;
        for (const auto &preset: presets) {
            if (auto result = validateFields(preset); !result) {
                return result;
            }
            const auto id = trim(getStr(preset, "id"));
            const auto name = trim(getStr(preset, "name"));
            const auto url = trim(getStr(preset, "baseUrl", ""));
            if (!preset.contains("id") || !preset.at("id").is_string() || !preset.contains("name") ||
                !preset.at("name").is_string() || id.empty() || name.empty() || !ids.insert(id).second ||
                !names.insert(name).second) {
                return std::unexpected(
                  ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "模型预设标识和名称不能为空或重复"});
            }
            if ((!url.starts_with("https://") && !url.starts_with("http://")) ||
                trim(getStr(preset, "apiKey", "")).empty()) {
                return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
                  .message = std::format("请填写模型预设“{}”的 HTTP(S) 接口地址和 API 密钥", name)});
            }
            if (auto result = validateProxy(preset, name); !result) {
                return result;
            }
        }
        if (llm.contains("routerJevEnabled") && !llm.at("routerJevEnabled").is_boolean()) {
            return std::unexpected(
              ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "routerJevEnabled 必须是布尔值"});
        }
        const auto &criteria = llm.at("routerJevActionCriteria");
        if (auto result = validateActionCriteria(criteria); !result) {
            return result;
        }
        for (const auto *role: kLlmRoles) {
            auto &models = llm.at(role);
            if (!models.is_array() || models.empty() || models.size() > kMaxModelsPerRole) {
                return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
                  .message = std::format("{} 必须包含 1～{} 项模型配置", role, kMaxModelsPerRole)});
            }
            for (auto &model: models) {
                if (auto result = validateFields(model); !result) {
                    return result;
                }
                if (model.contains("presetId")) {
                    const auto id = trim(getStr(model, "presetId"));
                    const auto preset =
                      std::ranges::find_if(presets, [&](const json &entry) { return trim(getStr(entry, "id")) == id; });
                    if (preset == presets.end()) {
                        return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
                          .message = std::format("{} 引用的模型预设不存在，请先解除关联再删除", role)});
                    }
                    model["apiKey"] = preset->at("apiKey");
                    model["baseUrl"] = preset->at("baseUrl");
                    model["proxyEnabled"] = getBool(*preset, "proxyEnabled", false);
                    model["proxyUrl"] = getStr(*preset, "proxyUrl", "");
                    if (std::string_view(role) != "asr" && !trim(getStr(*preset, "model")).empty()) {
                        model["model"] = preset->at("model");
                    }
                    if (!trim(getStr(*preset, "path", "")).empty()) {
                        model["path"] = preset->at("path");
                    }
                } else if (auto result = validateProxy(model, role); !result) {
                    return result;
                }
                if (std::string_view(role) == "asr" && !trim(getStr(model, "apiKey")).empty()) {
                    const auto url = trim(getStr(model, "baseUrl"));
                    const auto path = trim(getStr(model, "path"));
                    if ((!url.starts_with("https://") && !url.starts_with("http://")) || path.empty()) {
                        return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
                          .message = "语音识别需要 HTTP(S) 接口地址和请求路径"});
                    }
                }
            }
        }
        for (const auto *section: {"qq", "memory", "execution"}) {
            if (auto result = validateFields(value.at(section)); !result) {
                return result;
            }
        }

        routerLlm = loadChatList(llm.at("routerLlm"), false);
        executor = loadChatList(llm.at("executor"), true);
        executorThinking = loadChatList(llm.at("executorThinking"), false);
        image = loadChatList(llm.at("image"), false);
        memory = loadChatList(llm.at("memory"), false);

        routerJevEnabled = getBool(llm, "routerJevEnabled", false);
        m_routerJevActionCriteria = criteria;
        routerJev.clear();
        for (const auto &cfg: llm.at("routerJev")) {
            JevModelConfig item;
            loadApiFields(cfg, item.api);
            const f64 confidence = getDouble(cfg, "minConfidence", 0.6);
            item.minConfidence = std::isfinite(confidence) && confidence >= 0.0 && confidence <= 1.0 ? confidence : 0.6;
            routerJev.push_back(std::move(item));
        }

        imageGeneration.clear();
        for (const auto &cfg: llm.at("imageGeneration")) {
            ImageGenerationConfig item;
            loadApiFields(cfg, item);
            item.apiType = getStr(cfg, "apiType", "openrouter");
            item.editPath = trim(getStr(cfg, "editPath", "/images/edits"));
            imageGeneration.push_back(std::move(item));
        }

        embedding.clear();
        for (const auto &cfg: llm.at("embedding")) {
            LLMApiConfig item;
            loadApiFields(cfg, item);
            embedding.push_back(std::move(item));
        }

        asr.clear();
        for (const auto &cfg: llm.at("asr")) {
            AsrModelConfig item;
            item.apiKey = trim(getStr(cfg, "apiKey"));
            item.baseUrl = trim(getStr(cfg, "baseUrl"));
            item.path = trim(getStr(cfg, "path"));
            item.timeoutSeconds = getInt(cfg, "timeoutSeconds", 90);
            item.proxyEnabled = getBool(cfg, "proxyEnabled");
            item.proxyUrl = trim(getStr(cfg, "proxyUrl"));
            asr.push_back(std::move(item));
        }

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
            routerWindowSize.store(getInt(memCfg, "routerWindowSize", 10), std::memory_order_relaxed);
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
        for (const auto *role: kLlmRoles) {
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
        if (name == "routerLlm") {
            routerLlm = std::move(value.routerLlm);
        } else if (name == "routerJev") {
            routerJev = std::move(value.routerJev);
            routerJevEnabled = value.routerJevEnabled;
            m_routerJevActionCriteria = std::move(value.m_routerJevActionCriteria);
        } else if (name == "executor") {
            executor = std::move(value.executor);
        } else if (name == "executorThinking") {
            executorThinking = std::move(value.executorThinking);
        } else if (name == "image") {
            image = std::move(value.image);
        } else if (name == "asr") {
            asr = std::move(value.asr);
        } else if (name == "imageGeneration") {
            imageGeneration = std::move(value.imageGeneration);
        } else if (name == "memory") {
            memory = std::move(value.memory);
        } else if (name == "embedding") {
            embedding = std::move(value.embedding);
        }
    }

    auto Config::routerLlmConfigs() const -> std::vector<ChatModelConfig> {
        std::scoped_lock lock(m_updateMutex);
        return routerLlm;
    }

    auto Config::routerJevConfigs() const -> std::vector<JevModelConfig> {
        std::scoped_lock lock(m_updateMutex);
        return routerJev;
    }

    auto Config::botNameSnapshot() const -> std::string {
        std::scoped_lock lock(m_updateMutex);
        return botName;
    }

    auto Config::enabledRouterJevSettings() const -> RouterJevSettings {
        std::scoped_lock lock(m_updateMutex);
        if (!routerJevEnabled) {
            return {};
        }
        return {.models = routerJev, .actionCriteria = m_routerJevActionCriteria, .botName = botName};
    }

    auto Config::isRouterJevEnabled() const -> bool {
        std::scoped_lock lock(m_updateMutex);
        return routerJevEnabled;
    }

    auto Config::executorConfigs() const -> std::vector<ChatModelConfig> {
        std::scoped_lock lock(m_updateMutex);
        return executor;
    }

    auto Config::executorThinkingConfigs() const -> std::vector<ChatModelConfig> {
        std::scoped_lock lock(m_updateMutex);
        return executorThinking;
    }

    auto Config::imageConfigs() const -> std::vector<ChatModelConfig> {
        std::scoped_lock lock(m_updateMutex);
        return image;
    }

    auto Config::asrConfigs() const -> std::vector<AsrModelConfig> {
        std::scoped_lock lock(m_updateMutex);
        return asr;
    }

    auto Config::imageGenerationConfigs() const -> std::vector<ImageGenerationConfig> {
        std::scoped_lock lock(m_updateMutex);
        return imageGeneration;
    }

    auto Config::memoryConfigs() const -> std::vector<ChatModelConfig> {
        std::scoped_lock lock(m_updateMutex);
        return memory;
    }

    auto Config::embeddingConfigs() const -> std::vector<LLMApiConfig> {
        std::scoped_lock lock(m_updateMutex);
        return embedding;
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
        routerWindowSize.store(value.routerWindowSize.load(std::memory_order_relaxed), std::memory_order_relaxed);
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
        const json *modelsPtr = nullptr;
        if (value.is_array()) {
            modelsPtr = &value;
        } else if (value.is_object()) {
            if (auto result = validateModelInput(value); !result) {
                return result;
            }
            if (value.contains("models") && value["models"].is_array()) {
                modelsPtr = &value["models"];
            }
        }
        if (modelsPtr) {
            for (const auto &item: *modelsPtr) {
                if (auto result = validateModelInput(item); !result) {
                    return result;
                }
            }
        }
        Config next;
        return ConfigStore::saveLLMConfig(name, value, [&next](const json &stored) -> std::expected<void, ConfigError> {
            return next.loadValues(stored);
        }).transform([this, &next, &name] -> void {
            if (name == "presets") {
                for (const auto *role: kLlmRoles) {
                    applyLLMValues(role, next);
                }
            } else {
                applyLLMValues(name, next);
            }
        });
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
        if (!value.is_object()) {
            return std::unexpected(
              ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "配置必须是 JSON 对象"});
        }
        json normalized = value;
        if (normalized.contains("jevWindowSize")) {
            if (!normalized.contains("routerWindowSize")) {
                normalized["routerWindowSize"] = normalized["jevWindowSize"];
            }
            normalized.erase("jevWindowSize");
        }
        if (auto result = validateFields(normalized); !result) {
            return result;
        }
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
        if (!normalized.contains("routerWindowSize")) {
            normalized["routerWindowSize"] = routerWindowSize.load(std::memory_order_relaxed);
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
