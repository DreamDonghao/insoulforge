/// @file ModelRequestTests.cpp
/// @brief 模型请求控制：配置迁移、多节点链式降级、业务解析失败切换、稳定性统计、单次超时、重试边界与取消。
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

#include <drogon/drogon.h>
#include <openssl/evp.h>
#include <png.h>
#include <trantor/net/EventLoopThread.h>

#include <infrastructure/config/Config.hpp>
#include <infrastructure/http/HttpTrace.hpp>
#include <infrastructure/http/HttpUtil.hpp>
#include <infrastructure/storage/Database.hpp>
#include <workflow/MessageRouter.hpp>
#include <workflow/agent/llm/JevClient.hpp>
#include <workflow/agent/llm/LlmClient.hpp>
#include <workflow/agent/llm/ModelDiscovery.hpp>
#include <workflow/agent/llm/ModelTestService.hpp>
#include <workflow/agent/llm/usage/ModelStatsStore.hpp>
#include <workflow/agent/tools/image/ImageGenerationService.hpp>
#include <workflow/message/MessageRecord.hpp>
#include <workflow/message/image/ImageDescriptionService.hpp>
#include <workflow/message/image/ImageDescriptionStore.hpp>

namespace {
    using namespace insoulforge;

    void require(bool value, const char *message) {
        if (!value) {
            throw std::runtime_error(message);
        }
    }

    struct Fixture {
        std::mutex mutex;
        std::unordered_map<std::string, int> attempts;
        std::unordered_map<std::string, json> bodies;
        bool consistent = true;

        auto record(const std::string &key, const json &body) -> int {
            std::lock_guard lock(mutex);
            if (const auto found = bodies.find(key); found != bodies.end()) {
                consistent = consistent && found->second == body;
            }
            bodies[key] = body;
            consistent = consistent && !body.contains("timeoutSeconds") && !body.contains("maxRetries");
            return ++attempts[key];
        }
        auto count(const std::string &key) -> int {
            std::lock_guard lock(mutex);
            return attempts[key];
        }
    } fixture;

    void testConfiguration(const std::filesystem::path &path) {
        auto &config = Config::instance();
        require(config.initialize(path.string()).has_value() && !config.isRouterJevEnabled() &&
                  config.enabledRouterJevSettings().models.empty(),
          "Router Jev must default off");
        {
            std::ofstream file(path);
            file
              << R"({"llm":{"memory":{},"jev":{"apiKey":" legacy-key "},"executor":{"model":"exec-primary"},"executorFallback":{"apiKey":"fb-key","baseUrl":"https://fb.example.com","path":"/chat/completions","model":"exec-fb"}},"execution":{"routeWhileReplying":true},"memory":{"routerWindowTriggerCount":40,"routerWindowKeepCount":25,"jevWindowSize":12}})";
        }
        require(config.initialize(path.string()).has_value(), "old configuration failed to load");
        require(config.executor.size() == 2 && config.executor[0].api.model == "exec-primary" &&
                  config.executor[1].api.model == "exec-fb",
          "configured legacy executorFallback did not migrate to executor[1]");
        require(config.routerWindowSize.load() == 12 && config.getMemoryConfig()["routerWindowSize"] == 12 &&
                  !config.getMemoryConfig().contains("jevWindowSize"),
          "legacy jevWindowSize did not migrate to routerWindowSize");

        auto jevList = config.getLLMConfig("routerJev");
        require(config.isRouterJevEnabled() && !config.enabledRouterJevSettings().models.empty(),
          "legacy Jev key did not migrate to routerJevEnabled");
        require(config.saveLLMConfig("routerJev", {{"enabled", false}, {"models", jevList}}).has_value() &&
                  !config.isRouterJevEnabled() && config.enabledRouterJevSettings().models.empty() &&
                  config.getLLMConfig("routerJev") == jevList,
          "disabling Router Jev did not take effect or changed the saved credentials");
        require(!config.saveLLMConfig("routerJev", {{"enabled", "true"}, {"models", jevList}}) &&
                  !config.isRouterJevEnabled(),
          "Router Jev accepted a non-boolean setting");
        require(config.saveLLMConfig("routerJev", jevList).has_value() &&
                  config.initialize(path.string()).has_value() && !config.isRouterJevEnabled() &&
                  config.enabledRouterJevSettings().models.empty(),
          "saving models without enabled or restart reset the Router Jev switch");

        const auto defaultCriteria = config.getAllLLMConfigs().at("routerJevActionCriteria");
        require(defaultCriteria.size() == 3 && getStr(defaultCriteria, "reply").contains("{botName}"),
          "legacy configuration did not receive the default Router Jev criteria");
        const json customCriteria = {
          {"skip", "已回答"}, {"reply", " {botName} 可以补充\n结合上下文 "}, {"unclear", "待确认"}};
        json jevUpdate = {{"actionCriteria", customCriteria}, {"models", jevList}};
        require(config.saveLLMConfig("routerJev", jevUpdate).has_value() &&
                  config.saveLLMConfig("routerJev", jevList).has_value() &&
                  config.initialize(path.string()).has_value() &&
                  config.getAllLLMConfigs().at("routerJevActionCriteria") == customCriteria,
          "criteria were lost after saving without actionCriteria or restarting");
        jevUpdate["actionCriteria"]["skip"] = 1;
        require(!config.saveLLMConfig("routerJev", jevUpdate), "numeric criteria were accepted");
        jevUpdate["actionCriteria"]["skip"] = " \n";
        require(!config.saveLLMConfig("routerJev", jevUpdate), "blank criteria were accepted");
        jevUpdate["actionCriteria"].erase("skip");
        require(!config.saveLLMConfig("routerJev", jevUpdate) &&
                  config.getAllLLMConfigs().at("routerJevActionCriteria") == customCriteria,
          "missing criteria were accepted or an invalid update changed the stored criteria");
        jevUpdate["actionCriteria"] = defaultCriteria;
        require(config.saveLLMConfig("routerJev", jevUpdate).has_value(), "failed to restore default criteria");

        jevList = config.getLLMConfig("routerJev");
        require(jevList[0]["proxyEnabled"] == false && jevList[0]["proxyUrl"] == "",
          "existing model configs must default to direct connections");
        jevList[0]["proxyEnabled"] = true;
        require(!config.saveLLMConfig("routerJev", jevList), "enabled proxy requires an address");
        jevList[0]["proxyUrl"] = "https://proxy.example.com:8080";
        require(!config.saveLLMConfig("routerJev", jevList), "enabled proxy requires an HTTP endpoint");
        jevList[0]["proxyUrl"] = "http://proxy.example.com:8080";
        require(config.saveLLMConfig("routerJev", jevList).has_value() && config.routerJev[0].api.proxyEnabled &&
                  config.routerJev[0].api.proxyUrl == "http://proxy.example.com:8080" &&
                  !config.routerLlm[0].api.proxyEnabled,
          "proxy can be enabled for Router Jev independently");
        jevList[0]["proxyEnabled"] = false;
        jevList[0].erase("proxyUrl");
        require(config.saveLLMConfig("routerJev", jevList).has_value() &&
                  config.initialize(path.string()).has_value() && !config.routerJev[0].api.proxyEnabled &&
                  config.routerJev[0].api.proxyUrl == "http://proxy.example.com:8080",
          "disabling the proxy must preserve its address across restart");

        require(!config.getExecutionConfig().contains("routeWhileReplying"), "obsolete setting exposed");
        auto execution = config.getExecutionConfig();
        execution["routeWhileReplying"] = "ignored legacy value";
        require(config.saveExecutionConfig(execution).has_value() &&
                  !config.getExecutionConfig().contains("routeWhileReplying") &&
                  config.initialize(path.string()).has_value() &&
                  !config.getExecutionConfig().contains("routeWhileReplying"),
          "legacy setting must be ignored and removed on save");

        for (const auto *role: {"routerLlm", "executor", "executorThinking", "image", "memory", "imageGeneration",
               "embedding", "routerJev"}) {
            const std::string name(role);
            const int timeout = name == "embedding"                               ? 30
                                : name == "routerJev"                             ? 10
                                : (name == "memory" || name == "imageGeneration") ? 180
                                                                                  : 90;
            const int retries = (name == "routerLlm" || name == "executor" || name == "executorThinking") ? 3 : 0;
            const auto settings = config.getLLMConfig(name);
            require(settings.is_array() && !settings.empty() && settings[0]["timeoutSeconds"] == timeout &&
                      settings[0]["maxRetries"] == retries,
              "primary model defaults changed");
        }
        const auto compressionDefaults = config.getMemoryConfig();
        require(!compressionDefaults.contains("routerWindowTriggerCount") &&
                  !compressionDefaults.contains("routerWindowKeepCount"),
          "obsolete Router window settings survived migration");
        require(config.personCompressionTriggerTokens == 0, "compression must default off");
        auto compression = compressionDefaults;
        compression["personCompressionTriggerTokens"] = 2000;
        compression["personCompressionTargetTokens"] = 1500;
        require(config.saveMemoryConfig(compression).has_value(), "valid compression config rejected");
        for (const auto &bad: json::array({-1, 0, 2000, 3000, 1.5, true, "1500", nullptr, 2147483648ULL})) {
            auto invalid = compression;
            invalid["personCompressionTargetTokens"] = bad;
            require(!config.saveMemoryConfig(invalid), "invalid compression target accepted");
        }
        require(config.saveMemoryConfig(compressionDefaults).has_value(), "compression defaults restore failed");
        auto memorySettings = config.getMemoryConfig();
        memorySettings["routerWindowSize"] = 4;
        require(config.saveMemoryConfig(memorySettings).has_value() && config.routerWindowSize.load() == 4,
          "Router window did not hot update");
        for (const auto &bad: json::array({0, -1, 1.5, true, "10", nullptr, 2147483648ULL})) {
            auto invalid = memorySettings;
            invalid["routerWindowSize"] = bad;
            require(!config.saveMemoryConfig(invalid) && config.getMemoryConfig() == memorySettings &&
                      config.routerWindowSize.load() == 4,
              "invalid Router window changed settings");
        }
        memorySettings.erase("routerWindowSize");
        require(config.saveMemoryConfig(memorySettings).has_value() && config.routerWindowSize.load() == 4 &&
                  config.initialize(path.string()).has_value() && config.routerWindowSize.load() == 4,
          "old client or restart reset Router window");

        const auto originalMemorySettings = config.getMemoryConfig();
        require(originalMemorySettings["conversationSummaryMaxChars"] == 100 &&
                  originalMemorySettings["conversationSummaryMaxCount"] == 10,
          "legacy summary defaults changed");
        for (const auto *key: {"conversationSummaryMaxChars", "conversationSummaryMaxCount",
               "personMemoryEntryMaxChars", "longTermMemoryEntryMaxChars", "personProfileEntryMaxChars",
               "personProfileMaxChars", "personRelationshipEntryMaxChars", "personRelationshipMaxChars",
               "personInteractionEntryMaxChars", "personInteractionMaxChars"}) {
            auto updated = config.getMemoryConfig();
            updated[key] = 7;
            require(config.saveMemoryConfig(updated).has_value(), "summary setting did not save");
            for (const auto &bad: json::array({0, -1, 1.5, true, "10", nullptr, 2147483648ULL})) {
                auto invalid = updated;
                invalid[key] = bad;
                require(!config.saveMemoryConfig(invalid) && config.getMemoryConfig() == updated,
                  "invalid summary setting changed config");
            }
            updated.erase(key);
            require(config.saveMemoryConfig(updated).has_value() && config.getMemoryConfig()[key] == 7 &&
                      config.initialize(path.string()).has_value() && config.getMemoryConfig()[key] == 7,
              "old client or restart reset summary setting");
        }
        require(config.saveMemoryConfig(originalMemorySettings).has_value(), "summary config restore failed");

        auto settings = config.getLLMConfig("memory");
        settings[0]["timeoutSeconds"] = 600;
        settings[0]["maxRetries"] = 2;
        require(config.saveLLMConfig("memory", settings).has_value() && config.memory[0].api.timeoutSeconds == 600 &&
                  config.memory[0].api.maxRetries == 2,
          "request settings did not hot update");
        for (const auto *key: {"timeoutSeconds", "maxRetries"}) {
            for (const auto &bad: json::array({nullptr, "3", true, 1.5, -1, 3601, 18446744073709551615ULL})) {
                auto invalid = settings;
                invalid[0][key] = bad;
                require(!config.saveLLMConfig("memory", invalid) && config.getLLMConfig("memory") == settings,
                  "invalid request setting modified stored configuration");
            }
        }
        auto invalid = settings;
        invalid[0]["timeoutSeconds"] = 0;
        require(!config.saveLLMConfig("memory", invalid), "zero timeout was accepted");
        invalid = settings;
        invalid[0]["maxRetries"] = 11;
        require(!config.saveLLMConfig("memory", invalid), "excess retries were accepted");
        require(!config.saveLLMConfig("memory", json::array()), "empty model array was accepted");
        for (const auto timeout: {1, 3600}) {
            auto boundary = settings;
            boundary[0]["timeoutSeconds"] = timeout;
            boundary[0]["maxRetries"] = timeout == 1 ? 0 : 10;
            require(config.saveLLMConfig("memory", boundary).has_value() &&
                      config.memory[0].api.timeoutSeconds == timeout &&
                      config.memory[0].api.maxRetries == (timeout == 1 ? 0 : 10),
              "valid boundary request settings were rejected");
        }
        require(config.saveLLMConfig("memory", settings).has_value(), "could not restore request settings");
        auto oldClient = settings;
        oldClient[0].erase("timeoutSeconds");
        oldClient[0].erase("maxRetries");
        require(config.saveLLMConfig("memory", oldClient).has_value() && config.memory[0].api.timeoutSeconds == 600 &&
                  config.memory[0].api.maxRetries == 2,
          "old client reset existing request settings");
        require(config.initialize(path.string()).has_value() && config.memory[0].api.timeoutSeconds == 600 &&
                  config.memory[0].api.maxRetries == 2,
          "request settings did not persist");
        const auto invalidPath = path.string() + ".invalid";
        {
            std::ofstream file(invalidPath);
            file << R"({"llm":{"memory":{"timeoutSeconds":"600"}}})";
        }
        require(!config.initialize(invalidPath) && config.memory[0].api.timeoutSeconds == 600,
          "startup silently repaired an explicitly invalid request setting");
        std::filesystem::remove(invalidPath);
    }

    auto apiFor(const std::string &endpoint, const std::string &model, int retries = 1, int timeout = 2)
      -> LLMApiConfig {
        return {.apiKey = "fixture",
          .baseUrl = endpoint,
          .path = "/model-fixture",
          .model = model,
          .timeoutSeconds = timeout,
          .maxRetries = retries};
    }

    auto testJevWindow(const std::string &endpoint) -> drogon::Task<> {
        auto &config = Config::instance();
        config.routerJevEnabled = true;
        config.routerWindowSize.store(10);
        for (const int size: {5, 20, 21, 22, 23}) {
            const auto key = "jev-window-" + std::to_string(size);
            config.routerJev = {{.api = apiFor(endpoint, key, 0), .minConfidence = 0.6}};
            json records = json::array();
            for (int index = 0; index < size; ++index) {
                records.push_back(
                  {{"message_id", std::to_string(index)}, {"sender", {{"user_id", index == 12 ? "self" : "11"}}},
                    {"segments", json::array({{{"type", "text"}, {"text", "test"}}})}});
            }
            records.back()["executor_processed"] = false;
            const auto decision = co_await MessageRouter::route(insoulforge::SessionId::group("100"), records);
            require(!decision.shouldReply && fixture.count(key) == 1, "Router Jev decision unexpectedly fell back");
            json state;
            {
                std::lock_guard lock(fixture.mutex);
                state = fixture.bodies.at(key).at("state");
            }
            auto window = state.at("chat_records");
            window.push_back(state.at("new_messages").at(0));
            const int start = std::max(0, size - 10);
            require(window.size() == static_cast<size_t>(size - start), "wrong Router window size");
            for (int index = start; index < size; ++index) {
                const auto &record = window.at(static_cast<size_t>(index - start));
                require(record.at("message_id") == std::to_string(index) && !record.contains("is_current"),
                  "Router window order or trigger marker changed");
            }
            const bool spoke = start <= 12 && size > 12;
            require(state["bot_silence"]["spoke_in_window"] == spoke &&
                      state["bot_silence"]["messages_since_last_speak"] == (spoke ? size - 13 : size - start),
              "Router silence statistics used a different window");
        }
        config.routerJev = {{.api = apiFor(endpoint, "jev-window-groups", 0), .minConfidence = 0.6}};
        json grouped =
          json::array({{{"message_id", "100"}, {"sender", {{"user_id", "11"}}}, {"executor_processed", true},
                         {"segments", json::array({{{"type", "text"}, {"text", "history"}}})}},
            {{"message_id", "new"}, {"time", "2026-11-24 10:00:00"},
              {"sender", {{"user_id", "11"}, {"name", "sender"}, {"role", "owner"}, {"card", "card"}}},
              {"executor_processed", false}, {"segments", json::array({{{"type", "text"}, {"text", "new"}}})}},
            MessageRecord::createAssistantRecord("bot", -101, "[CQ:image]"),
            MessageRecord::createAssistantRecord("bot", std::nullopt, "unconfirmed"),
            MessageRecord::createAssistantRecord("bot", 102, "[CQ:reply,id=100]answer"),
            MessageRecord::createAssistantExecutionRecord("bot", json::array(), "no_reply")});
        grouped[3]["send_error"] = "confirmation timed out";
        (void) co_await MessageRouter::route(SessionId::group("100"), grouped);
        {
            std::lock_guard lock(fixture.mutex);
            const auto &state = fixture.bodies.at("jev-window-groups")["state"];
            require(state["chat_records"].size() == 3 &&
                      state["chat_records"][1]["send_error"] == "confirmation timed out" &&
                      state["new_messages"].size() == 1 && state["sent_messages"].size() == 2 &&
                      state["sent_messages"][0]["message_id"] == "-101" &&
                      state["sent_messages"][1]["reply_to"] == "100" && !state.contains("trigger_message_id"),
              "Router failed to partition all three message groups");
            require(state["new_messages"][0] == json{{"message_id", "new"}, {"sender", "sender"}, {"text", "new"}},
              "unexpected fields in routing message");
        }
        auto silent = json{{"executor_processed", false}, {"sender", {{"user_id", "system"}}},
          {"activity", {{"mode", "silent"}}}, {"segments", json::array()}};
        config.routerJev = {{.api = apiFor(endpoint, "jev-window-silent", 0), .minConfidence = 0.6}};
        require(!(co_await MessageRouter::route(SessionId::group("100"), json::array({silent}))).shouldReply &&
                  fixture.count("jev-window-silent") == 0,
          "silent-only batch unexpectedly requested Router Jev");
        auto mixed = json::array({silent, grouped[1]});
        require(!(co_await MessageRouter::route(SessionId::group("100"), mixed)).shouldReply &&
                  fixture.count("jev-window-silent") == 1,
          "silent notification prevented normal input from reaching Router Jev");
        {
            std::lock_guard lock(fixture.mutex);
            const auto &body = fixture.bodies.at("jev-window-silent");
            require(body["state"]["new_messages"][0]["activity"]["mode"] == "silent",
              "Router projection lost silent mode in mixed input");
            const auto &action = body["questions"]["action"];
            const auto instructions = getStr(action, "instructions");
            require(instructions.starts_with("判断群聊中的机器人接下来是否需要回复。") &&
                      instructions.contains("还没纳入任何一轮回复生成") &&
                      instructions.contains("bot_silence.messages_since_last_speak") &&
                      !instructions.contains("Executor") &&
                      getStr(action["criteria"], "skip").find("覆盖") != std::string::npos &&
                      getStr(action["criteria"], "reply").find("未覆盖") != std::string::npos,
              "Router Jev instructions and criteria do not judge coverage of the whole context");
        }
        // 低置信度时 Router LLM 收到和 Router Jev 完全相同的路由上下文。
        config.routerWindowSize.store(4);
        const json customCriteria = {{"skip", "已回答"}, {"reply", "请{botName}补充\n继续话题"}, {"unclear", "待确认"}};
        const json jevModel = {
          {"apiKey", "fixture"}, {"baseUrl", endpoint}, {"path", "/model-fixture"}, {"model", "jev-window-fallback"}};
        require(config
                  .saveLLMConfig("routerJev",
                    {{"enabled", true}, {"models", json::array({jevModel})}, {"actionCriteria", customCriteria}})
                  .has_value(),
          "could not update Router Jev criteria while running");
        config.routerLlm = {{.api = apiFor(endpoint, "router-window", 0)}};
        json records = json::array();
        for (int index = 0; index < 25; ++index) {
            records.push_back({{"message_id", std::to_string(index)}, {"sender", {{"user_id", "11"}}},
              {"segments", json::array({{{"type", "text"}, {"text", "test"}}})}});
        }
        records.back()["executor_processed"] = false;
        records[23] = silent;
        records[23]["executor_processed"] = true;
        (void) co_await MessageRouter::route(insoulforge::SessionId::group("100"), records);
        {
            std::lock_guard lock(fixture.mutex);
            require(fixture.bodies.at("jev-window-fallback")["state"]["chat_records"].size() == 3 &&
                      fixture.bodies.at("jev-window-fallback")["state"]["new_messages"].size() == 1,
              "custom routing window was ignored");
            const auto &messages = fixture.bodies.at("router-window").at("messages");
            const auto context = json::parse(messages.back().at("content").get<std::string>());
            require(context == fixture.bodies.at("jev-window-fallback").at("state") &&
                      context["chat_records"][0]["message_id"] == "21",
              "Router LLM did not reuse the shared routing context");
            require(
              context["chat_records"].back()["activity"]["mode"] == "silent", "Router projection lost Activity mode");
            const auto &action = fixture.bodies.at("jev-window-fallback")["questions"]["action"];
            require(action["criteria"] == json{{"skip", "已回答"}, {"reply", "请" + config.botName + "补充\n继续话题"},
                                            {"unclear", "待确认"}},
              "Router Jev did not send the saved action criteria with the bot name substituted");
            const auto jevInstructions = getStr(action, "instructions");
            require(messages.size() == 2 && messages[0]["role"] == "system" && messages[1]["role"] == "user" &&
                      getStr(messages[0], "content").ends_with(jevInstructions.substr(jevInstructions.find("sender"))),
              "Router LLM did not include the shared context instructions in its single system message");
        }
        config.routerJevEnabled = false;
        (void) co_await MessageRouter::route(SessionId::group("100"), records);
        require(fixture.count("jev-window-fallback") == 1 && fixture.count("router-window") == 2,
          "Router did not bypass disabled Router Jev with a configured key");
        config.routerJevEnabled = true;
        config.routerJev[0].api.apiKey.clear();
        (void) co_await MessageRouter::route(SessionId::group("100"), records);
        require(fixture.count("jev-window-fallback") == 1 && fixture.count("router-window") == 3,
          "Router did not bypass enabled Router Jev without a key");
        {
            std::lock_guard lock(fixture.mutex);
            const auto &messages = fixture.bodies.at("router-window").at("messages");
            require(json::parse(messages.back().at("content").get<std::string>()) ==
                      fixture.bodies.at("jev-window-fallback").at("state"),
              "Router without Router Jev used a different context");
        }
    }

    auto testMultiSlotChainAndStats(const std::string &endpoint) -> drogon::Task<> {
        auto &config = Config::instance();
        ModelStatsStore::clearStats();

        // 1. Router Jev 链式降级（节点 0 HTTP 500 重试 1 次失败 -> 节点 1 成功给出 skip）
        config.routerJevEnabled = true;
        config.routerJev = {
          {.api = apiFor(endpoint, "exhaust1", 1), .minConfidence = 0.6},
          {.api = apiFor(endpoint, "jev-window-chain", 0), .minConfidence = 0.6},
        };
        config.routerLlm = {{.api = apiFor(endpoint, "router-never-called", 0)}};
        const json snapshot = json::array({{{"executor_processed", false}, {"message_id", "1"},
          {"sender", {{"user_id", "11"}}}, {"segments", json::array({{{"type", "text"}, {"text", "hello"}}})}}});
        const auto jevChainDecision = co_await MessageRouter::route(SessionId::group("100"), snapshot);
        require(!jevChainDecision.shouldReply && fixture.count("router-never-called") == 0,
          "Router Jev second slot did not rescue failed first slot");

        // 2. Router LLM 3 节点链式降级（节点 0 HTTP 500 重试 1 次共 2 次失败 -> 节点 1 业务 JSON 解析失败 -> 节点 2
        // 成功 skip）
        config.routerJevEnabled = false;
        config.routerLlm = {
          {.api = apiFor(endpoint, "exhaust-router", 1)},
          {.api = apiFor(endpoint, "router-bad-business", 0)},
          {.api = apiFor(endpoint, "router-chain-good", 0)},
        };
        const auto routerChainDecision = co_await MessageRouter::route(SessionId::group("100"), snapshot);
        require(!routerChainDecision.shouldReply && fixture.count("router-bad-business") == 1,
          "Router LLM did not fall back on invalid business decision JSON");

        // 3. Memory 节点 0 业务校验失败 -> 节点 1 校验通过
        config.memory = {
          {.api = apiFor(endpoint, "memory-bad-business", 0)},
          {.api = apiFor(endpoint, "memory-good", 0)},
        };
        const auto memResp =
          co_await LlmClient::requestMaintenance(json::array({{{"role", "user"}, {"content", "check"}}}), std::nullopt,
            "memory", std::nullopt, {}, [](const std::string &txt) -> std::optional<std::string> {
                return txt == "valid-memory-payload" ? std::nullopt : std::optional<std::string>{"invalid schema"};
            });
        require(memResp && *memResp == "valid-memory-payload", "Memory did not fall back on business validation error");

        // 4. Embedding 节点 0 空向量 -> 节点 1 正常向量
        config.embedding = {apiFor(endpoint, "embedding-empty", 0), apiFor(endpoint, "embedding-good", 0)};
        const auto embResp = co_await LlmClient::requestEmbedding("hello");
        require(embResp && embResp->size() == 2, "Embedding did not fall back on empty vector");

        // 5. Image 描述：节点 0 失败 -> 节点 1 成功，且再次识别同图直接命中节点 1 的缓存而不重打已坏的节点 0
        (void) ImageDescriptionStore::clearAll();
        config.image = {
          {.api = apiFor(endpoint, "exhaust-image", 0)},
          {.api = apiFor(endpoint, "image-good", 0)},
        };
        const auto firstDesc = co_await ImageDescriptionService::describe(endpoint + "/pixel", SessionId::group("100"));
        require(firstDesc.has_value() && fixture.count("exhaust-image") == 1 && fixture.count("image-good") == 1,
          "Image recognition did not fall back to second model");
        const auto cachedDesc =
          co_await ImageDescriptionService::describe(endpoint + "/pixel", SessionId::group("100"));
        require(cachedDesc.has_value() && fixture.count("exhaust-image") == 1 && fixture.count("image-good") == 1,
          "Image cache missed fallback model description on repeat media");

        // 6. 核对口径 B（每次底层实际请求计入）的统计精确值
        const auto stats = ModelStatsStore::getAllStats();
        require(stats["routerJev"]["0"]["totalRequests"] == 2 && stats["routerJev"]["0"]["totalFailures"] == 2 &&
                  stats["routerJev"]["1"]["totalRequests"] == 1 && stats["routerJev"]["1"]["totalFailures"] == 0,
          "Router Jev per-attempt stats mismatch");
        require(stats["routerLlm"]["0"]["totalRequests"] == 2 && stats["routerLlm"]["0"]["totalFailures"] == 2 &&
                  stats["routerLlm"]["1"]["totalRequests"] == 1 && stats["routerLlm"]["1"]["totalFailures"] == 1 &&
                  stats["routerLlm"]["2"]["totalRequests"] == 1 && stats["routerLlm"]["2"]["totalFailures"] == 0,
          "Router LLM per-attempt stats mismatch");
        require(stats["memory"]["0"]["totalRequests"] == 1 && stats["memory"]["0"]["totalFailures"] == 1 &&
                  stats["memory"]["1"]["totalRequests"] == 1 && stats["memory"]["1"]["totalFailures"] == 0,
          "Memory per-attempt stats mismatch");
        require(stats["embedding"]["0"]["totalRequests"] == 1 && stats["embedding"]["0"]["totalFailures"] == 1 &&
                  stats["embedding"]["1"]["totalRequests"] == 1 && stats["embedding"]["1"]["totalFailures"] == 0,
          "Embedding per-attempt stats mismatch");
    }

    auto runTests(std::string endpoint, int &exitCode) -> drogon::Task<> {
        try {
            auto &config = Config::instance();
            require(Database::instance().initialize(":memory:").has_value(), "test database failed");
            co_await testJevWindow(endpoint);
            co_await testMultiSlotChainAndStats(endpoint);
            const json messages = json::array({{{"role", "user"}, {"content", "test"}}});
            const json cacheMessages = json::array({{{"role", "system"}, {"content", "system"}}, messages.front(),
              {{"role", "assistant"}, {"content", "previous reply"}}});
            LLMModelParams cacheParams;
            const auto group = SessionId::group("123456");
            const auto cacheApi = apiFor(endpoint, "cache");
            const auto defaultBody = LlmClient::buildChatRequestBody(cacheApi, cacheParams, cacheMessages, {}, group);
            require(!defaultBody.contains("prompt_cache_key") && defaultBody.at("messages") == cacheMessages,
              "disabled cache options changed the request");
            cacheParams.promptCacheKeyEnabled = true;
            cacheParams.sessionMarkerEnabled = true;
            const auto noSessionBody = LlmClient::buildChatRequestBody(cacheApi, cacheParams, cacheMessages);
            require(!noSessionBody.contains("prompt_cache_key") && noSessionBody.at("messages") == cacheMessages,
              "cache options changed a request without a session");
            const json markedMessages =
              json::array({cacheMessages[0], {{"role", "user"}, {"content", "insoulforge:executor:group:123456"}},
                cacheMessages[1], cacheMessages[2]});
            for (const auto *role: {"executor", "executorThinking", "routerLlm", "memory"}) {
                const std::string key = std::string("cache-") + role;
                require((co_await LlmClient::requestChat(
                           "test", role, apiFor(endpoint, key), cacheParams, cacheMessages, {}, group))
                          .has_value(),
                  "cache request failed");
                std::lock_guard lock(fixture.mutex);
                const auto &body = fixture.bodies.at(key);
                if (std::string_view(role) == "executor") {
                    require(body.at("prompt_cache_key") == "insoulforge:executor:group:123456",
                      "reply cache key is incorrect");
                    require(body.at("messages") == markedMessages, "session marker did not precede the original user");
                } else {
                    require(!body.contains("prompt_cache_key") && body.at("messages") == cacheMessages,
                      "cache options leaked to another model role");
                }
            }
            const auto privateChat = SessionId::privateChat(UserId{"123456"});
            cacheParams.sessionMarkerEnabled = false;
            const auto keyOnly = LlmClient::buildChatRequestBody(cacheApi, cacheParams, cacheMessages, {}, privateChat);
            require(keyOnly.at("prompt_cache_key") == "insoulforge:executor:private:123456" &&
                      keyOnly.at("messages") == cacheMessages,
              "private cache key is incorrect or changed the messages");
            cacheParams.promptCacheKeyEnabled = false;
            cacheParams.sessionMarkerEnabled = true;
            const auto markerOnly =
              LlmClient::buildChatRequestBody(cacheApi, cacheParams, cacheMessages, {}, privateChat);
            require(!markerOnly.contains("prompt_cache_key") &&
                      markerOnly.at("messages")[1].at("content") == "insoulforge:executor:private:123456",
              "private session marker is incorrect or enabled the cache key");
            LLMApiConfig proxyModel;
            proxyModel.baseUrl = endpoint + "/model-proxy";
            proxyModel.path = "/check";
            proxyModel.timeoutSeconds = 2;
            proxyModel.proxyUrl = "http://127.0.0.1:1";
            auto direct = co_await LlmClient::sendModelRequest("ProxyTest", proxyModel, json::object());
            require(direct && (*direct)->getStatusCode() == drogon::k200OK,
              "disabled model proxy did not use the direct connection");
            proxyModel.proxyEnabled = true;
            proxyModel.proxyUrl = endpoint;
            proxyModel.baseUrl = "http://model.invalid/model-proxy";
            auto proxied = co_await LlmClient::sendModelRequest("ProxyTest", proxyModel, json::object());
            require(proxied && (*proxied)->getStatusCode() == drogon::k200OK && (*proxied)->body() == "model.invalid",
              "enabled model proxy did not route to the proxy with the destination Host");
            for (const auto *key: {"chat", "fallback", "status429", "status500", "status503"}) {
                const auto response = co_await LlmClient::requestChat(
                  "test", "executor", apiFor(endpoint, key), LLMModelParams{}, messages);
                require(response.has_value() && fixture.count(key) == 2, "recoverable error did not retry once");
            }
            for (const auto *key: {"status400", "status401", "status403", "malformed"}) {
                const auto response = co_await LlmClient::requestChat(
                  "test", "executor", apiFor(endpoint, key, 3), LLMModelParams{}, messages);
                require(!response && fixture.count(key) == 1, "permanent or malformed response was retried");
                if (std::string_view(key) == "malformed") {
                    require(response.error().contains("JSON"), "malformed response lost its parse error");
                } else {
                    require(response.error().contains(std::string_view(key).substr(6)),
                      "permanent HTTP failure lost its status");
                }
            }
            for (const auto retries: {0, 2}) {
                const auto key = "exhaust" + std::to_string(retries);
                const auto response = co_await LlmClient::requestChat(
                  "test", "executor", apiFor(endpoint, key, retries), LLMModelParams{}, messages);
                require(!response && fixture.count(key) == retries + 1, "retry limit excluded the first attempt");
            }
            const auto started = std::chrono::steady_clock::now();
            const auto timed = co_await LlmClient::requestChat(
              "test", "executor", apiFor(endpoint, "timeout", 1, 1), LLMModelParams{}, messages);
            require(!timed && fixture.count("timeout") == 2 &&
                      std::chrono::steady_clock::now() - started < std::chrono::seconds{5},
              "configured timeout did not apply to each attempt");
            const auto slow = co_await LlmClient::requestChat(
              "test", "executor", apiFor(endpoint, "slow", 0, 2), LLMModelParams{}, messages);
            require(slow.has_value() && fixture.count("slow") == 1, "longer timeout did not permit a slow response");

            auto frozen = apiFor(endpoint, "frozen");
            trantor::EventLoop::getEventLoopOfCurrentThread()->runAfter(0.2, [&frozen] {
                frozen.baseUrl = "http://127.0.0.1:1";
                frozen.maxRetries = 0;
                frozen.model = "changed";
            });
            const auto frozenResponse =
              co_await LlmClient::requestChat("test", "executor", frozen, LLMModelParams{}, messages);
            require(frozenResponse.has_value() && fixture.count("frozen") == 2 && frozen.model == "changed",
              "running retries did not retain their configuration snapshot");

            config.memory = {{.api = apiFor(endpoint, "memory")}};
            require((co_await LlmClient::requestMaintenance(messages, std::nullopt)).has_value() &&
                      fixture.count("memory") == 2,
              "maintenance ignored retry settings");
            config.embedding = {apiFor(endpoint, "embedding")};
            require((co_await LlmClient::requestEmbedding("test")).has_value() && fixture.count("embedding") == 2,
              "embedding ignored retry settings");
            auto jev = apiFor(endpoint, "jev");
            require((co_await JevClient::requestSystemOne(jev, json::object(), json::object())).has_value() &&
                      fixture.count("jev") == 2,
              "Router Jev ignored retry settings");
            config.image = {{.api = apiFor(endpoint, "image")}};
            const auto image =
              co_await ImageDescriptionService::ask("test", {endpoint + "/pixel"}, insoulforge::SessionId::group("0"));
            require(image.has_value() && fixture.count("image") == 2, "image question ignored retry settings");
            for (const auto *key: {"generation", "edit"}) {
                ImageGenerationConfig imgCfg;
                static_cast<LLMApiConfig &>(imgCfg) = apiFor(endpoint, key);
                imgCfg.apiType = "openai";
                imgCfg.editPath = "/edit-fixture";
                config.imageGeneration = {imgCfg};
                const std::vector<std::string> references =
                  std::string(key) == "edit" ? std::vector<std::string>{"data:image/png;base64,fixture"}
                                             : std::vector<std::string>{};
                const auto result = co_await ImageGenerationService::generate(
                  "test", "1024x1024", insoulforge::SessionId::group("0"), references);
                require(result.image && result.source == result.image->id() && fixture.count(key) == 2,
                  "image generation/edit ignored retry settings");
            }
            config.memory = {{.api = apiFor(endpoint, "cancel", 3)}, {.api = apiFor(endpoint, "cancel-backup", 0)}};
            auto control = std::make_shared<LlmClient::MaintenanceRequestControl>();
            trantor::EventLoop::getEventLoopOfCurrentThread()->runAfter(0.2, [control] { control->cancel(); });
            const auto cancelled =
              co_await LlmClient::requestMaintenance(messages, std::nullopt, "memory", std::nullopt, control);
            require(!cancelled && cancelled.error().contains("取消") && fixture.count("cancel") == 1 &&
                      fixture.count("cancel-backup") == 0,
              "cancelled maintenance retried its request, switched to fallback, or lost its cancellation reason");

            // 获取可用模型名称列表：标准 /v1/models、路径前缀推导、/models -> /v1/models 回退、models
            // 字段格式、代理与错误提示
            const auto standardModels = co_await ModelDiscovery::fetchModels(
              {.apiKey = "list-key", .baseUrl = endpoint + "/v1", .path = "/chat/completions"});
            require(standardModels && *standardModels == std::vector<std::string>{"claude-3.5", "gpt-4o"},
              "fetchModels failed on standard OpenAI /v1/models response");

            const auto derivedModels = co_await ModelDiscovery::fetchModels(
              {.apiKey = "list-key", .baseUrl = endpoint, .path = "/v1/chat/completions"});
            require(derivedModels && *derivedModels == std::vector<std::string>{"claude-3.5", "gpt-4o"},
              "fetchModels failed to derive /v1/models from request path prefix");

            for (const auto *path: {"alt/chat/completions?version=2", "/alt/embeddings#section"}) {
                const auto models = co_await ModelDiscovery::fetchModels({.baseUrl = endpoint, .path = path});
                require(models && *models == std::vector<std::string>{"deepseek-chat", "llama3"},
                  "query or fragment discarded the model discovery path prefix");
            }

            const auto fallbackModels = co_await ModelDiscovery::fetchModels(
              {.apiKey = "list-key", .baseUrl = endpoint, .path = "/chat/completions"});
            require(fallbackModels && *fallbackModels == std::vector<std::string>{"claude-3.5", "gpt-4o"},
              "fetchModels did not fall back from /models 404 to /v1/models");

            const auto altFormatModels =
              co_await ModelDiscovery::fetchModels({.apiKey = "", .baseUrl = endpoint + "/alt", .path = ""});
            require(altFormatModels && *altFormatModels == std::vector<std::string>{"deepseek-chat", "llama3"},
              "fetchModels failed on models array response");

            const auto proxiedModels = co_await ModelDiscovery::fetchModels({.apiKey = "list-key",
              .baseUrl = "http://models.invalid/v1",
              .path = "/chat/completions",
              .proxyEnabled = true,
              .proxyUrl = endpoint});
            require(proxiedModels && *proxiedModels == std::vector<std::string>{"claude-3.5", "gpt-4o"},
              "fetchModels did not route through enabled HTTP proxy");

            const auto unauthorizedModels = co_await ModelDiscovery::fetchModels(
              {.apiKey = "wrong-key", .baseUrl = endpoint + "/v1", .path = "/chat/completions"});
            require(!unauthorizedModels && unauthorizedModels.error().contains("401") &&
                      unauthorizedModels.error().contains("不支持"),
              "fetchModels did not report HTTP 401 auth/unsupported hint");

            const auto badJsonModels =
              co_await ModelDiscovery::fetchModels({.apiKey = "", .baseUrl = endpoint + "/bad-json", .path = ""});
            require(
              !badJsonModels && badJsonModels.error().contains("JSON"), "fetchModels did not reject non-JSON response");

            // 测试模型请求：携带完整配置、记录到 HttpTrace（请求调试）、不记入稳定性统计
            HttpTrace::instance().clear();
            ModelStatsStore::clearStats();
            ModelTestService::ModelTestRequest executorTest;
            executorTest.role = "executor";
            executorTest.api = apiFor(endpoint, "test-exec", 0);
            executorTest.api.path = "model-fixture";
            executorTest.api.reasoningEffort = "medium";
            executorTest.params.maxTokens = 321;
            executorTest.params.temperature = 0.5;
            executorTest.params.topP = 0.8;
            executorTest.params.promptCacheKeyEnabled = true;
            executorTest.params.sessionMarkerEnabled = true;
            const auto execTestRes = co_await ModelTestService::testModelRequest(executorTest);
            require(execTestRes.has_value() && execTestRes->trace.status == 200 &&
                      execTestRes->trace.url == endpoint + "/model-[已隐藏]" &&
                      execTestRes->trace.requestBody.contains("test-exec") &&
                      execTestRes->trace.responseBody.contains("choices"),
              "testModelRequest failed or omitted trace for executor role");
            {
                std::lock_guard lock(fixture.mutex);
                const auto &body = fixture.bodies.at("test-exec");
                require(body.at("max_tokens") == 321 && body.at("temperature") == 0.5 && body.at("top_p") == 0.8 &&
                          body.at("reasoning_effort") == "medium" &&
                          body.at("prompt_cache_key") == "insoulforge:executor:group:0" &&
                          body.at("messages")[1].at("content") == "insoulforge:executor:group:0",
                  "testModelRequest did not send all current executor settings");
            }
            require(ModelStatsStore::getAllStats().empty(), "testModelRequest polluted stability stats");

            ModelTestService::ModelTestRequest imageTest;
            imageTest.role = "image";
            imageTest.api = apiFor(endpoint, "test-vision", 0);
            const auto visionRes = co_await ModelTestService::testModelRequest(imageTest);
            require(visionRes.has_value(), "testModelRequest failed for image role");
            {
                std::lock_guard lock(fixture.mutex);
                const auto &content = fixture.bodies.at("test-vision").at("messages")[0].at("content");
                require(content.is_array() && content[0].at("type") == "image_url",
                  "testModelRequest did not send multimodal image_url for image role");
            }

            ModelTestService::ModelTestRequest embedTest;
            embedTest.role = "embedding";
            embedTest.api = apiFor(endpoint, "test-embedding", 0);
            require((co_await ModelTestService::testModelRequest(embedTest)).has_value(),
              "testModelRequest failed for embedding role");

            ModelTestService::ModelTestRequest jevTest;
            jevTest.role = "routerJev";
            jevTest.api = apiFor(endpoint, "jev-window-test", 0);
            jevTest.actionCriteria = {{"skip", "跳过"}, {"reply", "{botName}回复"}, {"unclear", "不确定"}};
            require((co_await ModelTestService::testModelRequest(jevTest)).has_value(),
              "testModelRequest failed for routerJev role");

            ModelTestService::ModelTestRequest imgGenTest;
            imgGenTest.role = "imageGeneration";
            imgGenTest.api = apiFor(endpoint, "test-imggen", 0);
            require((co_await ModelTestService::testModelRequest(imgGenTest)).has_value(),
              "testModelRequest failed for imageGeneration role");

            ModelTestService::ModelTestRequest asrTest;
            asrTest.role = "asr";
            asrTest.api.apiKey = "asr-key";
            asrTest.api.baseUrl = endpoint;
            asrTest.api.path = "/asr-key/asr-fixture";
            asrTest.api.timeoutSeconds = 5;
            const auto asrResult = co_await ModelTestService::testModelRequest(asrTest);
            require(asrResult && asrResult->trace.url == endpoint + "/[已隐藏]/asr-fixture",
              "testModelRequest failed for asr role");

            ModelTestService::ModelTestRequest proxiedTest;
            proxiedTest.role = "executor";
            proxiedTest.api = apiFor("http://test-proxy.invalid", "test-proxied", 0);
            proxiedTest.api.proxyEnabled = true;
            proxiedTest.api.proxyUrl = endpoint;
            const auto proxiedTestRes = co_await ModelTestService::testModelRequest(proxiedTest);
            require(proxiedTestRes.has_value() && proxiedTestRes->trace.proxyUrl == endpoint,
              "testModelRequest did not route through enabled HTTP proxy");

            ModelTestService::ModelTestRequest failTest;
            failTest.role = "executor";
            failTest.api = apiFor(endpoint, "test-status401", 0);
            const auto failRes = co_await ModelTestService::testModelRequest(failTest);
            require(!failRes && failRes.error().message.contains("401") && failRes.error().trace.has_value() &&
                      failRes.error().trace->status == 401 && !failRes.error().trace->responseBody.contains("fixture"),
              "testModelRequest did not report HTTP 401 failure and trace");

            const auto traces = HttpTrace::instance().query(0, 20);
            require(traces.size() >= 7 && traces.front().tag == "ModelTest:executor" &&
                      traces.front().responseBody == failRes.error().trace->responseBody &&
                      std::ranges::any_of(traces, [](const auto &entry) { return entry.tag == "ModelTest:asr"; }),
              "testModelRequest did not record traces for RequestDebug");

            {
                std::lock_guard lock(fixture.mutex);
                require(fixture.consistent, "retry body changed or local settings leaked");
            }
            exitCode = 0;
            std::cout << "All model request tests passed\n";
        } catch (const std::exception &error) {
            std::cerr << error.what() << '\n';
        }
        drogon::app().quit();
    }
} // namespace

namespace {
    void testModelContracts() {
        using namespace insoulforge;
        const auto accepts = [](const std::string_view role, const std::string &body) {
            auto response = drogon::HttpResponse::newHttpResponse();
            response->setStatusCode(drogon::k200OK);
            response->setBody(body);
            return ModelTestService::validateResponse(role, response).has_value();
        };
        require(!accepts("executor", R"({"choices":[{}]})"), "missing message accepted");
        require(!accepts("image", R"({"choices":[{"message":{"content":"   "}}]})"), "blank output accepted");
        require(accepts("memory", R"({"choices":[{"message":{"content":"OK"}}]})"), "text rejected");
        require(!accepts("routerJev", R"({"answers":{"other":{}}})"), "missing action accepted");
        require(
          !accepts("routerJev", R"({"answers":{"action":{"choice":"other","confidence":1}}})"), "bad choice accepted");
        require(!accepts("routerJev", R"({"answers":{"action":{"choice":"skip","confidence":2}}})"),
          "bad confidence accepted");
        require(accepts("routerJev", R"({"answers":{"action":{"choice":"unclear","confidence":0}}})"),
          "valid low confidence rejected");
        require(!accepts("embedding", R"({"data":[{"embedding":[1e100]}]})"), "overflowing embedding accepted");
        require(accepts("embedding", R"({"data":[{"embedding":[0,1]}]})"), "vector rejected");
        require(accepts("asr", R"({"text":""})"), "silence rejected");
        require(!accepts("asr", R"({"text":null})"), "null transcript accepted");
        require(!accepts("imageGeneration", R"({"data":[{"url":"!"}]})"), "invalid image accepted");
        require(accepts("imageGeneration", R"({"data":[{"url":"https://example.org/image"}]})"), "image URL rejected");

        const auto body = ModelTestService::buildBody({.role = "image"});
        const auto url = body.at("messages").at(0).at("content").at(0).at("image_url").at("url").get<std::string>();
        constexpr std::string_view prefix = "data:image/png;base64,";
        require(url.starts_with(prefix), "missing PNG data URL");
        const auto bytes = drogon::utils::base64Decode(url.substr(prefix.size()));
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        require(png_image_begin_read_from_memory(&image, bytes.data(), bytes.size()) != 0, "invalid PNG header");
        image.format = PNG_FORMAT_RGB;
        std::vector<unsigned char> pixels(PNG_IMAGE_SIZE(image));
        const auto decoded = png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr);
        png_image_free(&image);
        require(decoded != 0 && pixels.size() == 64 * 64 * 3, "invalid image test pixels");

        require(!Config::parseModelDraft({{"maxTokens", 0}}, "executor"), "invalid token count accepted");
        require(!Config::parseModelDraft({{"topP", 1.1}}, "executor"), "bad topP accepted");
        require(!Config::parseModelDraft({{"timeoutSeconds", 0}}, "executor"), "zero timeout accepted");
        require(!Config::parseModelDraft(json::object(), "unsupported"), "unknown role accepted");
        require(!Config::validateActionCriteria({{"skip", "s"}, {"reply", "r"}, {"unclear", " "}}),
          "empty criteria accepted");
        require(HttpUtil::displayUrl("https://user:pass@host:443/v1?key=secret#fragment") == "https://host:443/v1",
          "trace URL leaks credentials");
        require(HttpUtil::isValidHttpBaseUrl("https://host/v1") && !HttpUtil::isValidHttpBaseUrl("http:///v1"),
          "base URL check failed");
        const auto shortKey = HttpUtil::redactCredentials(R"({"data":[1,true,"Bearer a"]})", "a", std::nullopt);
        require(shortKey.starts_with(R"({"data":[1,true,)") && !shortKey.contains("Bearer a"),
          "short key corrupted JSON structure");
        const auto safe = HttpUtil::redactCredentials(
          "Bearer test-secret and http://user:pass@host and pass", "test-secret", "http://user:pass@host");
        require(!safe.contains("test-secret") && !safe.contains("pass"), "trace body leaks credentials");
    }
} // namespace

int main(int argc, char **argv) {
    testModelContracts();
    if (argc == 2 && std::string_view(argv[1]) == "--contracts") {
        return 0;
    }

    const auto path = std::filesystem::temp_directory_path() /
                      ("insoulforge-model-requests-" +
                        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    testConfiguration(path);
    drogon::app().addListener("127.0.0.1", 0).setThreadNum(1);
    drogon::app().registerHandler("/v1/models",
      [](const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          if (request->getHeader("authorization") != "Bearer list-key") {
              response->setStatusCode(drogon::k401Unauthorized);
              response->setBody(R"({"error":{"message":"invalid key"}})");
              callback(response);
              return;
          }
          response->setBody(R"({"object":"list","data":[{"id":"gpt-4o"},{"id":"claude-3.5"},{"id":"gpt-4o"}]})");
          callback(response);
      },
      {drogon::Get});
    drogon::app().registerHandler("/alt/models",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          response->setBody(R"({"models":[{"name":"llama3"},{"id":"deepseek-chat"}]})");
          callback(response);
      },
      {drogon::Get});
    drogon::app().registerHandler("/asr-key/asr-fixture",
      [](const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          if (request->getHeader("authorization") != "Bearer asr-key") {
              response->setStatusCode(drogon::k401Unauthorized);
              response->setBody(R"({"error":"unauthorized"})");
          } else {
              response->setBody(R"({"text":""})");
          }
          callback(response);
      },
      {drogon::Post});
    drogon::app().registerHandler("/bad-json/models",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setBody("<html>not json</html>");
          callback(response);
      },
      {drogon::Get});
    drogon::app().registerHandler("/model-proxy/check",
      [](const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setBody(request->getHeader("host"));
          callback(response);
      },
      {drogon::Post});
    const auto handle = [](const drogon::HttpRequestPtr &request,
                          std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
        const auto body = json::parse(request->body());
        const auto key = body["model"].get<std::string>();
        const int attempt = fixture.record(key, body);
        const auto response = drogon::HttpResponse::newHttpResponse();
        response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
        response->setBody(
          json{{"choices", {{{"message", {{"content", "answer"}}}}}}, {"answers", {{"answer", json::object()}}},
            {"data", {{{"embedding", {1, 0}}, {"url", "http://" + request->getHeader("host") + "/pixel"}}}}}
            .dump());
        if (key.starts_with("jev-window-")) {
            response->setBody(key == "jev-window-fallback"
                                ? R"({"answers":{"action":{"choice":"skip","confidence":0.1}}})"
                                : R"({"answers":{"action":{"choice":"skip","confidence":1.0}}})");
            callback(response);
            return;
        }
        if (key == "router-window" || key == "router-chain-good") {
            response->setBody(R"({"choices":[{"message":{"content":"{\"action\":\"skip\"}"}}]})");
            callback(response);
            return;
        }
        if (key == "router-bad-business") {
            response->setBody(R"({"choices":[{"message":{"content":"not-a-router-json"}}]})");
            callback(response);
            return;
        }
        if (key == "memory-bad-business") {
            response->setBody(R"({"choices":[{"message":{"content":"bad-memory-payload"}}]})");
            callback(response);
            return;
        }
        if (key == "memory-good") {
            response->setBody(R"({"choices":[{"message":{"content":"valid-memory-payload"}}]})");
            callback(response);
            return;
        }
        if (key == "embedding-empty") {
            response->setBody(R"({"data":[{"embedding":[]}]})");
            callback(response);
            return;
        }
        if (key == "test-status401") {
            response->setBody(R"({"error":"invalid Bearer fixture"})");
            response->setStatusCode(drogon::k401Unauthorized);
            callback(response);
            return;
        }
        if (key == "embedding-good" || key == "image-good" || key.starts_with("test-")) {
            callback(response);
            return;
        }
        if (key == "malformed") {
            response->setBody("invalid JSON");
        } else if (key.starts_with("exhaust")) {
            response->setStatusCode(drogon::k500InternalServerError);
        } else if (key.starts_with("status")) {
            const int status = std::stoi(key.substr(6));
            if (status < 429 || attempt == 1) {
                response->setStatusCode(static_cast<drogon::HttpStatusCode>(status));
            }
        } else if (key != "timeout" && key != "slow" && attempt == 1) {
            response->setStatusCode(drogon::k503ServiceUnavailable);
        }
        if (key == "edit" && request->getPath() != "/edit-fixture") {
            response->setStatusCode(drogon::k400BadRequest);
        }
        if (key == "timeout" || key == "slow") {
            drogon::app().getLoop()->runAfter(1.3, [callback = std::move(callback), response] { callback(response); });
        } else {
            callback(response);
        }
    };
    drogon::app().registerHandler("/model-fixture", handle, {drogon::Post});
    drogon::app().registerHandler("/edit-fixture", handle, {drogon::Post});
    drogon::app().registerHandler("/pixel",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          const std::string encoded =
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAusB9Y9d1QAAAABJRU5ErkJggg==";
          std::string bytes(encoded.size() / 4 * 3, '\0');
          const int size = EVP_DecodeBlock(reinterpret_cast<unsigned char *>(bytes.data()),
            reinterpret_cast<const unsigned char *>(encoded.data()), static_cast<int>(encoded.size()));
          bytes.resize(static_cast<size_t>(size) - 2);
          const auto response = drogon::HttpResponse::newHttpResponse();
          response->setBody(bytes);
          callback(response);
      },
      {drogon::Get});
    trantor::EventLoopThread client;
    client.run();
    int exitCode = 1;
    drogon::app().registerBeginningAdvice([&] {
        const auto endpoint = "http://127.0.0.1:" + std::to_string(drogon::app().getListeners().front().toPort());
        client.getLoop()->queueInLoop([&, endpoint] {
            drogon::async_run([&, endpoint]() -> drogon::Task<> {
                co_await runTests(endpoint, exitCode);
                client.getLoop()->quit();
            });
        });
    });
    drogon::app().run();
    client.wait();
    Database::instance().close();
    std::filesystem::remove(path);
    return exitCode;
}
