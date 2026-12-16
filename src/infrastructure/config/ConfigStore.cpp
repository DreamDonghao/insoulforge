/// @file ConfigStore.cpp
/// @brief 全局配置文件存储 - 实现

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <string_view>
#include <utility>

#include <cassert>

#include <infrastructure/CommonUtil.hpp>
#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/config/Config.hpp>
#include <infrastructure/config/ConfigMigration.hpp>
#include <infrastructure/config/ConfigStore.hpp>
#include <infrastructure/logging/Logger.hpp>

namespace insoulforge::ConfigStore {
    namespace {
        constexpr std::array kLlmRoles{"routerLlm", "routerJev", "executor", "executorThinking", "image", "asr",
          "imageGeneration", "memory", "embedding"};

        struct ConfigFileState {
            std::filesystem::path path;
            json content;
            std::mutex mutex;
            bool initialized = false;
        };

        auto state() -> ConfigFileState & {
            static ConfigFileState instance;
            return instance;
        }

        [[nodiscard]] auto isValidRoleName(const std::string_view name) -> bool {
            return std::ranges::find(kLlmRoles, name) != kLlmRoles.end();
        }

        auto withDefaultProxy(json model) -> json {
            model["proxyEnabled"] = false;
            model["proxyUrl"] = "";
            return model;
        }

        auto defaultChatConfig(const i32 maxTokens, const f64 temperature, const f64 topP,
          const i32 timeoutSeconds = 90, const i32 maxRetries = 3, const bool replyModel = false) -> json {
            json result = {{"apiKey", ""}, {"baseUrl", ""}, {"path", "/chat/completions"}, {"model", ""},
              {"maxTokens", maxTokens}, {"temperature", temperature}, {"topP", topP}, {"reasoningEffort", ""},
              {"timeoutSeconds", timeoutSeconds}, {"maxRetries", maxRetries}};
            if (replyModel) {
                result["promptCacheKeyEnabled"] = false;
                result["sessionMarkerEnabled"] = false;
            }
            return withDefaultProxy(std::move(result));
        }

        auto defaultEmbeddingConfig() -> json {
            return withDefaultProxy({{"apiKey", ""}, {"baseUrl", ""}, {"path", "/embeddings"}, {"model", ""},
              {"timeoutSeconds", 30}, {"maxRetries", 0}});
        }

        auto defaultImageGenerationConfig(const bool primary = true) -> json {
            return withDefaultProxy({{"apiKey", ""}, {"baseUrl", primary ? "https://api.openai.com/v1" : ""},
              {"path", "/images/generations"}, {"model", primary ? "gpt-image-2.5-flare" : ""}, {"apiType", "openai"},
              {"editPath", "/images/edits"}, {"timeoutSeconds", 180}, {"maxRetries", 0}});
        }

        /// @brief 默认使用 OpenRouter Decisions API，由用户显式启用 Router Jev。
        auto defaultRouterJevConfig() -> json {
            return withDefaultProxy(
              {{"apiKey", ""}, {"baseUrl", "https://openrouter.ai/api/alpha"}, {"path", "/decisions"},
                {"model", "~typesafe/jev-latest"}, {"minConfidence", 0.6}, {"timeoutSeconds", 10}, {"maxRetries", 0}});
        }

        auto defaultAsrConfig(const bool primary = true) -> json {
            return withDefaultProxy({{"apiKey", ""}, {"baseUrl", primary ? "https://api.deepseek.com" : ""},
              {"path", "/v1/tools/asr"}, {"timeoutSeconds", 90}});
        }

        auto defaultModelForRole(const std::string_view role, const size_t index) -> json {
            const bool primary = index == 0;
            if (role == "routerLlm") {
                return defaultChatConfig(100, 0.3, 0.9, 90, primary ? 3 : 0);
            }
            if (role == "routerJev") {
                return defaultRouterJevConfig();
            }
            if (role == "executor") {
                return defaultChatConfig(150, 0.7, 0.9, 90, primary ? 3 : 0, true);
            }
            if (role == "executorThinking") {
                return defaultChatConfig(512, 0.7, 0.9, 90, primary ? 3 : 0);
            }
            if (role == "image") {
                return defaultChatConfig(1024, 0.7, 0.9, 90, 0);
            }
            if (role == "imageGeneration") {
                return defaultImageGenerationConfig(primary);
            }
            if (role == "memory") {
                return defaultChatConfig(4000, 0.4, 0.9, 180, 0);
            }
            if (role == "embedding") {
                return defaultEmbeddingConfig();
            }
            return defaultAsrConfig(primary);
        }

        auto defaultConfig() -> json {
            json llm = {{"routerJevEnabled", false}, {"presets", json::array()}};
            llm["routerJevActionCriteria"] = {
              {"skip", "值得回应的内容已全部被回复覆盖，或仅剩广告、刷屏、无实质内容的表情复读及不宜插入的群友互聊"},
              {"reply",
                "仍有未覆盖且值得{botName}回应的问题、补充或反馈，或有感兴趣的分享、有梗可发挥的话题值得自然接续"},
              {"unclear", "无法确定已发送内容是否覆盖问题，或是否仍有值得回应的内容"},
            };
            for (const auto *role: kLlmRoles) {
                llm[role] = json::array({defaultModelForRole(role, 0)});
            }
            return {{"llm", std::move(llm)},
              {"qq",
                {{"accessToken", ""}, {"selfQQNumber", 0}, {"oneBotImplementation", "napcat"},
                  {"oneBotTransport", "websocket"}, {"qqHttpHost", "http://127.0.0.1:3000"},
                  {"qqWebSocketHost", "ws://127.0.0.1:3001"}, {"botName", "机器人"}, {"defaultPrivateEnabled", false}}},
              {"memory",
                {{"affinityEnabled", true}, {"contextWindowLimit", 100}, {"sharedConversationMessageCount", 10},
                  {"memorySummaryTriggerCount", 100}, {"memorySummaryBatchSize", 50}, {"memorySummaryContextCount", 10},
                  {"conversationSummaryMaxChars", 100}, {"conversationSummaryMaxCount", 10},
                  {"personMemoryEntryMaxChars", 30}, {"longTermMemoryEntryMaxChars", 100},
                  {"personCompressionTriggerTokens", 0}, {"personCompressionTargetTokens", 1500},
                  {"personProfileEntryMaxChars", 50}, {"personProfileMaxChars", 300},
                  {"personRelationshipEntryMaxChars", 60}, {"personRelationshipMaxChars", 150},
                  {"personInteractionEntryMaxChars", 60}, {"personInteractionMaxChars", 250}, {"routerWindowSize", 10},
                  {"longTermRecallThreshold", 0.65}, {"longTermInjectThreshold", 0.45}}},
              {"execution", {{"maxToolRounds", ExecutionSettings::kDefaultMaxToolRounds}, {"replyDelaySeconds", 0.0},
                              {"mcpToolPageSize", 10}, {"mcpMaxToolsPerEnable", 4}, {"mcpMaxToolsPerReply", 12}}},
              {"activities", {{"token", ""}, {"servers", json::array()}}}, {"builtinTools", json::object()},
              {"mcp", {{"servers", json::array()}}}};
        }

        auto validToolRounds(const json &value) -> bool {
            return value.is_number_integer() && value >= ExecutionSettings::kMinToolRounds &&
                   value <= ExecutionSettings::kMaxToolRounds;
        }

        auto validInteger(const json &value, const i32 maximum) -> bool {
            return value.is_number_integer() && value >= 1 && value <= maximum;
        }

        auto validReplyDelay(const json &value) -> bool {
            if (!value.is_number()) {
                return false;
            }
            const auto seconds = value.get<f64>();
            return seconds >= 0.0 && seconds <= ExecutionSettings::kMaxReplyDelaySeconds;
        }

        auto validMcpLimits(const json &value) -> bool {
            return validInteger(atOrNull(value, "mcpToolPageSize"), 50) &&
                   validInteger(atOrNull(value, "mcpMaxToolsPerEnable"), 20) &&
                   validInteger(atOrNull(value, "mcpMaxToolsPerReply"), 64) &&
                   value["mcpMaxToolsPerEnable"] <= value["mcpMaxToolsPerReply"];
        }

        /// @brief 启动时将类型不符或超出范围的执行参数恢复为默认值。
        auto normalizeExecutionConfig(json &config) -> bool {
            auto &execution = config["execution"];
            bool changed = execution.erase("routeWhileReplying") != 0;
            const auto defaults = defaultConfig()["execution"];
            if (!validReplyDelay(execution["replyDelaySeconds"])) {
                execution["replyDelaySeconds"] = defaults["replyDelaySeconds"];
                changed = true;
            }
            for (const auto &[key, maximum]: std::array<std::pair<const char *, i32>, 3>{
                   {{"mcpToolPageSize", 50}, {"mcpMaxToolsPerEnable", 20}, {"mcpMaxToolsPerReply", 64}}}) {
                if (!validInteger(execution[key], maximum)) {
                    execution[key] = defaults[key];
                    changed = true;
                }
            }
            if (execution["mcpMaxToolsPerEnable"] > execution["mcpMaxToolsPerReply"]) {
                execution["mcpMaxToolsPerEnable"] = defaults["mcpMaxToolsPerEnable"];
                execution["mcpMaxToolsPerReply"] = defaults["mcpMaxToolsPerReply"];
                changed = true;
            }
            auto &rounds = config["execution"]["maxToolRounds"];
            if (validToolRounds(rounds)) {
                return changed;
            }
            rounds = ExecutionSettings::kDefaultMaxToolRounds;
            return true;
        }

        auto compatibleType(const json &value, const json &defaultValue) -> bool {
            if (defaultValue.is_number()) {
                return value.is_number();
            }
            return value.type() == defaultValue.type();
        }

        auto isStrictField(const std::string_view key) -> bool {
            constexpr std::array strictKeys{"presets", "personCompressionTriggerTokens",
              "personCompressionTargetTokens", "timeoutSeconds", "maxRetries", "proxyEnabled", "proxyUrl",
              "affinityEnabled", "routerWindowSize", "routerJevEnabled", "routerJevActionCriteria",
              "conversationSummaryMaxChars", "conversationSummaryMaxCount", "personMemoryEntryMaxChars",
              "longTermMemoryEntryMaxChars", "personProfileEntryMaxChars", "personProfileMaxChars",
              "personRelationshipEntryMaxChars", "personRelationshipMaxChars", "personInteractionEntryMaxChars",
              "personInteractionMaxChars"};
            return std::ranges::find(strictKeys, key) != strictKeys.end();
        }

        /// @brief 用默认结构修复缺失或类型不兼容的字段，保留未知字段以兼容后续版本。
        auto applyDefaults(json &config, const json &defaults) -> bool {
            bool changed = false;
            for (const auto &[key, defaultValue]: defaults.items()) {
                auto value = config.find(key);
                // 显式填写的严格校验字段不能悄悄修复错误类型。
                if (value != config.end() && isStrictField(key)) {
                    continue;
                }
                if (value == config.end() || !compatibleType(*value, defaultValue)) {
                    config[key] = defaultValue;
                    changed = true;
                    continue;
                }
                if (defaultValue.is_object()) {
                    changed = applyDefaults(*value, defaultValue) || changed;
                } else if (defaultValue.is_array() && isValidRoleName(key)) {
                    if (value->empty()) {
                        *value = defaultValue;
                        changed = true;
                        continue;
                    }
                    for (size_t index = 0; index < value->size(); ++index) {
                        const json itemDefault = defaultModelForRole(key, index);
                        if (!(*value)[index].is_object()) {
                            (*value)[index] = itemDefault;
                            changed = true;
                        } else {
                            changed = applyDefaults((*value)[index], itemDefault) || changed;
                        }
                    }
                }
            }
            return changed;
        }

        auto writeConfigFile(const std::filesystem::path &path, const json &config)
          -> std::expected<void, ConfigError> {
            const std::filesystem::path temporaryPath = path.string() + ".tmp";
            {
                std::ofstream output(temporaryPath, std::ios::trunc);
                if (!output) {
                    return std::unexpected(ConfigError{.type = ConfigErrorType::FileOperation,
                      .message = "无法写入配置临时文件: " + temporaryPath.string()});
                }
                output << dumpJson(config, true, 2) << '\n';
                output.flush();
                if (!output) {
                    return std::unexpected(ConfigError{.type = ConfigErrorType::FileOperation,
                      .message = "配置临时文件写入失败: " + temporaryPath.string()});
                }
                output.close();
                if (!output) {
                    return std::unexpected(ConfigError{.type = ConfigErrorType::FileOperation,
                      .message = "关闭配置临时文件失败: " + temporaryPath.string()});
                }
            }

            std::error_code error;
            std::filesystem::rename(temporaryPath, path, error);
            if (error) {
                return std::unexpected(ConfigError{
                  .type = ConfigErrorType::FileOperation, .message = "无法原子替换配置文件: " + error.message()});
            }
            return {};
        }

        /// @pre 调用方已持有配置状态锁。
        void requireInitializedLocked() {
            assert(state().initialized && "Config::initialize must succeed before accessing configuration");
        }

        auto getSection(const std::string_view section) -> json {
            auto &fileState = state();
            std::scoped_lock lock(fileState.mutex);
            requireInitializedLocked();
            return fileState.content[std::string(section)];
        }

        auto normalizePresetIds(json &llm) -> bool {
            bool changed = false;
            const auto normalize = [&](json &items, const char *key) -> void {
                if (!items.is_array()) {
                    return;
                }
                for (auto &item: items) {
                    const auto it = item.find(key);
                    if (it == item.end() || !it->is_string()) {
                        continue;
                    }
                    const auto id = trim(it->get_ref<const std::string &>());
                    if (*it != id) {
                        *it = id;
                        changed = true;
                    }
                }
            };
            normalize(llm.at("presets"), "id");
            for (const auto *role: kLlmRoles) {
                normalize(llm.at(role), "presetId");
            }
            return changed;
        }

        auto saveSection(const std::string_view section, json content, const ConfigValidator &validate)
          -> std::expected<void, ConfigError> {
            if (!content.is_object()) {
                return std::unexpected(
                  ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "配置必须是 JSON 对象"});
            }
            auto &fileState = state();
            std::scoped_lock lock(fileState.mutex);
            requireInitializedLocked();
            auto nextConfig = fileState.content;
            nextConfig[std::string(section)] = std::move(content);
            applyDefaults(nextConfig, defaultConfig());
            if (section == "llm") {
                normalizePresetIds(nextConfig.at("llm"));
            }
            if (auto result = validate(nextConfig); !result) {
                return result;
            }
            if (auto result = writeConfigFile(fileState.path, nextConfig); !result) {
                return result;
            }
            fileState.content = std::move(nextConfig);
            return {};
        }

        auto sanitizeRoleItem(const std::string_view name, const json &item, const json &previousItem) -> json {
            json persisted = item;
            persisted.erase("name");
            persisted.erase("models");
            for (const auto *key: {"timeoutSeconds", "maxRetries", "proxyEnabled", "proxyUrl"}) {
                if (!persisted.contains(key) && previousItem.is_object() && previousItem.contains(key)) {
                    persisted[key] = previousItem[key];
                }
            }
            for (const auto *key: {"promptCacheKeyEnabled", "sessionMarkerEnabled"}) {
                if (name == "executor") {
                    if (!persisted.contains(key)) {
                        persisted[key] = getBool(previousItem, key, false);
                    }
                } else {
                    persisted.erase(key);
                }
            }
            if (name == "imageGeneration") {
                if (!persisted.contains("apiType")) {
                    persisted["apiType"] = getStr(previousItem, "apiType", "openrouter");
                }
                if (!persisted.contains("editPath")) {
                    persisted["editPath"] = getStr(previousItem, "editPath", "/images/edits");
                }
            } else {
                persisted.erase("apiType");
                persisted.erase("editPath");
            }
            if (name == "asr") {
                persisted.erase("model");
                persisted.erase("maxRetries");
            }
            if (name == "embedding" || name == "routerJev" || name == "imageGeneration" || name == "asr") {
                persisted.erase("maxTokens");
                persisted.erase("temperature");
                persisted.erase("topP");
                persisted.erase("reasoningEffort");
                if (name == "routerJev") {
                    const f64 confidence =
                      getDouble(item, "minConfidence", getDouble(previousItem, "minConfidence", 0.6));
                    persisted["minConfidence"] = std::isfinite(confidence) ? std::clamp(confidence, 0.0, 1.0) : 0.6;
                }
            } else {
                persisted["topP"] = getDouble(item, "topP", 0.9);
            }
            persisted.erase("enabled");
            if (name != "routerJev") {
                persisted.erase("minConfidence");
            }
            if (persisted.contains("presetId")) {
                if (trim(getStr(persisted, "presetId")).empty()) {
                    persisted.erase("presetId");
                } else {
                    for (const auto *key: {"apiKey", "baseUrl", "proxyEnabled", "proxyUrl"}) {
                        persisted.erase(key);
                    }
                }
            }
            return persisted;
        }
    } // namespace

    auto initialize(const std::string_view path, const ConfigValidator &validate) -> std::expected<void, ConfigError> {
        auto &fileState = state();
        std::scoped_lock lock(fileState.mutex);

        const std::filesystem::path configPath(path);
        if (configPath.has_parent_path()) {
            std::error_code error;
            std::filesystem::create_directories(configPath.parent_path(), error);
            if (error) {
                return std::unexpected(ConfigError{
                  .type = ConfigErrorType::FileOperation, .message = "无法创建配置目录: " + error.message()});
            }
        }

        json config = defaultConfig();
        std::error_code existsError;
        bool needsWrite = !std::filesystem::exists(configPath, existsError);
        if (existsError) {
            return std::unexpected(ConfigError{
              .type = ConfigErrorType::FileOperation, .message = "无法检查配置文件: " + existsError.message()});
        }
        if (!needsWrite) {
            if (std::error_code fileError; !std::filesystem::is_regular_file(configPath, fileError) || fileError) {
                return std::unexpected(ConfigError{.type = ConfigErrorType::FileOperation,
                  .message = "配置路径不是可读取的普通文件: " + configPath.string()});
            }
            std::ifstream input(configPath);
            if (!input) {
                return std::unexpected(ConfigError{
                  .type = ConfigErrorType::FileOperation, .message = "无法读取配置文件: " + configPath.string()});
            }
            const std::string payload{std::istreambuf_iterator(input), std::istreambuf_iterator<char>()};
            if (input.bad()) {
                return std::unexpected(ConfigError{
                  .type = ConfigErrorType::FileOperation, .message = "配置文件读取失败: " + configPath.string()});
            }
            input.close();
            if (json parsed; !tryParseJson(payload, parsed) || !parsed.is_object()) {
                const auto timestamp =
                  std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                    .count();
                const std::filesystem::path backupPath = configPath.string() + ".broken." + std::to_string(timestamp);
                std::error_code error;
                std::filesystem::rename(configPath, backupPath, error);
                if (error) {
                    return std::unexpected(ConfigError{
                      .type = ConfigErrorType::FileOperation, .message = "无法备份损坏的配置文件: " + error.message()});
                }
                Logger::error(std::nullopt, "Config",
                  std::format("配置文件格式无效，已备份为 {} 并重建默认配置", backupPath.string()));
                needsWrite = true;
            } else {
                config = std::move(parsed);
                needsWrite = migrateConfigFile(config, defaultConfig());
                needsWrite = applyDefaults(config, defaultConfig()) || needsWrite;
            }
        }

        needsWrite = normalizePresetIds(config.at("llm")) || needsWrite;
        needsWrite = normalizeExecutionConfig(config) || needsWrite;
        if (auto result = validate(config); !result) {
            return result;
        }
        if (needsWrite) {
            if (auto result = writeConfigFile(configPath, config); !result) {
                return result;
            }
        }
        fileState.path = configPath;
        fileState.content = std::move(config);
        fileState.initialized = true;
        Logger::info(std::nullopt, "Config",
          std::format("全局配置文件已{}: {}", needsWrite ? "初始化" : "加载", configPath.string()));
        return {};
    }

    auto getLLMConfig(const std::string &name) -> json {
        const json llm = getSection("llm");
        const auto it = llm.find(name);
        return it == llm.end() ? json::array() : *it;
    }

    auto saveLLMConfig(const std::string &name, const json &config, const ConfigValidator &validate)
      -> std::expected<void, ConfigError> {
        if (name == "presets" && config.is_object() && config.contains("presets")) {
            auto llm = getSection("llm");
            llm["presets"] = config.at("presets");
            return saveSection("llm", std::move(llm), validate);
        }
        if (!isValidRoleName(name)) {
            return std::unexpected(
              ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "未知的模型角色名称: " + name});
        }
        const json *modelsPtr = nullptr;
        if (config.is_array()) {
            modelsPtr = &config;
        } else if (config.is_object() && config.contains("models") && config["models"].is_array()) {
            modelsPtr = &config["models"];
        } else {
            return std::unexpected(ConfigError{
              .type = ConfigErrorType::InvalidArgument, .message = "模型配置必须是模型数组或包含 models 数组的对象"});
        }
        if (modelsPtr->empty() || modelsPtr->size() > Config::kMaxModelsPerRole) {
            return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
              .message = std::format("每个角色需包含 1～{} 项模型配置", Config::kMaxModelsPerRole)});
        }

        json llm = getSection("llm");
        if (name == "routerJev" && config.is_object()) {
            if (config.contains("enabled")) {
                if (!config["enabled"].is_boolean()) {
                    return std::unexpected(
                      ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "enabled 必须是布尔值"});
                }
                llm["routerJevEnabled"] = config["enabled"];
            }
            if (config.contains("actionCriteria")) {
                llm["routerJevActionCriteria"] = config["actionCriteria"];
            }
        }

        const json &previousList = atOrNull(llm, name.c_str());
        json persistedList = json::array();
        for (size_t index = 0; index < modelsPtr->size(); ++index) {
            const auto &item = (*modelsPtr)[index];
            if (!item.is_object()) {
                return std::unexpected(
                  ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "模型配置项必须是 JSON 对象"});
            }
            const json previousItem =
              previousList.is_array() && index < previousList.size() ? previousList[index] : json::object();
            persistedList.push_back(sanitizeRoleItem(name, item, previousItem));
        }
        llm[name] = std::move(persistedList);
        if (auto result = saveSection("llm", std::move(llm), validate); !result) {
            return result;
        }
        Logger::info(std::nullopt, "Config", std::format("LLM 配置已保存: {}", name));
        return {};
    }

    auto getAllLLMConfigs() -> json { return getSection("llm"); }

    auto getQQConfig() -> json { return getSection("qq"); }

    auto saveQQConfig(const json &config, const ConfigValidator &validate) -> std::expected<void, ConfigError> {
        if (auto result = saveSection("qq", config, validate); !result) {
            return result;
        }
        Logger::info(std::nullopt, "Config", std::format("QQ Bot 配置已保存"));
        return {};
    }

    auto getMemoryConfig() -> json { return getSection("memory"); }

    auto saveMemoryConfig(const json &config, const ConfigValidator &validate) -> std::expected<void, ConfigError> {
        if (auto result = saveSection("memory", config, validate); !result) {
            return result;
        }
        Logger::info(std::nullopt, "Config", std::format("记忆配置已保存"));
        return {};
    }

    auto getExecutionConfig() -> json { return getSection("execution"); }

    auto getMcpConfig() -> json { return getSection("mcp"); }
    auto getActivitiesConfig() -> json { return getSection("activities"); }
    auto saveActivitiesConfig(const json &config, const ConfigValidator &validate) -> std::expected<void, ConfigError> {
        return saveSection("activities", config, validate);
    }
    auto getBuiltinToolsConfig() -> json { return getSection("builtinTools"); }
    auto saveBuiltinToolsConfig(const json &config, const ConfigValidator &validate)
      -> std::expected<void, ConfigError> {
        if (!config.is_object()) {
            return std::unexpected(
              ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "builtinTools 必须是对象"});
        }
        for (const auto &entry: config) {
            if (!entry.is_object() || !atOrNull(entry, "enabled").is_boolean() ||
                (!atOrNull(entry, "description").is_null() &&
                  (!entry["description"].is_string() || getStr(entry, "description").size() > 16000))) {
                return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
                  .message = "内置工具配置需要 enabled 布尔值，description 为不超过 16000 字节的字符串或 null"});
            }
        }
        return saveSection("builtinTools", config, validate);
    }
    auto saveMcpConfig(const json &config, const ConfigValidator &validate) -> std::expected<void, ConfigError> {
        if (!config.is_object() || !config.contains("servers") || !config["servers"].is_array()) {
            return std::unexpected(
              ConfigError{.type = ConfigErrorType::InvalidArgument, .message = "mcp.servers 必须是数组"});
        }
        return saveSection("mcp", config, validate);
    }

    auto saveExecutionConfig(const json &config, const ConfigValidator &validate) -> std::expected<void, ConfigError> {
        if (!config.is_object() || !validToolRounds(atOrNull(config, "maxToolRounds"))) {
            return std::unexpected(ConfigError{
              .type = ConfigErrorType::InvalidArgument, .message = "最大工具迭代轮数必须是 1 到 100 之间的整数"});
        }

        auto &fileState = state();
        std::scoped_lock lock(fileState.mutex);
        requireInitializedLocked();
        auto nextConfig = fileState.content;
        auto executionConfig = config;
        executionConfig.erase("routeWhileReplying");
        nextConfig["execution"].erase("routeWhileReplying");
        if (executionConfig.contains("defaultPrivateEnabled")) {
            nextConfig["qq"]["defaultPrivateEnabled"] = executionConfig["defaultPrivateEnabled"];
            executionConfig.erase("defaultPrivateEnabled");
        }
        nextConfig["execution"].update(executionConfig);
        if (!validReplyDelay(nextConfig["execution"]["replyDelaySeconds"])) {
            return std::unexpected(ConfigError{
              .type = ConfigErrorType::InvalidArgument, .message = "回复前等待时间必须是 0～3600 秒之间的数值"});
        }
        if (!validMcpLimits(nextConfig["execution"])) {
            return std::unexpected(ConfigError{.type = ConfigErrorType::InvalidArgument,
              .message = "MCP 每页数量须为 1～50，单次启用数量须为 1～20，总启用数量须为 1～64，且单次不能超过总数"});
        }
        if (auto result = validate(nextConfig); !result) {
            return result;
        }
        if (auto result = writeConfigFile(fileState.path, nextConfig); !result) {
            return result;
        }
        fileState.content = std::move(nextConfig);
        Logger::info(std::nullopt, "Config", "执行配置已保存");
        return {};
    }
} // namespace insoulforge::ConfigStore
