/// @file MessageContractTests.cpp
/// @brief 消息链路的契约测试

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <drogon/utils/coroutine.h>
#include <openssl/evp.h>
#include <regex>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>
#include <sstream>
#include <type_traits>

#include <admin/access/AdminAccessToken.hpp>
#include <admin/http/AdminController.hpp>
#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/SessionId.hpp>
#include <infrastructure/config/Config.hpp>
#include <infrastructure/http/HttpUtil.hpp>
#include <infrastructure/logging/LogBuffer.hpp>
#include <infrastructure/logging/Logger.hpp>
#include <infrastructure/storage/Database.hpp>
#include <infrastructure/storage/SchemaMigrator.hpp>
#include <infrastructure/storage/Statement.hpp>
#include <infrastructure/storage/Transaction.hpp>
#include <onebot/incoming/OneBotEventNormalizer.hpp>
#include <onebot/messaging/MessageFormatter.hpp>
#include <onebot/transport/OneBotClient.hpp>
#include <workflow/EventWorkflow.hpp>
#include <workflow/MessageList.hpp>
#include <workflow/MessageRouter.hpp>
#include <workflow/SessionWorkflowState.hpp>
#include <workflow/access/AdminStore.hpp>
#include <workflow/access/BlacklistStore.hpp>
#include <workflow/agent/ability/AsyncTaskManager.hpp>
#include <workflow/agent/llm/JevClient.hpp>
#include <workflow/agent/llm/prompts/ExecutorSystemPrompt.hpp>
#include <workflow/agent/llm/prompts/PromptService.hpp>
#include <workflow/agent/llm/prompts/PromptStore.hpp>
#include <workflow/agent/llm/usage/ModelStatsStore.hpp>
#include <workflow/agent/llm/usage/UsageStore.hpp>
#include <workflow/agent/memory/LongTermMemoryStore.hpp>
#include <workflow/agent/memory/MemoryStore.hpp>
#include <workflow/agent/memory/PersonMemoryStore.hpp>
#include <workflow/agent/memory/affinity/AffinityStore.hpp>
#include <workflow/agent/memory/maintenance/MemoryMaintenanceService.hpp>
#include <workflow/agent/memory/maintenance/MemoryMaintenanceStore.hpp>
#include <workflow/agent/memory/maintenance/PersonMemoryConsolidator.hpp>
#include <workflow/agent/runtime/AgentSystem.hpp>
#include <workflow/agent/runtime/ExecutorAgent.hpp>
#include <workflow/agent/tools/ToolRegistry.hpp>
#include <workflow/agent/tools/custom/LuaToolExecutor.hpp>
#include <workflow/agent/tools/custom/ToolStore.hpp>
#include <workflow/agent/tools/image/CharacterImageStore.hpp>
#include <workflow/agent/tools/image/ImageGenerationService.hpp>
#include <workflow/agent/tools/plugins/ActionToolsPlugin.hpp>
#include <workflow/command/CommandProcessor.hpp>
#include <workflow/history/ChatRecordManager.hpp>
#include <workflow/history/ChatRecordStore.hpp>
#include <workflow/history/SharedConversationContext.hpp>
#include <workflow/message/MessageRecord.hpp>
#include <workflow/message/MessageService.hpp>
#include <workflow/message/image/ImageDescriptionService.hpp>
#include <workflow/message/image/ImageDescriptionStore.hpp>
#include <workflow/scheduling/TaskStore.hpp>
#include <workflow/session/QQNameDirectory.hpp>
#include <workflow/session/SessionStore.hpp>

namespace {
    using insoulforge::i32;
    using insoulforge::i64;
    using insoulforge::u64;

    i32 failures = 0;

    void check(const bool condition, const std::string_view expression, const std::string_view testName) {
        if (!condition) {
            std::cerr << "[FAIL] " << testName << ": " << expression << '\n';
            ++failures;
        }
    }

    void testLogCredentialRedaction() {
        constexpr std::string_view kTestName = "log credential redaction before sinks and publication";
        std::ostringstream output;
        const auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(output);
        const auto previous = spdlog::default_logger();
        struct RestoreLogger {
            std::shared_ptr<spdlog::logger> previous;
            ~RestoreLogger() { spdlog::set_default_logger(previous); }
        } restore{previous};
        spdlog::set_default_logger(std::make_shared<spdlog::logger>("privacy-test", sink));
        const std::string secret = "fixture-logger-admin-secret";
        insoulforge::Logger::info(std::nullopt, "Admin", "管理后台访问令牌（重启后失效）: " + secret);
        insoulforge::Logger::info(std::nullopt, "Admin", "http://127.0.0.1:7778/index.html#token=" + secret);
        insoulforge::Logger::info(std::nullopt, "PrivacyFixture", "ordinary log remains visible");
        check(output.str().find(secret) == std::string::npos, "log sinks never receive raw credentials", kTestName);
        check(output.str().find("ordinary log remains visible") != std::string::npos, "ordinary output is preserved",
          kTestName);
        check(insoulforge::LogBuffer::instance().query({.keyword = secret}).entries.empty(),
          "published logs cannot contain or match the credential", kTestName);
    }

    void testOneBotMessageFormatter() {
        constexpr std::string_view kTestName = "OneBot message formatter";
        using insoulforge::MessageFormatter::convertAtToCQCode;
        insoulforge::QQNameDirectory::setCustomName(insoulforge::UserId{81001}, "FormatUser");
        insoulforge::QQNameDirectory::setCustomName(insoulforge::UserId{81002}, "FormatUserLong");
        check(convertAtToCQCode("hello") == "hello", "plain text is unchanged", kTestName);
        check(convertAtToCQCode("@[QQ:81003]") == "[CQ:at,qq=81003]", "numeric mention is converted", kTestName);
        check(convertAtToCQCode("@FormatUserLong @FormatUser") == "[CQ:at,qq=81002] [CQ:at,qq=81001]",
          "longer names are matched first", kTestName);
        check(
          convertAtToCQCode("@FormatUserSuffix") == "@FormatUserSuffix", "partial name is not converted", kTestName);
        check(
          convertAtToCQCode("[CQ:at,qq=81001]") == "[CQ:at,qq=81001]", "existing CQ mention is unchanged", kTestName);
    }

    void testNewWorkflowNormalizesOneBotEvent() {
        constexpr std::string_view kTestName = "new workflow OneBot event normalization";
        const insoulforge::json body = {
          {"post_type", "message"},
          {"time", 1'788'800'000},
          {"self_id", 42},
          {"message_type", "group"},
          {"group_id", 100},
          {"message_id", 7},
          {"sender", {{"user_id", 11}, {"nickname", "Alice"}}},
          {"message", {{{"type", "reply"}, {"data", {{"id", "6"}}}}, {{"type", "at"}, {"data", {{"qq", "42"}}}},
                        {{"type", "text"}, {"data", {{"text", "看图"}}}},
                        {{"type", "image"}, {"data", {{"file", "cat.jpg"}, {"url", "https://example.com/cat.jpg"}}}}}},
        };

        const auto record = insoulforge::OneBotEventNormalizer::normalize(body);
        check(record.has_value(), "message event is supported", kTestName);
        if (!record) {
            return;
        }
        check((*record)["sender"]["name"] == "Alice", "sender is normalized", kTestName);
        check((*record)["message_id"] == "7", "message ID is normalized to string", kTestName);
        check((*record)["session_id"] == "group:100", "group session ID is retained", kTestName);
        check((*record)["reply_to"] == "6", "reply ID is extracted", kTestName);
        check((*record)["segments"].size() == 3, "reply is not a content segment", kTestName);
        check((*record)["segments"][0]["type"] == "at", "at keeps segment order", kTestName);
        check((*record)["segments"][0]["target"]["user_id"] == "self", "bot mention uses self", kTestName);
        check((*record)["segments"][2]["image_index"] == 0, "image references asset by index", kTestName);
        check((*record)["assets"]["images"].size() == 1, "image source has one asset entry", kTestName);
        check((*record)["assets"]["images"][0]["source"]["url"] == "https://example.com/cat.jpg",
          "image URL stays in assets", kTestName);
        check(insoulforge::QQNameDirectory::getName(insoulforge::UserId{11}) == "Alice", "sender name is recorded",
          kTestName);
        check(insoulforge::SessionId::privateChat(insoulforge::UserId{11}).typeName() == "private",
          "private session storage target is preserved", kTestName);

        insoulforge::json selfEvent = body;
        auto cardEvent = body;
        for (const auto role: {"owner", "admin", "member"}) {
            auto roleEvent = body;
            roleEvent["sender"]["role"] = role;
            const auto roleRecord = insoulforge::OneBotEventNormalizer::normalize(roleEvent);
            check(roleRecord && (*roleRecord)["sender"]["role"] == role, "group role is preserved", kTestName);
            if (roleRecord) {
                check(insoulforge::MessageRecord::projectForAgent(*roleRecord)["sender"]["role"] == role,
                  "agent context includes group role", kTestName);
            }
            roleEvent.erase("group_id");
            roleEvent["message_type"] = "private";
            const auto privateRoleRecord = insoulforge::OneBotEventNormalizer::normalize(roleEvent);
            check(privateRoleRecord && !(*privateRoleRecord)["sender"].contains("role"),
              "private messages omit group role", kTestName);
        }
        for (const auto role: {"", "unknown"}) {
            auto roleEvent = body;
            roleEvent["sender"]["role"] = role;
            const auto roleRecord = insoulforge::OneBotEventNormalizer::normalize(roleEvent);
            check(roleRecord && !(*roleRecord)["sender"].contains("role"), "invalid group role is omitted", kTestName);
        }
        cardEvent["sender"]["card"] = "Group Alice";
        const auto cardRecord = insoulforge::OneBotEventNormalizer::normalize(cardEvent);
        check(
          cardRecord && (*cardRecord)["sender"]["card"] == "Group Alice" && (*cardRecord)["sender"]["name"] == "Alice",
          "group card is stored separately from nickname", kTestName);
        if (cardRecord) {
            check(!insoulforge::MessageRecord::projectForAgent(*cardRecord)["sender"].contains("card"),
              "disabled projection omits group card", kTestName);
            check(
              insoulforge::MessageRecord::projectForAgent(*cardRecord, false, true)["sender"]["card"] == "Group Alice",
              "enabled projection includes group card", kTestName);
            check((*cardRecord)["sender"]["card"] == "Group Alice", "projection preserves stored card", kTestName);
        }
        cardEvent.erase("group_id");
        cardEvent["message_type"] = "private";
        const auto privateRecord = insoulforge::OneBotEventNormalizer::normalize(cardEvent);
        check(
          privateRecord && !(*privateRecord)["sender"].contains("card"), "private messages omit group card", kTestName);
        cardEvent = body;
        cardEvent["sender"]["card"] = "";
        const auto emptyCardRecord = insoulforge::OneBotEventNormalizer::normalize(cardEvent);
        check(
          emptyCardRecord && !(*emptyCardRecord)["sender"].contains("card"), "empty group card is omitted", kTestName);
        selfEvent["message_id"] = 8;
        selfEvent["sender"] = {{"user_id", 42}, {"nickname", "Bot"}};
        const auto selfRecord = insoulforge::OneBotEventNormalizer::normalize(selfEvent);
        check(selfRecord.has_value(), "bot echo is supported", kTestName);
        if (selfRecord) {
            check((*selfRecord)["sender"]["user_id"] == "self", "bot echo is marked as self", kTestName);
        }

        const auto unsupported = insoulforge::OneBotEventNormalizer::normalize({{"post_type", "meta_event"}});
        check(!unsupported, "unsupported event is ignored", kTestName);
    }

    void testNewWorkflowNormalizesOneBotNotices() {
        constexpr std::string_view kTestName = "new workflow OneBot notice normalization";
        const auto poke =
          insoulforge::OneBotEventNormalizer::normalize({{"post_type", "notice"}, {"notice_type", "notify"},
            {"sub_type", "poke"}, {"time", 1'788'800'000}, {"self_id", 42}, {"user_id", 11}, {"target_id", 42}});
        check(poke.has_value(), "poke notice is supported", kTestName);
        if (poke) {
            check((*poke)["sender"]["user_id"] == "11", "poke actor becomes sender", kTestName);
            check((*poke)["session_id"] == "private:11", "private poke has private session ID", kTestName);
            check((*poke)["segments"][0]["type"] == "poke", "poke has semantic segment", kTestName);
            check((*poke)["segments"][0]["target"]["user_id"] == "self", "poke target uses self", kTestName);
            check((*poke)["segments"][0]["direction"] == "inbound", "poke direction is normalized", kTestName);
        }

        const auto membership =
          insoulforge::OneBotEventNormalizer::normalize({{"post_type", "notice"}, {"notice_type", "group_decrease"},
            {"sub_type", "kick"}, {"time", 1'788'800'000}, {"group_id", 100}, {"user_id", 11}, {"operator_id", 12}});
        check(membership.has_value(), "membership notice is supported", kTestName);
        if (membership) {
            check((*membership)["segments"][0]["type"] == "member_event", "membership has semantic segment", kTestName);
            check((*membership)["segments"][0]["action"] == "leave", "leave action is normalized", kTestName);
            check((*membership)["segments"][0]["reason"] == "kick", "membership reason is retained", kTestName);
            check((*membership)["segments"][0]["operator"]["user_id"] == "12", "membership operator is retained",
              kTestName);
        }
    }

    void testSelfIdentityNormalization() {
        using namespace insoulforge;
        constexpr std::string_view kTestName = "self identity normalization";
        auto &config = Config::instance();
        const auto originalSelf = config.selfQQNumber;
        config.selfQQNumber = 42;
        json record;
        record["session_id"] = "private:42";
        record["sender"] = {{"user_id", "42"}, {"name", "42"}};
        record["segments"] = json::array(
          {{{"type", "at"}, {"target", {{"user_id", "42"}}}}, {{"type", "poke"}, {"target", {{"user_id", "42"}}}},
            {{"type", "member_event"}, {"operator", {{"user_id", "42"}}}},
            {{"type", "at"}, {"target", {{"user_id", "43"}}}}, {{"type", "text"}, {"text", "42"}},
            {{"type", "unsupported"}, {"target", {{"user_id", "42"}}}}});
        record["tool_history"] = json::array({{{"arguments", {{"user_id", "42"}}}}});
        check(MessageRecord::normalizeSelfReferences(record, UserId{42}) && record["sender"]["user_id"] == "self" &&
                record["segments"][0]["target"]["user_id"] == "self" &&
                record["segments"][1]["target"]["user_id"] == "self" &&
                record["segments"][2]["operator"]["user_id"] == "self",
          "all supported identity positions normalize", kTestName);
        check(record["session_id"] == "private:42" && record["sender"]["name"] == "42" &&
                record["segments"][3]["target"]["user_id"] == "43" && record["segments"][4]["text"] == "42" &&
                record["segments"][5]["target"]["user_id"] == "42" &&
                record["tool_history"][0]["arguments"]["user_id"] == "42" &&
                !MessageRecord::normalizeSelfReferences(record, UserId{42}),
          "normalization is idempotent and leaves unrelated fields untouched", kTestName);
        json event = {{"post_type", "message"}, {"message_type", "group"}, {"group_id", 100}, {"message_id", 1},
          {"sender", {{"user_id", 42}}}, {"message", json::array({{{"type", "at"}, {"data", {{"qq", "42"}}}}})}};
        const auto fallback = OneBotEventNormalizer::normalize(event);
        check(fallback && MessageRecord::isAssistant(*fallback) && MessageRecord::mentions(*fallback, UserId{"self"}),
          "missing self_id uses the configured account", kTestName);
        event["self_id"] = 43;
        const auto reported = OneBotEventNormalizer::normalize(event);
        check(reported && !MessageRecord::isAssistant(*reported) && MessageRecord::mentions(*reported, UserId{42}),
          "reported self_id overrides the configured account", kTestName);
        config.selfQQNumber = 0;
        event.erase("self_id");
        const auto unknown = OneBotEventNormalizer::normalize(event);
        check(unknown && !MessageRecord::isAssistant(*unknown) && MessageRecord::mentions(*unknown, UserId{42}),
          "unknown bot identity is never guessed", kTestName);
        config.selfQQNumber = 42;
        const auto outgoing = MessageRecord::createAssistantRecord("bot", 10, "[CQ:at,qq=42]");
        check(
          MessageRecord::mentions(outgoing, UserId{"self"}), "sent CQ targets use self in stored records", kTestName);
        const auto membership = OneBotEventNormalizer::normalize(
          {{"notice_type", "group_decrease"}, {"group_id", 100}, {"user_id", 42}, {"operator_id", 42}});
        check(membership && MessageRecord::isAssistant(*membership) &&
                (*membership)["segments"][0]["operator"]["user_id"] == "self",
          "member notice sender and operator both normalize", kTestName);
        config.selfQQNumber = originalSelf;
    }

    void testNewWorkflowDetectsCommands() {
        constexpr std::string_view kTestName = "new workflow command detection";
        auto &db = insoulforge::Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes database", kTestName);
        auto &config = insoulforge::Config::instance();
        const u64 originalSelfId = config.selfQQNumber;
        config.selfQQNumber = 42;

        const insoulforge::json groupCommand = {{"session_id", "group:100"},
          {"segments",
            {{{"type", "at"}, {"target", {{"user_id", "self"}}}}, {{"type", "text"}, {"text", " /status"}}}}};
        check(insoulforge::CommandProcessor::isCommand(groupCommand), "bot mention enables group command", kTestName);

        const insoulforge::json groupMessage = {
          {"session_id", "group:100"}, {"segments", {{{"type", "text"}, {"text", "/status"}}}}};
        check(!insoulforge::CommandProcessor::isCommand(groupMessage), "group command needs bot mention", kTestName);

        const insoulforge::json privateCommand = {
          {"session_id", "private:11"}, {"segments", {{{"type", "text"}, {"text", "\t/help"}}}}};
        check(!insoulforge::CommandProcessor::isCommand(privateCommand), "private slash text is ordinary message",
          kTestName);
        auto privateMentionCommand = groupCommand;
        privateMentionCommand["session_id"] = insoulforge::SessionId::privateChat(insoulforge::UserId{11});
        check(!insoulforge::CommandProcessor::isCommand(privateMentionCommand),
          "private bot mention does not enable commands", kTestName);

        insoulforge::SessionStore::setCommandEnabled(insoulforge::SessionId::group("100"), false);
        check(!insoulforge::CommandProcessor::isCommand(groupCommand), "disabled commands use ordinary message path",
          kTestName);
        check(insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("200")).commandEnabled,
          "other groups remain enabled", kTestName);
        insoulforge::SessionStore::setCommandEnabled(
          insoulforge::SessionId::privateChat(insoulforge::UserId{11}), false);
        check(
          !insoulforge::CommandProcessor::isCommand(privateCommand), "private commands remain unsupported", kTestName);
        insoulforge::SessionStore::setCommandEnabled(insoulforge::SessionId::group("100"), true);
        check(
          insoulforge::CommandProcessor::isCommand(groupCommand), "re-enabling restores command parsing", kTestName);

        config.selfQQNumber = originalSelfId;
        db.close();
    }

    void testDefaultPrivateSessionState() {
        constexpr std::string_view kTestName = "default private session state";
        auto &db = insoulforge::Database::instance();
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-private-default-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db");
        check(db.initialize(path.string()).has_value(), "initializes database", kTestName);
        using namespace insoulforge;
        const auto disabled = SessionId::privateChat(insoulforge::UserId{11});
        const auto enabled = SessionId::privateChat(insoulforge::UserId{22});
        SessionStore::initializeSession(disabled, false);
        SessionStore::initializeSession(enabled, true);
        SessionStore::initializeSession(insoulforge::SessionId::group("100"), true);
        check(SessionStore::hasSessionConfig(disabled) && !SessionStore::isSessionEnabled(disabled) &&
                SessionStore::isSessionEnabled(enabled) &&
                !SessionStore::isSessionEnabled(insoulforge::SessionId::group("100")),
          "default only enables new private sessions", kTestName);
        check(SessionStore::getAllSessionsWithStatus().size() == 2 &&
                !SessionStore::getSessionConfig(enabled).crossSessionSharing,
          "disabled private sessions are visible without enabling sharing", kTestName);
        SessionStore::initializeSession(disabled, true);
        SessionStore::initializeSession(enabled, false);
        check(!SessionStore::isSessionEnabled(disabled) && SessionStore::isSessionEnabled(enabled),
          "changing default preserves existing sessions", kTestName);
        SessionStore::disableSession(enabled);
        SessionStore::initializeSession(enabled, true);
        check(!SessionStore::isSessionEnabled(enabled), "manual disabling is not reverted", kTestName);
        const auto manual = SessionId::privateChat(insoulforge::UserId{33});
        SessionStore::enableSession(manual);
        SessionStore::updateSessionName(manual, "kept name");
        SessionStore::initializeSession(manual, false);
        check(SessionStore::isSessionEnabled(manual) && SessionStore::getSessionName(manual) == "kept name",
          "preconfigured status and name survive first message", kTestName);
        const auto legacy = SessionId::privateChat(insoulforge::UserId{44});
        SessionStore::saveSessionConfig(legacy, {.allMesCount = 42});
        SessionStore::initializeSession(legacy, true);
        check(!SessionStore::isSessionEnabled(legacy) && SessionStore::getSessionConfig(legacy).allMesCount == 42,
          "legacy disabled session is not auto-enabled", kTestName);
        db.close();
        check(db.initialize(path.string()).has_value(), "reopens database", kTestName);
        SessionStore::initializeSession(disabled, true);
        check(!SessionStore::isSessionEnabled(disabled) && SessionStore::isSessionEnabled(manual),
          "restart preserves per-session choices", kTestName);
        db.close();
        std::filesystem::remove(path);
    }

    void testSessionProcessingCoalescing() {
        constexpr std::string_view kTestName = "session processing coalescing";
        auto &db = insoulforge::Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes database", kTestName);
        {
            using namespace insoulforge;
            const auto session = SessionId::group("100");
            auto &config = Config::instance();
            SessionWorkflowState state(session, db, config);
            const auto message = [](const std::string &id) -> json {
                return {{"message_id", id}, {"sender", {{"user_id", "11"}}},
                  {"segments", json::array({{{"type", "text"}, {"text", id}}})}};
            };
            check(!state.tryClaimProcess(), "empty session cannot start a consumer", kTestName);
            state.recordIncoming(message("first"));
            check(state.tryClaimProcess(), "first message lets an idle session start a consumer", kTestName);
            const auto routing = state.takeProcessEvents();
            check(routing && routing->size() == 1, "router freezes its own input", kTestName);
            state.recordIncoming(message("during-router"));
            check(
              !state.tryClaimProcess(), "preparation continues during routing without parallel consumer", kTestName);
            const auto execution = state.takeExecutorRequest();
            check(execution.size() == 2 && routing->size() == 1,
              "executor refreezes newer messages after positive route", kTestName);
            check(MessageRecord::isNewForExecutor(execution[0]) &&
                    !MessageRecord::isNewForExecutor(state.messageList().snapshot()[0]),
              "executor copy retains old flags and originals are marked atomically", kTestName);
            state.recordIncoming(message("during-executor"));
            check(!state.tryClaimProcess(), "arrival during executor waits for same consumer", kTestName);
            const auto after = state.takeProcessEvents();
            check(after && after->size() == 3 && MessageRecord::isNewForExecutor(after->back()),
              "executor completion has a new batch to judge", kTestName);
            check(!state.takeProcessEvents(), "skip with no newer arrival ends without unread loop", kTestName);
            state.recordIncoming(message("after-idle"));
            check(state.tryClaimProcess(), "arrival after consumer exit wakes a new consumer", kTestName);
            check(state.takeProcessEvents().has_value(), "new router batch exists", kTestName);
            state.recordIncoming(message("mention"));
            check(!state.tryClaimProcess(), "arrival during router does not start a second consumer", kTestName);
            state.recordIncoming(message("ordinary"));
            check(!state.tryClaimProcess(), "second arrival waits for the same consumer", kTestName);
            const auto coalesced = state.takeProcessEvents();
            check(coalesced && coalesced->size() >= 2 &&
                    (*coalesced)[coalesced->size() - 2]["message_id"] == "mention" &&
                    coalesced->back()["message_id"] == "ordinary",
              "negative route retains both newer messages in order for Router", kTestName);
            (void) state.takeExecutorRequest();
            check(!state.takeProcessEvents(), "positive execution consumes all pre-snapshot demands", kTestName);
            state.recordIncoming(message("silent"));
            check(state.tryClaimProcess() && state.takeProcessEvents().has_value() && !state.takeProcessEvents(),
              "every incoming event wakes one consumer and no event repeats without new input", kTestName);

            const auto oldLimit = config.contextWindowLimit;
            config.contextWindowLimit = 2;
            auto copy = state.messageList().executorSnapshot();
            check(copy.size() == 2 && state.messageList().fullSnapshot().size() > 2,
              "executor retains existing window bound", kTestName);
            MessageList limited(SessionId::group("101"), db, config);
            (void) limited.append(message("outside"));
            (void) limited.append(message("inside-1"));
            (void) limited.append(message("inside-2"));
            (void) limited.executorSnapshot();
            const auto all = limited.fullSnapshot();
            check(MessageRecord::isNewForExecutor(all[0]) && !MessageRecord::isNewForExecutor(all[1]) &&
                    !MessageRecord::isNewForExecutor(all[2]),
              "records outside executor window remain unprocessed", kTestName);
            config.contextWindowLimit = oldLimit;
            state.messageList().flushToStorage();
            MessageList restored(session, db, config);
            check(restored.fullSnapshot() == state.messageList().fullSnapshot(),
              "processed flags survive record persistence", kTestName);
            check(!MessageRecord::isNewForExecutor(message("legacy")), "old records default processed", kTestName);
        }
        db.close();
    }

    void testMessageRecordSemanticQueries() {
        constexpr std::string_view kTestName = "message record semantic queries";
        const insoulforge::json modernMention = {
          {"sender", {{"user_id", "self"}}},
          {"segments", insoulforge::json::array(
                         {{{"type", "at"}, {"target", {{"user_id", "42"}}}}, {{"type", "text"}, {"text", "hello"}}})},
        };
        const insoulforge::json legacyMention = {
          {"sender", {{"user_id", "system"}}},
          {"text", "legacy text"},
          {"segments", insoulforge::json::array({{{"type", "at"}, {"user_id", "42"}}})},
        };

        check(insoulforge::MessageRecord::extractText(modernMention) == "hello", "extracts ordered text segments",
          kTestName);
        check(insoulforge::MessageRecord::extractText(legacyMention).empty(),
          "does not mix legacy text when segments exist", kTestName);
        const insoulforge::json legacyText = {{"text", "legacy text"}};
        check(insoulforge::MessageRecord::extractText(legacyText).empty(), "runtime requires normalized text segments",
          kTestName);
        check(insoulforge::MessageRecord::mentions(modernMention, insoulforge::UserId{42}),
          "matches modern mention target", kTestName);
        check(!insoulforge::MessageRecord::mentions(legacyMention, insoulforge::UserId{42}),
          "flat mention targets must be migrated first", kTestName);
        check(
          insoulforge::MessageRecord::hasSegmentType(modernMention, "at"), "finds semantic segment type", kTestName);
        check(insoulforge::MessageRecord::isAssistant(modernMention), "recognizes assistant sender", kTestName);
        check(insoulforge::MessageRecord::isSystem(legacyMention), "recognizes system sender", kTestName);
    }

    void testNewWorkflowRouterHardRules() {
        constexpr std::string_view kTestName = "new workflow router hard rules";
        auto &database = insoulforge::Database::instance();
        check(database.initialize(":memory:").has_value(), "initializes session settings", kTestName);
        auto &config = insoulforge::Config::instance();
        const u64 originalSelfId = config.selfQQNumber;
        config.selfQQNumber = 42;

        using namespace insoulforge;
        auto records =
          json::array({{{"message_id", "in"}, {"sender", {{"user_id", "11"}}}, {"executor_processed", false}},
            MessageRecord::createAssistantRecord("bot", 1001, "first"),
            MessageRecord::createAssistantRecord("bot", 1002, "second")});
        check(MessageRecord::sentMessagesStart(records) == 1, "all consecutive successful sends form the suffix",
          kTestName);
        check(MessageRecord::isNewForExecutor(records[0]) && !MessageRecord::isNewForExecutor(records[1]),
          "new input excludes assistants regardless of their processed flag", kTestName);
        records.push_back(MessageRecord::createAssistantExecutionRecord("bot", json::array(), "no_reply"));
        check(MessageRecord::sentMessagesStart(records) == 1 && !MessageRecord::isConfirmedSend(records.back()),
          "execution status preserves the sent suffix without joining it", kTestName);
        records.back() = MessageRecord::createAssistantRecord("bot", std::nullopt, "failed");
        records.back()["send_error"] = "failed";
        check(MessageRecord::sentMessagesStart(records) == 1 && !MessageRecord::isConfirmedSend(records.back()),
          "unconfirmed send preserves the sent suffix without joining it", kTestName);
        records.push_back(records[0]);
        records.push_back(MessageRecord::createAssistantExecutionRecord("bot", json::array(), "no_reply"));
        check(MessageRecord::sentMessagesStart(records) == records.size(),
          "an intervening incoming message separates earlier deliveries from the suffix", kTestName);
        const auto group = SessionId::group("hard-rules");
        SessionStore::setAutoReply(group, false);
        auto mention = json{{"message_id", "mention"}, {"executor_processed", false}, {"sender", {{"user_id", "11"}}},
          {"segments", json::array({{{"type", "at"}, {"target", {{"user_id", "self"}}}}})}};
        auto pending = json::array({mention, MessageRecord::createAssistantRecord("bot", 1003, "reply"),
          {{"message_id", "ordinary"}, {"executor_processed", false}, {"sender", {{"user_id", "12"}}}}});
        const auto original = pending;
        const auto mandatory = drogon::sync_wait(MessageRouter::route(group, pending));
        check(mandatory.shouldReply && mandatory.isPriority && !mandatory.maxLength &&
                mandatory.reason == "用户@提及" && pending == original,
          "unprocessed mention anywhere in snapshot bypasses models without modifying flags", kTestName);
        pending[0]["executor_processed"] = true;
        check(!drogon::sync_wait(MessageRouter::route(group, pending)).shouldReply,
          "processed mention does not force a reply for later ordinary input", kTestName);
        pending[0] = {{"sender", {{"user_id", "system"}}}, {"executor_processed", false}};
        const auto system = drogon::sync_wait(MessageRouter::route(group, pending));
        check(system.shouldReply && system.maxLength == 100 && system.reason == "系统消息触发",
          "unprocessed system tasks use Router hard rules", kTestName);
        pending[0]["activity"] = {{"mode", "judge"}};
        check(!drogon::sync_wait(MessageRouter::route(group, pending)).shouldReply,
          "judge system notification does not bypass automatic routing", kTestName);
        pending[0]["activity"]["mode"] = "silent";
        SessionStore::setAutoReply(group, true);
        const auto silentOnly = json::array({pending[0]});
        check(!drogon::sync_wait(MessageRouter::route(group, silentOnly)).shouldReply &&
                !drogon::sync_wait(MessageRouter::route(SessionId::privateChat(UserId{"11"}), silentOnly)).shouldReply,
          "silent-only input skips models in both groups and private chats", kTestName);
        SessionStore::setAutoReply(group, false);
        pending[0]["activity"]["mode"] = "force";
        const auto forced = drogon::sync_wait(MessageRouter::route(group, pending));
        check(forced.shouldReply && forced.isPriority && !forced.maxLength && forced.reason == "Activity 通知",
          "force mode is decided by Router before disabled automatic reply", kTestName);
        const auto privateReply =
          drogon::sync_wait(MessageRouter::route(SessionId::privateChat(UserId{"11"}), json::array({mention})));
        check(privateReply.shouldReply && privateReply.isPrivate && privateReply.reason == "私聊直接执行",
          "private input is decided by Router without model request", kTestName);

        config.selfQQNumber = originalSelfId;
        database.close();
    }

    void testJevUnconfiguredFallsBackToExistingBehavior() {
        constexpr std::string_view kTestName = "jev unconfigured falls back to existing behavior";
        auto &database = insoulforge::Database::instance();
        check(database.initialize(":memory:").has_value(), "initializes database", kTestName);
        auto &config = insoulforge::Config::instance();
        const auto originalJev = config.routerJev;
        const auto originalJevEnabled = config.routerJevEnabled;
        const auto originalRouter = config.routerLlm;
        config.routerJev = {};
        config.routerJevEnabled = false;
        config.routerLlm = {};

        const insoulforge::json plainSnapshot = insoulforge::json::array(
          {{{"executor_processed", false}, {"message_id", "plain"}, {"sender", {{"user_id", "11"}}},
            {"segments", insoulforge::json::array({{{"type", "text"}, {"text", "今天天气的大家都在干什么"}}})}}});
        const auto fallback =
          drogon::sync_wait(insoulforge::MessageRouter::route(insoulforge::SessionId::group("100"), plainSnapshot));
        check(fallback.shouldReply, "unconfigured jev falls back to existing fail-open path", kTestName);
        check(fallback.reason == "Router LLM 请求失败", "fallback reason is unchanged", kTestName);

        const insoulforge::json shortSnapshot = insoulforge::json::array(
          {{{"executor_processed", false}, {"message_id", "short"}, {"sender", {{"user_id", "11"}}},
            {"segments", insoulforge::json::array({{{"type", "text"}, {"text", "嗯"}}})}}});
        const auto shortMessage =
          drogon::sync_wait(insoulforge::MessageRouter::route(insoulforge::SessionId::group("100"), shortSnapshot));
        check(shortMessage.shouldReply && shortMessage.reason == "Router LLM 请求失败",
          "single-character message reaches the same routing fallback as ordinary text", kTestName);

        config.routerJev = originalJev;
        config.routerJevEnabled = originalJevEnabled;
        config.routerLlm = originalRouter;
        database.close();
    }

    void testClassifyJevChoice() {
        constexpr std::string_view kTestName = "classify jev choice";
        using Action = insoulforge::RouterDecision::Action;

        for (const auto &[label, action]: {std::pair{"skip", Action::SKIP}, std::pair{"reply", Action::REPLY}}) {
            check(insoulforge::MessageRouter::classifyJevChoice(label, 0.9, 0.6) == action,
              "known label maps to its action", kTestName);
            check(insoulforge::MessageRouter::classifyJevChoice(label, 0.6, 0.6) == action,
              "threshold confidence is accepted", kTestName);
            for (const auto confidence: {std::optional<double>{0.59}, std::optional<double>{},
                   std::optional<double>{std::numeric_limits<double>::quiet_NaN()}}) {
                check(!insoulforge::MessageRouter::classifyJevChoice(label, confidence, 0.6),
                  "low, missing or non-finite confidence falls back", kTestName);
            }
        }
        check(!insoulforge::MessageRouter::classifyJevChoice("skip", 0.7, 0.8),
          "configured threshold controls fallback", kTestName);
        for (const auto *label: {"unclear", "other", ""}) {
            check(!insoulforge::MessageRouter::classifyJevChoice(label, 0.9, 0.6),
              "unclear, unknown or empty labels fall back", kTestName);
        }
    }

    void testJevClientChoiceAndConfidenceParsing() {
        constexpr std::string_view kTestName = "jev client choice and confidence parsing";
        const std::vector<std::string_view> validLabels{"skip", "reply", "unclear"};

        const insoulforge::json ok = {
          {"model", "typesafe/jev-1.13"},
          {"answers", {{"action", {{"choice", "reply"}, {"confidence", 0.82}}}}},
        };
        const auto choice = insoulforge::JevClient::readChoice(ok, "action", validLabels);
        check(choice.has_value() && *choice == "reply", "reads winning choice label", kTestName);
        const auto confidence = insoulforge::JevClient::readConfidence(ok, "action");
        check(confidence.has_value() && *confidence > 0.81 && *confidence < 0.83, "reads confidence", kTestName);

        check(!insoulforge::JevClient::readChoice(ok, "missing", validLabels).has_value(),
          "unknown question name yields nullopt", kTestName);
        check(!insoulforge::JevClient::readChoice(
                insoulforge::json{{"answers", insoulforge::json::object()}}, "action", validLabels)
                .has_value(),
          "empty answers yields nullopt", kTestName);
        check(!insoulforge::JevClient::readChoice(insoulforge::json::object(), "action", validLabels).has_value(),
          "missing answers yields nullopt", kTestName);
        check(!insoulforge::JevClient::readChoice(
                insoulforge::json{{"answers", {{"action", {{"choice", 42}}}}}}, "action", validLabels)
                .has_value(),
          "wrong answer type yields nullopt", kTestName);
        check(!insoulforge::JevClient::readChoice(
                insoulforge::json{{"answers", {{"action", {{"choice", "other"}}}}}}, "action", validLabels)
                .has_value(),
          "label outside valid set yields nullopt", kTestName);

        check(!insoulforge::JevClient::readConfidence(
                insoulforge::json{{"answers", {{"action", {{"choice", "reply"}, {"confidence", 1.5}}}}}}, "action")
                .has_value(),
          "out of range confidence yields nullopt", kTestName);
        check(!insoulforge::JevClient::readConfidence(
                insoulforge::json{{"answers", {{"action", {{"choice", "reply"}}}}}}, "action")
                .has_value(),
          "missing confidence yields nullopt", kTestName);
        check(!insoulforge::JevClient::readConfidence(insoulforge::json::object(), "action").has_value(),
          "missing answers yields nullopt for confidence", kTestName);
    }

    void testMessageRecordProjectionHidesImageSources() {
        constexpr std::string_view kTestName = "message record projection";
        const insoulforge::json record = {
          {"time", "2026-09-07 17:22:05"},
          {"sender", {{"name", "Alice"}, {"user_id", "11"}}},
          {"message_id", "7"},
          {"reply_to", "6"},
          {"segments", {{{"type", "text"}, {"text", "看这张图"}}, {{"type", "image"}, {"image_index", 0}}}},
          {"assets", {{"images", {{{"recognition_status", "succeeded"}, {"description", "一只蓝色的猫"},
                                   {"source", {{"file", "cat.jpg"}, {"url", "https://example.com/cat.jpg"}}}}}}}},
          {"memories", {{{"id", 1}, {"content", "用户偏好简洁回答"}, {"similarity", 0.8}}}},
        };

        const insoulforge::json projected = insoulforge::MessageRecord::projectForAgent(record);
        check(!projected.contains("assets"), "agent projection excludes assets", kTestName);
        check(projected["reply_to"] == "6", "agent projection retains quoted message ID", kTestName);
        check(projected["segments"][1]["image_index"] == 0, "image index remains stable", kTestName);
        check(
          projected["segments"][1]["description"] == "一只蓝色的猫", "image description remains visible", kTestName);
        check(
          !projected.dump().contains("https://example.com/cat.jpg"), "agent projection excludes image URL", kTestName);
        check(projected["memories"] == insoulforge::json::array({"用户偏好简洁回答"}),
          "agent projection keeps recalled memory content", kTestName);

        const auto source = insoulforge::MessageRecord::findImageSource(record, 0);
        check(source && source->file == "cat.jpg", "tool can resolve image source", kTestName);
        check(insoulforge::MessageRecord::extractRecallText(record).contains("一只蓝色的猫"),
          "image description participates in recall", kTestName);
    }

    void testAssistantStickerRecordKeepsOnlyName() {
        constexpr std::string_view kTestName = "assistant sticker record";
        const insoulforge::json record = insoulforge::MessageRecord::createAssistantRecord(
          "Bot(我)", 7, "[CQ:image,file=https://example.com/sticker.jpg,sub_type=1,summary=嘲讽]");
        check(record["segments"].size() == 1, "sticker has one semantic segment", kTestName);
        check(record["segments"][0]["type"] == "sticker", "sticker segment type", kTestName);
        check(record["segments"][0]["name"] == "嘲讽", "sticker summary becomes name", kTestName);
        check(
          !record.dump().contains("https://example.com/sticker.jpg"), "sticker record excludes CQ source", kTestName);
    }

    void testGeneratedImageRecordKeepsDescription() {
        constexpr std::string_view kTestName = "generated image record";
        const auto record =
          insoulforge::MessageRecord::createAssistantGeneratedImageRecord("Bot(我)", 8, "画面中有一只白猫坐在窗边。");
        const auto projected = insoulforge::MessageRecord::projectForAgent(record);
        check(record["segments"].size() == 1 && record["segments"][0]["type"] == "image",
          "sent image remains an image segment", kTestName);
        check(projected["segments"][0]["description"] == "画面中有一只白猫坐在窗边。",
          "model sees the visual description", kTestName);
        check(insoulforge::MessageRecord::extractRecallText(record).find("白猫") != std::string::npos,
          "visual description is available to memory recall", kTestName);
        check(!record.dump().contains("base64://"), "record excludes image transport data", kTestName);
    }

    // 恢复 v24 的整数会话结构，仅供构造已发布版本的迁移测试库。
    void restoreIntegerSessionSchema(sqlite3 *db) {
        using namespace insoulforge;
        const auto integerKey = [](std::string_view column) {
            return std::format("CASE WHEN {0} LIKE 'private:%' THEN CAST(substr({0},9) AS "
                               "INTEGER)|(-9223372036854775807-1) ELSE CAST(substr({0},7) AS INTEGER) END",
              column);
        };
        for (const std::string table: {"group_config", "enabled_groups", "chat_records", "short_term_memory",
               "long_term_memory", "person_memory_entries", "scheduled_tasks"}) {
            const bool source = table == "person_memory_entries", tasks = table == "scheduled_tasks";
            std::string body;
            std::vector<std::string> objects;
            {
                const Statement schema(db, "SELECT sql FROM sqlite_master WHERE type='table' AND name=?");
                schema.bind(1, table);
                check(schema.step(), "fixture table exists", "old session fixture");
                const auto sql = schema.getText(0);
                body = sql.substr(sql.find('('));
                const Statement indexes(db,
                  "SELECT sql FROM sqlite_master WHERE tbl_name=? AND type IN ('index','trigger') AND sql IS NOT NULL");
                indexes.bind(1, table);
                while (indexes.step()) {
                    objects.push_back(indexes.getText(0));
                }
            }
            if (tasks) {
                body = std::regex_replace(body, std::regex("session_id TEXT NOT NULL"),
                  "session_type TEXT NOT NULL CHECK(session_type IN ('group', 'private')), target_id INTEGER NOT NULL");
            } else if (source) {
                body = std::regex_replace(body, std::regex("source_session TEXT"), "source_session INTEGER");
            } else {
                body = std::regex_replace(
                  body, std::regex("session_id TEXT NOT NULL PRIMARY KEY"), "group_id INTEGER PRIMARY KEY");
                body = std::regex_replace(body, std::regex("session_id TEXT"), "group_id INTEGER");
            }
            std::string columns, values;
            {
                const Statement info(db, std::format("PRAGMA table_info({})", table));
                while (info.step()) {
                    const auto name = info.getText(1);
                    if (!columns.empty()) {
                        columns += ',';
                        values += ',';
                    }
                    if (tasks && name == "session_id") {
                        columns += "session_type,target_id";
                        values += "substr(session_id,1,instr(session_id,':')-1),CAST(substr(session_id,instr(session_"
                                  "id,':')+1) AS INTEGER)";
                    } else if (name == "session_id" || (source && name == "source_session")) {
                        columns += source ? name : "group_id";
                        values += integerKey(name);
                    } else {
                        columns += name;
                        values += name;
                    }
                }
            }
            Statement(db, std::format("CREATE TABLE {}_oldsession {}", table, body)).execOrThrow();
            Statement(
              db, std::format("INSERT INTO {}_oldsession ({}) SELECT {} FROM {}", table, columns, values, table))
              .execOrThrow();
            Statement(db, "DROP TABLE " + table).execOrThrow();
            Statement(db, std::format("ALTER TABLE {}_oldsession RENAME TO {}", table, table)).execOrThrow();
            for (auto sql: objects) {
                if (!source && !tasks) {
                    sql = std::regex_replace(sql, std::regex("session_id"), "group_id");
                }
                Statement(db, sql).execOrThrow();
            }
        }
    }

    void restoreIntegerUserSchema(sqlite3 *db) {
        restoreIntegerSessionSchema(db);
        using namespace insoulforge;
        Statement(db, "DROP INDEX idx_person_memory_entries_user_id").execOrThrow();
        for (const std::string table:
          {"admins", "blacklisted_users", "person_affinity", "person_memories", "person_memory_entries"}) {
            std::string body;
            {
                const Statement schema(db, "SELECT sql FROM sqlite_master WHERE name=? AND type='table'");
                schema.bind(1, table);
                check(schema.step(), "fixture table exists", "integer identity fixture");
                const auto sql = schema.getText(0);
                body = sql.substr(sql.find('('));
            }
            const auto start = body.find("user_id TEXT NOT NULL PRIMARY KEY");
            if (start != std::string::npos) {
                body.replace(
                  start, std::string_view("user_id TEXT NOT NULL PRIMARY KEY").size(), "user_id INTEGER PRIMARY KEY");
            } else {
                body.replace(body.find("user_id TEXT"), std::string_view("user_id TEXT").size(), "user_id INTEGER");
            }
            Statement(db, std::format("CREATE TABLE {}_old {}", table, body)).execOrThrow();
            Statement(db, std::format("INSERT INTO {}_old SELECT * FROM {}", table, table)).execOrThrow();
            Statement(db, "DROP TABLE " + table).execOrThrow();
            Statement(db, std::format("ALTER TABLE {}_old RENAME TO {}", table, table)).execOrThrow();
        }
        Statement(db, "CREATE INDEX idx_person_memory_entries_user_id ON person_memory_entries(user_id, id)")
          .execOrThrow();
    }

    // v1.7.0 的身份列为 qq_number，会话仍使用最高位标记的整数编码。
    void prepareV24Schema(sqlite3 *db) {
        restoreIntegerUserSchema(db);
        for (const auto *table:
          {"admins", "blacklisted_users", "person_affinity", "person_memories", "person_memory_entries"}) {
            insoulforge::Statement(db, std::format("ALTER TABLE {} RENAME COLUMN user_id TO qq_number", table))
              .execOrThrow();
        }
        insoulforge::Statement(db, "DROP INDEX idx_person_memory_entries_user_id").execOrThrow();
        insoulforge::Statement(db, "CREATE INDEX idx_person_memory_entries_qq ON person_memory_entries(qq_number, id)")
          .execOrThrow();
        insoulforge::Statement(db, "PRAGMA user_version=24").execOrThrow();
    }

    void testStringUserId() {
        using namespace insoulforge;
        constexpr std::string_view kTestName = "string user identity";
        static_assert(!std::is_convertible_v<u64, UserId>);
        static_assert(!std::is_convertible_v<std::string, UserId>);
        static_assert(!std::is_convertible_v<UserId, u64>);
        static_assert(!std::is_convertible_v<UserId, std::string>);
        static_assert(!std::is_default_constructible_v<UserId>);
        const UserId number{std::numeric_limits<u64>::max()};
        check(number.toU64() == std::numeric_limits<u64>::max() && number.toString() == "18446744073709551615",
          "maximum unsigned integer round trips", kTestName);
        check(UserId{0}.toString() == "0" && UserId{"00123"} != UserId{123} && UserId{"00123"}.toString() == "00123",
          "string identity is never normalized", kTestName);
        check(UserId{"用户:abc"}.toString() == "用户:abc" && !UserId{"用户:abc"}.toU64() &&
                !UserId{"18446744073709551616"}.toU64() && !UserId{"-1"}.toU64() && !UserId{" 1"}.toU64() &&
                !UserId{"1 "}.toU64(),
          "numeric conversions report invalid IDs", kTestName);
        bool negativeRejected = false, emptyRejected = false;
        try {
            const UserId invalid{-1};
        } catch (const std::invalid_argument &) {
            negativeRejected = true;
        }
        try {
            const UserId invalid{""};
        } catch (const std::invalid_argument &) {
            emptyRejected = true;
        }
        check(negativeRejected && emptyRejected && !UserId::parse("") && !UserId::parse(std::string_view{"a\0b", 3}),
          "constructors and parse reject invalid input", kTestName);
        const std::unordered_set<UserId> ids{UserId{"00123"}, UserId{123}, UserId{"用户:abc"}, UserId{"00123"}};
        check(ids.size() == 3 && ids.contains(UserId{"用户:abc"}) && UserId{"a"} < UserId{"b"},
          "hash and ordering use exact strings", kTestName);

        auto &db = Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes string identity storage", kTestName);
        const UserId person{"user:alpha/测试"};
        const UserId padded{"00123"};
        AdminStore::addAdmin(person);
        BlacklistStore::add(person);
        QQNameDirectory::recordName(person, "Alpha");
        AffinityStore::adjustAffinity(person, 3);
        MemoryMaintenanceStore::apply(db, insoulforge::SessionId::group("100"),
          {.personEntries = {{person, "喜欢摄影"}, {padded, "保留前导零"}, {UserId{123}, "另一个人"}}});
        check(AdminStore::isAdmin(person) && BlacklistStore::contains(person) &&
                QQNameDirectory::getName(person) == "Alpha" && PersonMemoryStore::getPerson(person)["affinity"] == 3,
          "non-numeric identity works across stores and nickname cache", kTestName);
        check(PersonMemoryStore::getPerson(padded)["pending_entries"][0]["content"] == "保留前导零" &&
                PersonMemoryStore::getPerson(UserId{123})["pending_entries"][0]["content"] == "另一个人",
          "TEXT storage keeps padded and unpadded identities separate", kTestName);
        const auto profiles = PersonMemoryStore::getForSenders(
          json::array({{{"sender", {{"user_id", person.toString()}}}}, {{"sender", {{"user_id", "self"}}}}}));
        check(profiles.size() == 1 && profiles[0]["user_id"] == person.toString(),
          "context loads non-numeric people and excludes self", kTestName);
        const auto aliases =
          MemoryStore::normalizeSessionMemory({{"aliases", {{{"user_id", person.toString()}, {"names", {"阿甲"}}}}}});
        check(aliases && (*aliases)["aliases"][0]["user_id"] == person.toString(),
          "session aliases accept non-numeric users", kTestName);
        const AdminController controller;
        drogon::HttpResponsePtr response;
        drogon::sync_wait(controller.getPerson(
          drogon::HttpRequest::newHttpRequest(), [&](const auto &value) { response = value; }, person.toString()));
        check(response && json::parse(response->body())["user_id"] == person.toString(),
          "person API accepts and returns an exact string identity", kTestName);
        auto original = PersonMemoryStore::getPerson(person);
        auto edit = original;
        edit["profile"] = {"喜欢摄影"};
        check(PersonMemoryStore::updatePerson(person, original, edit), "string user can be edited", kTestName);
        const auto snapshot = PersonMemoryStore::pendingSnapshot(person);
        check(snapshot.has_value(), "string user has consolidation snapshot", kTestName);
        PersonMemoryStore::applyConsolidation(*snapshot,
          {{"profile", {"喜欢摄影"}}, {"relationship", json::array()}, {"recent_interactions", json::array()}});
        check(PersonMemoryStore::getPerson(person)["pending_entries"].empty(), "string user can be consolidated",
          kTestName);
        check(PersonMemoryStore::deletePerson(person, PersonMemoryStore::getPerson(person)),
          "string user can be deleted", kTestName);
        AdminStore::removeAdmin(person);
        BlacklistStore::remove(person);
        check(!AdminStore::isAdmin(person) && !BlacklistStore::contains(person), "string access records can be removed",
          kTestName);
        check(!drogon::sync_wait(OneBotClient::sendPrivateMsg(person, "must not send")),
          "numeric protocol rejects non-numeric users before network calls", kTestName);
        db.close();
    }

    void testTextUserIdMigration() {
        using namespace insoulforge;
        constexpr std::string_view kTestName = "text user identity migration";
        auto &db = Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes migration fixture", kTestName);
        AdminStore::addAdmin(UserId{9007199254740993ULL});
        BlacklistStore::add(UserId{42});
        AffinityStore::adjustAffinity(UserId{42}, 7);
        MemoryMaintenanceStore::apply(
          db, insoulforge::SessionId::group("100"), {.personEntries = {{UserId{42}, "保留条目"}}});
        const auto original = PersonMemoryStore::getPerson(UserId{42});
        prepareV24Schema(db.handle());
        Statement(db.handle(), "INSERT INTO admins(qq_number) VALUES (-1)").execOrThrow();
        Statement(db.handle(), "CREATE INDEX custom_affinity_index ON person_affinity(affinity)").execOrThrow();
        Statement(db.handle(),
          "CREATE TRIGGER reject_blocked_user BEFORE INSERT ON admins WHEN NEW.qq_number='blocked' "
          "BEGIN SELECT RAISE(ABORT,'blocked'); END")
          .execOrThrow();
        Statement(db.handle(), "UPDATE sqlite_sequence SET seq=100 WHERE name='person_memory_entries'").execOrThrow();
        sqlite3_set_authorizer(
          db.handle(),
          [](void *, int action, const char *name, const char *, const char *, const char *) -> int {
              return action == SQLITE_DROP_TABLE && std::string_view(name) == "person_memories" ? SQLITE_DENY
                                                                                                : SQLITE_OK;
          },
          nullptr);
        bool rejected = false;
        try {
            SchemaMigrator::migrate(db.handle());
        } catch (const DbError &) {
            rejected = true;
        }
        sqlite3_set_authorizer(db.handle(), nullptr, nullptr);
        {
            const Statement version(db.handle(), "PRAGMA user_version");
            const Statement type(db.handle(), "SELECT type FROM pragma_table_info('admins') WHERE name='qq_number'");
            check(rejected && version.step() && version.getInt(0) == 24 && type.step() && type.getText(0) == "INTEGER",
              "failed rebuild rolls back all table conversions and version", kTestName);
        }
        SchemaMigrator::migrate(db.handle());
        check(AdminStore::isAdmin(UserId{9007199254740993ULL}) &&
                AdminStore::isAdmin(UserId{std::numeric_limits<u64>::max()}) && BlacklistStore::contains(UserId{42}) &&
                PersonMemoryStore::getPerson(UserId{42}) == original,
          "migration preserves large identity, memory, source session and affinity", kTestName);
        for (const auto *table:
          {"admins", "blacklisted_users", "person_affinity", "person_memories", "person_memory_entries"}) {
            const Statement type(
              db.handle(), std::format("SELECT type FROM pragma_table_info('{}') WHERE name='user_id'", table));
            check(type.step() && type.getText(0) == "TEXT", "all user identity columns are TEXT", kTestName);
        }
        bool triggerPreserved = false;
        try {
            Statement(db.handle(), "INSERT INTO admins(user_id) VALUES ('blocked')").execOrThrow();
        } catch (const DbError &) {
            triggerPreserved = true;
        }
        const Statement index(db.handle(), "SELECT 1 FROM sqlite_master WHERE name='custom_affinity_index'");
        check(triggerPreserved && index.step(), "migration preserves triggers and custom indexes", kTestName);
        MemoryMaintenanceStore::apply(
          db, insoulforge::SessionId::group("100"), {.personEntries = {{UserId{"new-user"}, "新记录"}}});
        check(std::stoll(
                PersonMemoryStore::getPerson(UserId{"new-user"})["pending_entries"][0]["id"].get<std::string>()) > 100,
          "migration preserves AUTOINCREMENT high watermark", kTestName);
        SchemaMigrator::migrate(db.handle());
        check(PersonMemoryStore::getPerson(UserId{"new-user"})["pending_entries"].size() == 1,
          "repeat migration preserves string identity", kTestName);
        db.close();
    }

    void testSessionIdentity() {
        using namespace insoulforge;
        constexpr std::string_view kTestName = "typed string sessions";
        static_assert(!std::is_constructible_v<SessionId, u64>);
        static_assert(!std::is_convertible_v<SessionId, std::string>);
        static_assert(!std::is_default_constructible_v<SessionId>);
        std::unordered_set<SessionId> ids;
        for (const auto *target: {"42", "00123", "some-user", "a:b/%[]\n", "机器人", "18446744073709551616"}) {
            const auto group = SessionId::group(target), direct = SessionId::privateChat(UserId{target});
            check(group.isGroup() && direct.isPrivate() && group != direct && group.targetId() == target &&
                    direct.targetId() == target,
              "type separates otherwise identical raw targets", kTestName);
            check(SessionId::parse(group.toString()) == group && SessionId::parse(direct.toString()) == direct,
              "canonical encoding round trips without normalization", kTestName);
            ids.insert(group);
            ids.insert(direct);
        }
        check(ids.size() == 12 && ids.contains(SessionId::group("42")) &&
                SessionId::group("00123") != SessionId::group("123"),
          "hash preserves exact typed identity", kTestName);
        for (const auto *value: {"", "42", "group:", "private:", "channel:42", "group:a/b", "group:%", "group:%0G",
               "group:%00", "group:%41", "group:a%2fb", "private:a b"}) {
            check(
              !SessionId::parse(value), "rejects missing type, empty targets and noncanonical encodings", kTestName);
        }
        bool emptyRejected = false;
        try {
            const auto invalid = SessionId::group("");
        } catch (const std::invalid_argument &) {
            emptyRejected = true;
        }
        check(emptyRejected && SessionId::group("a:b/%").toString() == "group:a%3Ab%2F%25",
          "factories validate and escape reserved delimiters", kTestName);
        check(json(SessionId::group("42")) == "group:42", "JSON uses the canonical string", kTestName);

        auto &db = Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes fixture", kTestName);
        const auto group = SessionId::group("room:alpha/测试"),
                   direct = SessionId::privateChat(UserId{"room:alpha/测试"});
        SessionStore::enableSession(group);
        SessionStore::enableSession(direct);
        SessionStore::saveSessionConfig(group, {.allMesCount = 2, .crossSessionSharing = true});
        SessionStore::saveSessionConfig(direct, {.allMesCount = 3, .crossSessionSharing = true});
        SessionStore::updateSessionName(group, "群测试");
        SessionStore::updateSessionName(direct, "私聊测试");
        check(SessionStore::getSharedSessions(group).size() == 1 &&
                SessionStore::getSharedSessions(group)[0].first == direct &&
                SessionStore::getSessionConfig(group).allMesCount == 2 &&
                SessionStore::getSessionConfig(direct).allMesCount == 3,
          "string sessions keep independent configuration and sharing", kTestName);
        ChatRecordStore::addChatRecord(group, "user", "group record");
        ChatRecordStore::addChatRecord(direct, "user", "private record");
        check(ChatRecordStore::getChatRecords(group)[0]["content"] == "group record" &&
                ChatRecordStore::getChatRecords(direct)[0]["content"] == "private record",
          "same-target group and private histories do not collide", kTestName);
        MemoryMaintenanceStore::apply(db, direct, {.personEntries = {{UserId{"person"}, "记住来源"}}});
        check(
          PersonMemoryStore::getPerson(UserId{"person"})["pending_entries"][0]["source_session"] == direct.toString(),
          "person memory source is a canonical string", kTestName);
        const auto taskId = TaskStore::addScheduledTask({.sessionId = direct, .remindTime = 123, .content = "任务"});
        const auto tasks = TaskStore::getPendingScheduledTasksBySession(direct);
        check(tasks.size() == 1 && tasks[0].id == taskId && tasks[0].sessionId == direct &&
                TaskStore::getPendingScheduledTasksBySession(group).empty(),
          "scheduled tasks preserve typed string targets", kTestName);
        check(!drogon::sync_wait(OneBotClient::sendGroupMsg(group, "must not send")) &&
                !drogon::sync_wait(OneBotClient::sendPrivateMsg(UserId{direct.targetId()}, "must not send")),
          "only the numeric OneBot 11 boundary rejects string targets", kTestName);
        db.close();
    }

    void testSessionIdentityMigration() {
        using namespace insoulforge;
        constexpr std::string_view kTestName = "session identity migration";
        auto &db = Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes migration fixture", kTestName);
        const auto group = SessionId::group("42"), direct = SessionId::privateChat(UserId{42});
        for (const auto &id: {group, direct}) {
            SessionStore::enableSession(id);
            SessionStore::saveSessionConfig(id, {.allMesCount = 7, .crossSessionSharing = true});
            SessionStore::updateSessionName(id, id.isPrivate() ? "私聊" : "群聊");
        }
        const auto legacyId = (1ULL << 63) | 42ULL;
        const auto record = json{{"session_id", legacyId}, {"sender", {{"user_id", "42"}}},
          {"segments", {{{"type", "text"}, {"text", "原始正文"}}}},
          {"tool_history", {{{"arguments", {{"session_id", legacyId}}}}}}};
        ChatRecordStore::addChatRecord(direct, "user", dumpJson(record));
        MemoryMaintenanceStore::apply(db, direct,
          {.shortTerm = R"({"aliases":[],"pending_entries":["待整理"]})",
            .longTerm = {{.content = "长期记忆", .embedding = {0.1F, 0.2F}}},
            .personEntries = {{UserId{42}, "人物条目"}}});
        const auto taskId =
          TaskStore::addScheduledTask({.sessionId = direct, .remindTime = 123, .content = "恢复任务", .isDaily = true});
        prepareV24Schema(db.handle());
        // 早期安装升级到 v24 后仍保留这些外键，新安装的 v24 没有，二者都必须可升级。
        Statement(db.handle(), R"(CREATE TABLE chat_records_with_fk (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            group_id INTEGER NOT NULL,
            role TEXT NOT NULL CHECK(role IN ('user', 'assistant')),
            content TEXT NOT NULL,
            created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
            FOREIGN KEY (group_id) REFERENCES group_config(group_id)
        ))")
          .execOrThrow();
        Statement(db.handle(), "INSERT INTO chat_records_with_fk SELECT * FROM chat_records").execOrThrow();
        Statement(db.handle(), "DROP TABLE chat_records").execOrThrow();
        Statement(db.handle(), "ALTER TABLE chat_records_with_fk RENAME TO chat_records").execOrThrow();
        Statement(db.handle(), "CREATE INDEX idx_chat_records_group ON chat_records(group_id)").execOrThrow();
        Statement(db.handle(), R"(CREATE TABLE short_term_memory_with_fk (
            group_id INTEGER PRIMARY KEY,
            memory_content TEXT,
            updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
            FOREIGN KEY (group_id) REFERENCES group_config(group_id)
        ))")
          .execOrThrow();
        Statement(db.handle(), "INSERT INTO short_term_memory_with_fk SELECT * FROM short_term_memory").execOrThrow();
        Statement(db.handle(), "DROP TABLE short_term_memory").execOrThrow();
        Statement(db.handle(), "ALTER TABLE short_term_memory_with_fk RENAME TO short_term_memory").execOrThrow();
        Statement(db.handle(), R"(CREATE TABLE memory_items (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            group_id INTEGER NOT NULL,
            content TEXT NOT NULL,
            FOREIGN KEY (group_id) REFERENCES group_config(group_id)
        ))")
          .execOrThrow();
        Statement(db.handle(), "INSERT INTO memory_items(group_id,content) "
                               "SELECT group_id,'保留历史记忆' FROM group_config")
          .execOrThrow();
        Statement(db.handle(), "CREATE INDEX idx_memory_items_group ON memory_items(group_id)").execOrThrow();
        Statement(db.handle(), "UPDATE sqlite_sequence SET seq=100 WHERE name IN "
                               "('scheduled_tasks','chat_records','person_memory_entries','long_term_memory')")
          .execOrThrow();
        sqlite3_set_authorizer(
          db.handle(),
          [](void *, int action, const char *name, const char *, const char *, const char *) {
              return action == SQLITE_DROP_TABLE && std::string_view(name) == "chat_records" ? SQLITE_DENY : SQLITE_OK;
          },
          nullptr);
        bool failed = false;
        try {
            SchemaMigrator::migrate(db.handle());
        } catch (const DbError &) {
            failed = true;
        }
        sqlite3_set_authorizer(db.handle(), nullptr, nullptr);
        {
            const Statement version(db.handle(), "PRAGMA user_version");
            const Statement oldColumn(
              db.handle(), "SELECT type FROM pragma_table_info('group_config') WHERE name='group_id'");
            check(failed && version.step() && version.getInt(0) == 24 && oldColumn.step() &&
                    oldColumn.getText(0) == "INTEGER",
              "failed rebuild rolls back earlier tables and version", kTestName);
        }
        SchemaMigrator::migrate(db.handle());
        for (const auto *table: {"chat_records", "short_term_memory", "memory_items"}) {
            const Statement foreignKey(db.handle(), std::format("PRAGMA foreign_key_list({})", table));
            check(foreignKey.step() && foreignKey.getText(2) == "group_config" &&
                    foreignKey.getText(3) == "session_id" && foreignKey.getText(4) == "session_id",
              "converts both sides of legacy foreign keys", kTestName);
        }
        {
            const Statement violations(db.handle(), "PRAGMA foreign_key_check");
            check(!violations.step(), "migration preserves foreign key integrity", kTestName);
            const Statement legacy(db.handle(), "SELECT session_id,content FROM memory_items ORDER BY session_id");
            check(legacy.step() && legacy.getText(0) == group.toString() && legacy.getText(1) == "保留历史记忆" &&
                    legacy.step() && legacy.getText(0) == direct.toString() && !legacy.step(),
              "preserves legacy memory rows and separates group and private sessions", kTestName);
            const Statement index(db.handle(), "SELECT name FROM pragma_index_info('idx_memory_items_group')");
            check(index.step() && index.getText(0) == "session_id", "preserves legacy memory index", kTestName);
        }
        const auto restored = json::parse(ChatRecordStore::getChatRecords(direct)[0]["content"].get<std::string>());
        check(restored["session_id"] == direct.toString() && restored["segments"] == record["segments"] &&
                restored["tool_history"] == record["tool_history"],
          "rewrites only the structured session field", kTestName);
        check(SessionStore::getSessionName(group) == "群聊" && SessionStore::getSessionName(direct) == "私聊" &&
                SessionStore::getSessionConfig(direct).allMesCount == 7 &&
                SessionStore::getSharedSessions(group)[0].first == direct,
          "legacy group and negative SQLite private keys keep independent state", kTestName);
        check(
          MemoryStore::pendingEntries(MemoryStore::getShortTermMemory(direct)) == std::vector<std::string>{"待整理"} &&
            LongTermMemoryStore::searchSimilar(direct, {0.1F, 0.2F}, 1).size() == 1 &&
            PersonMemoryStore::getPerson(UserId{42})["pending_entries"][0]["source_session"] == direct.toString(),
          "migration preserves session memory, vector bytes and person source", kTestName);
        const auto tasks = TaskStore::getPendingScheduledTasksBySession(direct);
        check(tasks.size() == 1 && tasks[0].id == taskId && tasks[0].isDaily && tasks[0].content == "恢复任务",
          "pending daily tasks keep target and content", kTestName);
        check(TaskStore::addScheduledTask({.sessionId = group, .remindTime = 456, .content = "新任务"}) > 100,
          "migration retains autoincrement watermark", kTestName);
        SchemaMigrator::migrate(db.handle());
        check(TaskStore::getPendingScheduledTasks().size() == 2, "repeated startup does not duplicate data", kTestName);
        db.close();
    }

    void testSystemSenderMigration() {
        using namespace insoulforge;
        constexpr std::string_view kTestName = "system sender migration";
        sqlite3 *db = nullptr;
        check(sqlite3_open(":memory:", &db) == SQLITE_OK, "opens fixture", kTestName);
        if (!db) {
            return;
        }
        SchemaMigrator::migrate(db);
        json content;
        content["sender"] = {{"user_id", "10000000000"}, {"name", "系统任务"}};
        content["segments"] = json::array({{{"type", "text"}, {"text", "10000000000"}}});
        content["tool_history"] = json::array({{{"args", {{"user_id", "10000000000"}}}}});
        const Statement insert(db, "INSERT INTO chat_records(session_id,role,content) VALUES('group:42','user',?)");
        for (const auto &sender:
          {json("10000000000"), json(10000000000ULL), json("person"), json("system"), json("self")}) {
            auto record = content;
            record["sender"]["user_id"] = sender;
            insert.bind(1, dumpJson(record));
            insert.execOrThrow();
            insert.reset();
        }
        json knownSelf = {{"self_id", 42}, {"sender", {{"user_id", "person"}}},
          {"segments",
            json::array(
              {{{"type", "at"}, {"target", {{"user_id", "42"}}}}, {{"type", "poke"}, {"target", {{"user_id", "42"}}}},
                {{"type", "member_event"}, {"operator", {{"user_id", "42"}}}}, {{"type", "text"}, {"text", "42"}}})}};
        auto assistant = knownSelf;
        assistant.erase("self_id");
        assistant["sender"]["user_id"] = "42";
        auto unknownSelf = knownSelf;
        unknownSelf.erase("self_id");
        for (const auto &record: {knownSelf, assistant, unknownSelf}) {
            insert.bind(1, dumpJson(record));
            insert.execOrThrow();
            insert.reset();
        }
        Statement(db, "UPDATE chat_records SET role='assistant' WHERE id=7").execOrThrow();
        const auto read = [db](i32 id) {
            const Statement query(db, "SELECT content FROM chat_records WHERE id=?");
            query.bind(1, id);
            return query.step() ? json::parse(query.getText(0)) : json{};
        };
        prepareV24Schema(db);
        Statement(db, "CREATE TRIGGER reject_system_update BEFORE UPDATE ON chat_records WHEN OLD.id=2 "
                      "BEGIN SELECT RAISE(ABORT,'test rollback'); END")
          .execOrThrow();
        bool failed = false;
        try {
            SchemaMigrator::migrate(db);
        } catch (const DbError &) {
            failed = true;
        }
        {
            const Statement version(db, "PRAGMA user_version");
            check(failed && version.step() && version.getInt(0) == 24 && read(1) == content,
              "failed conversion rolls back both records and schema version", kTestName);
        }
        Statement(db, "DROP TRIGGER reject_system_update").execOrThrow();
        SchemaMigrator::migrate(db);
        auto expected = content;
        expected["sender"]["user_id"] = "system";
        check(read(1) == expected && read(2) == expected,
          "string and numeric legacy senders convert without modifying text or tool arguments", kTestName);
        check(read(3)["sender"]["user_id"] == "person" && read(4) == expected &&
                read(5)["sender"]["user_id"] == "self" && MessageRecord::isSystem(read(1)) &&
                !MessageRecord::isSystem(content),
          "runtime recognizes only system and preserves other identities", kTestName);
        check(read(6)["segments"][0]["target"]["user_id"] == "self" &&
                read(6)["segments"][1]["target"]["user_id"] == "self" &&
                read(6)["segments"][2]["operator"]["user_id"] == "self" && read(6)["segments"][3]["text"] == "42" &&
                read(7)["sender"]["user_id"] == "self" && read(7)["segments"][0]["target"]["user_id"] == "self" &&
                read(8) == unknownSelf,
          "confirmed historical self references convert while unknown identities and text are preserved", kTestName);
        SchemaMigrator::migrate(db);
        check(read(1) == expected, "repeated startup preserves converted messages", kTestName);
        // Statements 必须先析构；close_v2 允许其在离开作用域时完成清理。
        sqlite3_close_v2(db);
    }

    void testSchemaMigration() {
        constexpr std::string_view kTestName = "schema migration boundary";
        using namespace insoulforge;
        sqlite3 *db = nullptr;
        check(sqlite3_open(":memory:", &db) == SQLITE_OK, "opens fixture", kTestName);
        if (!db) {
            return;
        }
        const auto schema = [db] {
            json result = json::array();
            const Statement query(db, "SELECT type,name,tbl_name,sql FROM sqlite_master ORDER BY type,name");
            while (query.step()) {
                result.push_back({query.getText(0), query.getText(1), query.getText(2), query.getText(3)});
            }
            return result;
        };
        const auto version = [db] {
            const Statement query(db, "PRAGMA user_version");
            return query.step() ? query.getInt(0) : -1;
        };
        SchemaMigrator::migrate(db);
        {
            const Statement tables(
              db, "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'");
            check(tables.step() && tables.getInt(0) == 16 && version() == SchemaMigrator::kLatestVersion,
              "new installation creates all current tables and latest version directly", kTestName);
            const Statement obsolete(db,
              "SELECT COUNT(*) FROM sqlite_master WHERE name IN "
              "('custom_tools','group_affinity','memory_maintenance_jobs','affinity_maintenance_jobs','kb_config','"
              "memory_config','qq_config','llm_config','settings')");
            check(obsolete.step() && obsolete.getInt(0) == 0, "does not create obsolete tables", kTestName);
        }
        const auto original = schema();
        SchemaMigrator::migrate(db);
        check(schema() == original, "current version is unchanged on repeated startup", kTestName);
        Statement(db, "INSERT INTO prompts(prompt_key,prompt_content) VALUES('preserved','original')").execOrThrow();
        for (const auto legacyVersion: {0, 1, 12, 23}) {
            Statement(db, std::format("PRAGMA user_version={}", legacyVersion)).execOrThrow();
            std::string error;
            try {
                SchemaMigrator::migrate(db);
            } catch (const DbError &e) {
                error = e.what();
            }
            const Statement data(db, "SELECT prompt_content FROM prompts WHERE prompt_key='preserved'");
            check(error.find("v1.7.x") != std::string::npos && error.find("v24") != std::string::npos &&
                    version() == legacyVersion && schema() == original && data.step() && data.getText(0) == "original",
              "unsupported old database is rejected with upgrade instructions and no changes", kTestName);
        }
        Statement(db, std::format("PRAGMA user_version={}", SchemaMigrator::kLatestVersion + 1)).execOrThrow();
        bool rejectedFuture = false;
        try {
            SchemaMigrator::migrate(db);
        } catch (const DbError &) {
            rejectedFuture = true;
        }
        check(rejectedFuture && version() == SchemaMigrator::kLatestVersion + 1 && schema() == original,
          "newer database is rejected without downgrading or changing its schema", kTestName);
        sqlite3_close(db);

        db = nullptr;
        check(sqlite3_open(":memory:", &db) == SQLITE_OK, "opens fresh rollback fixture", kTestName);
        if (!db) {
            return;
        }
        sqlite3_set_authorizer(
          db,
          [](void *, int action, const char *name, const char *, const char *, const char *) {
              return action == SQLITE_CREATE_TABLE && name && std::string_view(name) == "person_memories" ? SQLITE_DENY
                                                                                                          : SQLITE_OK;
          },
          nullptr);
        bool failed = false;
        try {
            SchemaMigrator::migrate(db);
        } catch (const DbError &) {
            failed = true;
        }
        sqlite3_set_authorizer(db, nullptr, nullptr);
        {
            const Statement tables(db, "SELECT COUNT(*) FROM sqlite_master WHERE type='table'");
            const Statement current(db, "PRAGMA user_version");
            check(failed && tables.step() && tables.getInt(0) == 0 && current.step() && current.getInt(0) == 0,
              "failed fresh initialization rolls back tables and version together", kTestName);
        }
        SchemaMigrator::migrate(db);
        sqlite3_close(db);
    }

    void testFileToolStore() {
        constexpr std::string_view kTestName = "file custom tool storage";
        namespace store = insoulforge::ToolStore;
        const auto directory =
          std::filesystem::temp_directory_path() /
          ("insoulforge-tools-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        auto &database = insoulforge::Database::instance();
        check(database.initialize((directory / "bot.db").string()).has_value(), "opens file database", kTestName);
        auto tool = store::CustomTool{.name = "test_lua",
          .description = "test",
          .parameters = R"({"type":"object"})",
          .executorType = "lua",
          .scriptContent = "function run() return 'hello' end"};
        tool.id = store::addCustomTool(tool);
        check(std::filesystem::exists(directory / "tools/test_lua/main.lua"), "writes separate script", kTestName);
        check(store::getCustomTools().size() == 1 && store::getCustomTools()[0].scriptContent == tool.scriptContent,
          "reads tool metadata and script", kTestName);
        store::toggleCustomTool(tool.id);
        check(store::getEnabledCustomTools(database).empty(), "disabled tool is not registered", kTestName);
        tool.name = "renamed_tool";
        store::updateCustomTool(tool);
        check(!std::filesystem::exists(directory / "tools/test_lua") && store::hasCustomTool("renamed_tool"),
          "rename preserves ID and moves directory", kTestName);
        std::filesystem::rename(
          directory / "tools/renamed_tool", directory / ("tools/.backup-" + std::to_string(tool.id)));
        check(store::getCustomTools().size() == 1 && std::filesystem::exists(directory / "tools/renamed_tool"),
          "recovers interrupted directory replacement", kTestName);
        tool.parameters = "invalid JSON";
        try {
            store::updateCustomTool(tool);
            check(false, "rejects invalid metadata", kTestName);
        } catch (const std::exception &) {
            check(store::getCustomTools()[0].parameters == R"({"type":"object"})", "failed save preserves old tool",
              kTestName);
        }
        try {
            auto invalid = tool;
            invalid.name = "../escape";
            std::ignore = store::addCustomTool(invalid);
            check(false, "rejects path traversal", kTestName);
        } catch (const std::exception &) {
            check(!std::filesystem::exists(directory / "escape"), "no files outside tool directory", kTestName);
        }
        std::filesystem::create_directory_symlink(directory / "tools/renamed_tool", directory / "tools/symlink_tool");
        check(store::getCustomTools().size() == 1, "skips symlink tool directory", kTestName);
        database.close();
        check(database.initialize((directory / "bot.db").string()).has_value() && store::getCustomTools().size() == 1,
          "restart loads tools without database tool table", kTestName);
        store::deleteCustomTool(tool.id);
        tool.name = "new_tool";
        tool.parameters = "{}";
        const auto newId = store::addCustomTool(tool);
        check(newId > tool.id, "deleted IDs are not reused", kTestName);
        auto httpTool = tool;
        httpTool.name = "legacy_http";
        httpTool.executorType = "http";
        try {
            std::ignore = store::addCustomTool(httpTool);
            check(false, "rejects HTTP executor", kTestName);
        } catch (const std::exception &) {
            check(!std::filesystem::exists(directory / "tools/legacy_http"), "HTTP tool is not saved", kTestName);
        }
        std::filesystem::create_directory(directory / "tools/legacy_http");
        {
            std::ofstream metadata(directory / "tools/legacy_http/tool.json");
            metadata << R"({"id":999,"name":"legacy_http","description":"old","executorType":"http"})";
        }
        check(store::getCustomTools().size() == 1 && std::filesystem::exists(directory / "tools/legacy_http/tool.json"),
          "legacy HTTP tool is skipped without deleting user files", kTestName);
        auto pythonTool = tool;
        pythonTool.name = "legacy_python";
        pythonTool.executorType = "python";
        try {
            std::ignore = store::addCustomTool(pythonTool);
            check(false, "rejects Python executor", kTestName);
        } catch (const std::exception &) {
            check(!std::filesystem::exists(directory / "tools/legacy_python"), "Python tool is not saved", kTestName);
        }
        std::filesystem::create_directory(directory / "tools/legacy_python");
        {
            std::ofstream metadata(directory / "tools/legacy_python/tool.json");
            metadata << R"({"id":998,"name":"legacy_python","description":"old","executorType":"python"})";
        }
        check(
          store::getCustomTools().size() == 1 && std::filesystem::exists(directory / "tools/legacy_python/tool.json"),
          "legacy Python tool is skipped without deleting user files", kTestName);
        database.close();
        std::filesystem::remove_all(directory);
    }

    void testLuaToolExamples() {
        constexpr std::string_view kTestName = "Lua tool examples";
        const auto root = std::filesystem::path(__FILE__).parent_path().parent_path();
        const auto load = [&root](const std::string &name) -> std::string {
            std::ifstream stream(root / "agentTools" / (name + ".json"));
            insoulforge::json definition;
            stream >> definition;
            return definition.at("scriptContent").get<std::string>();
        };
        for (const auto &name:
          {"fetch_webpage", "search_web", "random", "get_weather", "deepseek_search", "deepseek_fetch"}) {
            check(insoulforge::LuaToolExecutor::validate(load(name)).has_value(), "valid Lua example", kTestName);
        }
        const auto execute = [&load](const std::string &name, insoulforge::json args) -> std::string {
            return drogon::sync_wait(insoulforge::LuaToolExecutor::execute(
              load(name), std::move(args), insoulforge::SessionId::group("123"), false, true));
        };
        check(execute("random", {{"min", 4}, {"max", 4}}).find('4') != std::string::npos,
          "random example runs without Python", kTestName);
        check(execute("fetch_webpage", {{"url", "ftp://example.com"}}).starts_with("错误"),
          "webpage example rejects unsupported schemes", kTestName);
        check(execute("fetch_webpage", {{"url", "example.com"}}).find("https://example.com") != std::string::npos,
          "webpage example supplies HTTPS in mocked request body", kTestName);
        check(execute("search_web", {{"query", "a &b"}}).find("a+%26b") != std::string::npos,
          "search example encodes query", kTestName);
        check(execute("get_weather", {{"city", "New York"}}) == "天气接口响应格式无效",
          "weather example validates mocked response", kTestName);
        check(execute("deepseek_search", {{"query", "   "}}).starts_with("错误"),
          "DeepSeek search rejects blank queries", kTestName);
        check(execute("deepseek_search", {{"query", "test"}, {"count", 51}}).starts_with("错误"),
          "DeepSeek search rejects invalid result counts", kTestName);
        check(execute("deepseek_search", {{"query", "test"}}).find("API Key") != std::string::npos,
          "DeepSeek search requires a configured key", kTestName);
        check(execute("deepseek_fetch", {{"url", "ftp://example.com"}}).starts_with("错误"),
          "DeepSeek fetch rejects unsupported schemes", kTestName);
        check(execute("deepseek_fetch", {{"url", "https://user:pass@example.com"}}).starts_with("错误"),
          "DeepSeek fetch rejects embedded credentials", kTestName);
        check(execute("deepseek_fetch", {{"url", "example.com"}}).find("API Key") != std::string::npos,
          "DeepSeek fetch accepts addresses without a scheme", kTestName);
        for (const auto &name: {"deepseek_search", "deepseek_fetch"}) {
            const auto script = load(name) + R"lua(
                function run(args, ctx)
                    local text = string.rep("中", args.count)
                    local result = limit_output(text)
                    return json.encode({
                        length = utf8.len(result),
                        unchanged = result == text,
                        truncated = result:find("内容已截断", 1, true) ~= nil
                    })
                end
            )lua";
            for (const auto count: {19999, 20000, 20001, 50000}) {
                const auto output = drogon::sync_wait(insoulforge::LuaToolExecutor::execute(
                  script, {{"count", count}}, insoulforge::SessionId::group("123"), false, true));
                const auto result = insoulforge::json::parse(output);
                check(result["length"] == std::min(count, 20000), "DeepSeek output respects character cap", kTestName);
                check(result["unchanged"] == (count <= 20000), "DeepSeek preserves output within cap", kTestName);
                check(result["truncated"] == (count > 20000), "DeepSeek marks truncated output", kTestName);
            }
        }
    }

    void testLuaToolExecutor() {
        constexpr std::string_view kTestName = "Lua custom tool";
        constexpr std::string_view script = R"lua(
            function run(args, ctx)
                local sent = bot.send_message(args.text)
                local task = bot.start_task("测试后台任务", {text = args.text})
                return ctx.session_id .. ":" .. sent.message_id .. ":" .. task.status
            end
            function background(payload, ctx)
                return payload.text .. ":" .. ctx.session_id
            end
        )lua";
        check(insoulforge::LuaToolExecutor::validate(script).has_value(), "valid script accepted", kTestName);
        const auto invalidScript = insoulforge::LuaToolExecutor::validate("function other() end");
        check(!invalidScript && invalidScript.error().contains("run"), "missing run rejected with a reason", kTestName);
        const std::string result = drogon::sync_wait(insoulforge::LuaToolExecutor::execute(
          std::string(script), {{"text", "你好"}}, insoulforge::SessionId::group("123"), false, true));
        check(result == "group:123:test-message:started", "host operations resume script", kTestName);
        const std::string background = drogon::sync_wait(insoulforge::LuaToolExecutor::execute(
          std::string(script), {{"text", "完成"}}, insoulforge::SessionId::group("123"), true, true));
        check(background == "完成:group:123", "background entry receives payload", kTestName);
        const auto standalone = drogon::sync_wait(insoulforge::LuaToolExecutor::execute(R"lua(
            function run(args, ctx)
                assert(ctx.session_id == json.null and ctx.is_private == false)
                return "standalone"
            end
        )lua",
          {}, std::nullopt, false, true));
        check(standalone == "standalone", "standalone tool tests have explicit null session ownership", kTestName);
        const auto utilities = drogon::sync_wait(insoulforge::LuaToolExecutor::execute(R"lua(
            function run()
                local value = json.decode('{"items":[],"missing":null,"text":"你好"}')
                assert(value.missing == json.null)
                local body = json.encode(value)
                assert(body:find('"items":[]', 1, true))
                assert(body:find('"missing":null', 1, true))
                local response = http.request({url="https://example.com?query=test#fragment",
                    method="POST", headers={['Content-Type']='application/json'}, body=body})
                assert(response.ok and response.status == 200 and response.body == body)
                assert(not http.request({url="file:///tmp/test"}).ok)
                assert(not http.request({url="https://example.com", timeout_ms=0}).ok)
                assert(not http.request({url="https://user:pass@example.com"}).ok)
                assert(not pcall(json.decode, '{bad'))
                return url.encode("a b&c")
            end
        )lua",
          insoulforge::json::object(), insoulforge::SessionId::group("123"), false, true));
        check(utilities == "a+b%26c", "HTTP validation and JSON/URL helpers", kTestName);
        try {
            std::ignore = drogon::sync_wait(insoulforge::LuaToolExecutor::execute(
              "function run() while true do end end", insoulforge::json::object(), std::nullopt, false, true));
            check(false, "infinite loop rejected", kTestName);
        } catch (const std::exception &) {
            check(true, "infinite loop rejected", kTestName);
        }
    }

    void testToolRegistryReload() {
        constexpr std::string_view kTestName = "tool registry reload";
        auto &registry = insoulforge::ToolRegistry::instance();
        const auto registerVersion = [&registry](std::string pluginId, std::string result) -> bool {
            return registry.registerPlugin(std::move(pluginId), [&result](insoulforge::ToolRegistry &staged) -> void {
                staged.registerTool(
                  {.name = "contract_reload_tool",
                    .description = "test",
                    .handler = [result](insoulforge::json, insoulforge::ToolCallContext) -> drogon::Task<std::string> {
                        co_return result;
                    }},
                  insoulforge::ToolCategory::INFORMATION);
            });
        };
        check(registerVersion("contract.plugin", "old"), "initial registration succeeds", kTestName);
        check(!registerVersion("other.plugin", "conflict"), "cross-plugin name collision fails", kTestName);
        check(drogon::sync_wait(registry.executeTool("contract_reload_tool", {}, {})) == "old",
          "failed registration preserves old handler", kTestName);
        check(registerVersion("contract.plugin", "new"), "reload succeeds", kTestName);
        check(drogon::sync_wait(registry.executeTool("contract_reload_tool", {}, {})) == "new",
          "reload replaces handler", kTestName);
        registry.unregisterPlugin("contract.plugin");
    }

    void testFinalRoundToolPolicy() {
        constexpr std::string_view kTestName = "final round tool policy";
        auto &registry = insoulforge::ToolRegistry::instance();
        i32 executed = 0;
        const auto handler = [&executed](insoulforge::json, insoulforge::ToolCallContext) -> drogon::Task<std::string> {
            ++executed;
            co_return "executed";
        };
        check(registry.registerPlugin("contract.round-policy",
                [&](insoulforge::ToolRegistry &staged) -> void {
                    staged.registerTool(
                      {.name = "contract_round_reply", .handler = handler}, insoulforge::ToolCategory::REPLY);
                    staged.registerTool({.name = "contract_round_group_reply",
                                          .handler = handler,
                                          .scope = insoulforge::ToolScope::GROUP_ONLY},
                      insoulforge::ToolCategory::REPLY);
                    staged.registerTool(
                      {.name = "contract_round_query", .handler = handler}, insoulforge::ToolCategory::INFORMATION);
                    staged.registerTool(
                      {.name = "contract_round_action", .handler = handler}, insoulforge::ToolCategory::ACTION);
                }),
          "policy tools register", kTestName);

        const auto names = [](const insoulforge::json &tools) -> std::vector<std::string> {
            std::vector<std::string> result;
            for (const auto &tool: tools) {
                result.push_back(tool["function"]["name"].get<std::string>());
            }
            return result;
        };
        const auto regularNames = names(registry.getTools({}));
        check(std::ranges::find(regularNames, "contract_round_query") != regularNames.end() &&
                std::ranges::find(regularNames, "contract_round_action") != regularNames.end(),
          "normal rounds keep query and action tools", kTestName);
        const auto finalNames = names(registry.getTools({.replyOnly = true}));
        check(std::ranges::find(finalNames, "contract_round_reply") != finalNames.end(),
          "final round exposes reply tools", kTestName);
        check(std::ranges::find(finalNames, "contract_round_query") == finalNames.end() &&
                std::ranges::find(finalNames, "contract_round_action") == finalNames.end(),
          "final round excludes query and action tools", kTestName);
        const auto privateNames = names(registry.getTools({.isPrivateSession = true, .replyOnly = true}));
        check(std::ranges::find(privateNames, "contract_round_group_reply") == privateNames.end(),
          "reply filtering preserves private-session restrictions", kTestName);

        for (const auto name: {"contract_round_query", "contract_round_action"}) {
            const auto result = drogon::sync_wait(registry.executeTool(name, {}, {.replyOnly = true}));
            check(result.find("未执行") != std::string::npos && executed == 0,
              "non-reply calls cannot execute on final round", kTestName);
        }
        check(drogon::sync_wait(registry.executeTool("contract_round_reply", {}, {.replyOnly = true})) == "executed" &&
                executed == 1,
          "final-round policy allows reply category", kTestName);
        check(drogon::sync_wait(registry.executeTool("contract_round_query", {}, {})) == "executed" && executed == 2,
          "normal-round execution is unchanged", kTestName);
        registry.unregisterPlugin("contract.round-policy");
    }

    void testIterationRequestMessages() {
        constexpr std::string_view kTestName = "iteration request messages";
        const auto history = insoulforge::json::array({{{"role", "system"}, {"content", "original prompt"}},
          {{"role", "user"}, {"content", R"({"response_requirements":{"max_length":100},"recent_messages":[]})"}},
          {{"role", "assistant"}, {"tool_calls", {{{"id", "call-1"}, {"type", "function"}}}}},
          {{"role", "tool"}, {"tool_call_id", "call-1"}, {"content", "source data"}}});

        const auto first = insoulforge::ExecutorAgent::buildIterationMessages(history, 1, 8);
        const auto middle = insoulforge::ExecutorAgent::buildIterationMessages(history, 3, 8);
        const auto updated = insoulforge::ExecutorAgent::buildIterationMessages(first, 3, 8);
        check(updated == middle, "updating state replaces the previous round without duplication", kTestName);
        const auto userContext = insoulforge::json::parse(middle[1]["content"].get<std::string>());
        check(userContext.items().begin().key() == "response_requirements" &&
                (--userContext.end()).key() == "execution_state",
          "execution state is the last field", kTestName);

        const auto last = insoulforge::ExecutorAgent::buildIterationMessages(history, 8, 8);
        check(first.size() == history.size() && middle.size() == first.size() && last.size() == first.size(),
          "each request updates user context without adding messages", kTestName);
        for (size_t index = 0; index < history.size(); ++index) {
            if (index == 1) {
                continue;
            }
            check(first[index] == history[index] && middle[index] == history[index] && last[index] == history[index],
              "request status preserves the full history and tool results", kTestName);
        }
        const auto context = [](const insoulforge::json &messages) {
            return insoulforge::json::parse(messages[1]["content"].get<std::string>());
        };
        const auto firstContext = context(first);
        check(firstContext["execution_state"]["remaining_rounds"] == 7 &&
                firstContext["execution_state"]["reply_only"] == false,
          "first round counts future requests excluding the current one", kTestName);
        check(context(middle)["execution_state"]["current_round"] == 3 &&
                context(middle)["execution_state"]["remaining_rounds"] == 5,
          "intermediate status reflects the current round", kTestName);
        check(context(last)["execution_state"]["remaining_rounds"] == 0 &&
                context(last)["execution_state"]["reply_only"] == true,
          "last round explicitly requires a reply decision", kTestName);
        const auto single = insoulforge::ExecutorAgent::buildIterationMessages(history, 1, 1);
        check(context(single)["execution_state"]["reply_only"] == true, "a one-round limit is immediately reply-only",
          kTestName);
        check(first.front()["role"] == "system" && firstContext.size() == 3,
          "user context retains its fields alongside execution state", kTestName);
        const insoulforge::json mcp = {
          {"page_size", 10}, {"max_per_enable", 4}, {"max_per_reply", 12}, {"selected_count", 2}};
        const auto withMcp = insoulforge::ExecutorAgent::buildIterationMessages(history, 2, 8, mcp);
        check(context(withMcp)["execution_state"]["mcp"] == mcp &&
                context(withMcp)["execution_state"]["current_round"] == 2,
          "each request replaces stale execution state and includes current MCP limits", kTestName);
        const auto finalMcp = insoulforge::ExecutorAgent::buildIterationMessages(history, 8, 8, mcp);
        check(!context(finalMcp)["execution_state"].contains("mcp") && !firstContext["execution_state"].contains("mcp"),
          "MCP status is absent when unavailable or reply-only", kTestName);
        check(history.size() == 4 && history.front()["content"] == "original prompt",
          "transient status never modifies the original conversation", kTestName);
    }

    void testToolRegistryReturnsHandlerErrors() {
        constexpr std::string_view kTestName = "tool handler error result";
        auto &registry = insoulforge::ToolRegistry::instance();
        check(registry.registerPlugin("contract.error",
                [](insoulforge::ToolRegistry &staged) -> void {
                    staged.registerTool(
                      {.name = "contract_error_tool",
                        .description = "test",
                        .handler = [](insoulforge::json, insoulforge::ToolCallContext) -> drogon::Task<std::string> {
                            throw std::runtime_error("具体失败原因");
                            co_return "";
                        }},
                      insoulforge::ToolCategory::INFORMATION);
                }),
          "error tool registers", kTestName);
        const auto result = drogon::sync_wait(
          registry.executeTool("contract_error_tool", {}, {.sessionId = insoulforge::SessionId::group("100")}));
        check(result.find("具体失败原因") != std::string::npos, "handler error is returned to model", kTestName);
        registry.unregisterPlugin("contract.error");
    }

    void testCharacterImageStore() {
        constexpr std::string_view kTestName = "character image storage";
        constexpr std::string_view encoded =
          "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAusB9Y9d1QAAAABJRU5ErkJggg==";
        std::string image(encoded.size() / 4 * 3, '\0');
        const i32 decoded = EVP_DecodeBlock(reinterpret_cast<unsigned char *>(image.data()),
          reinterpret_cast<const unsigned char *>(encoded.data()), encoded.size());
        check(decoded > 0, "test PNG decodes", kTestName);
        image.resize(static_cast<size_t>(decoded) - 2);

        check(insoulforge::ImageDescriptionService::staticImageMimeType(image) == "image/png",
          "valid PNG is recognized", kTestName);
        check(insoulforge::ImageDescriptionService::staticImageDataUrl(image).value_or("").starts_with(
                "data:image/png;base64,"),
          "data URL retains MIME type", kTestName);
        check(!insoulforge::ImageDescriptionService::staticImageMimeType(image.substr(0, image.size() - 12)),
          "truncated PNG is rejected", kTestName);
        check(!insoulforge::ImageDescriptionService::staticImageMimeType("GIF89a"), "GIF is rejected", kTestName);

        const auto originalPath = std::filesystem::current_path();
        const auto testPath =
          std::filesystem::temp_directory_path() /
          ("insoulforge-character-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(testPath);
        std::filesystem::current_path(testPath);
        const auto initial = insoulforge::CharacterImageStore::load();
        check(initial && !*initial, "initially empty", kTestName);
        check(insoulforge::CharacterImageStore::save(image).has_value(), "upload succeeds", kTestName);
        check(!std::filesystem::exists("cache/images"), "role image stays outside transient cache", kTestName);
        const auto stored = insoulforge::CharacterImageStore::load();
        check(stored && *stored && (*stored)->bytes == image && (*stored)->mimeType == "image/png",
          "saved bytes persist", kTestName);
        const auto invalidImage = insoulforge::CharacterImageStore::save("invalid");
        check(!invalidImage && !invalidImage.error().empty(), "invalid replacement rejected with a reason", kTestName);
        const auto unchanged = insoulforge::CharacterImageStore::load();
        check(
          unchanged && *unchanged && (*unchanged)->bytes == image, "failed replacement preserves original", kTestName);
        check(!insoulforge::CharacterImageStore::save(
                std::string(insoulforge::CharacterImageStore::kMaxImageBytes + 1, 'x')),
          "oversized image rejected", kTestName);
        std::ofstream("data/character-image", std::ios::binary | std::ios::trunc) << "invalid";
        const auto corrupt = insoulforge::CharacterImageStore::load();
        check(!corrupt && !corrupt.error().empty(), "corrupt image returns an error", kTestName);
        check(insoulforge::CharacterImageStore::remove(), "delete succeeds", kTestName);
        const auto removed = insoulforge::CharacterImageStore::load();
        check(removed && !*removed, "deleted image is absent", kTestName);
        std::filesystem::current_path(originalPath);
        std::filesystem::remove_all(testPath);
    }

    void testHttpTraceImageRedaction() {
        constexpr std::string_view kTestName = "HTTP image trace redaction";
        const auto imageData = std::string("data:image/png;base64,") + std::string(2048, 'A');
        insoulforge::json request = {{"model", "image-model"}, {"prompt", "画出你自己"}, {"size", "1024x1024"}};
        request["input_references"] =
          insoulforge::json::array({{{"type", "image_url"}, {"image_url", {{"url", imageData}}}}});
        const auto redacted = insoulforge::HttpUtil::redactImagePayloads(request);
        check(redacted["prompt"] == "画出你自己" && redacted["size"] == "1024x1024",
          "prompt and dimensions remain visible", kTestName);
        check(redacted["input_references"][0]["image_url"]["url"] == "[图片数据已省略]", "only image URL is redacted",
          kTestName);
        check(
          request["input_references"][0]["image_url"]["url"] == imageData, "actual request stays unchanged", kTestName);

        const insoulforge::json response = {
          {"created", 123}, {"data", {{{"revised_prompt", "保留这段描述"}, {"b64_json", std::string(2048, 'A')}}}}};
        const auto redactedResponse = insoulforge::HttpUtil::redactImagePayloads(response);
        check(redactedResponse["data"][0]["revised_prompt"] == "保留这段描述", "response metadata remains visible",
          kTestName);
        check(redactedResponse["data"][0]["b64_json"] == "[图片数据已省略]", "response image is redacted", kTestName);
    }

    void testCharacterImageToolRequiresUpload() {
        constexpr std::string_view kTestName = "self image tool reference";
        auto &registry = insoulforge::ToolRegistry::instance();
        check(registry.registerPlugin("contract.character-image",
                [](insoulforge::ToolRegistry &staged) -> void {
                    insoulforge::ActionToolsPlugin{"test-bot"}.registerTools(staged);
                }),
          "action tools register", kTestName);
        const auto oldConfig = insoulforge::Config::instance().imageGeneration;
        insoulforge::ImageGenerationConfig configuredImageGen;
        configuredImageGen.apiKey = "test";
        configuredImageGen.baseUrl = "https://example.com";
        configuredImageGen.path = "/images";
        configuredImageGen.model = "test";
        insoulforge::Config::instance().imageGeneration = {configuredImageGen};
        bool foundGeneration = false;
        for (const auto &tool: registry.getTools({})) {
            const auto &definition = tool["function"];
            check(definition["name"] != "edit_image", "old edit tool is removed", kTestName);
            if (definition["name"] == "generate_image") {
                foundGeneration = true;
                check(definition["parameters"]["required"] == insoulforge::json::array({"prompt"}) &&
                        definition["parameters"]["properties"]["reference_images"]["type"] == "array",
                  "unified tool accepts optional reference array", kTestName);
            }
        }
        check(foundGeneration, "unified image tool exists", kTestName);
        for (const auto &images: {insoulforge::json(nullptr), insoulforge::json("url"), insoulforge::json::array({42}),
               insoulforge::json::array({{{"message_id", "1"}, {"image_index", -1}}}),
               insoulforge::json::array({{{"message_id", "1"}, {"image_index", 0.5}}}),
               insoulforge::json::array({{{"message_id", "1"}, {"image_index", "0"}}})}) {
            const auto error = drogon::sync_wait(
              registry.executeTool("generate_image", {{"prompt", "参考图片"}, {"reference_images", images}},
                {.sessionId = insoulforge::SessionId::group("123")}));
            check(error.find("数组") != std::string::npos || error.find("整数图片索引") != std::string::npos,
              "invalid references reject before task starts", kTestName);
        }
        const auto result = drogon::sync_wait(
          registry.executeTool("generate_image", {{"prompt", "画出你自己"}, {"use_self_reference", true}},
            {.sessionId = insoulforge::SessionId::group("123")}));
        check(result.find("尚未在管理后台上传") != std::string::npos, "missing image rejects before task starts",
          kTestName);
        insoulforge::Config::instance().imageGeneration = oldConfig;
        registry.unregisterPlugin("contract.character-image");
    }

    void testQzoneToolValidation() {
        constexpr std::string_view kTestName = "qzone tool validation";
        auto &registry = insoulforge::ToolRegistry::instance();
        check(registry.registerPlugin("contract.qzone",
                [](insoulforge::ToolRegistry &staged) -> void {
                    insoulforge::ActionToolsPlugin{"test-bot"}.registerTools(staged);
                }),
          "action tools register", kTestName);
        for (const auto &tool: registry.getTools({})) {
            if (tool["function"]["name"] == "send_qzone_msg") {
                check(tool["function"]["parameters"]["properties"]["ugc_right"]["default"] == 1,
                  "qzone default visibility is public", kTestName);
            }
        }
        const auto reject = [&](const insoulforge::json &args, const std::string_view expected) -> void {
            const auto result = drogon::sync_wait(
              registry.executeTool("send_qzone_msg", args, {.sessionId = insoulforge::SessionId::group("123")}));
            check(result.find(expected) != std::string::npos, "invalid arguments reject before publishing", kTestName);
        };
        reject({{"content", " \n "}}, "非空");
        reject({{"content", "test"}, {"ugc_right", 16}}, "ugc_right");
        reject({{"content", "test"}, {"ugc_right", "4"}}, "ugc_right");
        reject({{"content", "test"}, {"images", "https://example.com/a.png"}}, "数组");
        reject({{"content", "test"}, {"images", insoulforge::json::array({42})}}, "HTTP/HTTPS");
        reject({{"content", "test"}, {"images", {"file:///tmp/a.png"}}}, "HTTP/HTTPS");
        reject({{"content", "test"}, {"images", {"https:///a.png"}}}, "主机名");
        reject({{"content", "test"}, {"images", {"https://"}}}, "主机名");
        reject({{"content", "test"}, {"images", {"https://example.com/a b.png"}}}, "HTTP/HTTPS");
        insoulforge::json tooMany = insoulforge::json::array();
        for (int i = 0; i < 10; ++i) {
            tooMany.push_back("https://example.com/a.png");
        }
        reject({{"content", "test"}, {"images", tooMany}}, "9");
        registry.unregisterPlugin("contract.qzone");
    }

    void testBuiltinToolConfig() {
        constexpr std::string_view kTestName = "builtin tool config";
        auto &registry = insoulforge::ToolRegistry::instance();
        auto &config = insoulforge::Config::instance();
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-builtin-tools-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
        check(config.initialize(path.string()).has_value(), "initializes config", kTestName);
        int executed = 0;
        const auto registrar = [&](insoulforge::ToolRegistry &staged) {
            staged.registerTool(
              {.name = "contract_builtin",
                .description = "default description",
                .handler = [&](insoulforge::json, insoulforge::ToolCallContext) -> drogon::Task<std::string> {
                    ++executed;
                    co_return "executed";
                }},
              insoulforge::ToolCategory::REPLY);
        };
        check(registry.registerPlugin("builtin.contract-config", registrar), "registers builtin", kTestName);
        const auto definition = [&]() -> insoulforge::json {
            for (const auto &tool: registry.getTools({})) {
                if (tool["function"]["name"] == "contract_builtin") {
                    return tool["function"];
                }
            }
            return nullptr;
        };
        const auto defaultDefinitions = registry.getTools({.defaultDefinitionsOnly = true});
        bool includesBuiltin = false;
        for (const auto &tool: defaultDefinitions) {
            includesBuiltin = includesBuiltin || tool["function"]["name"] == "contract_builtin";
        }
        check(includesBuiltin, "default token input includes enabled builtin definitions", kTestName);
        const auto cachedUsage = registry.getDefaultToolsTokenUsage(false);
        check(cachedUsage == registry.getDefaultToolsTokenUsage(false), "reuses cached count or error", kTestName);
        check(definition()["description"] == "default description", "default description preserved", kTestName);
        check(!registry.isToolDisabled("missing_builtin"), "unknown tool is not explicitly disabled", kTestName);
        check(registry
                .saveBuiltinToolConfig("contract_builtin", {{"enabled", false}, {"description", "custom description"}})
                .has_value(),
          "saves disabled tool", kTestName);
        check(
          definition().is_null() && registry.hasTool("contract_builtin") && registry.isToolDisabled("contract_builtin"),
          "disabled tool hidden but name remains reserved", kTestName);
        check(drogon::sync_wait(registry.executeTool("contract_builtin", {}, {})).find("已关闭") != std::string::npos &&
                executed == 0,
          "disabled tool cannot execute", kTestName);
        check(config.initialize(path.string()).has_value(), "reloads file", kTestName);
        registry.loadBuiltinToolsConfig(config.getBuiltinToolsConfig());
        check(
          registry.registerPlugin("builtin.contract-config", registrar) && registry.isToolDisabled("contract_builtin"),
          "reload preserves disabled state", kTestName);
        check(registry.saveBuiltinToolConfig("contract_builtin", {{"enabled", true}}).has_value() &&
                definition()["description"] == "custom description",
          "custom description reaches model", kTestName);
        check(drogon::sync_wait(registry.executeTool("contract_builtin", {}, {})) == "executed" && executed == 1,
          "enabled tool executes", kTestName);
        check(!registry.saveBuiltinToolConfig("contract_builtin", {{"enabled", false}, {"description", 42}}) &&
                !registry.isToolDisabled("contract_builtin"),
          "invalid config preserves runtime state", kTestName);
        check(!registry.saveBuiltinToolConfig("contract_builtin", {{"description", std::string(16001, 'a')}}) &&
                !registry.isToolDisabled("contract_builtin"),
          "oversized description preserves state", kTestName);
        check(
          !registry.saveBuiltinToolConfig("missing_builtin", {{"enabled", false}}), "unknown tool rejected", kTestName);
        check(registry.saveBuiltinToolConfig("contract_builtin", {{"description", nullptr}}).has_value() &&
                definition()["description"] == "default description",
          "null restores default description", kTestName);
        bool listed = false;
        for (const auto &tool: registry.getBuiltinTools()) {
            if (tool["name"] == "contract_builtin") {
                listed = tool["enabled"] == true && tool["customDescription"] == false && tool["category"] == "回复";
            }
        }
        check(listed, "management list includes default metadata", kTestName);
        const insoulforge::AdminController controller;
        drogon::HttpResponsePtr response;
        const auto save = [&](const insoulforge::json &body) {
            const auto request = drogon::HttpRequest::newHttpRequest();
            request->setBody(insoulforge::dumpJson(body));
            drogon::sync_wait(controller.saveBuiltinTool(request, [&](const auto &value) { response = value; }));
            return insoulforge::parseJson(std::string(response->body()));
        };
        check(save({{"name", "contract_builtin"}, {"enabled", false}, {"description", "edited via API"}})["success"] ==
                  true &&
                registry.isToolDisabled("contract_builtin"),
          "endpoint applies setting", kTestName);
        check(save({{"name", "contract_builtin"}, {"enabled", "true"}, {"description", nullptr}}).contains("error") &&
                registry.isToolDisabled("contract_builtin"),
          "endpoint rejects invalid enabled type", kTestName);
        check(save({{"name", "contract_builtin"}, {"description", "description-only edit"}})["success"] == true &&
                registry.isToolDisabled("contract_builtin"),
          "description edit preserves disabled state", kTestName);
        check(save({{"name", "contract_builtin"}, {"enabled", true}})["success"] == true &&
                definition()["description"] == "description-only edit",
          "toggle preserves edited description", kTestName);
        check(save({{"name", "contract_builtin"}, {"description", nullptr}})["success"] == true &&
                !registry.isToolDisabled("contract_builtin") && definition()["description"] == "default description",
          "restore preserves enabled state", kTestName);
        check(save({{"name", "contract_builtin"}}).contains("error"), "empty patch rejected", kTestName);
        check(save({{"name", "contract_builtin"}, {"parameters", nullptr}}).contains("error"), "unknown field rejected",
          kTestName);
        std::filesystem::remove(path);
        std::filesystem::create_directory(path);
        check(!registry.saveBuiltinToolConfig("contract_builtin", {{"enabled", false}}) &&
                !registry.isToolDisabled("contract_builtin"),
          "write failure preserves runtime state", kTestName);
        registry.unregisterPlugin("builtin.contract-config");
        registry.loadBuiltinToolsConfig(insoulforge::json::object());
        std::filesystem::remove(path);
    }

    void testScopedTransaction() {
        using namespace insoulforge;
        constexpr std::string_view kTestName = "scoped transaction";
        sqlite3 *handle = nullptr;
        check(sqlite3_open(":memory:", &handle) == SQLITE_OK, "opens fixture", kTestName);
        if (!handle) {
            return;
        }
        const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> database(handle, sqlite3_close);
        Statement(handle, "CREATE TABLE entries(value INTEGER)").execOrThrow();
        const auto count = [handle] {
            const Statement query(handle, "SELECT COUNT(*) FROM entries");
            return query.step() ? query.getInt(0) : -1;
        };
        {
            Transaction transaction(handle);
            Statement(handle, "INSERT INTO entries VALUES(1)").execOrThrow();
            transaction.commit();
            bool repeatedCommitRejected = false;
            try {
                transaction.commit();
            } catch (const DbError &) {
                repeatedCommitRejected = true;
            }
            check(repeatedCommitRejected, "finished transaction cannot commit again", kTestName);
        }
        check(count() == 1 && sqlite3_get_autocommit(handle), "explicit commit persists writes", kTestName);
        [handle] {
            Transaction transaction(handle);
            Statement(handle, "INSERT INTO entries VALUES(2)").execOrThrow();
            return; // 未提交的正常提前返回也必须回滚。
        }();
        check(count() == 1 && sqlite3_get_autocommit(handle), "early return rolls back uncommitted writes", kTestName);
        std::string error;
        try {
            Transaction transaction(handle);
            Statement(handle, "INSERT INTO entries VALUES(2)").execOrThrow();
            throw std::runtime_error("original error");
        } catch (const std::exception &failure) {
            error = failure.what();
        }
        check(error == "original error" && count() == 1 && sqlite3_get_autocommit(handle),
          "unwinding rolls back without replacing the original exception", kTestName);
        {
            Transaction transaction(handle);
            Statement(handle, "INSERT INTO entries VALUES(2)").execOrThrow();
            transaction.rollback();
        }
        check(count() == 1, "explicit rollback discards writes", kTestName);
        {
            Transaction outer(handle);
            Statement(handle, "INSERT INTO entries VALUES(2)").execOrThrow();
            bool nestedRejected = false;
            try {
                Transaction nested(handle);
            } catch (const DbError &) {
                nestedRejected = true;
            }
            check(
              nestedRejected && !sqlite3_get_autocommit(handle), "failed BEGIN keeps the outer transaction", kTestName);
            outer.commit();
        }
        check(count() == 2, "outer transaction can commit after nested BEGIN is rejected", kTestName);
        Statement(handle, "PRAGMA foreign_keys=ON").execOrThrow();
        Statement(handle, "CREATE TABLE parent(id INTEGER PRIMARY KEY)").execOrThrow();
        Statement(handle, "CREATE TABLE child(parent_id INTEGER REFERENCES parent(id) DEFERRABLE INITIALLY DEFERRED)")
          .execOrThrow();
        bool commitFailed = false;
        try {
            Transaction transaction(handle);
            Statement(handle, "INSERT INTO child VALUES(99)").execOrThrow();
            transaction.commit();
        } catch (const DbError &) {
            commitFailed = true;
        }
        const Statement children(handle, "SELECT COUNT(*) FROM child");
        check(commitFailed && sqlite3_get_autocommit(handle) && children.step() && children.getInt(0) == 0,
          "failed COMMIT is followed by rollback", kTestName);
    }

    void testMemoryMaintenanceStore() {
        constexpr std::string_view kTestName = "memory maintenance results";
        auto &database = insoulforge::Database::instance();
        check(database.initialize(":memory:").has_value(), "initializes database", kTestName);
        const auto noTaskTables = [&]() -> bool {
            sqlite3_stmt *stmt = nullptr;
            const bool prepared = sqlite3_prepare_v2(database.handle(),
                                    "SELECT COUNT(*) FROM sqlite_master WHERE name IN "
                                    "('memory_maintenance_jobs','affinity_maintenance_jobs')",
                                    -1, &stmt, nullptr) == SQLITE_OK;
            const bool absent = prepared && sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_int(stmt, 0) == 0;
            sqlite3_finalize(stmt);
            return absent;
        };
        check(noTaskTables(), "fresh schema has no maintenance queues", kTestName);
        const insoulforge::PreparedLongTermMemory longTerm{.content = "Alice 喜欢 C++", .embedding = {0.1F, 0.2F}};
        insoulforge::MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("100"),
          {.shortTerm = "近期状态",
            .longTerm = {longTerm},
            .personEntries = {{insoulforge::UserId{11}, "喜欢 C++"}},
            .affinity = {{insoulforge::UserId{11}, 3}}});
        const auto personSenders = insoulforge::json::array({{{"sender", {{"user_id", "11"}}}}});
        const auto initialProfiles = insoulforge::PersonMemoryStore::getForSenders(personSenders);
        const auto resultsPreserved = [&]() -> bool {
            return insoulforge::MemoryStore::getShortTermMemory(insoulforge::SessionId::group("100")) == "近期状态" &&
                   insoulforge::LongTermMemoryStore::countMemories(insoulforge::SessionId::group("100")) == 1 &&
                   insoulforge::AffinityStore::getAffinityMap()[insoulforge::UserId{11}] == 3 &&
                   insoulforge::PersonMemoryStore::getForSenders(personSenders) == initialProfiles;
        };
        check(resultsPreserved(), "commits memory and affinity together", kTestName);
        check(
          sqlite3_exec(database.handle(),
            "CREATE TRIGGER reject_affinity BEFORE INSERT ON person_affinity BEGIN SELECT RAISE(ABORT, 'test'); END",
            nullptr, nullptr, nullptr) == SQLITE_OK,
          "creates failure fixture", kTestName);
        bool failed = false;
        try {
            insoulforge::MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("100"),
              {.shortTerm = "不能保存",
                .longTerm = {longTerm},
                .personEntries = {{insoulforge::UserId{11}, "不能保存"}},
                .affinity = {{insoulforge::UserId{12}, 5}}});
        } catch (const insoulforge::DbError &) {
            failed = true;
        }
        check(failed && resultsPreserved(), "affinity failure rolls back all memory writes", kTestName);
        // 删除旧记忆后发生的写入失败也必须恢复原 ID，不能只回滚新条目。
        const auto existingId =
          insoulforge::LongTermMemoryStore::listMemories(insoulforge::SessionId::group("100"), 1, 0).front().id;
        failed = false;
        try {
            insoulforge::MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("100"),
              {.shortTerm = "不能保存",
                .longTerm = {longTerm},
                .replacedLongTermIds = {existingId},
                .affinity = {{insoulforge::UserId{12}, 5}}});
        } catch (const insoulforge::DbError &) {
            failed = true;
        }
        check(failed && resultsPreserved() &&
                insoulforge::LongTermMemoryStore::listMemories(insoulforge::SessionId::group("100"), 1, 0).front().id ==
                  existingId,
          "failed commit restores deleted old IDs and original session memory", kTestName);
        check(sqlite3_exec(database.handle(), "DROP TRIGGER reject_affinity", nullptr, nullptr, nullptr) == SQLITE_OK,
          "removes failure fixture", kTestName);
        insoulforge::MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("100"), {});
        check(resultsPreserved(), "empty result preserves saved memory", kTestName);
        const auto memory = drogon::sync_wait(insoulforge::MemoryMaintenanceService::prepare(
          insoulforge::SessionId::group("100"), insoulforge::json::array(), insoulforge::json::array()));
        check(
          memory.has_value() && memory->affinity.empty(), "empty input is a successful empty calculation", kTestName);
        insoulforge::MemoryMaintenanceStore::apply(
          database, insoulforge::SessionId::group("200"), {.longTerm = {longTerm}});
        const auto oldEntries =
          insoulforge::LongTermMemoryStore::listMemories(insoulforge::SessionId::group("200"), 1, 0);
        const i64 sourceId = oldEntries.front().id;
        const insoulforge::PreparedLongTermMemory replacementA{.content = "Alice 喜欢编程", .embedding = {0.1F, 0.2F}};
        const insoulforge::PreparedLongTermMemory replacementB{.content = "Alice 使用 C++", .embedding = {0.2F, 0.3F}};
        insoulforge::MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("200"),
          {.longTerm = {replacementA, replacementB}, .replacedLongTermIds = {sourceId, sourceId}});
        const auto replacements =
          insoulforge::LongTermMemoryStore::listMemories(insoulforge::SessionId::group("200"), 10, 0);
        check(replacements.size() == 2 &&
                std::ranges::none_of(replacements, [sourceId](const auto &entry) { return entry.id == sourceId; }),
          "store deduplicates replacement IDs across all new memories", kTestName);
        // 外号吸收了全部信息时，允许空向量结果独立删除旧条目；删除必须限定当前会话。
        insoulforge::MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("200"),
          {.replacedLongTermIds = {replacements[0].id, replacements[1].id, existingId}});
        check(insoulforge::LongTermMemoryStore::countMemories(insoulforge::SessionId::group("200")) == 0 &&
                resultsPreserved(),
          "empty replacement deletes supplied old IDs without affecting another session", kTestName);
        const auto batchSession = insoulforge::SessionId::group("300");
        insoulforge::MemoryMaintenanceStore::apply(database, batchSession,
          {.longTerm = {{.content = "first", .embedding = {1.0F, 0.0F}}, {.content = "empty", .embedding = {}},
             {.content = "last", .embedding = {0.0F, 1.0F}}},
            .personEntries = {{insoulforge::UserId{31}, "first entry"}, {insoulforge::UserId{32}, "other person"},
              {insoulforge::UserId{31}, "last entry"}},
            .affinity = {
              {insoulforge::UserId{31}, 150}, {insoulforge::UserId{32}, -150}, {insoulforge::UserId{31}, -5}}});
        {
            const insoulforge::Statement rows(database.handle(),
              "SELECT content,embedding FROM long_term_memory WHERE session_id='group:300' ORDER BY id");
            check(rows.step() && rows.getText(0) == "first" && rows.getBlob(1).size() == 2 * sizeof(float) &&
                    rows.step() && rows.getText(0) == "empty" && rows.isNull(1) && rows.step() &&
                    rows.getText(0) == "last" && rows.getBlob(1).size() == 2 * sizeof(float) && !rows.step(),
              "batch preserves distinct content and null versus non-null embeddings", kTestName);
        }
        const auto entries = insoulforge::PersonMemoryStore::getPerson(insoulforge::UserId{31})["pending_entries"];
        const auto scores = insoulforge::AffinityStore::getAffinityMap();
        check(entries.size() == 2 && entries[0]["content"] == "last entry" && entries[1]["content"] == "first entry" &&
                scores.at(insoulforge::UserId{31}) == 95 && scores.at(insoulforge::UserId{32}) == -100,
          "batch keeps user bindings and sequential affinity clamping independent", kTestName);
        insoulforge::Statement(database.handle(),
          "CREATE TRIGGER reject_batch_entry BEFORE INSERT ON person_memory_entries "
          "WHEN NEW.content='reject-batch' BEGIN SELECT RAISE(ABORT,'test'); END")
          .execOrThrow();
        failed = false;
        try {
            insoulforge::MemoryMaintenanceStore::apply(database, batchSession,
              {.longTerm = {longTerm},
                .personEntries = {
                  {insoulforge::UserId{33}, "accepted first"}, {insoulforge::UserId{34}, "reject-batch"}}});
        } catch (const insoulforge::DbError &) {
            failed = true;
        }
        check(failed && insoulforge::LongTermMemoryStore::countMemories(batchSession) == 3 &&
                insoulforge::PersonMemoryStore::getPerson(insoulforge::UserId{33}).is_null() &&
                insoulforge::PersonMemoryStore::getPerson(insoulforge::UserId{34}).is_null(),
          "failure midway through a batch rolls back prior rows and profiles", kTestName);
        insoulforge::Statement(database.handle(), "DROP TRIGGER reject_batch_entry").execOrThrow();
        database.close();
    }

    void testUserIdMigration() {
        constexpr std::string_view kTestName = "user identity migration";
        using namespace insoulforge;
        auto &db = Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes fixture", kTestName);
        const auto record = json::parse(R"({
          "sender": {"qq": "9007199254740993", "name": "Alice"},
          "segments": [
            {"type": "at", "target": {"qq": "42"}},
            {"type": "member_event", "operator": {"qq": "43"}},
            {"type": "text", "text": "qq [CQ:at,qq=42]"}
          ],
          "tool_history": [{"arguments": {"qq": "custom tool parameter"}}]
        })");
        ChatRecordStore::addChatRecord(insoulforge::SessionId::group("100"), "user", dumpJson(record));
        MemoryStore::updateShortTermMemory(insoulforge::SessionId::group("100"),
          R"({"aliases":[{"qq":"9007199254740993","names":["老王"]}],"conversation_summaries":[]})");
        AdminStore::addAdmin(insoulforge::UserId{9007199254740993ULL});
        AffinityStore::adjustAffinity(insoulforge::UserId{42}, 7);
        BlacklistStore::add(insoulforge::UserId{42});
        MemoryMaintenanceStore::apply(
          db, insoulforge::SessionId::group("100"), {.personEntries = {{insoulforge::UserId{42}, "待整理内容"}}});
        Statement(db.handle(), R"(UPDATE person_memories SET profile='["喜欢摄影"]',
          relationship='["经常交流"]', recent_interactions='["约好拍照"]' WHERE user_id=42)")
          .execOrThrow();
        PersonMemoryStore::saveDailyState({"2026-10-30", ""});
        const auto originalPerson = PersonMemoryStore::getPerson(insoulforge::UserId{42});
        ChatRecordStore::addChatRecord(
          insoulforge::SessionId::group("101"), "user", R"({"text":"旧正文","sender":{"qq":"11"},
          "images":[{"file":"legacy.jpg","url":"https://example.com/legacy.jpg","description":"旧图片","recognition_status":"succeeded"}],
          "faces":[{"id":"1","label":"微笑"}],
          "notifications":[{"kind":"member_increase","operator_id":42}]})");
        ChatRecordStore::addChatRecord(insoulforge::SessionId::group("102"), "user", R"({"segments":[
          {"type":"at","qq":"0"},{"type":"at","qq":"42","name":"Alice"},
          {"type":"poke","target_id":"43","target_name":"Bob"},
          {"type":"notification","kind":"member_decrease","sub_type":"leave","operator_id":42},
          {"type":"image","file":"inline.jpg","url":"https://example.com/inline.jpg","description":"段内图片"}]})");
        ChatRecordStore::addChatRecord(insoulforge::SessionId::group("103"), "assistant", "纯文本历史消息");
        ChatRecordStore::addChatRecord(
          insoulforge::SessionId::group("104"), "user", R"({"segments":[],"text":"空段旧正文", "faces":[{"id":"2"}]})");
        MemoryStore::updateShortTermMemory(insoulforge::SessionId::group("101"), " 旧事件 \n\n旧称呼\n");
        MemoryStore::updateShortTermMemory(insoulforge::SessionId::group("102"), R"(["旧条目","旧条目","第二条"])");
        MemoryStore::updateShortTermMemory(
          insoulforge::SessionId::group("103"), R"({"aliases":[{"qq":"11","names":["老王"]}],
          "recent_events":["旧事件","旧事件"],"legacy_entries":["旧偏好"],
          "conversation_summaries":[{"start_time":"2026-10-30 10:00:00","end_time":"2026-10-30 10:10:00","summary":"聊天摘要"}]})");
        MemoryStore::updateShortTermMemory(insoulforge::SessionId::group("104"), "");
        const auto legacyRecord = [&] {
            const Statement row(
              db.handle(), "SELECT content FROM chat_records WHERE group_id=100 ORDER BY id DESC LIMIT 1");
            if (!row.step()) {
                throw std::runtime_error("missing legacy record");
            }
            return json::parse(row.getText(0));
        };
        const auto legacyMemory = [&](i64 id, std::string_view content) {
            const Statement row(db.handle(), "INSERT INTO short_term_memory(group_id,memory_content) VALUES (?,?) ON "
                                             "CONFLICT(group_id) DO UPDATE SET memory_content=excluded.memory_content");
            row.bind(1, id);
            row.bind(2, content);
            row.execOrThrow();
        };
        prepareV24Schema(db.handle());
        Statement(db.handle(), "CREATE TABLE llm_config(name TEXT)").execOrThrow();
        Statement(db.handle(), "CREATE TABLE settings(key TEXT,value TEXT)").execOrThrow();
        check(sqlite3_exec(db.handle(),
                "CREATE TRIGGER reject_identity_migration BEFORE UPDATE ON chat_records "
                "BEGIN SELECT RAISE(ABORT,'test'); END",
                nullptr, nullptr, nullptr) == SQLITE_OK,
          "installs migration failure fixture", kTestName);
        bool failed = false;
        try {
            SchemaMigrator::migrate(db.handle());
        } catch (const DbError &) {
            failed = true;
        }
        {
            const Statement score(db.handle(), "SELECT affinity FROM person_affinity WHERE qq_number=42");
            check(failed && score.step() && score.getInt(0) == 7 && legacyRecord() == record,
              "failed conversion rolls back both schema and records", kTestName);
        }
        check(
          sqlite3_exec(db.handle(), "DROP TRIGGER reject_identity_migration", nullptr, nullptr, nullptr) == SQLITE_OK,
          "removes failure fixture", kTestName);
        legacyMemory(105, R"({"aliases":[],"legacy_entries":42})");
        bool invalidMemoryRejected = false;
        try {
            SchemaMigrator::migrate(db.handle());
        } catch (const DbError &error) {
            invalidMemoryRejected = std::string(error.what()).find("105") != std::string::npos;
        }
        {
            const Statement version(db.handle(), "PRAGMA user_version");
            check(invalidMemoryRejected && version.step() && version.getInt(0) == 24 && legacyRecord() == record,
              "malformed historical memory reports its session and rolls back prior record conversions", kTestName);
        }
        legacyMemory(105, "修复后的历史条目");
        SchemaMigrator::migrate(db.handle());
        const auto migrated = json::parse(
          ChatRecordStore::getChatRecords(insoulforge::SessionId::group("100"), 1)[0]["content"].get<std::string>());
        check(migrated["sender"]["user_id"] == "9007199254740993" && !migrated["sender"].contains("qq") &&
                migrated["segments"][0]["target"]["user_id"] == "42" &&
                migrated["segments"][1]["operator"]["user_id"] == "43",
          "migrates sender, target and operator without losing integer precision", kTestName);
        check(migrated["segments"][2]["text"] == record["segments"][2]["text"] &&
                migrated["tool_history"] == record["tool_history"],
          "does not rewrite text, CQ codes or custom tool arguments", kTestName);
        check(MemoryStore::projectShortTermMemory(MemoryStore::getShortTermMemory(
                insoulforge::SessionId::group("100")))["aliases"][0]["user_id"] == "9007199254740993" &&
                AdminStore::isAdmin(insoulforge::UserId{9007199254740993ULL}) &&
                AffinityStore::getAffinityMap().at(insoulforge::UserId{42}) == 7,
          "preserves aliases, administrators and affinity", kTestName);
        check(PersonMemoryStore::getPerson(insoulforge::UserId{42}) == originalPerson &&
                BlacklistStore::contains(insoulforge::UserId{42}) &&
                PersonMemoryStore::dailyState().completedDay == "2026-10-30",
          "v24 upgrade preserves existing person profiles, pending entries, blacklist and daily state", kTestName);
        const auto readRecord = [&](u64 id) {
            return json::parse(ChatRecordStore::getChatRecords(SessionId::group(std::to_string(id)), 1)[0]["content"]
                .get<std::string>());
        };
        const auto oldMedia = readRecord(101);
        const auto oldSegments = readRecord(102);
        check(!oldMedia.contains("text") && !oldMedia.contains("images") && !oldMedia.contains("faces") &&
                !oldMedia.contains("notifications") && MessageRecord::extractText(oldMedia) == "旧正文" &&
                MessageRecord::findImageSource(oldMedia, 0)->file == "legacy.jpg" &&
                MessageRecord::projectForAgent(oldMedia)["segments"][1]["description"] == "旧图片" &&
                oldMedia["segments"][2]["type"] == "face" && oldMedia["segments"][3]["type"] == "member_event",
          "converts old text, image assets, faces and notifications for current readers", kTestName);
        check(oldSegments["segments"][0]["target"]["kind"] == "all" &&
                MessageRecord::mentions(oldSegments, insoulforge::UserId{42}) &&
                oldSegments["segments"][2]["target"]["user_id"] == "43" &&
                oldSegments["segments"][3]["reason"] == "leave" &&
                MessageRecord::findImageSource(oldSegments, 0)->file == "inline.jpg" &&
                MessageRecord::isAssistant(readRecord(103)) &&
                MessageRecord::extractText(readRecord(103)) == "纯文本历史消息" &&
                MessageRecord::extractText(readRecord(104)) == "空段旧正文" &&
                readRecord(104)["segments"][1]["type"] == "face",
          "converts flat targets, inline image sources and raw assistant text", kTestName);
        check(MemoryStore::pendingEntries(MemoryStore::getShortTermMemory(insoulforge::SessionId::group("101"))) ==
                  std::vector<std::string>{"旧事件", "旧称呼"} &&
                MemoryStore::pendingEntries(MemoryStore::getShortTermMemory(insoulforge::SessionId::group("102"))) ==
                  std::vector<std::string>{"旧条目", "第二条"} &&
                MemoryStore::pendingEntries(MemoryStore::getShortTermMemory(insoulforge::SessionId::group("103"))) ==
                  std::vector<std::string>{"旧事件", "旧偏好"} &&
                MemoryStore::normalizeSessionMemory(
                  json::parse(MemoryStore::getShortTermMemory(insoulforge::SessionId::group("104"))))
                  .has_value() &&
                MemoryStore::conversationSummaries(
                  MemoryStore::getShortTermMemory(insoulforge::SessionId::group("103")))[0]["summary"] == "聊天摘要",
          "converts historical memory once while preserving pending contents, aliases and summaries", kTestName);
        {
            const Statement obsolete(
              db.handle(), "SELECT COUNT(*) FROM sqlite_master WHERE name IN ('llm_config','settings')");
            check(obsolete.step() && obsolete.getInt(0) == 0, "removes configuration tables with no runtime readers",
              kTestName);
        }
        SchemaMigrator::migrate(db.handle());
        check(readRecord(100) == migrated && readRecord(101) == oldMedia && readRecord(102) == oldSegments,
          "repeated migration is idempotent", kTestName);
        db.close();
    }

    void testGlobalPersonMemory() {
        constexpr std::string_view kTestName = "global person memory";
        using namespace insoulforge;
        auto &db = Database::instance();
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-person-memory-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db");
        check(db.initialize(path.string()).has_value(), "initializes database", kTestName);
        AffinityStore::adjustAffinity(insoulforge::UserId{11}, 11);
        AffinityStore::adjustAffinity(insoulforge::UserId{22}, -4);
        AffinityStore::adjustAffinity(insoulforge::UserId{33}, 100);
        AffinityStore::adjustAffinity(insoulforge::UserId{11}, 2);
        SchemaMigrator::migrate(db.handle());
        check(AffinityStore::getAffinityMap().at(insoulforge::UserId{11}) == 13, "startup preserves global scores",
          kTestName);
        const auto privateId = SessionId::privateChat(insoulforge::UserId{11});
        MemoryMaintenanceStore::apply(db, insoulforge::SessionId::group("100"),
          {.personEntries = {{insoulforge::UserId{11}, "喜欢摄影"}, {insoulforge::UserId{22}, "喜欢编程"}}});
        MemoryMaintenanceStore::apply(db, privateId,
          {.personEntries = {{insoulforge::UserId{11}, "准备比赛"}}, .affinity = {{insoulforge::UserId{11}, -1}}});
        const auto senders = json::array({{{"sender", {{"user_id", "11"}}}}, {{"sender", {{"user_id", "11"}}}},
          {{"sender", {{"user_id", "self"}}}}, {{"sender", {{"user_id", "system"}}}}, {{"sender", {{"user_id", "33"}}}},
          {{"segments", {{{"type", "at"}, {"target", {{"user_id", "22"}}}}}}}});
        const auto profiles = PersonMemoryStore::getForSenders(senders);
        if (!profiles.empty()) {
            auto expected = profiles.front();
            std::shared_lock lock(db.mutex());
            check(PersonMemoryStore::contextSnapshot(UserId{11}) == expected,
              "token snapshot matches actual context including pending entries", kTestName);
        }
        check(profiles.size() == 1 && profiles[0]["user_id"] == "11" && profiles[0]["pending_entries"].size() == 2 &&
                profiles[0]["pending_entries"][1]["source_session"] == privateId.toString() &&
                AffinityStore::getAffinityMap().at(insoulforge::UserId{11}) == 12,
          "deduplicates recent senders, excludes mentions and missing profiles, shares private entries globally",
          kTestName);
        check(!SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).crossSessionSharing &&
                !SessionStore::getSessionConfig(privateId).crossSessionSharing,
          "person memory is independent of raw-message sharing", kTestName);
        MemoryMaintenanceStore::apply(
          db, insoulforge::SessionId::group("100"), {.personEntries = {{insoulforge::UserId{44}, "仅有人物记忆"}}});
        const auto people = PersonMemoryStore::listPeople();
        check(people.size() == 4 && people[0]["pending_count"] == 2 && !people[0].contains("pending_entries"),
          "admin summaries include memory-only and affinity-only people without loading memory bodies", kTestName);
        const auto person = PersonMemoryStore::getPerson(insoulforge::UserId{11});
        check(person["affinity"] == 12 && person["pending_entries"].size() == 2 &&
                person["pending_entries"][0]["source_session"] == privateId.toString(),
          "person detail combines global score and newest-first entries with exact session IDs", kTestName);
        check(profiles[0]["pending_entries"][0].contains("created_at") &&
                !profiles[0]["pending_entries"][0].contains("time") && person["pending_entries"][1].contains("time") &&
                !person["pending_entries"][1].contains("created_at") &&
                profiles[0]["pending_entries"][0]["created_at"] == person["pending_entries"][1]["time"],
          "model uses created_at while admin API retains original timestamp contract", kTestName);
        check(PersonMemoryStore::getPerson(insoulforge::UserId{33})["profile"].empty() &&
                PersonMemoryStore::getPerson(insoulforge::UserId{44})["affinity"] == 0 &&
                PersonMemoryStore::getPerson(insoulforge::UserId{999}).is_null(),
          "handles score-only, memory-only and unknown profiles", kTestName);
        const AdminController controller;
        auto response = drogon::HttpResponsePtr{};
        const auto callback = [&](const drogon::HttpResponsePtr &value) { response = value; };
        for (const u64 user_id: {11, 22, 33, 44}) {
            QQNameDirectory::recordName(insoulforge::UserId{user_id}, "Known " + std::to_string(user_id));
        }
        drogon::sync_wait(controller.getPeople(drogon::HttpRequest::newHttpRequest(), callback));
        check(json::parse(response->body()).size() == 4, "people API returns all profiles", kTestName);
        drogon::sync_wait(controller.getPerson(drogon::HttpRequest::newHttpRequest(), callback, "11"));
        check(json::parse(response->body())["user_id"] == "11", "person API returns string identity", kTestName);
        drogon::sync_wait(controller.getPerson(drogon::HttpRequest::newHttpRequest(), callback, "invalid"));
        check(json::parse(response->body()).contains("error"), "person API rejects invalid identities", kTestName);
        std::thread first([] {
            for (int index = 0; index < 50; ++index) {
                AffinityStore::adjustAffinity(insoulforge::UserId{77}, 1);
            }
        });
        std::thread second([] {
            for (int index = 0; index < 50; ++index) {
                AffinityStore::adjustAffinity(insoulforge::UserId{77}, 1);
            }
        });
        first.join();
        second.join();
        AffinityStore::adjustAffinity(insoulforge::UserId{77}, 10);
        check(AffinityStore::getAffinityMap().at(insoulforge::UserId{77}) == 100,
          "concurrent global increments do not overwrite or overflow", kTestName);
        {
            const Statement query(db.handle(), "SELECT COUNT(*) FROM sqlite_master WHERE name = 'group_affinity'");
            check(query.step() && query.getInt(0) == 0, "old per-session affinity table is removed", kTestName);
        }
        db.close();
        check(db.initialize(path.string()).has_value() && PersonMemoryStore::getForSenders(senders) == profiles,
          "person entries survive restart", kTestName);
        db.close();
        std::filesystem::remove(path);
    }

    void testPersonConsolidationStore() {
        constexpr std::string_view kTestName = "person consolidation store and calendar";
        using namespace insoulforge;
        const auto localTime = [](int year, int month, int day, int hour, int minute = 0, int second = 0) {
            std::tm value{};
            value.tm_year = year - 1900;
            value.tm_mon = month - 1;
            value.tm_mday = day;
            value.tm_hour = hour;
            value.tm_min = minute;
            value.tm_sec = second;
            value.tm_isdst = -1;
            return std::mktime(&value);
        };
        const auto due = PersonMemoryConsolidator::dueDay;
        check(!due(localTime(2026, 10, 20, 2, 59, 59), {}) && due(localTime(2026, 10, 20, 3), {}) == "2026-10-20",
          "first run waits until local 03:00 exactly", kTestName);
        check(
          !due(localTime(2026, 10, 20, 23), {"2026-10-20", ""}) && !due(localTime(2026, 10, 21, 2), {"2026-10-20", ""}),
          "completed day is not repeated across midnight", kTestName);
        check(due(localTime(2027, 1, 1, 2), {"2026-12-29", ""}) == "2026-12-31" &&
                due(localTime(2026, 10, 22, 8), {"2026-10-19", "2026-10-20"}) == "2026-10-22" &&
                due(localTime(2026, 10, 21, 2), {"", "2026-10-20"}) == "2026-10-20",
          "missed dates coalesce and unfinished run resumes even before 03:00", kTestName);
        auto &db = Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes database", kTestName);
        PersonMemoryStore::saveDailyState({"2026-10-19", "2026-10-20"});
        SchemaMigrator::migrate(db.handle());
        const auto state = PersonMemoryStore::dailyState();
        check(state.completedDay == "2026-10-19" && state.runningDay == "2026-10-20",
          "startup preserves daily checkpoint", kTestName);
        MemoryMaintenanceStore::apply(db, insoulforge::SessionId::group("100"),
          {.personEntries = {{insoulforge::UserId{11}, "旧条目"}}, .affinity = {{insoulforge::UserId{11}, 3}}});
        const auto snapshot = PersonMemoryStore::pendingSnapshot(insoulforge::UserId{11});
        check(snapshot.has_value(), "reads pending snapshot", kTestName);
        if (snapshot) {
            MemoryMaintenanceStore::apply(db, SessionId::privateChat(insoulforge::UserId{11}),
              {.personEntries = {{insoulforge::UserId{11}, "并发新增"}}});
            const json profile = {
              {"profile", {"喜欢摄影"}}, {"relationship", {"经常交流摄影"}}, {"recent_interactions", {"准备一起拍照"}}};
            check(sqlite3_exec(db.handle(),
                    "CREATE TRIGGER reject_person_delete BEFORE DELETE ON person_memory_entries "
                    "BEGIN SELECT RAISE(ABORT, 'test'); END",
                    nullptr, nullptr, nullptr) == SQLITE_OK,
              "creates delete failure trigger", kTestName);
            bool failed = false;
            try {
                PersonMemoryStore::applyConsolidation(*snapshot, profile);
            } catch (const DbError &) {
                failed = true;
            }
            check(failed && PersonMemoryStore::getPerson(insoulforge::UserId{11})["profile"].empty() &&
                    PersonMemoryStore::getPerson(insoulforge::UserId{11})["pending_entries"].size() == 2,
              "delete failure rolls back profile update and preserves entries", kTestName);
            check(
              sqlite3_exec(db.handle(), "DROP TRIGGER reject_person_delete", nullptr, nullptr, nullptr) == SQLITE_OK,
              "removes failure trigger", kTestName);
            PersonMemoryStore::applyConsolidation(*snapshot, profile);
            const auto person = PersonMemoryStore::getPerson(insoulforge::UserId{11});
            check(person["profile"] == profile["profile"] && person["pending_entries"].size() == 1 &&
                    person["relationship"] == profile["relationship"] &&
                    person["pending_entries"][0]["content"] == "并发新增" && person["affinity"] == 3 &&
                    MemoryStore::getShortTermMemory(insoulforge::SessionId::group("100")).empty(),
              "snapshot commit keeps new entries and does not touch affinity or session memory", kTestName);
        }
        check(!PersonMemoryStore::pendingSnapshot(insoulforge::UserId{999}), "absent person has no work", kTestName);
        auto original = PersonMemoryStore::getPerson(insoulforge::UserId{11});
        auto edited = original;
        edited["affinity"] = -100;
        edited["profile"] = json::array();
        edited["pending_entries"][0]["content"] = "人工修正";
        const auto stale = PersonMemoryStore::pendingSnapshot(insoulforge::UserId{11});
        check(PersonMemoryStore::updatePerson(insoulforge::UserId{11}, original, edited), "updates person atomically",
          kTestName);
        check(PersonMemoryStore::getPerson(insoulforge::UserId{11})["affinity"] == -100 &&
                PersonMemoryStore::getPerson(insoulforge::UserId{11})["pending_entries"][0]["content"] == "人工修正",
          "edits affinity and pending content", kTestName);
        check(!PersonMemoryStore::updatePerson(insoulforge::UserId{11}, original, edited) &&
                !PersonMemoryStore::deletePerson(insoulforge::UserId{11}, original),
          "rejects stale admin snapshots", kTestName);
        bool conflict = false;
        try {
            PersonMemoryStore::applyConsolidation(
              *stale, {{"profile", {"过期结果"}}, {"recent_interactions", json::array()}});
        } catch (const PersonMemoryStore::ConsolidationConflict &) {
            conflict = true;
        }
        check(conflict && PersonMemoryStore::getPerson(insoulforge::UserId{11})["profile"].empty(),
          "daily consolidation cannot overwrite manual edits", kTestName);
        original = PersonMemoryStore::getPerson(insoulforge::UserId{11});
        edited = original;
        edited["pending_entries"] = json::array();
        check(PersonMemoryStore::updatePerson(insoulforge::UserId{11}, original, edited) &&
                PersonMemoryStore::getPerson(insoulforge::UserId{11})["pending_entries"].empty(),
          "editing can remove pending entries", kTestName);
        MemoryMaintenanceStore::apply(db, insoulforge::SessionId::group("100"),
          {.personEntries = {{insoulforge::UserId{11}, "删除前条目"}, {insoulforge::UserId{22}, "保留其他人"}}});
        const auto beforeDelete = PersonMemoryStore::pendingSnapshot(insoulforge::UserId{11});
        check(PersonMemoryStore::deletePerson(
                insoulforge::UserId{11}, PersonMemoryStore::getPerson(insoulforge::UserId{11})) &&
                PersonMemoryStore::getPerson(insoulforge::UserId{11}).is_null() &&
                !PersonMemoryStore::getPerson(insoulforge::UserId{22}).is_null(),
          "deletes all person data without touching others", kTestName);
        conflict = false;
        try {
            PersonMemoryStore::applyConsolidation(
              *beforeDelete, {{"profile", {"过期结果"}}, {"recent_interactions", json::array()}});
        } catch (const PersonMemoryStore::ConsolidationConflict &) {
            conflict = true;
        }
        check(conflict && PersonMemoryStore::getPerson(insoulforge::UserId{11}).is_null(),
          "daily consolidation cannot recreate deleted person", kTestName);
        MemoryMaintenanceStore::apply(
          db, insoulforge::SessionId::group("100"), {.affinity = {{insoulforge::UserId{33}, 1}}});
        original = PersonMemoryStore::getPerson(insoulforge::UserId{33});
        edited = original;
        edited["profile"] = {"首次手动记忆"};
        edited["relationship"] = {"熟悉的聊天伙伴"};
        check(PersonMemoryStore::updatePerson(insoulforge::UserId{33}, original, edited) &&
                PersonMemoryStore::getPerson(insoulforge::UserId{33})["profile"] == edited["profile"],
          "affinity-only person can receive a profile", kTestName);
        check(!PersonMemoryStore::pendingSnapshot(insoulforge::UserId{33}) &&
                PersonMemoryStore::pendingSnapshot(insoulforge::UserId{33}, true),
          "manual snapshot includes existing profile without pending entries", kTestName);
        const auto manual = PersonMemoryStore::pendingSnapshot(insoulforge::UserId{33}, true);
        edited = PersonMemoryStore::getPerson(insoulforge::UserId{33});
        original = edited;
        edited["relationship"] = {"人工修改关系"};
        check(
          PersonMemoryStore::updatePerson(insoulforge::UserId{33}, original, edited), "edits relationship", kTestName);
        conflict = false;
        try {
            PersonMemoryStore::applyConsolidation(*manual, original);
        } catch (const PersonMemoryStore::ConsolidationConflict &) {
            conflict = true;
        }
        check(
          conflict && PersonMemoryStore::getPerson(insoulforge::UserId{33})["relationship"] == edited["relationship"],
          "manual consolidation checks relationship even without pending entries", kTestName);
        const auto context = PersonMemoryStore::getForSenders(json::array({{{"sender", {{"user_id", "33"}}}}}));
        check(context.size() == 1 && context[0]["relationship"] == edited["relationship"] &&
                !context[0].contains("stable_memory"),
          "context exposes new profile and relationship fields", kTestName);
        const AdminController controller;
        drogon::HttpResponsePtr response;
        const auto callback = [&](const drogon::HttpResponsePtr &value) { response = value; };
        const auto unchanged = PersonMemoryStore::getPerson(insoulforge::UserId{22});
        check(sqlite3_exec(db.handle(),
                "CREATE TRIGGER reject_unchanged_entry_update BEFORE UPDATE ON person_memory_entries "
                "BEGIN SELECT RAISE(ABORT, 'unexpected entry update'); END",
                nullptr, nullptr, nullptr) == SQLITE_OK,
          "creates no-op update guard", kTestName);
        check(PersonMemoryStore::updatePerson(insoulforge::UserId{22}, unchanged, unchanged),
          "unchanged pending entries do not issue updates", kTestName);
        sqlite3_exec(db.handle(), "DROP TRIGGER reject_unchanged_entry_update", nullptr, nullptr, nullptr);
        auto duplicateEntries = unchanged;
        duplicateEntries["pending_entries"].push_back(duplicateEntries["pending_entries"][0]);
        auto duplicateRequest = drogon::HttpRequest::newHttpRequest();
        duplicateRequest->setBody(json({{"expected", unchanged}, {"replacement", duplicateEntries}}).dump());
        drogon::sync_wait(controller.updatePerson(duplicateRequest, callback, "22"));
        check(response->statusCode() == drogon::k400BadRequest &&
                PersonMemoryStore::getPerson(insoulforge::UserId{22}) == unchanged,
          "duplicate pending IDs are rejected without modifying data", kTestName);
        const auto update = [&](const json &body) {
            auto request = drogon::HttpRequest::newHttpRequest();
            request->setContentTypeCode(drogon::CT_APPLICATION_JSON);
            request->setBody(body.dump());
            drogon::sync_wait(controller.updatePerson(request, callback, "33"));
            return response->statusCode();
        };
        original = PersonMemoryStore::getPerson(insoulforge::UserId{33});
        edited = original;
        for (const json &score: {json(-101), json(101), json(0.5), json("1")}) {
            edited["affinity"] = score;
            check(update({{"expected", original}, {"replacement", edited}}) == drogon::k400BadRequest,
              "API rejects invalid affinity without writing", kTestName);
        }
        edited["affinity"] = 100;
        edited["profile"] = {" "};
        check(update({{"expected", original}, {"replacement", edited}}) == drogon::k400BadRequest,
          "API rejects blank memory items", kTestName);
        edited["profile"] = json::array();
        edited["pending_entries"] = {{{"id", "999999"}, {"content", "伪造条目"}}};
        check(update({{"expected", original}, {"replacement", edited}}) == drogon::k400BadRequest,
          "API cannot add arbitrary pending IDs", kTestName);
        edited["pending_entries"] = json::array();
        check(update({{"expected", original}, {"replacement", edited}}) == drogon::k200OK &&
                PersonMemoryStore::getPerson(insoulforge::UserId{33})["affinity"] == 100,
          "API accepts upper affinity bound and empty categories", kTestName);
        check(update({{"expected", original}, {"replacement", edited}}) == drogon::k409Conflict,
          "API reports stale edits as HTTP 409", kTestName);
        auto request = drogon::HttpRequest::newHttpRequest();
        request->setBody(json({{"expected", original}}).dump());
        drogon::sync_wait(controller.deletePerson(request, callback, "33"));
        check(response->statusCode() == drogon::k409Conflict, "delete API rejects stale snapshot", kTestName);
        request->setBody(json({{"expected", PersonMemoryStore::getPerson(insoulforge::UserId{33})}}).dump());
        drogon::sync_wait(controller.deletePerson(request, callback, "33"));
        check(
          response->statusCode() == drogon::k200OK && PersonMemoryStore::getPerson(insoulforge::UserId{33}).is_null(),
          "delete API removes person", kTestName);
        db.close();
    }

    void testSessionShortTermMemory() {
        constexpr std::string_view kTestName = "session short-term memory";
        using namespace insoulforge;
        auto &db = Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes database", kTestName);
        const json input = {
          {"aliases", {{{"user_id", "11"}, {"names", {" 老王 ", "老王"}}}, {{"user_id", "11"}, {"names", {"摄影佬"}}}}},
          {"pending_entries", {" 联机待定 ", "联机待定"}}};
        const auto normalized = MemoryStore::normalizeSessionMemory(input);
        check(normalized && (*normalized)["aliases"].size() == 1 &&
                (*normalized)["aliases"][0]["names"] == json::array({"老王", "摄影佬"}) &&
                (*normalized)["pending_entries"] == json::array({"联机待定"}),
          "deduplicates current aliases, names and pending entries", kTestName);
        check(MemoryStore::pendingEntries(dumpJson(*normalized)) == std::vector<std::string>{"联机待定"},
          "reads canonical pending entries", kTestName);
        for (const auto &invalid:
          json::array({nullptr, json::array(), json{{"aliases", json::array()}, {"pending_entries", "wrong"}},
            json{{"aliases", {{{"user_id", "self"}, {"names", {"bot"}}}}}},
            json{{"aliases", json::array()}, {"pending_entries", {42}}},
            json{{"aliases", json::array()}, {"recent_events", {"old"}}}})) {
            check(!MemoryStore::normalizeSessionMemory(invalid), "rejects noncanonical structures", kTestName);
        }
        const AdminController controller;
        drogon::HttpResponsePtr response;
        const auto save = [&](const std::string &content) {
            auto request = drogon::HttpRequest::newHttpRequest();
            request->setBody(dumpJson({{"memory", content}}));
            drogon::sync_wait(
              controller.updateSessionMemory(request, [&](const auto &value) { response = value; }, "group:100"));
        };
        save(dumpJson(input));
        check(response->getStatusCode() == drogon::k200OK &&
                MemoryStore::projectShortTermMemory(MemoryStore::getShortTermMemory(
                  insoulforge::SessionId::group("100"))) == json{{"aliases", (*normalized)["aliases"]}},
          "manual editing saves normalized structured memory", kTestName);
        drogon::sync_wait(controller.getSessionMemory(
          drogon::HttpRequest::newHttpRequest(), [&](const auto &value) { response = value; }, "group:100"));
        const auto displayed = getStr(json::parse(response->body()), "memory");
        check(displayed.find('\n') != std::string::npos && json::parse(displayed) == *normalized,
          "existing editor receives formatted JSON", kTestName);
        check(json::parse(response->body())["conversationSummaries"] == json::array(),
          "sessions without summaries return an empty list", kTestName);
        auto withSummaries = *normalized;
        withSummaries["conversation_summaries"] = json::array(
          {{{"start_time", "2026-10-29 10:00:00"}, {"end_time", "2026-10-29 11:00:00"}, {"summary", "讨论部署"}}});
        save(dumpJson(withSummaries));
        drogon::sync_wait(controller.getSessionMemory(
          drogon::HttpRequest::newHttpRequest(), [&](const auto &value) { response = value; }, "group:100"));
        check(json::parse(response->body())["conversationSummaries"] == withSummaries["conversation_summaries"],
          "summary viewer receives stored summaries with their time ranges", kTestName);
        save(dumpJson(input));
        for (const auto &bad: {std::string{"{"}, std::string{R"({"aliases":"invalid"})"}}) {
            save(bad);
            check(response->getStatusCode() == drogon::k400BadRequest &&
                    MemoryStore::projectShortTermMemory(MemoryStore::getShortTermMemory(
                      insoulforge::SessionId::group("100"))) == json{{"aliases", (*normalized)["aliases"]}},
              "invalid manual JSON preserves saved memory", kTestName);
        }
        check(MemoryStore::getShortTermMemory(insoulforge::SessionId::group("200")).empty() &&
                PersonMemoryStore::getForSenders(json::array({{{"sender", {{"user_id", "11"}}}}})).empty() &&
                AffinityStore::getAffinityMap().empty(),
          "session editing does not modify other sessions or global state", kTestName);
        db.close();
    }

    void testRemovedShortTermLimit() {
        constexpr std::string_view kTestName = "removed short-term limit";
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-no-memory-limit-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
        {
            std::ofstream output(path);
            output << R"({"memory":{"shortTermMemoryMax":"obsolete","contextWindowLimit":73,"futureSetting":true}})";
        }
        auto &config = insoulforge::Config::instance();
        check(config.initialize(path.string()).has_value(), "loads old field without validating its obsolete type",
          kTestName);
        auto memory = config.getMemoryConfig();
        check(!memory.contains("shortTermMemoryMax") && memory["contextWindowLimit"] == 73 &&
                memory["futureSetting"] == true,
          "removes obsolete field and preserves other settings", kTestName);
        {
            std::ifstream input(path);
            const auto stored = insoulforge::json::parse(input);
            check(!stored["memory"].contains("shortTermMemoryMax"), "writes migration back to disk", kTestName);
        }
        check(config.initialize(path.string()).has_value() && !config.getMemoryConfig().contains("shortTermMemoryMax"),
          "removed field does not return after restart", kTestName);
        std::filesystem::remove(path);
    }

    void testImageApiConfig() {
        constexpr std::string_view kTestName = "image API configuration";
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-image-api-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
        auto &config = insoulforge::Config::instance();
        check(config.initialize(path.string()).has_value(), "new configuration initializes", kTestName);
        auto settings = config.getLLMConfig("imageGeneration");
        check(settings.is_array() && !settings.empty() && settings[0]["apiType"] == "openai" &&
                settings[0]["editPath"] == "/images/edits" && config.imageGeneration[0].apiType == "openai",
          "new installations default to OpenAI", kTestName);
        settings[0]["baseUrl"] = "https://proxy.example.com/v1";
        settings[0]["model"] = "gpt-image-2.5-sunburst";
        settings[0]["editPath"] = "/custom/edits";
        check(config.saveLLMConfig("imageGeneration", settings).has_value() &&
                config.imageGeneration[0].editPath == "/custom/edits",
          "edit path updates at runtime", kTestName);
        for (const auto &invalid: insoulforge::json::array({"unknown", "", 123, nullptr})) {
            auto bad = settings;
            bad[0]["apiType"] = invalid;
            check(!config.saveLLMConfig("imageGeneration", bad) && config.getLLMConfig("imageGeneration") == settings &&
                    config.imageGeneration[0].apiType == "openai",
              "invalid protocol preserves configuration", kTestName);
        }
        for (const auto &invalid: insoulforge::json::array({"", " \t", 123, nullptr})) {
            auto bad = settings;
            bad[0]["editPath"] = invalid;
            check(!config.saveLLMConfig("imageGeneration", bad) && config.getLLMConfig("imageGeneration") == settings,
              "invalid edit path preserves configuration", kTestName);
        }
        auto oldClient = settings;
        oldClient[0].erase("apiType");
        oldClient[0].erase("editPath");
        check(config.saveLLMConfig("imageGeneration", oldClient).has_value() &&
                nlohmann::json::parse(config.getLLMConfig("imageGeneration").dump()) ==
                  nlohmann::json::parse(settings.dump()),
          "older clients preserve protocol and edit path", kTestName);
        settings[0]["apiType"] = "openrouter";
        check(config.saveLLMConfig("imageGeneration", settings).has_value() &&
                config.imageGeneration[0].apiType == "openrouter",
          "protocol switches without restart", kTestName);
        check(config.initialize(path.string()).has_value() && config.imageGeneration[0].apiType == "openrouter" &&
                config.imageGeneration[0].editPath == "/custom/edits",
          "protocol persists after restart", kTestName);
        {
            std::ofstream output(path);
            output
              << R"({"llm":{"imageGeneration":{"apiKey":"old-key","baseUrl":"https://old.example.com","path":"/custom/images","model":"old-model"}}})";
        }
        check(config.initialize(path.string()).has_value() && config.imageGeneration[0].apiType == "openrouter" &&
                config.imageGeneration[0].path == "/custom/images" && config.imageGeneration[0].apiKey == "old-key" &&
                config.getLLMConfig("imageGeneration")[0]["apiType"] == "openrouter",
          "legacy image settings retain their original protocol and connection", kTestName);
        std::filesystem::remove(path);
    }

    void testAffinitySwitch() {
        using namespace insoulforge;
        constexpr std::string_view kTestName = "affinity switch";
        auto &config = Config::instance();
        auto &database = Database::instance();
        check(database.initialize(":memory:").has_value(), "initializes database", kTestName);
        config.affinityEnabled = true;
        MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("100"),
          {.personEntries = {{insoulforge::UserId{11}, "喜欢摄影"}}, .affinity = {{insoulforge::UserId{11}, 7}}});
        config.affinityEnabled = false;
        MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("100"),
          {.personEntries = {{insoulforge::UserId{11}, "会修相机"}},
            .affinity = {{insoulforge::UserId{11}, 5}, {insoulforge::UserId{22}, 3}}});
        AffinityStore::adjustAffinity(insoulforge::UserId{11}, 5);
        check(AffinityStore::getAffinityMap().empty(), "disabled scores cannot be read", kTestName);
        auto person = PersonMemoryStore::getPerson(insoulforge::UserId{11});
        check(!person.contains("affinity") && person["pending_entries"].size() == 2 &&
                !PersonMemoryStore::listPeople()[0].contains("affinity"),
          "disabled score is hidden while memory still updates", kTestName);
        auto replacement = person;
        replacement["profile"] = {"喜欢摄影，会修相机"};
        replacement["affinity"] = 99;
        check(PersonMemoryStore::updatePerson(insoulforge::UserId{11}, person, replacement),
          "disabled score is ignored when editing", kTestName);
        person = PersonMemoryStore::getPerson(insoulforge::UserId{11});
        AdminController controller;
        drogon::HttpResponsePtr response;
        const auto callback = [&](const auto &value) { response = value; };
        drogon::sync_wait(controller.getSessionAffinity(drogon::HttpRequest::newHttpRequest(), callback, "group:100"));
        check(response->statusCode() == drogon::k403Forbidden, "legacy score API is disabled", kTestName);
        auto request = drogon::HttpRequest::newHttpRequest();
        request->setContentTypeCode(drogon::CT_APPLICATION_JSON);
        request->setBody(json{{"expected", person}, {"replacement", person}}.dump());
        drogon::sync_wait(controller.updatePerson(request, callback, "11"));
        check(response->statusCode() == drogon::k200OK, "memory API accepts edits without scores", kTestName);
        config.affinityEnabled = true;
        check(AffinityStore::getAffinityMap().at(insoulforge::UserId{11}) == 7 &&
                !AffinityStore::getAffinityMap().contains(insoulforge::UserId{22}) &&
                PersonMemoryStore::getPerson(insoulforge::UserId{11})["profile"] == replacement["profile"],
          "re-enabling restores historical scores without backfilling", kTestName);
        MemoryMaintenanceStore::apply(
          database, insoulforge::SessionId::group("100"), {.affinity = {{insoulforge::UserId{11}, 2}}});
        check(AffinityStore::getAffinityMap().at(insoulforge::UserId{11}) == 9, "updates resume after re-enabling",
          kTestName);
        database.close();
    }

    void testMemoryModelConfigMigration() {
        constexpr std::string_view kTestName = "memory model config migration";
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-memory-config-test-" + std::to_string(suffix) + ".json");
        {
            std::ofstream output(path);
            output
              << R"({"llm":{"executor":{"apiKey":"old-key","baseUrl":"https://old.example.com/v1","path":"/chat/completions","model":"old-model","maxTokens":150,"temperature":0.7,"top_P":0.8,"reasoningEffort":""}},"memory":{"memoryExtractMaxTokens":8192}})";
        }
        check(insoulforge::Config::instance().initialize(path.string()).has_value(), "initializes config", kTestName);
        const auto defaultGeneration = insoulforge::Config::instance().getLLMConfig("imageGeneration");
        check(defaultGeneration[0].value("baseUrl", "") == "https://api.openai.com/v1",
          "creates official image generation URL default", kTestName);
        check(defaultGeneration[0].value("model", "") == "gpt-image-2.5-flare",
          "creates official image generation model default", kTestName);
        const auto executor = insoulforge::Config::instance().getLLMConfig("executor");
        check(executor[0]["topP"] == 0.8 && !executor[0].contains("top_P"),
          "startup converts legacy top_P before runtime reads", kTestName);
        {
            std::ifstream input(path);
            const auto persisted = insoulforge::json::parse(input);
            check(persisted["llm"]["executor"][0]["topP"] == 0.8 && !persisted["llm"]["executor"][0].contains("top_P"),
              "converted configuration is persisted", kTestName);
        }
        const auto memory = insoulforge::Config::instance().getLLMConfig("memory");
        check(memory[0].value("model", "") == "old-model", "inherits executor model", kTestName);
        check(memory[0].value("maxTokens", 0) == 8192, "preserves old memory token limit", kTestName);
        check(memory[0].value("temperature", 0.0) == 0.4, "preserves extraction sampling temperature", kTestName);
        check(!insoulforge::Config::instance().getMemoryConfig().contains("memoryExtractMaxTokens"),
          "removes legacy token field", kTestName);
        auto &config = insoulforge::Config::instance();
        check(config.affinityEnabled && config.getMemoryConfig()["affinityEnabled"] == true,
          "old configurations enable affinity by default", kTestName);
        check(config.saveMemoryConfig({{"affinityEnabled", false}}).has_value() && !config.affinityEnabled,
          "affinity switch hot updates", kTestName);
        check(config.saveMemoryConfig({{"sharedConversationMessageCount", 10}}).has_value() && !config.affinityEnabled,
          "old client preserves affinity switch", kTestName);
        for (const auto &invalid: insoulforge::json::array({0, 1, "false", nullptr})) {
            check(!config.saveMemoryConfig({{"affinityEnabled", invalid}}) && !config.affinityEnabled,
              "affinity switch rejects non-boolean values", kTestName);
        }
        check(config.initialize(path.string()).has_value() && !config.affinityEnabled, "affinity switch persists",
          kTestName);
        check(config.saveMemoryConfig({{"affinityEnabled", true}}).has_value() && config.affinityEnabled,
          "affinity can be re-enabled", kTestName);
        check(config.sharedConversationMessageCount == 10 &&
                config.getMemoryConfig()["sharedConversationMessageCount"] == 10,
          "old configuration receives ten shared messages per session", kTestName);
        check(config.saveMemoryConfig({{"sharedConversationMessageCount", 25}}).has_value() &&
                config.sharedConversationMessageCount == 25,
          "sharing count updates at runtime", kTestName);
        for (const auto &invalid: insoulforge::json::array({0, -1, 1.5, "10", true, nullptr})) {
            check(!config.saveMemoryConfig({{"sharedConversationMessageCount", invalid}}) &&
                    config.sharedConversationMessageCount == 25,
              "invalid counts preserve configuration", kTestName);
        }
        check(config.initialize(path.string()).has_value() && config.sharedConversationMessageCount == 25,
          "sharing count persists", kTestName);
        std::filesystem::remove(path);
    }

    void testStartupResults() {
        constexpr std::string_view kTestName = "startup initialization results";
        check(insoulforge::AdminAccessToken::initialize().has_value(), "generates admin token", kTestName);
        check(insoulforge::AdminAccessToken::token().size() == 64, "token contains 32 random bytes encoded as hex",
          kTestName);

        auto &database = insoulforge::Database::instance();
        check(database.initialize(":memory:").has_value(), "initializes database", kTestName);
        const auto oldConnection = database.handle();
        const auto directory =
          std::filesystem::temp_directory_path() /
          ("insoulforge-db-init-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directory(directory);
        const auto blocked = directory / "blocked";
        {
            std::ofstream output(blocked);
            output << "not a directory";
        }
        const auto directoryFailure = database.initialize((blocked / "db.sqlite").string());
        check(!directoryFailure && !directoryFailure.error().empty() && database.handle() == oldConnection,
          "directory failure returns a reason and preserves connection", kTestName);
        check(!database.initialize(directory.string()) && database.handle() == oldConnection,
          "database open failure preserves connection", kTestName);
        const auto invalidDatabase = directory / "invalid.sqlite";
        {
            std::ofstream output(invalidDatabase);
            output << "this is not a SQLite database";
        }
        check(!database.initialize(invalidDatabase.string()) && database.handle() == oldConnection,
          "migration failure returns an error and preserves connection", kTestName);

        auto &agent = insoulforge::AgentSystem::instance();
        check(agent.initialize(database, "explicit-bot-name").has_value(), "Agent initialization succeeds", kTestName);
        bool foundScheduleTool = false;
        for (const auto &tool: insoulforge::ToolRegistry::instance().getAllTools()) {
            if (const auto &function = tool["function"]; function["name"] == "create_scheduled_task") {
                foundScheduleTool = true;
                check(function["parameters"]["properties"]["content"]["description"].get<std::string>().find(
                        "explicit-bot-name") != std::string::npos,
                  "tool registration uses the supplied name rather than global configuration", kTestName);
            }
        }
        check(foundScheduleTool, "schedule tool is registered", kTestName);
        check(sqlite3_exec(database.handle(), "DROP TABLE prompts", nullptr, nullptr, nullptr) == SQLITE_OK,
          "simulates unavailable prompt storage", kTestName);
        const auto agentFailure = agent.initialize(database, "explicit-bot-name");
        check(!agentFailure && !agentFailure.error().empty(), "Agent dependency failure returns an error", kTestName);
        database.close();
        check(!agent.initialize(database, "explicit-bot-name"),
          "uninitialized database is rejected before dependency access", kTestName);
        std::filesystem::remove_all(directory);
    }

    void testAdminRequestAccess() {
        constexpr std::string_view kTestName = "admin request access";
        using insoulforge::AdminAccessToken;
        check(AdminAccessToken::initialize().has_value(), "initializes token", kTestName);
        const auto loginResponse = drogon::HttpResponse::newHttpResponse();
        AdminAccessToken::grantSession(loginResponse);
        for (const auto *path: {"/index.html", "/onebot", "/admin/api/auth/login", "/admin/api/auth/status",
               "/admin/api/execution-config", "/admin/ws", "/admin/logs/ws", "/admin/api/auth/login/"}) {
            const std::string_view route = path;
            const bool protectedRoute =
              route.starts_with("/admin/api/") || route == "/admin/ws" || route == "/admin/logs/ws";
            const bool publicAuth = route == "/admin/api/auth/login" || route == "/admin/api/auth/status";
            for (const auto authenticated: {false, true}) {
                const auto request = drogon::HttpRequest::newHttpRequest();
                request->setPath(path);
                if (authenticated) {
                    for (const auto &[name, cookie]: loginResponse->cookies()) {
                        request->addCookie(name, cookie.value());
                    }
                }
                bool continued = false;
                drogon::HttpResponsePtr rejected;
                AdminAccessToken::checkRequestAccess(
                  request, [&rejected](const drogon::HttpResponsePtr &response) -> void { rejected = response; },
                  [&continued] -> void { continued = true; });
                const bool allowed = !protectedRoute || publicAuth || authenticated;
                check(continued == allowed && static_cast<bool>(rejected) == !allowed,
                  "calls exactly one routing callback", kTestName);
                if (!allowed && rejected) {
                    check(rejected->getStatusCode() == drogon::k401Unauthorized &&
                            insoulforge::parseJson(std::string(rejected->body()))["success"] == false,
                      "protected request returns the original unauthorized response", kTestName);
                }
            }
        }
    }

    void testConfigInitialization() {
        constexpr std::string_view kTestName = "explicit configuration initialization";
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory =
          std::filesystem::temp_directory_path() / ("insoulforge-config-init-" + std::to_string(suffix));
        std::filesystem::create_directory(directory);
        const auto path = directory / "selected.json";
        const auto temporaryPath = directory / "selected.json.tmp";
        std::filesystem::create_directory(temporaryPath);
        const auto failed = insoulforge::Config::instance().initialize(path.string());
        check(!failed && failed.error().type == insoulforge::ConfigErrorType::FileOperation,
          "first initialization returns file failure", kTestName);
        std::filesystem::remove(temporaryPath);
        check(insoulforge::Config::instance().initialize(path.string()).has_value() && std::filesystem::exists(path),
          "retry creates defaults at the explicitly selected path", kTestName);
        check(insoulforge::Config::instance().getExecutionConfig()["maxToolRounds"] == 8,
          "created defaults are readable", kTestName);
        check(!insoulforge::Config::instance().defaultPrivateEnabled.load() &&
                insoulforge::Config::instance().getQQConfig()["defaultPrivateEnabled"] == false,
          "new private sessions default to disabled", kTestName);
        std::filesystem::remove_all(directory);
    }

    void testConfigFacade() {
        constexpr std::string_view kTestName = "configuration facade";
        const auto directory =
          std::filesystem::temp_directory_path() /
          ("insoulforge-config-facade-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directory(directory);
        const auto path = directory / "config.json";
        auto &config = insoulforge::Config::instance();
        check(config.initialize(path.string()).has_value(), "initializes storage and runtime together", kTestName);
        check(config
                  .saveQQConfig(
                    {{"botName", "facade-bot"}, {"selfQQNumber", 3457355246ULL}, {"defaultPrivateEnabled", true}})
                  .has_value() &&
                config.botName == "facade-bot" && config.selfQQNumber == 3457355246ULL &&
                config.defaultPrivateEnabled.load() && config.getQQConfig()["defaultPrivateEnabled"] == true,
          "saving immediately applies typed QQ configuration", kTestName);
        auto stringQQ = config.getQQConfig();
        stringQQ["selfQQNumber"] = "9007199254740993";
        check(config.saveQQConfig(stringQQ).has_value() && config.selfQQNumber == 9007199254740993ULL &&
                config.getQQConfig()["selfQQNumber"] == 9007199254740993ULL,
          "decimal QQ strings retain precision in storage and runtime", kTestName);
        stringQQ["selfQQNumber"] = 3457355246ULL;
        check(config.saveQQConfig(stringQQ).has_value(), "numeric QQ configuration remains compatible", kTestName);
        const auto oldQQ = config.getQQConfig();
        for (const auto &invalid:
          insoulforge::json::array({{{"selfQQNumber", -1}}, {{"selfQQNumber", 123.5}}, {{"selfQQNumber", ""}},
            {{"selfQQNumber", "12x"}}, {{"selfQQNumber", "-1"}}, {{"selfQQNumber", "18446744073709551616"}},
            {{"botName", 23}}, {{"defaultPrivateEnabled", "true"}}, {{"defaultPrivateEnabled", 1}}})) {
            const auto result = config.saveQQConfig(invalid);
            check(!result && result.error().type == insoulforge::ConfigErrorType::InvalidArgument &&
                    config.getQQConfig() == oldQQ && config.botName == "facade-bot",
              "invalid conversion leaves storage and runtime unchanged", kTestName);
        }
        const auto legacyPath = directory / "legacy-sources.json";
        for (const bool hasPresets: {false, true}) {
            auto legacy = insoulforge::json::parse(
              R"({"llm":{"sources":[{"id":" old ","name":"Legacy","apiKey":"key","baseUrl":"https://example.org","model":"legacy"}],"executor":[{"sourceId":"old "}],"memory":[{"sourceId":" old"}]}})");
            if (hasPresets) {
                legacy["llm"]["presets"] = insoulforge::json::array();
            }
            std::ofstream(legacyPath) << legacy;
            check(config.initialize(legacyPath.string()) && config.executorConfigs().front().api.model == "legacy" &&
                    config.getLLMConfig("memory")[0]["presetId"] == "old" &&
                    config.getAllLLMConfigs()["presets"][0]["id"] == "old" &&
                    !config.getAllLLMConfigs().contains("sources") &&
                    !config.getLLMConfig("executor")[0].contains("sourceId") &&
                    config.initialize(legacyPath.string()) && config.executorConfigs().front().api.apiKey == "key",
              "legacy sources and normalized references survive reload", kTestName);
        }
        check(config.initialize(path.string()).has_value(), "restore facade configuration", kTestName);
        insoulforge::json presets = {{"presets", insoulforge::json::array({{{"id", " shared "}, {"name", "Shared"},
                                                   {"baseUrl", "https://example.org"}, {"apiKey", "first"}}})}};
        const auto linked = insoulforge::json::array(
          {{{"presetId", "shared "}, {"model", "chat"}, {"path", "/chat"}, {"apiKey", "unused"}}});
        check(config.saveLLMConfig("presets", presets) && config.saveLLMConfig("executor", linked) &&
                config.saveLLMConfig("executorThinking", linked) &&
                config.getLLMConfig("executor")[0]["presetId"] == "shared" &&
                config.getAllLLMConfigs()["presets"][0]["id"] == "shared" &&
                config.executorConfigs().front().api.apiKey == "first" &&
                config.executorConfigs().front().api.model == "chat" &&
                config.executorConfigs().front().api.path == "/chat" &&
                config.getLLMConfig("executor")[0]["apiKey"] != "unused",
          "linked models use preset credentials and local paths", kTestName);
        presets["presets"][0]["apiKey"] = "second";
        presets["presets"][0]["path"] = "/shared";
        presets["presets"][0]["model"] = "shared-model";
        check(config.saveLLMConfig("presets", presets) &&
                config.executorThinkingConfigs().front().api.apiKey == "second" &&
                config.executorConfigs().front().api.model == "shared-model" &&
                config.executorThinkingConfigs().front().api.model == "shared-model" &&
                config.executorConfigs().front().api.path == "/shared" &&
                !config.saveLLMConfig("presets", {{"presets", insoulforge::json::array()}}) &&
                config.executorConfigs().front().api.apiKey == "second",
          "preset updates propagate and referenced presets cannot be deleted", kTestName);
        presets["presets"][0]["model"] = "";
        check(config.saveLLMConfig("presets", presets) && config.executorConfigs().front().api.model == "chat",
          "clearing the preset model restores the local model", kTestName);
        const auto manual = insoulforge::json::array({{{"model", "manual"}, {"apiKey", "own"}}});
        check(config.initialize(path.string()) && config.executorConfigs().front().api.apiKey == "second" &&
                config.saveLLMConfig("executor", manual) && config.saveLLMConfig("executorThinking", manual) &&
                config.saveLLMConfig("presets", {{"presets", insoulforge::json::array()}}) &&
                !config.saveLLMConfig("executor", linked) && config.executorConfigs().front().api.apiKey == "own",
          "links survive restart and independent models survive preset removal", kTestName);
        check(!config.saveLLMConfig("routerLlm", insoulforge::json::array({{{"maxTokens", 100.5}}})),
          "fractional token limits are rejected", kTestName);
        check(!config.saveLLMConfig("routerLlm", insoulforge::json::array({{{"temperature", 3.0}}})),
          "out-of-range sampling parameters are rejected", kTestName);
        const auto invalidPath = directory / "invalid.json";
        const std::string invalidContent =
          R"({"llm":{"router":{"maxTokens":4294967296}},"qq":{"botName":"not-applied"}})";
        {
            std::ofstream output(invalidPath);
            output << invalidContent;
        }
        const auto invalidInit = config.initialize(invalidPath.string());
        check(!invalidInit && invalidInit.error().type == insoulforge::ConfigErrorType::InvalidArgument &&
                config.botName == "facade-bot" && config.getQQConfig() == oldQQ,
          "failed startup conversion preserves existing runtime and storage", kTestName);
        {
            std::ifstream input(invalidPath);
            const std::string content{std::istreambuf_iterator(input), std::istreambuf_iterator<char>()};
            check(content == invalidContent, "conversion failure does not overwrite the source file", kTestName);
        }
        config.executor[0].api.model = "unrelated-runtime-model";
        check(config.saveExecutionConfig({{"maxToolRounds", 16}}).has_value() &&
                config.execution.maxToolRounds.load() == 16,
          "saving after failed initialization still uses the previous file", kTestName);
        check(config.executor[0].api.model == "unrelated-runtime-model",
          "execution saves do not rewrite unrelated runtime fields", kTestName);
        check(config.initialize(path.string()).has_value() && config.execution.maxToolRounds.load() == 16 &&
                config.botName == "facade-bot",
          "unified initialization restores saved runtime values", kTestName);
        std::filesystem::remove_all(directory);
    }

    void testGroupCardSettings() {
        constexpr std::string_view kTestName = "group card settings";
        auto &db = insoulforge::Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes database", kTestName);
        check(!insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).sendGroupCard,
          "defaults to disabled", kTestName);
        insoulforge::SessionStore::incrementMessageCount(insoulforge::SessionId::group("100"));
        insoulforge::SessionStore::setSendGroupCard(insoulforge::SessionId::group("100"), true);
        insoulforge::SessionStore::incrementMessageCount(insoulforge::SessionId::group("100"));
        check(insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).sendGroupCard &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).allMesCount == 2 &&
                !insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("200")).sendGroupCard,
          "groups are independent and statistics preserved", kTestName);
        insoulforge::SessionStore::enableSession(insoulforge::SessionId::group("100"));
        insoulforge::SessionStore::disableSession(insoulforge::SessionId::group("100"));
        insoulforge::SessionStore::enableSession(insoulforge::SessionId::group("100"));
        check(insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).sendGroupCard,
          "enable cycle preserves setting", kTestName);
        auto command = insoulforge::json{{"session_id", "group:100"}, {"sender", {{"user_id", "11"}}},
          {"segments", insoulforge::json::array({{{"type", "text"}, {"text", "/groupcard off"}}})}};
        drogon::sync_wait(insoulforge::CommandProcessor::execute(command));
        check(insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).sendGroupCard,
          "non-admin cannot change setting", kTestName);
        insoulforge::AdminStore::addAdmin(insoulforge::UserId{11});
        drogon::sync_wait(insoulforge::CommandProcessor::execute(command));
        check(!insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).sendGroupCard,
          "admin command disables setting", kTestName);
        command["segments"][0]["text"] = "/groupcard on";
        drogon::sync_wait(insoulforge::CommandProcessor::execute(command));
        check(insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).sendGroupCard,
          "admin command enables setting", kTestName);
        command["session_id"] = insoulforge::SessionId::privateChat(insoulforge::UserId{11});
        drogon::sync_wait(insoulforge::CommandProcessor::execute(command));
        check(
          !insoulforge::SessionStore::hasSessionConfig(insoulforge::SessionId::privateChat(insoulforge::UserId{11})),
          "private command rejected", kTestName);
        db.close();
    }

    void testGroupAutoReply() {
        constexpr std::string_view kTestName = "group auto reply";
        auto &db = insoulforge::Database::instance();
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-auto-reply-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db");
        check(db.initialize(path.string()).has_value(), "initializes database", kTestName);
        check(insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).autoReply,
          "new groups default on", kTestName);
        insoulforge::SessionStore::incrementMessageCount(insoulforge::SessionId::group("100"));
        insoulforge::SessionStore::setSendGroupCard(insoulforge::SessionId::group("100"), true);
        insoulforge::SessionStore::setAutoReply(insoulforge::SessionId::group("100"), false);
        insoulforge::SessionStore::incrementMessageCount(insoulforge::SessionId::group("100"));
        check(!insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).autoReply &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("200")).autoReply &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).sendGroupCard &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).allMesCount == 2,
          "settings are independent and statistics preserved", kTestName);
        insoulforge::SessionStore::disableSession(insoulforge::SessionId::group("100"));
        insoulforge::SessionStore::enableSession(insoulforge::SessionId::group("100"));
        check(!insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).autoReply,
          "enable cycle preserves setting", kTestName);

        auto &config = insoulforge::Config::instance();
        const auto originalSelf = config.selfQQNumber;
        const auto originalRouter = config.routerLlm;
        config.selfQQNumber = 42;
        config.routerLlm = {};
        auto message =
          insoulforge::json{{"executor_processed", false}, {"message_id", "auto-test"}, {"sender", {{"user_id", "11"}}},
            {"segments", insoulforge::json::array({{{"type", "text"}, {"text", "ordinary group message"}}})}};
        const auto route = [&]() {
            return drogon::sync_wait(insoulforge::MessageRouter::route(
              insoulforge::SessionId::group("100"), insoulforge::json::array({message})));
        };
        check(route().action == insoulforge::RouterDecision::Action::SKIP, "normal messages skip without model request",
          kTestName);
        message["segments"].push_back({{"type", "at"}, {"target", {{"user_id", "99"}}}});
        check(route().action == insoulforge::RouterDecision::Action::SKIP, "mentioning another user still skips",
          kTestName);
        message["segments"].back()["target"]["user_id"] = "self";
        check(route().action == insoulforge::RouterDecision::Action::REPLY,
          "unprocessed bot mention bypasses disabled automatic reply", kTestName);
        message["executor_processed"] = true;
        check(route().action == insoulforge::RouterDecision::Action::SKIP,
          "processed bot mention does not repeat the mandatory rule", kTestName);
        message["executor_processed"] = false;
        message["segments"].erase(1);
        message["sender"]["user_id"] = "system";
        check(route().action == insoulforge::RouterDecision::Action::REPLY,
          "unprocessed system task bypasses automatic reply setting", kTestName);
        message["sender"]["user_id"] = "11";
        const auto privateId = insoulforge::SessionId::privateChat(insoulforge::UserId{11});
        insoulforge::SessionStore::setAutoReply(privateId, false);
        check(
          drogon::sync_wait(insoulforge::MessageRouter::route(privateId, insoulforge::json::array({message}))).action ==
            insoulforge::RouterDecision::Action::REPLY,
          "private replies are unaffected", kTestName);
        config.selfQQNumber = originalSelf;
        config.routerLlm = originalRouter;

        auto command = insoulforge::json{{"session_id", "group:100"}, {"sender", {{"user_id", "11"}}},
          {"segments", insoulforge::json::array({{{"type", "text"}, {"text", "/autoreply on"}}})}};
        drogon::sync_wait(insoulforge::CommandProcessor::execute(command));
        check(!insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).autoReply,
          "non-admin cannot change setting", kTestName);
        insoulforge::AdminStore::addAdmin(insoulforge::UserId{11});
        drogon::sync_wait(insoulforge::CommandProcessor::execute(command));
        check(insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).autoReply,
          "admin command enables setting", kTestName);
        command["segments"][0]["text"] = "/autoreply off";
        drogon::sync_wait(insoulforge::CommandProcessor::execute(command));
        check(!insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).autoReply,
          "admin command disables setting", kTestName);
        command["segments"][0]["text"] = "/autoreply invalid";
        drogon::sync_wait(insoulforge::CommandProcessor::execute(command));
        check(!insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).autoReply,
          "invalid argument preserves setting", kTestName);
        command["session_id"] = privateId;
        command["segments"][0]["text"] = "/autoreply on";
        drogon::sync_wait(insoulforge::CommandProcessor::execute(command));
        check(!insoulforge::SessionStore::getSessionConfig(privateId).autoReply, "private command rejected", kTestName);

        const insoulforge::AdminController controller;
        drogon::HttpResponsePtr response;
        const auto save = [&](const std::string &id, const insoulforge::json &body) {
            auto request = drogon::HttpRequest::newHttpRequest();
            request->setContentTypeCode(drogon::CT_APPLICATION_JSON);
            request->setBody(insoulforge::dumpJson(body));
            drogon::sync_wait(controller.saveGroupAutoReply(request, [&](const auto &value) { response = value; }, id));
        };
        save("group:100", {{"autoReply", true}});
        check(response->getStatusCode() == drogon::k200OK &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).autoReply,
          "web endpoint enables setting", kTestName);
        save("group:100", {{"autoReply", false}});
        check(response->getStatusCode() == drogon::k200OK &&
                !insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).autoReply,
          "web endpoint disables setting", kTestName);
        save("group:100", {{"autoReply", "false"}});
        check(response->getStatusCode() == drogon::k400BadRequest, "rejects non-boolean value", kTestName);
        save(privateId.toString(), {{"autoReply", true}});
        check(response->getStatusCode() == drogon::k400BadRequest, "web endpoint rejects private session", kTestName);
        save("0", {{"autoReply", true}});
        check(response->getStatusCode() == drogon::k400BadRequest, "web endpoint rejects invalid group", kTestName);

        db.close();
        check(db.initialize(path.string()).has_value() &&
                !insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).autoReply,
          "setting survives restart", kTestName);
        db.close();
        std::filesystem::remove(path);
    }

    void testGroupCommandSettings() {
        constexpr std::string_view kTestName = "group command settings";
        auto &db = insoulforge::Database::instance();
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-command-settings-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db");
        check(db.initialize(path.string()).has_value(), "initializes database", kTestName);
        check(insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).commandEnabled,
          "defaults on", kTestName);
        insoulforge::SessionStore::setSendGroupCard(insoulforge::SessionId::group("100"), true);
        insoulforge::SessionStore::setAutoReply(insoulforge::SessionId::group("100"), false);
        insoulforge::SessionStore::setAdditionalPrompt(insoulforge::SessionId::group("100"), "test prompt");
        insoulforge::SessionStore::incrementMessageCount(insoulforge::SessionId::group("100"));
        insoulforge::SessionStore::setCommandEnabled(insoulforge::SessionId::group("100"), false);
        auto saved = insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100"));
        check(!saved.commandEnabled && saved.sendGroupCard && !saved.autoReply && saved.allMesCount == 1 &&
                saved.additionalPrompt == "test prompt",
          "single-field update preserves other settings", kTestName);
        insoulforge::SessionStore::saveSessionConfig(insoulforge::SessionId::group("100"), saved);
        insoulforge::SessionStore::disableSession(insoulforge::SessionId::group("100"));
        insoulforge::SessionStore::enableSession(insoulforge::SessionId::group("100"));
        check(!insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).commandEnabled,
          "full save and enable cycle preserve setting", kTestName);

        const insoulforge::AdminController controller;
        drogon::HttpResponsePtr response;
        const auto save = [&](const std::string &id, const insoulforge::json &body) {
            auto request = drogon::HttpRequest::newHttpRequest();
            request->setContentTypeCode(drogon::CT_APPLICATION_JSON);
            request->setBody(insoulforge::dumpJson(body));
            drogon::sync_wait(
              controller.saveGroupCommandEnabled(request, [&](const auto &value) { response = value; }, id));
        };
        save("group:100", {{"commandEnabled", true}});
        check(response->getStatusCode() == drogon::k200OK &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).commandEnabled,
          "web endpoint enables setting", kTestName);
        save("group:100", {{"commandEnabled", false}});
        check(response->getStatusCode() == drogon::k200OK &&
                !insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).commandEnabled,
          "web endpoint disables setting", kTestName);
        for (const auto &id: {std::string{"0"}, std::string{"invalid"},
               insoulforge::SessionId::privateChat(insoulforge::UserId{11}).toString()}) {
            save(id, {{"commandEnabled", true}});
            check(response->getStatusCode() == drogon::k400BadRequest, "rejects invalid group", kTestName);
        }
        save("group:100", {{"commandEnabled", "false"}});
        check(response->getStatusCode() == drogon::k400BadRequest, "rejects non-boolean setting", kTestName);
        db.close();
        check(db.initialize(path.string()).has_value() &&
                !insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).commandEnabled,
          "setting survives restart", kTestName);
        db.close();
        std::filesystem::remove(path);
    }

    void testCrossSessionSharing() {
        constexpr std::string_view kTestName = "cross session sharing";
        using insoulforge::json;
        auto &db = insoulforge::Database::instance();
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-sharing-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db");
        check(db.initialize(path.string()).has_value(), "initializes database", kTestName);
        const auto privateId = insoulforge::SessionId::privateChat(insoulforge::UserId{11});
        for (const auto id: {insoulforge::SessionId::group("100"), insoulforge::SessionId::group("200"),
               insoulforge::SessionId::group("300"), privateId}) {
            insoulforge::SessionStore::enableSession(id);
            check(!insoulforge::SessionStore::getSessionConfig(id).crossSessionSharing,
              "groups and private sessions default off", kTestName);
        }
        insoulforge::SessionStore::setCrossSessionSharing(insoulforge::SessionId::group("200"), true);
        check(insoulforge::SessionStore::getSharedSessions(insoulforge::SessionId::group("100")).empty(),
          "nonparticipant receives nothing", kTestName);
        insoulforge::SessionStore::setCrossSessionSharing(insoulforge::SessionId::group("100"), true);
        insoulforge::SessionStore::setCrossSessionSharing(privateId, true);
        insoulforge::SessionStore::updateSessionName(insoulforge::SessionId::group("200"), "shared group");
        auto sources = insoulforge::SessionStore::getSharedSessions(insoulforge::SessionId::group("100"));
        check(sources.size() == 2 &&
                std::ranges::find(
                  sources, std::pair<insoulforge::SessionId, std::string>{insoulforge::SessionId::group("200"),
                             "shared group"}) != sources.end() &&
                std::ranges::any_of(sources, [privateId](const auto &source) { return source.first == privateId; }),
          "excludes self and nonparticipants, includes private sources", kTestName);
        check(insoulforge::SessionStore::getSharedSessions(privateId).size() == 2,
          "private participants also receive group context", kTestName);
        insoulforge::SessionStore::toggleSessionStatus(insoulforge::SessionId::group("200"));
        check(insoulforge::SessionStore::getSharedSessions(insoulforge::SessionId::group("100")).size() == 1 &&
                insoulforge::SessionStore::getSharedSessions(insoulforge::SessionId::group("200")).empty(),
          "disabled sessions neither send nor receive", kTestName);
        insoulforge::SessionStore::setSendGroupCard(insoulforge::SessionId::group("100"), true);
        insoulforge::SessionStore::incrementMessageCount(insoulforge::SessionId::group("100"));
        auto config = insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100"));
        insoulforge::SessionStore::saveSessionConfig(insoulforge::SessionId::group("100"), config);
        check(insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).crossSessionSharing &&
                config.allMesCount == 1,
          "full saves and statistics preserve sharing", kTestName);

        const insoulforge::AdminController controller;
        drogon::HttpResponsePtr response;
        const auto save = [&](const std::string &id, const json &body) {
            auto request = drogon::HttpRequest::newHttpRequest();
            request->setContentTypeCode(drogon::CT_APPLICATION_JSON);
            request->setBody(insoulforge::dumpJson(body));
            drogon::sync_wait(controller.saveSessionSharing(request, [&](const auto &value) { response = value; }, id));
        };
        save(privateId.toString(), {{"crossSessionSharing", false}});
        check(response->getStatusCode() == drogon::k200OK &&
                !insoulforge::SessionStore::getSessionConfig(privateId).crossSessionSharing,
          "private sharing can be disabled through API", kTestName);
        save("group:100", {{"crossSessionSharing", "true"}});
        check(response->getStatusCode() == drogon::k400BadRequest &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).crossSessionSharing,
          "rejects non-boolean without changing state", kTestName);
        save("0", {{"crossSessionSharing", true}});
        check(response->getStatusCode() == drogon::k400BadRequest, "rejects invalid session", kTestName);

        insoulforge::MessageList list(insoulforge::SessionId::group("100"), db, insoulforge::Config::instance());
        const auto message = [](const std::string &time, const std::string &text) {
            return json{{"time", time}, {"sender", {{"name", "test"}, {"user_id", "11"}}}, {"message_id", "123"},
              {"reply_to", {{"message_id", "122"}}}, {"segments", json::array({{{"type", "text"}, {"text", text}}})}};
        };
        const auto append = [&](json record) {
            record.erase("message_id");
            static_cast<void>(list.append(std::move(record)));
        };
        append(message("2026-10-15 12:00:00", "expired"));
        append(message("2026-10-16 12:00:00", "boundary"));
        append(message("2026-10-18 12:00:00", "recent"));
        append(message("2026-10-20 12:00:00", "future"));
        append(message("", "missing time"));
        auto failed = message("2026-10-18 13:00:00", "not delivered");
        failed["send_error"] = "failed";
        append(failed);
        auto internal = message("2026-10-18 14:00:00", "internal");
        internal["record_type"] = "tool_execution";
        append(internal);
        const auto snapshot = list.sharedSnapshot(10, "2026-10-16 12:00:00", "2026-10-19 12:00:00");
        check(snapshot.size() == 2 && snapshot[0]["segments"][0]["text"] == "boundary" &&
                snapshot[1]["segments"][0]["text"] == "recent",
          "time window includes boundary, excludes future and internal messages, preserves order", kTestName);
        check(!snapshot[0].contains("message_id") && !snapshot[0].contains("reply_to"),
          "shared messages cannot be referenced or recalled", kTestName);
        check(list.sharedSnapshot(1, "2026-10-16 12:00:00", "2026-10-19 12:00:00").size() == 1 &&
                list.fullSnapshot().size() == 7,
          "sharing limit is independent and does not alter history", kTestName);
        std::string chinese;
        for (int index = 0; index < 120; ++index) {
            chinese += "中";
        }
        auto longMessage = message("2026-10-18 12:00:00", chinese);
        longMessage["segments"].push_back(
          {{"type", "image"}, {"recognition_status", "succeeded"}, {"description", chinese}, {"image_index", 0}});
        longMessage["memories"] = {"not shared"};
        longMessage["tool_history"] = {"not shared"};
        const auto projected = insoulforge::SharedConversationContext::projectMessage(longMessage);
        check(projected && (*projected)["truncated"] == true &&
                (*projected)["segments"][0]["text"].get<std::string>().size() == 120 * 3 &&
                (*projected)["segments"][1]["description"].get<std::string>().size() == 80 * 3 &&
                !(*projected)["segments"][1].contains("image_index") && !projected->contains("memories") &&
                !projected->contains("tool_history"),
          "text and image descriptions share a 200-codepoint budget without media indices or recalled memories",
          kTestName);
        auto exact = message("2026-10-18 12:00:00", std::string(199, 'a') + "😀");
        exact["sender"]["card"] = "not shared";
        const auto exactProjection = insoulforge::SharedConversationContext::projectMessage(exact);
        check(
          exactProjection && !exactProjection->contains("truncated") && !(*exactProjection)["sender"].contains("card"),
          "exactly 200 codepoints are intact and group cards are not leaked", kTestName);
        exact["segments"][0]["text"] = std::string(199, 'a') + "😀尾";
        const auto cut = insoulforge::SharedConversationContext::projectMessage(exact);
        check(cut && (*cut)["truncated"] == true && (*cut)["segments"][0]["text"] == std::string(199, 'a') + "😀",
          "truncation preserves four-byte Unicode characters", kTestName);
        exact["sender"]["user_id"] = "system";
        check(!insoulforge::SharedConversationContext::projectMessage(exact), "internal system messages are not shared",
          kTestName);
        db.close();
        check(db.initialize(path.string()).has_value() &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).crossSessionSharing,
          "sharing survives restart", kTestName);
        db.close();
        std::filesystem::remove(path);
    }

    void testContextPromptMigration() {
        using namespace insoulforge;
        constexpr std::string_view kTestName = "context prompt migration";
        auto &db = Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes database", kTestName);
        PromptStore::setPrompt(db, "router_system",
          "custom prefix\n是否应该回复最新一条消息\n1. 看最新一条消息的性质\n- [{botName}]: 机器人发送的消息\n   - "
          "如果{botName}在最近1-2条内刚发过言，除非新消息明确针对它（追问、反驳、接它的话），否则 skip\n"
          "未交给 Executor 不等于尚未回答；新消息可能在上一轮生成期间到达，刚发送的内容可能已经覆盖它。\ncustom "
          "suffix");
        PromptStore::setPrompt(db, "executor_system", "custom\n只回复最新的一条消息或话题，不要同时回复多条消息");
        PromptService::initialize(db);
        const auto router = PromptStore::getPrompt(db, "router_system", "");
        const auto executor = PromptStore::getPrompt(db, "executor_system", "");
        check(router.starts_with("custom prefix") && router.ends_with("custom suffix") &&
                router.find("最新一条消息") == std::string::npos && router.find("最近1-2条") == std::string::npos &&
                router.find("[{botName}]") == std::string::npos && !router.contains("未交给 Executor") &&
                router.contains("刚发送的内容可能已经覆盖它"),
          "known legacy rules upgrade without overwriting custom content", kTestName);
        check(executor.starts_with("custom") && executor.find("只回复最新") == std::string::npos,
          "executor legacy focus rule also upgrades", kTestName);
        const auto privatePrompt = PromptStore::getPrompt(db, "router_private_system", "");
        check(privatePrompt.contains("刚发送的内容可能已经覆盖它") && !privatePrompt.contains("未交给 Executor") &&
                privatePrompt.find("可以稍等") == std::string::npos &&
                privatePrompt.find("其余情况一律 reply") == std::string::npos,
          "default private Router reasons about coverage without fictitious delayed replies", kTestName);
        PromptService::initialize(db);
        check(PromptStore::getPrompt(db, "router_system", "") == router, "prompt upgrade is idempotent", kTestName);
        db.close();
    }

    void testGroupAdditionalPrompt() {
        constexpr std::string_view kTestName = "group additional prompt";
        auto &db = insoulforge::Database::instance();
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-group-prompt-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db");
        check(db.initialize(path.string()).has_value(), "initializes database", kTestName);
        insoulforge::PromptService::initialize(db);
        const auto base = insoulforge::ExecutorAgent::buildSystemPrompt(insoulforge::SessionId::group("100"));
        check(
          insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).additionalPrompt.empty(),
          "defaults empty", kTestName);
        const std::string prompt = "本群回复使用中文。\n保留专业名词。";
        insoulforge::SessionStore::setAdditionalPrompt(insoulforge::SessionId::group("100"), prompt);
        insoulforge::SessionStore::setSendGroupCard(insoulforge::SessionId::group("100"), true);
        insoulforge::SessionStore::setAutoReply(insoulforge::SessionId::group("100"), false);
        insoulforge::SessionStore::incrementMessageCount(insoulforge::SessionId::group("100"));
        const auto combined = insoulforge::ExecutorAgent::buildSystemPrompt(insoulforge::SessionId::group("100"));
        const auto snapshot =
          insoulforge::ExecutorSystemPrompt::instance().buildSnapshot(insoulforge::SessionId::group("100"));
        std::string reconstructed;
        for (const auto &part: snapshot.parts) {
            reconstructed += part.text;
        }
        check(reconstructed == combined && snapshot.text == combined && snapshot.parts[5].text.ends_with(prompt),
          "six part texts reconstruct the unchanged system", kTestName);
        const auto repeated =
          insoulforge::ExecutorSystemPrompt::instance().buildSnapshot(insoulforge::SessionId::group("100"));
        for (std::size_t i = 0; i < snapshot.parts.size(); ++i) {
            check(snapshot.parts[i].tokens == repeated.parts[i].tokens, "unchanged parts reuse their token results",
              kTestName);
        }

        check(combined.starts_with(base) && combined.ends_with(prompt), "appends without replacing global prompt",
          kTestName);
        check(insoulforge::ExecutorAgent::buildSystemPrompt(insoulforge::SessionId::group("200")) == base,
          "other groups do not inherit prompt", kTestName);
        const auto privateId = insoulforge::SessionId::privateChat(insoulforge::UserId{11});
        insoulforge::SessionStore::setAdditionalPrompt(privateId, "private-marker");
        check(insoulforge::ExecutorAgent::buildSystemPrompt(privateId).find("private-marker") == std::string::npos,
          "private session does not receive group prompt", kTestName);
        insoulforge::SessionStore::disableSession(insoulforge::SessionId::group("100"));
        insoulforge::SessionStore::enableSession(insoulforge::SessionId::group("100"));
        check(insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).additionalPrompt ==
                  prompt &&
                !insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).autoReply &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).sendGroupCard,
          "other operations preserve prompt", kTestName);

        const insoulforge::AdminController controller;
        drogon::HttpResponsePtr response;
        const auto save = [&](const std::string &id, const insoulforge::json &body) {
            auto request = drogon::HttpRequest::newHttpRequest();
            request->setContentTypeCode(drogon::CT_APPLICATION_JSON);
            request->setBody(insoulforge::dumpJson(body));
            drogon::sync_wait(controller.saveGroupPrompt(request, [&](const auto &value) { response = value; }, id));
        };
        save("group:100", {{"additionalPrompt", prompt}});
        check(response->getStatusCode() == drogon::k200OK &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).additionalPrompt ==
                  prompt,
          "endpoint saves prompt", kTestName);
        drogon::sync_wait(controller.getGroupPrompt(
          drogon::HttpRequest::newHttpRequest(), [&](const auto &value) { response = value; }, "group:100"));
        check(insoulforge::parseJson(std::string(response->body()))["additionalPrompt"] == prompt,
          "endpoint loads prompt", kTestName);
        save("group:100", {{"additionalPrompt", 123}});
        check(response->getStatusCode() == drogon::k400BadRequest, "rejects non-string", kTestName);
        save(privateId.toString(), {{"additionalPrompt", "disallowed"}});
        check(response->getStatusCode() == drogon::k400BadRequest, "endpoint rejects private session", kTestName);
        save("group:100",
          {{"additionalPrompt", std::string(insoulforge::SessionStore::kMaxAdditionalPromptBytes + 1, 'a')}});
        check(response->getStatusCode() == drogon::k400BadRequest &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).additionalPrompt ==
                  prompt,
          "oversized prompt preserves old setting", kTestName);
        save("group:100", {{"additionalPrompt", ""}});
        check(
          response->getStatusCode() == drogon::k200OK &&
            insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).additionalPrompt.empty(),
          "endpoint clears prompt", kTestName);
        insoulforge::SessionStore::setAdditionalPrompt(insoulforge::SessionId::group("100"), prompt);
        db.close();
        check(db.initialize(path.string()).has_value() &&
                insoulforge::SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).additionalPrompt ==
                  prompt,
          "prompt survives restart", kTestName);
        db.close();
        std::filesystem::remove(path);
    }

    void testExecutionConfig() {
        constexpr std::string_view kTestName = "execution config";
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-execution-config-test-" + std::to_string(suffix) + ".json");
        {
            std::ofstream output(path);
            output << R"({"qq":{"botName":"existing-bot"}})";
        }
        check(insoulforge::Config::instance().initialize(path.string()).has_value(), "initializes config", kTestName);
        check(insoulforge::Config::instance().getExecutionConfig()["maxToolRounds"] == 8,
          "old files receive the default limit", kTestName);
        check(insoulforge::Config::instance().getMcpConfig()["servers"].is_array() &&
                insoulforge::Config::instance().getMcpConfig()["servers"].empty(),
          "old files receive disabled MCP configuration", kTestName);
        check(insoulforge::Config::instance().execution.maxToolRounds.load() == 8, "loads the default runtime limit",
          kTestName);
        check(insoulforge::Config::instance().getExecutionConfig()["replyDelaySeconds"] == 0 &&
                insoulforge::Config::instance().execution.replyDelaySeconds.load() == 0.0,
          "old files default to no reply delay", kTestName);
        check(insoulforge::Config::instance().getExecutionConfig()["mcpToolPageSize"] == 10 &&
                insoulforge::Config::instance().getExecutionConfig()["mcpMaxToolsPerEnable"] == 4 &&
                insoulforge::Config::instance().getExecutionConfig()["mcpMaxToolsPerReply"] == 12,
          "old files receive MCP defaults", kTestName);
        check(insoulforge::Config::instance().executor.size() == 1, "single slot is created by default", kTestName);
        check(insoulforge::Config::instance()
                .saveExecutionConfig({{"maxToolRounds", 8}, {"futureSetting", true}})
                .has_value(),
          "saves execution config", kTestName);

        check(insoulforge::Config::instance()
                  .saveExecutionConfig({{"maxToolRounds", 8}, {"defaultPrivateEnabled", true}})
                  .has_value() &&
                insoulforge::Config::instance().defaultPrivateEnabled.load() &&
                insoulforge::Config::instance().getExecutionConfig()["defaultPrivateEnabled"] == true,
          "execution page updates private default", kTestName);
        check(insoulforge::Config::instance()
                .saveExecutionConfig({{"maxToolRounds", 8}, {"defaultPrivateEnabled", false}})
                .has_value(),
          "restore private default", kTestName);
        auto &oneBotConfig = insoulforge::Config::instance();
        const auto originalQQConfig = oneBotConfig.getQQConfig();
        check(
          oneBotConfig.getQQConfig()["oneBotImplementation"] == "napcat", "old configs default to NapCat", kTestName);
        check(oneBotConfig.saveQQConfig({{"oneBotImplementation", "snowluma"}}).has_value(), "SnowLuma can be saved",
          kTestName);
        check(oneBotConfig.oneBotImplementation == "snowluma" &&
                oneBotConfig.getQQConfig()["oneBotImplementation"] == "snowluma",
          "implementation round trips", kTestName);
        check(oneBotConfig.saveQQConfig({{"botName", "fixture"}}).has_value() &&
                oneBotConfig.oneBotImplementation == "snowluma",
          "old client preserves selected implementation", kTestName);
        const auto connectionBeforeInvalid = oneBotConfig.oneBotSnapshot();
        for (const auto &invalid: insoulforge::json::array({"unknown", "", 1, true, nullptr})) {
            check(!oneBotConfig.saveQQConfig({{"oneBotImplementation", invalid}}) &&
                    oneBotConfig.oneBotSnapshot() == connectionBeforeInvalid,
              "invalid implementation cannot change runtime", kTestName);
        }
        check(oneBotConfig.saveQQConfig(originalQQConfig).has_value(), "restore NapCat", kTestName);

        const insoulforge::AdminController controller;
        drogon::HttpResponsePtr response;
        const auto callback = [&response](const drogon::HttpResponsePtr &value) -> void { response = value; };
        drogon::sync_wait(controller.getExecutionConfig(drogon::HttpRequest::newHttpRequest(), callback));
        check(response->getStatusCode() == drogon::k200OK &&
                insoulforge::parseJson(std::string(response->body()))["maxToolRounds"] == 8,
          "GET returns stored execution settings", kTestName);

        const auto save = [&](const std::string &body) -> void {
            auto request = drogon::HttpRequest::newHttpRequest();
            request->setContentTypeCode(drogon::CT_APPLICATION_JSON);
            request->setBody(body);
            drogon::sync_wait(controller.saveExecutionConfig(request, callback));
        };
        for (const auto limit: {1, 32, 100}) {
            save(insoulforge::dumpJson({{"maxToolRounds", limit}}));
            check(response->getStatusCode() == drogon::k200OK &&
                    insoulforge::parseJson(std::string(response->body()))["success"] == true,
              "accepts valid limits including boundaries", kTestName);
            check(insoulforge::Config::instance().execution.maxToolRounds.load() == limit,
              "save updates runtime without reload", kTestName);
        }
        check(insoulforge::Config::instance().getExecutionConfig()["futureSetting"] == true,
          "saving preserves other execution fields", kTestName);
        check(insoulforge::Config::instance().getQQConfig()["botName"] == "existing-bot",
          "saving leaves other configuration sections unchanged", kTestName);

        save(
          R"({"maxToolRounds":100,"replyDelaySeconds":0.5,"mcpToolPageSize":50,"mcpMaxToolsPerEnable":20,"mcpMaxToolsPerReply":64})");
        check(response->getStatusCode() == drogon::k200OK &&
                insoulforge::Config::instance().getExecutionConfig()["mcpMaxToolsPerReply"] == 64 &&
                insoulforge::Config::instance().execution.replyDelaySeconds.load() == 0.5,
          "MCP boundaries save and fractional reply delay applies immediately", kTestName);
        save(R"({"maxToolRounds":100,"mcpToolPageSize":10,"mcpMaxToolsPerEnable":4,"mcpMaxToolsPerReply":12})");
        const auto stored = insoulforge::Config::instance().getExecutionConfig();
        check(stored["replyDelaySeconds"] == 0.5, "omitting reply delay preserves the stored value", kTestName);
        const auto invalidExecutionValues =
          insoulforge::json{{"mcpToolPageSize", {0, 51, 1.5, "10"}}, {"mcpMaxToolsPerEnable", {0, 21, 13}},
            {"mcpMaxToolsPerReply", {0, 65, 3}}, {"replyDelaySeconds", {-0.5, 3601, "1", true, nullptr}}};
        for (const auto &[field, badValues]: invalidExecutionValues.items()) {
            for (const auto &value: badValues) {
                save(insoulforge::dumpJson({{"maxToolRounds", 100}, {field, value}}));
                check(response->getStatusCode() == drogon::k400BadRequest &&
                        insoulforge::Config::instance().getExecutionConfig() == stored &&
                        insoulforge::Config::instance().execution.replyDelaySeconds.load() == 0.5,
                  "invalid execution values preserve configuration", kTestName);
            }
        }
        const auto invalidValues =
          insoulforge::json::array({0, -1, 101, 8.0, 8.5, "8", true, nullptr, std::numeric_limits<u64>::max()});
        for (const auto &value: invalidValues) {
            save(insoulforge::dumpJson({{"maxToolRounds", value}}));
            check(response->getStatusCode() == drogon::k400BadRequest,
              "POST rejects non-integers and out-of-range limits", kTestName);
            check(insoulforge::Config::instance().getExecutionConfig() == stored &&
                    insoulforge::Config::instance().execution.maxToolRounds.load() == 100,
              "invalid saves do not change stored or runtime values", kTestName);
        }
        for (const auto body: {"{}", "[]", "null", "not json"}) {
            save(body);
            check(response->getStatusCode() == drogon::k400BadRequest,
              "POST rejects missing settings and invalid JSON bodies", kTestName);
        }

        // Blocking the temporary path makes the write fail even when tests run with elevated permissions.
        const auto temporaryPath = std::filesystem::path(path.string() + ".tmp");
        std::filesystem::create_directory(temporaryPath);
        save(R"({"maxToolRounds":16,"replyDelaySeconds":2})");
        check(
          response->getStatusCode() == drogon::k500InternalServerError, "file write errors are reported", kTestName);
        check(insoulforge::Config::instance().getExecutionConfig() == stored &&
                insoulforge::Config::instance().execution.maxToolRounds.load() == 100 &&
                insoulforge::Config::instance().execution.replyDelaySeconds.load() == 0.5,
          "write failure leaves stored and runtime values unchanged", kTestName);
        const auto oldQQ = insoulforge::Config::instance().getQQConfig();
        const auto oldMemory = insoulforge::Config::instance().getMemoryConfig();
        const auto oldModels = insoulforge::Config::instance().getAllLLMConfigs();
        auto qqRequest = drogon::HttpRequest::newHttpRequest();
        qqRequest->setContentTypeCode(drogon::CT_APPLICATION_JSON);
        qqRequest->setBody(insoulforge::dumpJson({{"botName", "not-applied"}, {"selfQQNumber", 123},
          {"oneBotTransport", "http"}, {"qqHttpHost", "http://not-applied"}}));
        const auto oldOneBotSnapshot = insoulforge::Config::instance().oneBotSnapshot();
        const auto oldBotName = insoulforge::Config::instance().botName;
        const auto oldTransport = insoulforge::Config::instance().oneBotTransport;
        drogon::sync_wait(controller.saveQQConfig(qqRequest, callback));
        check(response->getStatusCode() == drogon::k500InternalServerError &&
                insoulforge::Config::instance().botName == oldBotName &&
                insoulforge::Config::instance().oneBotTransport == oldTransport &&
                insoulforge::Config::instance().oneBotSnapshot() == oldOneBotSnapshot,
          "QQ HTTP write failure does not apply runtime settings", kTestName);
        check(!insoulforge::Config::instance().saveQQConfig({{"botName", "not-saved"}}) &&
                insoulforge::Config::instance().getQQConfig() == oldQQ,
          "QQ write failure preserves memory state", kTestName);
        check(!insoulforge::Config::instance().saveMemoryConfig({{"contextWindowLimit", 23}}) &&
                insoulforge::Config::instance().getMemoryConfig() == oldMemory,
          "memory write failure preserves memory state", kTestName);
        check(!insoulforge::Config::instance().saveLLMConfig(
                "routerLlm", insoulforge::json::array({{{"model", "not-saved"}}})) &&
                insoulforge::Config::instance().getAllLLMConfigs() == oldModels,
          "model write failure preserves memory state", kTestName);
        const auto invalidSave = insoulforge::Config::instance().saveMemoryConfig(nullptr);
        check(!invalidSave && invalidSave.error().type == insoulforge::ConfigErrorType::InvalidArgument,
          "invalid section returns a typed error", kTestName);

        const auto failedPath = std::filesystem::path(path.string() + ".new");
        const auto blockedPath = std::filesystem::path(failedPath.string() + ".tmp");
        std::filesystem::create_directory(blockedPath);
        const auto failedInit = insoulforge::Config::instance().initialize(failedPath.string());
        check(!failedInit && failedInit.error().type == insoulforge::ConfigErrorType::FileOperation &&
                insoulforge::Config::instance().getQQConfig() == oldQQ &&
                insoulforge::Config::instance().getExecutionConfig() == stored,
          "failed reinitialization preserves existing configuration", kTestName);
        std::filesystem::remove(blockedPath);
        std::filesystem::remove(temporaryPath);

        check(insoulforge::Config::instance().saveMemoryConfig(oldMemory).has_value(),
          "failed reinitialization preserves the original file path", kTestName);
        check(!std::filesystem::exists(failedPath), "failure does not create the requested config file", kTestName);

        check(insoulforge::Config::instance().initialize(path.string()).has_value(), "reinitializes config", kTestName);
        check(insoulforge::Config::instance().execution.maxToolRounds.load() == 100 &&
                insoulforge::Config::instance().execution.replyDelaySeconds.load() == 0.5,
          "saved values survive reinitialization", kTestName);

        for (const auto &value: invalidValues) {
            {
                std::ofstream output(path);
                output << insoulforge::dumpJson({{"execution", {{"maxToolRounds", value}}}});
            }
            check(insoulforge::Config::instance().initialize(path.string()).has_value(), "repairs config", kTestName);
            check(insoulforge::Config::instance().getExecutionConfig()["maxToolRounds"] == 8,
              "startup repairs invalid file values", kTestName);
            std::ifstream input(path);
            const auto repaired = insoulforge::json::parse(input);
            check(repaired["execution"]["maxToolRounds"] == 8, "startup persists the repaired default", kTestName);
        }
        {
            std::ofstream output(path);
            output
              << R"({"execution":{"maxToolRounds":8,"mcpToolPageSize":0,"mcpMaxToolsPerEnable":20,"mcpMaxToolsPerReply":1}})";
        }
        check(insoulforge::Config::instance().initialize(path.string()).has_value(), "repairs MCP limits", kTestName);
        check(insoulforge::Config::instance().getExecutionConfig()["mcpToolPageSize"] == 10 &&
                insoulforge::Config::instance().getExecutionConfig()["mcpMaxToolsPerEnable"] == 4 &&
                insoulforge::Config::instance().getExecutionConfig()["mcpMaxToolsPerReply"] == 12,
          "startup restores invalid and contradictory MCP limits", kTestName);
        std::filesystem::remove(path);
    }

    void testToolHistoryRecords() {
        constexpr std::string_view kTestName = "tool history records";
        const insoulforge::json arguments{{"query", "测试搜索"}, {"apiKey", "private-key"},
          {"headers", {{"Authorization", "Bearer private-token"}}}, {"image", "data:image/png;base64,aGVsbG8="}};
        const auto search = insoulforge::MessageRecord::createToolHistoryEntry("search_web", arguments, "returned");
        check(search["arguments"]["query"] == "测试搜索", "keeps ordinary tool arguments", kTestName);
        check(insoulforge::dumpJson(search).find("private-") == std::string::npos &&
                insoulforge::dumpJson(search).find("aGVsbG8=") == std::string::npos,
          "history does not retain credentials or image bytes", kTestName);
        check(arguments["apiKey"] == "private-key", "sanitizing history does not alter execution arguments", kTestName);
        const auto large =
          insoulforge::MessageRecord::createToolHistoryEntry("custom", {{"value", std::string(3000, '.')}}, "returned");
        check(large["arguments"].contains("_omitted"), "oversized arguments are explicitly omitted", kTestName);

        const auto noReply =
          insoulforge::MessageRecord::createToolHistoryEntry("no_reply", insoulforge::json::object(), "decision");
        const auto history = insoulforge::json::array({search, noReply});
        const auto record =
          insoulforge::MessageRecord::createAssistantExecutionRecord("机器人(我)", history, "no_reply");
        check(insoulforge::MessageRecord::isAssistant(record) && !record.contains("message_id") &&
                record["segments"].empty() && record["execution_status"] == "no_reply",
          "no_reply is an internal assistant record, not a sent QQ message", kTestName);
        check(record["tool_history"][0]["name"] == "search_web" && record["tool_history"][1]["name"] == "no_reply",
          "history keeps call order and the no_reply decision", kTestName);
        check(!insoulforge::MessageRecord::projectForAgent(record).contains("tool_history"),
          "router and maintenance projections omit tool history", kTestName);
        check(insoulforge::MessageRecord::projectForAgent(record, true)["tool_history"] == history,
          "executor projection retains internal history", kTestName);

        auto sent = insoulforge::MessageRecord::createAssistantRecord("机器人(我)", 123, "最终回复");
        check(!insoulforge::MessageRecord::projectForAgent(sent, true).contains("send_error"),
          "successful messages do not have a send error", kTestName);
        auto failed = insoulforge::MessageRecord::createAssistantRecord("机器人(我)", std::nullopt, "最终回复");
        failed["send_error"] = "retcode=1200, message=机器人已被禁言";
        const auto failedProjection = insoulforge::MessageRecord::projectForAgent(failed);
        check(failedProjection["send_error"] == failed["send_error"] && !failedProjection.contains("message_id") &&
                insoulforge::MessageRecord::extractText(failed) == "最终回复",
          "failed delivery preserves attempted content and error without a platform message ID", kTestName);
        const auto failedImage =
          insoulforge::MessageRecord::createAssistantGeneratedImageRecord("机器人(我)", std::nullopt, "生成的图片描述");
        check(!failedImage.contains("message_id") && failedImage["segments"][0]["description"] == "生成的图片描述",
          "generated image records support missing platform message IDs", kTestName);
        sent["tool_history"] = history;
        check(insoulforge::MessageRecord::projectForAgent(sent, true)["tool_history"] == history &&
                insoulforge::MessageRecord::extractText(sent) == "最终回复",
          "sent messages carry history without changing outgoing text", kTestName);
        sent["sender"]["user_id"] = "11";
        check(!insoulforge::MessageRecord::projectForAgent(sent, true).contains("tool_history"),
          "user records cannot claim assistant tool history", kTestName);

        auto &database = insoulforge::Database::instance();
        check(database.initialize(":memory:").has_value(), "initializes database", kTestName);
        insoulforge::MessageList messages(
          insoulforge::SessionId::group("987654"), database, insoulforge::Config::instance());
        const auto update = messages.append(record);
        check(update.back()["tool_history"] == history, "no_reply history enters the context snapshot", kTestName);
        const auto failedUpdate = messages.append(failed);
        check(failedUpdate.back()["send_error"] == failed["send_error"], "failed delivery enters the context snapshot",
          kTestName);
        messages.flushToStorage();
        insoulforge::MessageList restored(
          insoulforge::SessionId::group("987654"), database, insoulforge::Config::instance());
        check(restored.fullSnapshot() == messages.fullSnapshot(), "no_reply survives persistence and restoration",
          kTestName);
        database.close();
    }

    void testImageDescriptionCacheStore() {
        constexpr std::string_view kTestName = "image description cache store";
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-model-config-test-" + std::to_string(suffix) + ".json");
        auto &database = insoulforge::Database::instance();
        check(database.initialize(":memory:").has_value(), "initializes database", kTestName);
        check(insoulforge::Config::instance().initialize(path.string()).has_value(), "initializes config", kTestName);

        insoulforge::ImageDescriptionStore::upsert("hash", "vision-model", 1, "gif", true, "角色挥手", 16);
        const auto succeeded = insoulforge::ImageDescriptionStore::find("hash", "vision-model", 1);
        check(succeeded && succeeded->succeeded, "stores successful description", kTestName);
        check(succeeded && succeeded->description == "角色挥手", "stores description", kTestName);
        check(succeeded && succeeded->sampledFrameCount == 16, "stores sampled frame count", kTestName);

        insoulforge::ImageDescriptionStore::upsert("hash", "vision-model", 1, "gif", false, "", 0);
        const auto failed = insoulforge::ImageDescriptionStore::find("hash", "vision-model", 1);
        check(failed && !failed->succeeded, "updates cached failure", kTestName);
        check(insoulforge::ImageDescriptionStore::clearAll() == 1, "clears all cached descriptions", kTestName);
        check(!insoulforge::ImageDescriptionStore::find("hash", "vision-model", 1), "cleared entry is unavailable",
          kTestName);

        check(insoulforge::Config::instance()
                .saveLLMConfig(
                  "image", insoulforge::json::array({{{"apiKey", "key"}, {"baseUrl", "https://example.com"},
                             {"path", "/v1/chat/completions"}, {"model", "vision-model"}, {"maxTokens", 1536},
                             {"temperature", 0.4}, {"topP", 0.8}, {"reasoningEffort", ""}, {"minConfidence", 0.2}}}))
                .has_value(),
          "saves image config", kTestName);
        check(!insoulforge::Config::instance().getLLMConfig("image")[0].contains("minConfidence"),
          "Jev threshold is not stored with other models", kTestName);
        check(insoulforge::Config::instance().image[0].params.maxTokens == 1536, "loads configured image max tokens",
          kTestName);

        check(insoulforge::Config::instance()
                .saveLLMConfig("imageGeneration",
                  insoulforge::json::array({{{"apiKey", "image-key"}, {"baseUrl", "https://example.com/v1"},
                    {"path", "/images/generations"}, {"model", "test-image"}, {"maxTokens", 100}}}))
                .has_value(),
          "saves image generation config", kTestName);
        check(!insoulforge::Config::instance().getLLMConfig("imageGeneration")[0].contains("maxTokens"),
          "image generation does not persist chat parameters", kTestName);
        check(insoulforge::Config::instance().imageGeneration[0].model == "test-image", "loads image generation model",
          kTestName);

        check(insoulforge::Config::instance()
                .saveLLMConfig("memory",
                  insoulforge::json::array({{{"apiKey", "memory-key"}, {"baseUrl", "https://memory.example.com/v1"},
                    {"path", "/chat/completions"}, {"model", "memory-model"}, {"maxTokens", 2048}, {"temperature", 0.4},
                    {"topP", 0.9}, {"reasoningEffort", "none"}}}))
                .has_value(),
          "saves memory model config", kTestName);
        auto cacheConfig = insoulforge::Config::instance().getLLMConfig("executor");
        cacheConfig.push_back(cacheConfig[0]);
        check(!insoulforge::Config::instance().executor[0].params.promptCacheKeyEnabled,
          "cache key defaults to disabled", kTestName);
        check(!insoulforge::Config::instance().executor[0].params.sessionMarkerEnabled,
          "session marker defaults to disabled", kTestName);
        cacheConfig[0]["promptCacheKeyEnabled"] = true;
        cacheConfig[0]["sessionMarkerEnabled"] = true;
        check(insoulforge::Config::instance().saveLLMConfig("executor", cacheConfig).has_value() &&
                insoulforge::Config::instance().executor.size() == 2 &&
                insoulforge::Config::instance().executor[0].params.promptCacheKeyEnabled &&
                insoulforge::Config::instance().executor[0].params.sessionMarkerEnabled &&
                !insoulforge::Config::instance().executor[1].params.sessionMarkerEnabled,
          "cache settings load independently per executor slot", kTestName);
        auto unchangedCacheConfig = cacheConfig;
        unchangedCacheConfig[0].erase("promptCacheKeyEnabled");
        unchangedCacheConfig[0].erase("sessionMarkerEnabled");
        check(insoulforge::Config::instance().saveLLMConfig("executor", unchangedCacheConfig).has_value() &&
                insoulforge::Config::instance().executor[0].params.promptCacheKeyEnabled &&
                insoulforge::Config::instance().executor[0].params.sessionMarkerEnabled,
          "older clients preserve the cache settings when omitted", kTestName);
        cacheConfig[0]["promptCacheKeyEnabled"] = "true";
        check(!insoulforge::Config::instance().saveLLMConfig("executor", cacheConfig),
          "cache key setting rejects non-boolean values", kTestName);
        cacheConfig[0]["promptCacheKeyEnabled"] = false;
        cacheConfig[0]["sessionMarkerEnabled"] = "true";
        check(!insoulforge::Config::instance().saveLLMConfig("executor", cacheConfig),
          "session marker setting rejects non-boolean values", kTestName);
        cacheConfig[0]["sessionMarkerEnabled"] = false;
        check(insoulforge::Config::instance().saveLLMConfig("executor", cacheConfig).has_value() &&
                !insoulforge::Config::instance().executor[0].params.promptCacheKeyEnabled &&
                !insoulforge::Config::instance().executor[0].params.sessionMarkerEnabled,
          "cache settings can be disabled", kTestName);
        auto nonReplyConfig = insoulforge::Config::instance().getLLMConfig("memory");
        nonReplyConfig[0]["promptCacheKeyEnabled"] = true;
        nonReplyConfig[0]["sessionMarkerEnabled"] = true;
        check(insoulforge::Config::instance().saveLLMConfig("memory", nonReplyConfig).has_value() &&
                !insoulforge::Config::instance().memory[0].params.promptCacheKeyEnabled &&
                !insoulforge::Config::instance().memory[0].params.sessionMarkerEnabled &&
                !insoulforge::Config::instance().getLLMConfig("memory")[0].contains("promptCacheKeyEnabled") &&
                !insoulforge::Config::instance().getLLMConfig("memory")[0].contains("sessionMarkerEnabled"),
          "non-reply models do not persist or load cache settings", kTestName);
        const auto primaryExecutor = insoulforge::Config::instance().getLLMConfig("executor")[0];
        auto twoExecutors = insoulforge::json::array({primaryExecutor,
          {{"apiKey", "fallback-key"}, {"baseUrl", "https://fallback.example.com/v1"}, {"path", "/chat/completions"},
            {"model", "fallback-model"}, {"maxTokens", 300}, {"temperature", 0.5}, {"topP", 0.8},
            {"reasoningEffort", "none"}, {"sessionMarkerEnabled", true}}});
        check(insoulforge::Config::instance().saveLLMConfig("executor", twoExecutors).has_value(),
          "saves multi-slot executor config", kTestName);
        check(insoulforge::Config::instance().executor.size() == 2 &&
                insoulforge::Config::instance().executor[1].api.model == "fallback-model" &&
                insoulforge::Config::instance().executor[1].params.maxTokens == 300 &&
                insoulforge::Config::instance().executor[1].params.sessionMarkerEnabled,
          "loads independent fallback slot model and parameters", kTestName);
        check(insoulforge::Config::instance().getLLMConfig("executor")[0] == primaryExecutor,
          "fallback slot configuration preserves primary executor", kTestName);
        check(insoulforge::Config::instance().memory[0].api.model == "memory-model", "loads independent memory model",
          kTestName);
        check(insoulforge::Config::instance().memory[0].params.maxTokens == 2048,
          "loads independent memory token limit", kTestName);
        check(insoulforge::Config::instance().memory[0].api.reasoningEffort == "none", "loads memory reasoning effort",
          kTestName);

        check(insoulforge::Config::instance()
                .saveLLMConfig("routerJev",
                  {{"enabled", true},
                    {"models", insoulforge::json::array({{{"apiKey", "key"}, {"baseUrl", "https://example.com"},
                                 {"path", "/decisions"}, {"model", "jev-model"}, {"minConfidence", 0.8}}})}})
                .has_value(),
          "saves Router Jev config", kTestName);
        check(insoulforge::Config::instance().routerJev[0].minConfidence == 0.8 &&
                insoulforge::Config::instance().isRouterJevEnabled(),
          "loads configured Router Jev confidence threshold and switch", kTestName);
        check(insoulforge::Config::instance()
                .saveLLMConfig(
                  "routerJev", insoulforge::json::array({{{"apiKey", "key"}, {"baseUrl", "https://example.com"},
                                 {"path", "/decisions"}, {"model", "jev-model"}}}))
                .has_value(),
          "preserves Router Jev threshold and switch", kTestName);
        check(insoulforge::Config::instance().getLLMConfig("routerJev")[0]["minConfidence"] == 0.8 &&
                insoulforge::Config::instance().isRouterJevEnabled(),
          "saving Router Jev without a threshold or switch keeps previous values", kTestName);
        std::filesystem::remove(path);
        database.close();
    }

    void testImageGenerationResponse() {
        constexpr std::string_view kTestName = "image generation response";
        const auto urlImage = insoulforge::ImageGenerationService::imageCode(
          {{"data", {{{"url", "https://example.com/image.png?a=1&b=2"}}}}});
        check(urlImage && urlImage->message == "[CQ:image,file=https://example.com/image.png?a=1&amp;b=2]" &&
                urlImage->source == "https://example.com/image.png?a=1&b=2",
          "escapes URL for OneBot CQ", kTestName);
        const std::string encoded = "R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7";
        for (const auto &payload: {insoulforge::json{{"url", "data:image/gif;base64," + encoded}},
               insoulforge::json{{"url", encoded}}, insoulforge::json{{"b64_json", encoded}}}) {
            const auto image = insoulforge::ImageGenerationService::imageCode({{"data", {payload}}});
            check(image && image->image && image->source == image->image->id() &&
                    image->message == "[CQ:image,file=base64://" + encoded + "]",
              "caches Base64 image responses", kTestName);
        }
        check(!insoulforge::ImageGenerationService::imageCode({{"data", {{{"b64_json", "aGVsbG8="}}}}}),
          "rejects Base64 without image bytes", kTestName);
        check(!insoulforge::ImageGenerationService::imageCode({{"data", {{{"b64_json", "bad!"}}}}}),
          "rejects malformed base64", kTestName);
        check(!insoulforge::ImageGenerationService::imageCode({{"data", insoulforge::json::array()}}),
          "rejects missing images", kTestName);
    }

    void testUsageSummaryUsesLatestRoleModel() {
        constexpr std::string_view kTestName = "usage summary model selection";
        auto &database = insoulforge::Database::instance();
        check(database.initialize(":memory:").has_value(), "initializes database", kTestName);

        insoulforge::UsageStore::addUsageRecord("router", "old-model", 10, 5, 15, 0);
        insoulforge::UsageStore::addUsageRecord("router", "current-model", 20, 10, 30, 0);
        const insoulforge::json summary = insoulforge::UsageStore::getUsageSummary(30);
        const insoulforge::json &roles = summary["by_role"];
        check(roles.size() == 1, "aggregates calls for the same role", kTestName);
        check(roles[0]["model"] == "current-model", "uses most recently called model instead of lexical maximum",
          kTestName);
        check(roles[0]["total"] == 45, "preserves aggregated token count", kTestName);
        database.close();
    }

    void testAgentMessageSnapshotOwnership() {
        constexpr std::string_view kTestName = "agent message snapshot ownership";
        using insoulforge::ChatRecordManager;
        using insoulforge::json;
        static_assert(std::is_same_v<decltype(std::declval<const ChatRecordManager &>().getRecords()), const json &>);
        auto messages = json::array({"legacy text", {{"message_id", "1"}, {"sender", {{"user_id", "11"}}},
                                                      {"segments", {{{"type", "text"}, {"text", "original"}}}}}});
        const auto expected = messages;
        const ChatRecordManager copied(insoulforge::SessionId::group("100"), messages);
        messages[1]["segments"][0]["text"] = "changed";
        messages.push_back({{"message_id", "2"}});
        check(copied.getSessionId() == insoulforge::SessionId::group("100") && copied.getRecords() == expected,
          "snapshot owns an independent ordered copy including plain text", kTestName);
        check(&copied.getRecords() == &copied.getRecords(), "repeated reads refer to the owned snapshot", kTestName);
        const auto *ownedElements = &messages[0];
        const ChatRecordManager moved(insoulforge::SessionId::group("200"), std::move(messages));
        check(&moved.getRecords()[0] == ownedElements, "moving transfers the array without copying its messages",
          kTestName);
        check(copied.getRecords() == expected, "later snapshots do not change the frozen context", kTestName);
    }

    void testMessageSnapshotAtomicReplacement() {
        constexpr std::string_view kTestName = "atomic message snapshot replacement";
        auto &database = insoulforge::Database::instance();
        check(database.initialize(":memory:").has_value(), "initializes database", kTestName);
        const auto makeMessage = [](const char *id, const char *user_id) -> insoulforge::json {
            return {
              {"message_id", id}, {"sender", {{"user_id", user_id}}}, {"segments", {{{"type", "text"}, {"text", id}}}}};
        };
        const auto oldMessages = insoulforge::json::array({makeMessage("old", "11")});
        insoulforge::ChatRecordStore::replaceSessionChatRecords(
          database, insoulforge::SessionId::group("100"), oldMessages);
        insoulforge::ChatRecordStore::replaceSessionChatRecords(
          database, insoulforge::SessionId::group("200"), oldMessages);
        const auto oldRecords =
          insoulforge::ChatRecordStore::getChatRecords(database, insoulforge::SessionId::group("100"));
        const auto otherRecords =
          insoulforge::ChatRecordStore::getChatRecords(database, insoulforge::SessionId::group("200"));

        insoulforge::MessageList messages(
          insoulforge::SessionId::group("100"), database, insoulforge::Config::instance());
        static_cast<void>(messages.append(makeMessage("new-user", "11")));
        static_cast<void>(messages.append(makeMessage("new-assistant", "self")));
        const auto snapshot = messages.fullSnapshot();
        insoulforge::Statement(database.handle(),
          "CREATE TRIGGER reject_second_chat_record BEFORE INSERT ON chat_records "
          "WHEN NEW.session_id = 'group:100' AND (SELECT COUNT(*) FROM chat_records WHERE session_id = 'group:100') = "
          "1 "
          "BEGIN SELECT RAISE(ABORT, 'test insertion failure'); END")
          .execOrThrow();
        bool failed = false;
        try {
            messages.flushToStorage();
        } catch (const insoulforge::DbError &) {
            failed = true;
        }
        check(failed, "insertion failure propagates", kTestName);
        check(
          insoulforge::ChatRecordStore::getChatRecords(database, insoulforge::SessionId::group("100")) == oldRecords,
          "failed replacement restores all old records without partial inserts", kTestName);
        check(messages.fullSnapshot() == snapshot, "failed flush preserves runtime messages", kTestName);
        check(sqlite3_get_autocommit(database.handle()) != 0, "failure leaves no open transaction", kTestName);

        insoulforge::Statement(database.handle(), "DROP TRIGGER reject_second_chat_record").execOrThrow();
        messages.flushToStorage();
        const auto saved = insoulforge::ChatRecordStore::getChatRecords(database, insoulforge::SessionId::group("100"));
        check(saved.size() == snapshot.size(), "retry saves complete snapshot", kTestName);
        for (size_t i = 0; i < saved.size(); ++i) {
            check(saved[i]["content"] == insoulforge::dumpJson(snapshot[i]),
              "preserves message content and chronological order", kTestName);
            check(saved[i]["role"] == (i == 2 ? "assistant" : "user"), "preserves message roles", kTestName);
        }
        messages.flushToStorage();
        check(insoulforge::ChatRecordStore::getChatRecords(database, insoulforge::SessionId::group("100")) == saved,
          "repeated flush does not duplicate messages", kTestName);
        insoulforge::MessageList restored(
          insoulforge::SessionId::group("100"), database, insoulforge::Config::instance());
        check(restored.fullSnapshot() == snapshot, "restores full snapshot after replacement", kTestName);
        insoulforge::ChatRecordStore::replaceSessionChatRecords(
          database, insoulforge::SessionId::group("100"), insoulforge::json::array());
        check(insoulforge::ChatRecordStore::getChatRecords(database, insoulforge::SessionId::group("100")).empty(),
          "empty snapshot clears session", kTestName);
        check(
          insoulforge::ChatRecordStore::getChatRecords(database, insoulforge::SessionId::group("200")) == otherRecords,
          "replacement and rollback leave other sessions unchanged", kTestName);
        database.close();
    }

    void testMessageListSnapshotsAndPersistence() {
        constexpr std::string_view kTestName = "new workflow message list";
        auto &database = insoulforge::Database::instance();
        check(database.initialize(":memory:").has_value(), "initializes database", kTestName);

        auto &config = insoulforge::Config::instance();
        const i32 originalContextLimit = config.contextWindowLimit;
        const i32 originalTriggerCount = config.memorySummaryTriggerCount;
        const i32 originalBatchSize = config.memorySummaryBatchSize;
        const i32 originalSummaryContextCount = config.memorySummaryContextCount;
        config.contextWindowLimit = 2;
        config.memorySummaryTriggerCount = 3;
        config.memorySummaryBatchSize = 2;
        config.memorySummaryContextCount = 1;

        const auto makeMessage = [](const i32 id) -> insoulforge::json {
            insoulforge::json message;
            message["message_id"] = std::to_string(id);
            message["sender"] = {{"user_id", "11"}, {"name", "Alice"}};
            message["segments"] = {{{"type", "text"}, {"text", "message " + std::to_string(id)}}};
            message["assets"]["images"] = {{{"source", {{"url", "https://example.com/image.jpg"}}}}};
            return message;
        };

        {
            insoulforge::MessageList repeatedMessages(insoulforge::SessionId::group("101"), database, config);
            static_cast<void>(repeatedMessages.append(makeMessage(1)));
            const auto repeated = repeatedMessages.append(makeMessage(1));
            check(repeated.size() == 2 && repeated[0]["message_id"] == repeated[1]["message_id"],
              "append retains messages with the same ID", kTestName);
        }

        insoulforge::MessageList messages(insoulforge::SessionId::group("100"), database, config);
        const auto first = messages.append(makeMessage(1));
        check(!messages.createSummaryBatch(), "does not summarize below threshold", kTestName);
        static_cast<void>(messages.append(makeMessage(2)));
        static_cast<void>(messages.append(makeMessage(3)));
        const auto fourth = messages.append(makeMessage(4));
        const auto batch = messages.createSummaryBatch();

        check(first.size() == 1, "first snapshot stays immutable after later appends", kTestName);
        check(batch.has_value(), "reserves summary when message count exceeds threshold", kTestName);
        check(batch->messages.size() == 2, "summary batch has configured size", kTestName);
        check(batch->messages[0]["message_id"] == "1", "summary batch keeps chronological order", kTestName);
        check(batch->contextMessages.size() == 1, "summary batch includes configured context", kTestName);
        check(!messages.createSummaryBatch(), "does not create another summary while one is pending", kTestName);
        check(fourth.size() == 2, "snapshot retains configured recent window", kTestName);
        check(fourth[0]["message_id"] == "3", "snapshot starts at configured context limit", kTestName);
        check(fourth[1]["assets"]["images"][0]["source"]["url"] == "https://example.com/image.jpg",
          "complete image source remains available to tools", kTestName);
        check(insoulforge::ChatRecordStore::getChatRecords(insoulforge::SessionId::group("100")).empty(),
          "runtime append does not write database", kTestName);

        messages.finishSummaryBatch(batch->messages.size());
        check(messages.snapshot().size() == 2, "completed summary deletes only its oldest batch", kTestName);
        check(messages.snapshot()[0]["message_id"] == "3", "completed summary retains newer messages", kTestName);

        messages.flushToStorage();
        const auto restoredRecords = insoulforge::ChatRecordStore::getChatRecords(insoulforge::SessionId::group("100"));
        check(restoredRecords.size() == 2, "flush persists only retained messages", kTestName);
        insoulforge::MessageList restored(insoulforge::SessionId::group("100"), database, config);
        check(restored.snapshot() == fourth, "startup restoration rebuilds retained snapshot", kTestName);

        messages.clear();
        check(messages.fullSnapshot().empty(), "clear removes runtime messages", kTestName);
        check(insoulforge::ChatRecordStore::getChatRecords(insoulforge::SessionId::group("100")).empty(),
          "clear removes stored messages", kTestName);
        messages.flushToStorage();
        check(insoulforge::ChatRecordStore::getChatRecords(insoulforge::SessionId::group("100")).empty(),
          "flush does not resurrect cleared messages", kTestName);

        static_cast<void>(messages.append(makeMessage(5)));
        static_cast<void>(messages.append(makeMessage(6)));
        static_cast<void>(messages.append(makeMessage(7)));
        const auto pending = messages.createSummaryBatch();
        check(pending.has_value(), "reserves summary at exact threshold", kTestName);
        messages.clear();
        static_cast<void>(messages.append(makeMessage(8)));
        check(!messages.createSummaryBatch(), "clear does not release an active task", kTestName);
        messages.finishSummaryBatch(pending->messages.size());
        check(messages.fullSnapshot().empty(), "old completion deletes the current prefix even after manual clear",
          kTestName);

        static_cast<void>(messages.append(makeMessage(9)));
        static_cast<void>(messages.append(makeMessage(10)));
        static_cast<void>(messages.append(makeMessage(11)));
        check(messages.createSummaryBatch().has_value(), "starts a batch at threshold", kTestName);
        messages.finishSummaryBatch(0);
        check(messages.fullSnapshot().size() == 3, "failed task preserves messages", kTestName);
        const auto retried = messages.createSummaryBatch();
        check(retried.has_value(), "a later preparation check can retry a failed batch", kTestName);
        static_cast<void>(messages.append(makeMessage(12)));
        static_cast<void>(messages.append(makeMessage(13)));
        messages.finishSummaryBatch(retried->messages.size());
        check(messages.fullSnapshot().size() == 3, "success deletes only the reserved count", kTestName);
        check(messages.createSummaryBatch().has_value(), "completion does not reserve the next batch", kTestName);
        messages.flushToStorage();
        insoulforge::MessageList restarted(insoulforge::SessionId::group("100"), database, config);
        check(
          restarted.createSummaryBatch().has_value(), "restart does not restore in-memory execution state", kTestName);

        config.contextWindowLimit = originalContextLimit;
        config.memorySummaryTriggerCount = originalTriggerCount;
        config.memorySummaryBatchSize = originalBatchSize;
        config.memorySummaryContextCount = originalSummaryContextCount;
        database.close();
    }

    void testAsyncTaskSessionExclusivity() {
        constexpr std::string_view kTestName = "async task session exclusivity";
        auto &database = insoulforge::Database::instance();
        auto &config = insoulforge::Config::instance();
        auto &agent = insoulforge::AgentSystem::instance();
        auto &workflow = insoulforge::EventWorkflow::instance();
        database.close();
        check(!workflow.getSessionMessages(insoulforge::SessionId::group("555")),
          "getting the workflow does not restore sessions", kTestName);
        check(!workflow.initialize(database, config, agent), "uninitialized database returns an error", kTestName);
        check(database.initialize(":memory:").has_value(), "initializes database", kTestName);
        check(insoulforge::Config::instance().initialize("data/message-contract-test-config.json").has_value(),
          "initializes config", kTestName);


        check(agent.initialize(database, config.botName).has_value(), "initializes Agent", kTestName);
        check(sqlite3_exec(database.handle(), "DROP TABLE chat_records", nullptr, nullptr, nullptr) == SQLITE_OK,
          "simulates restore failure", kTestName);
        const auto failedRestore = workflow.initialize(database, config, agent);
        check(!failedRestore && !failedRestore.error().empty() &&
                !workflow.getSessionMessages(insoulforge::SessionId::group("555")),
          "restore failure returns an error without publishing sessions", kTestName);
        check(database.initialize(":memory:").has_value(), "recreates database after failure", kTestName);
        check(agent.initialize(database, config.botName).has_value(), "reinitializes Agent dependencies", kTestName);
        auto restoredMessage = insoulforge::MessageRecord::createAssistantRecord("test", 777, "restored");
        insoulforge::ChatRecordStore::addChatRecord(
          database, insoulforge::SessionId::group("555"), "assistant", insoulforge::dumpJson(restoredMessage));
        check(workflow.initialize(database, config, agent).has_value(), "initializes workflow", kTestName);
        const auto restored = workflow.getSessionMessages(insoulforge::SessionId::group("555"));
        restoredMessage["executor_processed"] = true;
        check(restored && restored->size() == 1 && restored->front() == restoredMessage,
          "explicit initialization restores persisted messages", kTestName);
        workflow.appendDeliveredAssistantMessage(insoulforge::SessionId::group("555"),
          insoulforge::MessageRecord::createAssistantRecord("test", 778, "new message"));
        check(workflow.initialize(database, config, agent).has_value() &&
                workflow.getSessionMessages(insoulforge::SessionId::group("555"))->size() == 2,
          "repeat initialization does not overwrite live messages", kTestName);
        const auto privateId = insoulforge::SessionId::privateChat(insoulforge::UserId{42});
        for (const auto id: {insoulforge::SessionId::group("555"), insoulforge::SessionId::group("556"), privateId}) {
            insoulforge::SessionStore::enableSession(id);
            insoulforge::SessionStore::setCrossSessionSharing(id, true);
        }
        workflow.appendDeliveredAssistantMessage(insoulforge::SessionId::group("556"),
          insoulforge::MessageRecord::createAssistantRecord("test", 779, "other group"));
        workflow.appendDeliveredAssistantMessage(
          privateId, insoulforge::MessageRecord::createAssistantRecord("test", 780, "private conversation"));
        const auto shared = insoulforge::SharedConversationContext::build(insoulforge::SessionId::group("555"), 1);
        const auto sharedGroup =
          std::ranges::find_if(shared, [](const auto &item) { return item["session"]["type"] == "group"; });
        const auto sharedPrivate =
          std::ranges::find_if(shared, [](const auto &item) { return item["session"]["type"] == "private"; });
        check(shared.size() == 2 && sharedGroup != shared.end() && sharedPrivate != shared.end() &&
                (*sharedGroup)["session"]["group_id"] == "556" && (*sharedGroup)["messages"].size() == 1 &&
                (*sharedPrivate)["session"]["user_id"] == "42",
          "context groups live group and private messages with explicit source identity", kTestName);
        insoulforge::SessionStore::setCrossSessionSharing(insoulforge::SessionId::group("555"), false);
        check(insoulforge::SharedConversationContext::build(insoulforge::SessionId::group("555"), 10).empty() &&
                shared.size() == 2,
          "opt-out stops new requests without mutating an existing snapshot", kTestName);
        auto &tasks = insoulforge::AsyncTaskManager::instance();
        const auto delayedResult = []() -> drogon::Task<insoulforge::AsyncTaskManager::Result> {
            co_await drogon::sleepCoro(drogon::app().getLoop(), 60.0);
            co_return insoulforge::AsyncTaskManager::Result{.content = "unused"};
        };
        const auto first = tasks.start(insoulforge::SessionId::group("100"), "测试任务", delayedResult);
        const auto busy = tasks.start(insoulforge::SessionId::group("100"), "重复任务", delayedResult);
        const auto otherSession = tasks.start(insoulforge::SessionId::group("200"), "独立任务", delayedResult);
        check(
          first.status == insoulforge::AsyncTaskManager::StartResult::Status::Started, "first task starts", kTestName);
        check(busy.status == insoulforge::AsyncTaskManager::StartResult::Status::Busy && busy.taskId == first.taskId,
          "same session returns active task", kTestName);
        check(otherSession.status == insoulforge::AsyncTaskManager::StartResult::Status::Started,
          "different session starts independently", kTestName);

        const auto messages =
          insoulforge::EventWorkflow::instance().getSessionMessages(insoulforge::SessionId::group("100"));
        check(messages && messages->size() == 1, "start writes one status record", kTestName);
        if (messages && !messages->empty()) {
            check(insoulforge::MessageRecord::isSystem((*messages)[0]), "status has system sender", kTestName);
            check(insoulforge::MessageRecord::projectForAgent((*messages)[0])["segments"][0]["text"]
                      .get<std::string>()
                      .find("已开始") != std::string::npos,
              "status is visible in model projection", kTestName);
        }

        tasks.stop();
        const auto stopped = tasks.start(insoulforge::SessionId::group("300"), "退出后任务", delayedResult);
        check(stopped.status == insoulforge::AsyncTaskManager::StartResult::Status::Stopping,
          "shutdown rejects new tasks", kTestName);
        const auto stoppedMessages =
          insoulforge::EventWorkflow::instance().getSessionMessages(insoulforge::SessionId::group("100"));
        check(stoppedMessages && stoppedMessages->size() == 2 &&
                insoulforge::MessageRecord::extractText(stoppedMessages->back()).find("中断") != std::string::npos,
          "shutdown records interruption", kTestName);
        database.close();
    }
} // namespace

auto main() -> int {
    testLogCredentialRedaction();
    testAdminRequestAccess();
    testConfigInitialization();
    testOneBotMessageFormatter();
    testNewWorkflowNormalizesOneBotEvent();
    testNewWorkflowNormalizesOneBotNotices();
    testSelfIdentityNormalization();
    testNewWorkflowDetectsCommands();
    testDefaultPrivateSessionState();
    testSessionProcessingCoalescing();
    testMessageRecordSemanticQueries();
    testNewWorkflowRouterHardRules();
    testJevUnconfiguredFallsBackToExistingBehavior();
    testClassifyJevChoice();
    testJevClientChoiceAndConfidenceParsing();
    testMessageRecordProjectionHidesImageSources();
    testAssistantStickerRecordKeepsOnlyName();
    testGeneratedImageRecordKeepsDescription();
    testSchemaMigration();
    testSessionIdentity();
    testSessionIdentityMigration();
    testSystemSenderMigration();
    testStringUserId();
    testTextUserIdMigration();
    testFileToolStore();
    testLuaToolExecutor();
    testLuaToolExamples();
    testToolRegistryReload();
    testFinalRoundToolPolicy();
    testIterationRequestMessages();
    testToolRegistryReturnsHandlerErrors();
    testCharacterImageStore();
    testHttpTraceImageRedaction();
    testCharacterImageToolRequiresUpload();
    testQzoneToolValidation();
    testBuiltinToolConfig();
    testMemoryMaintenanceStore();
    testScopedTransaction();
    testUserIdMigration();
    testGlobalPersonMemory();
    testPersonConsolidationStore();
    testSessionShortTermMemory();
    testRemovedShortTermLimit();
    testMemoryModelConfigMigration();
    testAffinitySwitch();
    testImageApiConfig();
    testConfigFacade();
    testExecutionConfig();
    testGroupCardSettings();
    testGroupAutoReply();
    testGroupCommandSettings();
    testCrossSessionSharing();
    testContextPromptMigration();
    testGroupAdditionalPrompt();
    testToolHistoryRecords();
    testImageDescriptionCacheStore();
    testImageGenerationResponse();
    testUsageSummaryUsesLatestRoleModel();
    {
        constexpr std::string_view kTestName = "model request stability stats and v27 migration";
        auto &db = insoulforge::Database::instance();
        check(db.initialize(":memory:").has_value(), "initializes stats database", kTestName);

        // 验证 v26 -> v27 迁移升级规范化旧角色名并保留统计表
        {
            insoulforge::Statement(db.handle(), "DROP TABLE llm_request_stats").execOrThrow();
            insoulforge::Statement(db.handle(),
              "INSERT INTO llm_usage (role, model, total_tokens) VALUES ('router', 'r-m', 10), ('jev', 'j-m', 5), "
              "('executorFallback', 'e-fb', 20)")
              .execOrThrow();
            insoulforge::Statement(db.handle(), "PRAGMA user_version = 26").execOrThrow();
            insoulforge::SchemaMigrator::migrate(db.handle());
            const insoulforge::Statement checkRoles(
              db.handle(), "SELECT COUNT(*) FROM llm_usage WHERE role IN ('router', 'jev', 'executorFallback')");
            const insoulforge::Statement checkMigrated(
              db.handle(), "SELECT COUNT(*) FROM llm_usage WHERE role IN ('routerLlm', 'routerJev', 'executor')");
            check(
              checkRoles.step() && checkRoles.getInt(0) == 0 && checkMigrated.step() && checkMigrated.getInt(0) == 3,
              "v27 migration normalizes historical usage role names", kTestName);
        }

        const auto oldTimestamp =
          std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
            .count() -
          90000;
        {
            const insoulforge::Statement insertOld(db.handle(),
              "INSERT INTO llm_request_stats (role, slot_index, succeeded, created_at) VALUES ('routerLlm', 0, 0, ?)");
            insertOld.bind(1, oldTimestamp);
            insertOld.execOrThrow();
        }
        insoulforge::ModelStatsStore::recordAttempt("routerLlm", 0, false);
        insoulforge::ModelStatsStore::recordAttempt("routerLlm", 0, true);
        insoulforge::ModelStatsStore::recordAttempt("routerLlm", 1, true);
        insoulforge::ModelStatsStore::recordAttempt("executor", 0, true);

        const insoulforge::AdminController controller;
        drogon::HttpResponsePtr response;
        const auto callback = [&response](const drogon::HttpResponsePtr &value) -> void { response = value; };
        drogon::sync_wait(controller.getLLMRequestStats(drogon::HttpRequest::newHttpRequest(), callback));
        const auto payload = insoulforge::parseJson(std::string(response->body()));
        const auto &slot0 = payload["stats"]["routerLlm"]["0"];
        check(slot0["totalRequests"] == 3 && slot0["totalFailures"] == 2 && slot0["last24hRequests"] == 2 &&
                slot0["last24hFailures"] == 1 && slot0["last24hSuccessRate"] == 50.0,
          "distinguishes 24h window from all-time totals", kTestName);
        check(
          payload["stats"]["routerLlm"]["1"]["totalRequests"] == 1, "records sibling slot independently", kTestName);

        auto badReq = drogon::HttpRequest::newHttpRequest();
        badReq->setParameter("slot", "0");
        drogon::sync_wait(controller.clearLLMRequestStats(badReq, callback));
        check(response->getStatusCode() == drogon::k400BadRequest, "rejects slot clear without role", kTestName);

        auto clearSlotReq = drogon::HttpRequest::newHttpRequest();
        clearSlotReq->setParameter("role", "routerLlm");
        clearSlotReq->setParameter("slot", "0");
        drogon::sync_wait(controller.clearLLMRequestStats(clearSlotReq, callback));
        check(response->getStatusCode() == drogon::k200OK, "clears single slot", kTestName);
        const auto afterSlotClear = insoulforge::ModelStatsStore::getAllStats();
        check(!afterSlotClear["routerLlm"].contains("0") && afterSlotClear["routerLlm"]["1"]["totalRequests"] == 1 &&
                afterSlotClear["executor"]["0"]["totalRequests"] == 1,
          "single slot clear preserves sibling slots and other roles", kTestName);

        auto clearRoleReq = drogon::HttpRequest::newHttpRequest();
        clearRoleReq->setParameter("role", "routerLlm");
        drogon::sync_wait(controller.clearLLMRequestStats(clearRoleReq, callback));
        const auto afterRoleClear = insoulforge::ModelStatsStore::getAllStats();
        check(!afterRoleClear.contains("routerLlm") && afterRoleClear["executor"]["0"]["totalRequests"] == 1,
          "role clear preserves other roles", kTestName);

        drogon::sync_wait(controller.clearLLMRequestStats(drogon::HttpRequest::newHttpRequest(), callback));
        check(insoulforge::ModelStatsStore::getAllStats().empty(), "global clear empties all stats", kTestName);
        db.close();
    }
    testMessageListSnapshotsAndPersistence();
    testAgentMessageSnapshotOwnership();
    testMessageSnapshotAtomicReplacement();
    testAsyncTaskSessionExclusivity();
    testStartupResults();
    if (failures == 0) {
        std::cout << "All message contract tests passed\n";
        return 0;
    }
    std::cerr << failures << " contract test(s) failed\n";
    return 1;
}
