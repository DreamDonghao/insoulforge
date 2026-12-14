/// @file MemoryMaintenanceTests.cpp
/// @brief 本地模型接口验证联合提取、旧记忆整理和事务提交边界。

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <functional>
#include <iostream>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>

#include <drogon/MultiPart.h>
#include <drogon/drogon.h>
#include <drogon/utils/Utilities.h>
#include <trantor/net/EventLoopThread.h>

#include <admin/http/AdminController.hpp>
#include <admin/http/PersonNameResolver.hpp>
#include <infrastructure/CommonUtil.hpp>
#include <infrastructure/SessionId.hpp>
#include <infrastructure/config/Config.hpp>
#include <infrastructure/http/HttpTrace.hpp>
#include <infrastructure/storage/Database.hpp>
#include <infrastructure/storage/Statement.hpp>
#include <infrastructure/tokenizer/TokenCounter.hpp>
#include <onebot/incoming/OneBotEventNormalizer.hpp>
#include <workflow/EventWorkflow.hpp>
#include <workflow/MessageList.hpp>
#include <workflow/agent/llm/prompts/PromptService.hpp>
#include <workflow/agent/memory/LongTermMemoryStore.hpp>
#include <workflow/agent/memory/MemoryStore.hpp>
#include <workflow/agent/memory/PersonMemoryStore.hpp>
#include <workflow/agent/memory/affinity/AffinityStore.hpp>
#include <workflow/agent/memory/maintenance/MemoryMaintenanceCoordinator.hpp>
#include <workflow/agent/memory/maintenance/MemoryMaintenanceService.hpp>
#include <workflow/agent/memory/maintenance/MemoryMaintenanceStore.hpp>
#include <workflow/agent/memory/maintenance/PersonMemoryConsolidator.hpp>
#include <workflow/agent/runtime/AgentSystem.hpp>
#include <workflow/agent/runtime/ExecutorAgent.hpp>
#include <workflow/agent/tools/ToolRegistry.hpp>
#include <workflow/agent/tools/ToolRuntime.hpp>
#include <workflow/agent/tools/plugins/InfoToolsPlugin.hpp>
#include <workflow/history/ChatRecordManager.hpp>
#include <workflow/message/MessageContentEnricher.hpp>
#include <workflow/message/MessageRecord.hpp>
#include <workflow/session/QQNameDirectory.hpp>
#include <workflow/session/SessionStore.hpp>

namespace {
    using namespace insoulforge;
    std::atomic<i32> favoriteRequests{0};
    std::atomic<i32> executorFallbackRequests{0};
    const std::string escapedSticker = "微笑\"\\与换行\n";

    struct PersonFixture {
        std::atomic<i32> requests{0};
        std::atomic_bool fail{true};
        std::atomic_bool injectNew{true};
        std::atomic_bool editRelationship{false};
        std::atomic_bool omitRelationship{false};
        std::atomic_bool delay{false};
        std::atomic<PersonMemoryConsolidator *> stopService{nullptr};
        std::atomic<LlmClient::MaintenanceRequestControl *> cancelRequest{nullptr};
    } personFixture;
    std::atomic<i32> thinkingRequests{0};
    const std::string thinkingQuestion = "已知 x + 2 = 5，求 x。\n查询结果：x 为实数。";

    auto testPersonConsolidation(const std::string &endpoint) -> drogon::Task<> {
        auto &db = Database::instance();
        db.close();
        const auto path = std::filesystem::temp_directory_path() /
                          ("insoulforge-person-stop-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db");
        if (!db.initialize(path.string())) {
            throw std::runtime_error("person test database initialization failed");
        }
        auto &config = Config::instance();
        if (config.memory.empty()) {
            config.memory.emplace_back();
        }
        config.memory[0].api.baseUrl = endpoint;
        config.memory[0].api.path = "/person-consolidation-fixture";
        config.memory[0].api.model = "fixture";
        MemoryMaintenanceStore::apply(db, insoulforge::SessionId::group("100"),
          {.personEntries = {{insoulforge::UserId{22}, "已有条目"}, {insoulforge::UserId{88001}, "喜欢摄影"},
             {insoulforge::UserId{88002}, "继续保留"}, {insoulforge::UserId{88003}, "请求失败"}},
            .affinity = {{insoulforge::UserId{22}, 3}}});
        std::tm local{};
        local.tm_year = 126;
        local.tm_mon = 9;
        local.tm_mday = 20;
        local.tm_hour = 3;
        local.tm_isdst = -1;
        const auto today = std::mktime(&local);
        PersonMemoryConsolidator service;
        co_await service.runDue(today);
        auto person = PersonMemoryStore::getPerson(insoulforge::UserId{88001});
        if (personFixture.requests != 4 || person["profile"] != json::array({"整理后的人物档案"}) ||
            person["relationship"] != json::array({"相处随意"}) || person["pending_entries"].size() != 1 ||
            person["pending_entries"][0]["content"] != "请求期间新增" ||
            PersonMemoryStore::getPerson(insoulforge::UserId{88002})["pending_entries"].size() != 1 ||
            PersonMemoryStore::getPerson(insoulforge::UserId{88003})["pending_entries"].size() != 1 ||
            PersonMemoryStore::dailyState().completedDay != "2026-10-20" ||
            PersonMemoryStore::getPerson(insoulforge::UserId{22})["affinity"] != 3) {
            throw std::runtime_error("daily consolidation lost entries, failed isolation, or changed affinity");
        }
        co_await service.runDue(today);
        if (personFixture.requests != 4) {
            throw std::runtime_error("completed daily run repeated");
        }
        personFixture.fail = false;
        ++local.tm_mday;
        const auto tomorrow = std::mktime(&local);
        PersonMemoryConsolidator restarted;
        co_await restarted.runDue(tomorrow);
        if (personFixture.requests != 7 || !PersonMemoryStore::pendingPeople().empty()) {
            throw std::runtime_error("next daily run did not consume remaining entries only");
        }
        ++local.tm_mday;
        co_await restarted.runDue(std::mktime(&local));
        if (personFixture.requests != 7) {
            throw std::runtime_error("empty daily run called model");
        }

        // 仅有旧档案也能进入第二阶段，且超限压缩只进行一次。
        const auto original = PersonMemoryStore::getPerson(UserId{88001});
        auto large = original;
        large["profile"] = json::array({std::string(8000, 'a')});
        if (!PersonMemoryStore::updatePerson(UserId{88001}, original, large)) {
            throw std::runtime_error("cannot prepare large profile");
        }
        config.personCompressionTriggerTokens = 200;
        config.personCompressionTargetTokens = 100;
        const auto beforeCompression = personFixture.requests.load();
        ++local.tm_mday;
        co_await restarted.runDue(std::mktime(&local));
        if (personFixture.requests != beforeCompression + 1 ||
            getInt(PersonMemoryStore::getPerson(UserId{88001}), "estimated_tokens") >= 200) {
            throw std::runtime_error("daily compression did not shrink existing profile");
        }
        config.personCompressionTriggerTokens = 0;
        // 相同内容不能作为有效压缩提交，过期快照不能覆盖修改。
        const auto snapshot = PersonMemoryStore::pendingSnapshot(UserId{88001}, true);
        const auto current = PersonMemoryStore::getPerson(UserId{88001});
        if (!snapshot || PersonMemoryStore::applyCompression(*snapshot, current)) {
            throw std::runtime_error("unchanged compression was accepted");
        }
        auto edited = current;
        edited["relationship"] = json::array({"并发编辑"});
        PersonMemoryStore::updatePerson(UserId{88001}, current, edited);
        bool conflict = false;
        try {
            (void) PersonMemoryStore::applyCompression(*snapshot, current);
        } catch (const PersonMemoryStore::ConsolidationConflict &) {
            conflict = true;
        }
        if (!conflict) {
            throw std::runtime_error("compression overwrote concurrent edit");
        }

        // 压缩等待期间追加的待整理条目必须完整保留。
        auto expanded = PersonMemoryStore::getPerson(UserId{88001});
        auto expandedReplacement = expanded;
        expandedReplacement["profile"] = json::array({std::string(8000, 'b')});
        PersonMemoryStore::updatePerson(UserId{88001}, expanded, expandedReplacement);
        const auto compressionSnapshot = PersonMemoryStore::pendingSnapshot(UserId{88001}, true);
        MemoryMaintenanceStore::apply(
          db, SessionId::group("100"), {.personEntries = {{UserId{88001}, "压缩请求期间新增的约定"}}});
        if (!compressionSnapshot || !PersonMemoryStore::applyCompression(*compressionSnapshot, current) ||
            PersonMemoryStore::getPerson(UserId{88001})["pending_entries"].size() != 1) {
            throw std::runtime_error("compression consumed new pending entry");
        }

        using Result = PersonMemoryConsolidator::Result;
        const auto beforeDirect = personFixture.requests.load();
        config.personCompressionTargetTokens = 10000;
        if (co_await restarted.runPerson(UserId{88001}, true) != Result::Unchanged ||
            personFixture.requests != beforeDirect + 2) {
            throw std::runtime_error("manual compression must consolidate pending then ignore automatic threshold");
        }
        config.personCompressionTargetTokens = 1500;

        const auto checkpoint = PersonMemoryStore::dailyState();
        const auto beforeManual = personFixture.requests.load();
        if (co_await restarted.runPerson(insoulforge::UserId{999999}) != Result::NoMemory ||
            co_await restarted.runPerson(insoulforge::UserId{88001}) != Result::Updated ||
            personFixture.requests != beforeManual + 1 ||
            PersonMemoryStore::dailyState().completedDay != checkpoint.completedDay ||
            PersonMemoryStore::dailyState().runningDay != checkpoint.runningDay) {
            throw std::runtime_error(
              "manual consolidation cannot reorganize existing memory or changes daily checkpoint");
        }
        personFixture.editRelationship = true;
        if (co_await restarted.runPerson(insoulforge::UserId{88001}) != Result::Conflict ||
            PersonMemoryStore::getPerson(insoulforge::UserId{88001})["relationship"] != json::array({"人工修改关系"})) {
            throw std::runtime_error("manual consolidation overwrote concurrent relationship edit");
        }
        personFixture.omitRelationship = true;
        const auto beforeInvalid = PersonMemoryStore::getPerson(insoulforge::UserId{88001});
        if (co_await restarted.runPerson(insoulforge::UserId{88001}) != Result::Failed ||
            PersonMemoryStore::getPerson(insoulforge::UserId{88001}) != beforeInvalid) {
            throw std::runtime_error("invalid model profile overwrote original data");
        }
        personFixture.delay = true;
        std::atomic_bool manualDone{false};
        Result manualResult = Result::Failed;
        const auto beforeBusy = personFixture.requests.load();
        drogon::async_run([&]() -> drogon::Task<> {
            manualResult = co_await restarted.runPerson(insoulforge::UserId{88001});
            manualDone = true;
        });
        while (personFixture.requests == beforeBusy) {
            co_await drogon::sleepCoro(drogon::app().getLoop(), 0.001);
        }
        const auto busy = co_await restarted.runPerson(insoulforge::UserId{88002});
        co_await restarted.runDue(today);
        while (!manualDone) {
            co_await drogon::sleepCoro(drogon::app().getLoop(), 0.001);
        }
        personFixture.delay = false;
        if (busy != Result::Busy || manualResult != Result::Updated || personFixture.requests != beforeBusy + 1) {
            throw std::runtime_error("manual and daily consolidation overlap");
        }
        const AdminController controller;
        drogon::HttpResponsePtr apiResponse;
        const auto callback = [&](const drogon::HttpResponsePtr &response) { apiResponse = response; };
        auto request = drogon::HttpRequest::newHttpRequest();
        co_await controller.consolidatePerson(request, callback, "");
        if (apiResponse->statusCode() != drogon::k400BadRequest) {
            throw std::runtime_error("manual API accepts empty user ID");
        }
        co_await controller.consolidatePerson(request, callback, "999999");
        if (apiResponse->statusCode() != drogon::k404NotFound) {
            throw std::runtime_error("manual API accepts absent person");
        }
        MemoryMaintenanceStore::apply(
          db, insoulforge::SessionId::group("100"), {.affinity = {{insoulforge::UserId{88005}, 1}}});
        const auto beforeEmpty = personFixture.requests.load();
        co_await controller.consolidatePerson(request, callback, "88005");
        if (apiResponse->statusCode() != drogon::k200OK || personFixture.requests != beforeEmpty) {
            throw std::runtime_error("empty manual API calls model");
        }
        co_await controller.consolidatePerson(request, callback, "88001");
        if (apiResponse->statusCode() != drogon::k200OK || personFixture.requests != beforeEmpty + 1) {
            throw std::runtime_error("manual API did not consolidate existing profile");
        }
        personFixture.fail = true;
        const auto beforeFailure = PersonMemoryStore::getPerson(insoulforge::UserId{88003});
        co_await controller.consolidatePerson(request, callback, "88003");
        if (apiResponse->statusCode() != drogon::k502BadGateway ||
            PersonMemoryStore::getPerson(insoulforge::UserId{88003}) != beforeFailure) {
            throw std::runtime_error("manual API failed to preserve original data on model failure");
        }
        personFixture.fail = false;
        MemoryMaintenanceStore::apply(
          db, insoulforge::SessionId::group("100"), {.personEntries = {{insoulforge::UserId{88004}, "退出期间保留"}}});
        ++local.tm_mday;
        const auto interruptedDay = std::mktime(&local);
        PersonMemoryConsolidator interrupted;
        const auto usageCount = [&db] {
            const Statement query(db.handle(), "SELECT COUNT(*) FROM llm_usage");
            return query.step() ? query.getInt(0) : -1;
        };
        const json durableMemory = {{"aliases", json::array()},
          {"conversation_summaries", {{{"start_time", "2026-10-28 10:00:00"}, {"end_time", "2026-10-28 10:10:00"},
                                       {"summary", "测试重启保留聊天摘要。"}}}}};
        MemoryMaintenanceStore::apply(db, insoulforge::SessionId::group("99999"), {.shortTerm = durableMemory.dump()});
        const auto beforeStop = usageCount();
        if (beforeStop == 0) {
            throw std::runtime_error("normal consolidation did not record usage");
        }
        personFixture.stopService = &interrupted;
        co_await interrupted.runDue(interruptedDay);
        if (db.handle() || !db.initialize(path.string()) || usageCount() != beforeStop) {
            throw std::runtime_error("late response wrote usage after service stop and database closure");
        }
        if (MemoryStore::conversationSummaries(MemoryStore::getShortTermMemory(
              insoulforge::SessionId::group("99999"))) != durableMemory["conversation_summaries"]) {
            throw std::runtime_error("database reopen lost conversation summaries");
        }
        if (PersonMemoryStore::getPerson(insoulforge::UserId{88004})["pending_entries"].empty() ||
            PersonMemoryStore::dailyState().runningDay != "2026-10-24") {
            throw std::runtime_error("stopped service committed late result or completed unfinished run");
        }
        PersonMemoryConsolidator resumed;
        co_await resumed.runDue(interruptedDay);
        if (!PersonMemoryStore::pendingPeople().empty() ||
            PersonMemoryStore::dailyState().completedDay != "2026-10-24") {
            throw std::runtime_error("unfinished daily run did not resume");
        }
        const auto afterResume = usageCount();
        auto control = std::make_shared<LlmClient::MaintenanceRequestControl>();
        personFixture.cancelRequest = control.get();
        const auto cancelled = co_await LlmClient::requestMaintenance(
          json::array({{{"role", "system"}, {"content", "fixture"}},
            {{"role", "user"},
              {"content",
                R"({"user_id":"88004","profile":[],"relationship":[],"recent_interactions":[],"pending_entries":[]})"}}}),
          std::nullopt, "memory", std::nullopt, control);
        const auto requestCount = personFixture.requests.load();
        const auto alreadyCancelled =
          co_await LlmClient::requestMaintenance(json::array(), std::nullopt, "memory", std::nullopt, control);
        if (cancelled || alreadyCancelled || personFixture.requests != requestCount || db.handle() ||
            !db.initialize(path.string()) || usageCount() != afterResume) {
            throw std::runtime_error("cancelled maintenance touched closed database or returned content");
        }
        db.close();
        if (!db.initialize(":memory:")) {
            throw std::runtime_error("could not restore test database");
        }
        MemoryMaintenanceStore::apply(
          db, insoulforge::SessionId::group("100"), {.affinity = {{insoulforge::UserId{22}, 3}}});
        std::filesystem::remove(path);
    }

    struct NameFixture {
        std::atomic<i32> active{0};
        std::atomic<i32> peak{0};
        std::mutex mutex;
        std::unordered_map<u64, i32> requests;
        auto count(const u64 user_id) -> i32 {
            std::lock_guard lock(mutex);
            return requests[user_id];
        }
    } nameFixture;

    auto waitFor(std::function<bool()> condition) -> drogon::Task<> {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (!condition()) {
            if (std::chrono::steady_clock::now() > deadline) {
                throw std::runtime_error("timed out waiting for nickname fixture");
            }
            co_await drogon::sleepCoro(drogon::app().getLoop(), 0.01);
        }
    }
    enum class Mode {
        StringIdentity,
        Success,
        ExtractFailure,
        ReconcileFailure,
        OutputEmbeddingFailure,
        ManyShortTerm,
        InvalidSessionMemory,
        EventOnly,
        AliasCorrection,
        EventRetired,
        LegacyForget,
        LegacyInjection,
        Empty,
        AffinityOnly,
        MemoryOnly,
        InvalidQq,
        DuplicateAffinity,
        MalformedDelta,
        ContextOnlyQq,
        DuplicateMemory,
        MissingSummary,
        Projection
    };

    auto sessionMemory(const bool legacy = false) -> json {
        json result = {{"aliases", {{{"user_id", "11"}, {"names", {"阿梨"}}}}}};
        if (legacy) {
            result["pending_entries"] = {"原记忆"};
        }
        return result;
    }

    auto storedSessionMemory(const SessionId sessionId) -> json {
        auto value = json::parse(MemoryStore::getShortTermMemory(sessionId));
        value.erase("conversation_summaries");
        return value;
    }

    void require(const bool condition, const char *message) {
        if (!condition) {
            throw std::runtime_error(message);
        }
    }

    auto testPersonNames(const std::string &endpoint, std::atomic<i32> &nameRequests) -> drogon::Task<> {
        auto &config = Config::instance();
        auto &database = Database::instance();
        config.oneBotTransport = "http";
        config.qqHttpHost = endpoint;
        for (u64 user_id = 91000; user_id < 91012; ++user_id) {
            AffinityStore::adjustAffinity(insoulforge::UserId{user_id}, 1);
        }
        const AdminController controller;
        drogon::HttpResponsePtr response;
        const auto callback = [&](const drogon::HttpResponsePtr &value) { response = value; };
        const auto started = std::chrono::steady_clock::now();
        co_await controller.getPeople(drogon::HttpRequest::newHttpRequest(), callback);
        const auto initialPeople = json::parse(response->body());
        require(!initialPeople.empty() && initialPeople[0]["name_pending"] == true &&
                  std::chrono::steady_clock::now() - started < std::chrono::milliseconds(100),
          "people list waited for slow nickname queries");
        co_await controller.getPeople(drogon::HttpRequest::newHttpRequest(), callback);
        co_await controller.getPerson(drogon::HttpRequest::newHttpRequest(), callback, "22");
        co_await waitFor([&initialPeople] {
            return std::ranges::all_of(initialPeople, [](const json &person) {
                return !PersonNameResolver::instance()
                          .lookup(insoulforge::UserId{person["user_id"].get<std::string>()})
                          .pending;
            });
        });
        require(nameFixture.peak == 4 && nameFixture.count(22) == 1 && nameFixture.count(91000) == 1 &&
                  nameFixture.count(91011) == 1,
          "nickname query concurrency limit or request deduplication failed");
        const auto queried = nameRequests.load();
        co_await controller.getPeople(drogon::HttpRequest::newHttpRequest(), callback);
        require(nameRequests.load() == queried, "people list repeated cached nickname queries");
        co_await controller.getPerson(drogon::HttpRequest::newHttpRequest(), callback, "22");
        require(json::parse(response->body())["name"] == "Fixture 22" && nameRequests.load() == queried,
          "person detail did not reuse resolved nickname");
        QQNameDirectory::setCustomName(insoulforge::UserId{22}, "自定义昵称");
        co_await controller.getPerson(drogon::HttpRequest::newHttpRequest(), callback, "22");
        require(json::parse(response->body())["name"] == "自定义昵称" && nameRequests.load() == queried,
          "custom nickname was overwritten or queried unnecessarily");
        MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("100"),
          {.affinity = {{insoulforge::UserId{991}, 1}, {insoulforge::UserId{992}, 2}}});
        for (const auto *user_id: {"991", "992"}) {
            co_await controller.getPerson(drogon::HttpRequest::newHttpRequest(), callback, user_id);
            const auto person = json::parse(response->body());
            require(person["name"] == "未知" && person.contains("affinity") && person.contains("pending_entries"),
              "failed or empty nickname hid person data");
        }
        co_await waitFor([] {
            return !PersonNameResolver::instance().lookup(insoulforge::UserId{991}).pending &&
                   !PersonNameResolver::instance().lookup(insoulforge::UserId{992}).pending;
        });
        const auto failedQueries = nameRequests.load();
        co_await controller.getPerson(drogon::HttpRequest::newHttpRequest(), callback, "991");
        require(nameRequests.load() == failedQueries && json::parse(response->body())["name_pending"] == false,
          "failed nickname query bypassed cooldown");
        require(PersonNameResolver::instance()
                  .lookup(insoulforge::UserId{991}, PersonNameResolver::Clock::now() + std::chrono::seconds(61))
                  .pending,
          "failed nickname query could not retry after cooldown");
        co_await waitFor([] { return !PersonNameResolver::instance().lookup(insoulforge::UserId{991}).pending; });
        require(nameRequests.load() == failedQueries + 1, "cooldown retry did not issue one request");
        require(PersonNameResolver::instance().lookup(insoulforge::UserId{995}).pending, "timeout test did not start");
        co_await waitFor([] { return !PersonNameResolver::instance().lookup(insoulforge::UserId{995}).pending; });
        require(QQNameDirectory::getName(insoulforge::UserId{995}) == "未知", "timed out nickname query updated cache");
        config.oneBotTransport = "websocket";
        MemoryMaintenanceStore::apply(
          database, insoulforge::SessionId::group("100"), {.affinity = {{insoulforge::UserId{993}, 1}}});
        co_await controller.getPerson(drogon::HttpRequest::newHttpRequest(), callback, "993");
        require(json::parse(response->body())["name"] == "未知", "disconnected OneBot broke person detail");
        co_await waitFor([] { return !PersonNameResolver::instance().lookup(insoulforge::UserId{993}).pending; });
        config.oneBotTransport = "http";
        require(
          PersonNameResolver::instance().lookup(insoulforge::UserId{996}).pending, "stop test did not queue nickname");
        co_await waitFor([] { return nameFixture.count(996) == 1; });
        require(PersonNameResolver::instance().lookup(insoulforge::UserId{997}).pending,
          "stop test did not queue next nickname");
        PersonNameResolver::instance().stop();
        co_await waitFor([] { return nameFixture.active == 0; });
        require(QQNameDirectory::getName(insoulforge::UserId{996}) == "未知" &&
                  QQNameDirectory::getName(insoulforge::UserId{997}) == "未知" &&
                  !PersonNameResolver::instance().lookup(insoulforge::UserId{998}).pending,
          "stopped resolver updated nickname cache or accepted new work");
    }

    auto voiceWav(const u32 samples = 80) -> std::string {
        std::string bytes = "RIFF";
        const auto write = [&](const u32 value, const size_t count) {
            for (size_t index = 0; index < count; ++index) {
                bytes.push_back(static_cast<char>((value >> (8 * index)) & 0xffU));
            }
        };
        write(36 + samples * 2, 4);
        bytes += "WAVEfmt ";
        write(16, 4);
        write(1, 2);
        write(1, 2);
        write(8000, 4);
        write(16000, 4);
        write(2, 2);
        write(16, 2);
        bytes += "data";
        write(samples * 2, 4);
        bytes.append(samples * 2, '\0');
        return bytes;
    }

    std::atomic<i32> voiceRequests{0};
    std::atomic<i32> asrRequests{0};

    auto testVoiceRecognition(const std::string endpoint) -> drogon::Task<> {
        auto &config = Config::instance();
        const auto originalQQ = config.getQQConfig();
        const auto originalASR = config.getLLMConfig("asr");
        require(originalASR.is_array() && !originalASR.empty() && originalASR[0]["apiKey"] == "" &&
                  originalASR[0]["timeoutSeconds"] == 90,
          "ASR must default to disabled");
        auto qq = originalQQ;
        qq["oneBotTransport"] = "http";
        qq["qqHttpHost"] = endpoint;
        require(config.saveQQConfig(qq).has_value(), "could not set ASR fixture OneBot endpoint");

        auto message = OneBotEventNormalizer::normalize(
          {{"post_type", "message"}, {"message_type", "private"}, {"user_id", 11}, {"message_id", 12},
            {"message",
              json::array({{{"type", "text"}, {"data", {{"text", "开头"}}}},
                {{"type", "record"}, {"data", {{"file", "fixture.amr"}, {"url", "https://voice.invalid/secret"}}}},
                {{"type", "at"}, {"data", {{"qq", "42"}}}}})}});
        require(message.has_value(), "could not normalize incoming voice event");
        const auto session = MessageRecord::getSessionId(*message);
        require(!MessageRecord::projectForAgent(*message)["segments"][1].contains("onebot_file"),
          "audio projection exposed the OneBot file identifier before enrichment");
        const auto skipped = co_await MessageContentEnricher::transcribeAudio(*message, session);
        require(skipped["segments"][1]["recognition_status"] == "skipped" && voiceRequests == 0 && asrRequests == 0 &&
                  !skipped["segments"][1].contains("onebot_file"),
          "disabled ASR requested or retained audio");

        auto asr = originalASR;
        asr[0]["apiKey"] = "fixture-asr-key";
        asr[0]["baseUrl"] = endpoint + "/fixture";
        asr[0]["path"] = "/asr";
        require(config.saveLLMConfig("asr", asr).has_value(), "could not save ASR fixture endpoint");
        const auto recognized = co_await MessageContentEnricher::transcribeAudio(*message, session);
        const auto &segments = recognized["segments"];
        require(
          segments.size() == 3 && segments[0]["text"] == "开头" && segments[2]["type"] == "at" &&
            segments[1] == json{{"type", "audio"}, {"recognition_status", "succeeded"}, {"transcript", "语音正文"}},
          "recognition changed segment order, lost the transcript or retained transport data");
        require(MessageRecord::projectForAgent(recognized)["segments"][1]["transcript"] == "语音正文" &&
                  MessageRecord::extractRecallText(recognized).find("语音正文") != std::string::npos,
          "recognized voice was missing from model projection or recall text");
        const auto trace = HttpTrace::instance().query(0, 8);
        require(std::ranges::any_of(trace,
                  [](const auto &entry) { return entry.url.ends_with("/get_record") && entry.duration.has_value(); }),
          "OneBot request duration was not traced");
        require(std::ranges::none_of(trace,
                  [](const auto &entry) {
                      return entry.responseBody.contains("UklGR") || entry.requestBody.contains("fixture-asr-key") ||
                             entry.requestBody.contains("voice.wav");
                  }),
          "debug trace retained WAV bytes or ASR request details");

        for (const auto *file: {"too-long.amr", "oversized.amr", "broken.amr", "empty.amr", "failure.amr"}) {
            (*message)["segments"][1]["onebot_file"] = file;
            const auto failed = co_await MessageContentEnricher::transcribeAudio(*message, session);
            require(failed["segments"][1] == json{{"type", "audio"}, {"recognition_status", "failed"}} &&
                      failed["segments"][0]["text"] == "开头" && failed["segments"][2]["type"] == "at",
              "ASR failure lost other message segments or retained transport data");
        }
        require(voiceRequests == 6 && asrRequests == 3, "invalid audio reached ASR or a request was retried");
        require(config.saveLLMConfig("asr", originalASR).has_value() && config.saveQQConfig(originalQQ).has_value(),
          "could not restore configuration after ASR fixture");
    }

    auto runTests(const std::string endpoint, std::atomic<Mode> &mode, std::atomic<i32> &requests,
      std::atomic<i32> &nameRequests, i32 &exitCode) -> drogon::Task<> {
        try {
            co_await testVoiceRecognition(endpoint);
            auto &database = Database::instance();
            auto &config = Config::instance();
            require(database.initialize(":memory:").has_value(), "database initialization failed");
            config.memory = {{.api = {.baseUrl = endpoint, .path = "/maintenance-fixture", .model = "fixture"}}};
            config.embedding = {};
            config.memorySummaryTriggerCount = 3;
            config.memorySummaryBatchSize = 2;
            config.memorySummaryContextCount = 1;
            const auto originalMemory = json{{"aliases", json::array()}, {"pending_entries", {"原记忆"}}}.dump();
            MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("100"),
              {.shortTerm = originalMemory, .affinity = {{insoulforge::UserId{22}, 1}}});
            MessageList list(insoulforge::SessionId::group("100"), database, config);
            for (i32 index = 0; index < 3; ++index) {
                std::ignore = list.append({{"message_id", std::to_string(index)},
                  {"sender", {{"user_id", index == 0 ? "11" : "22"}, {"name", "Alice"}}},
                  {"segments", {{{"type", "text"}, {"text", "我喜欢编程"}}}}});
            }
            const auto original = list.fullSnapshot();
            mode.store(Mode::StringIdentity);
            auto stringRecords = original;
            stringRecords[0]["sender"]["user_id"] = "user:alpha";
            stringRecords[1]["sender"]["user_id"] = "00123";
            stringRecords[2]["sender"]["user_id"] = "00123";
            const auto stringResult =
              co_await MemoryMaintenanceService::prepare(insoulforge::SessionId::group("100"), stringRecords, {});
            require(stringResult && stringResult->personEntries[0].userId == UserId{"user:alpha"} &&
                      stringResult->affinity[0].first == UserId{"00123"},
              "model extraction lost string identity");
            config.affinityEnabled = false;
            mode.store(Mode::Empty);
            const auto withoutScores =
              co_await MemoryMaintenanceService::prepare(insoulforge::SessionId::group("100"), original, json::array());
            require(withoutScores && withoutScores->affinity.empty(), "disabled extraction still requires scores");
            mode.store(Mode::MalformedDelta);
            const auto ignoredScores =
              co_await MemoryMaintenanceService::prepare(insoulforge::SessionId::group("100"), original, json::array());
            require(ignoredScores && !ignoredScores->personEntries.empty() && ignoredScores->affinity.empty(),
              "disabled extraction rejects or retains extra model scores");
            config.affinityEnabled = true;
            for (const auto failure:
              {Mode::ExtractFailure, Mode::MissingSummary, Mode::ReconcileFailure, Mode::InvalidQq,
                Mode::DuplicateAffinity, Mode::MalformedDelta, Mode::ContextOnlyQq, Mode::InvalidSessionMemory}) {
                mode.store(failure);
                const auto batch = list.createSummaryBatch();
                require(batch.has_value() && !list.createSummaryBatch(), "maintenance reservation failed");
                auto context = batch->contextMessages;
                context.push_back(
                  {{"sender", {{"user_id", "33"}}}, {"segments", {{{"type", "text"}, {"text", "context only"}}}}});
                const auto before = requests.load();
                const bool completed = co_await MemoryMaintenanceCoordinator::process(
                  database, insoulforge::SessionId::group("100"), batch->messages, std::move(context));
                require(
                  !completed && requests.load() - before ==
                                  (failure == Mode::ReconcileFailure || failure == Mode::InvalidSessionMemory ? 2 : 1),
                  "invalid extraction advanced or retried");
                list.finishSummaryBatch(0);
                require(list.fullSnapshot() == original &&
                          MemoryStore::getShortTermMemory(insoulforge::SessionId::group("100")) == originalMemory &&
                          AffinityStore::getAffinityMap()[insoulforge::UserId{22}] == 1 &&
                          PersonMemoryStore::getForSenders(original).empty(),
                  "failure committed partial memory or affinity");
            }

            config.embedding = {{.baseUrl = endpoint, .path = "/embedding-fixture", .model = "fixture"}};
            mode.store(Mode::Success);
            const auto embeddingBatch = list.createSummaryBatch();
            const bool embeddingCompleted = co_await MemoryMaintenanceCoordinator::process(database,
              insoulforge::SessionId::group("100"), embeddingBatch->messages, embeddingBatch->contextMessages);
            list.finishSummaryBatch(embeddingCompleted ? embeddingBatch->messages.size() : 0);
            require(!embeddingCompleted && list.fullSnapshot() == original &&
                      PersonMemoryStore::getForSenders(original).empty() &&
                      AffinityStore::getAffinityMap()[insoulforge::UserId{22}] == 1,
              "embedding failure committed partial extraction");
            config.embedding = {};

            mode.store(Mode::Success);
            const auto batch = list.createSummaryBatch();
            const auto before = requests.load();
            const bool completed = co_await MemoryMaintenanceCoordinator::process(
              database, insoulforge::SessionId::group("100"), batch->messages, batch->contextMessages);
            require(completed && requests.load() - before == 2, "extraction and affinity were not one shared call");
            list.finishSummaryBatch(batch->messages.size());
            const auto profiles = PersonMemoryStore::getForSenders(original);
            require(list.fullSnapshot().size() == 1 &&
                      storedSessionMemory(SessionId::group("100")) == sessionMemory(true) &&
                      AffinityStore::getAffinityMap()[insoulforge::UserId{22}] == 3 && profiles.size() == 1 &&
                      profiles[0]["user_id"] == "11" && profiles[0]["pending_entries"].size() == 1 &&
                      profiles[0]["profile"].empty() && profiles[0]["recent_interactions"].empty(),
              "success failed to atomically save independent people and preserve old reconciliation");

            mode.store(Mode::Empty);
            const auto emptyBefore = requests.load();
            require(co_await MemoryMaintenanceCoordinator::process(
                      database, insoulforge::SessionId::group("100"), original, json::array()),
              "empty results were treated as failure");
            require(requests.load() - emptyBefore == 1 &&
                      AffinityStore::getAffinityMap()[insoulforge::UserId{22}] == 3 &&
                      PersonMemoryStore::getForSenders(original) == profiles &&
                      storedSessionMemory(SessionId::group("100")) == sessionMemory(true),
              "empty person extraction skipped session summary or changed global state");

            const auto privateId = SessionId::privateChat(insoulforge::UserId{22});
            mode.store(Mode::AffinityOnly);
            require(co_await MemoryMaintenanceCoordinator::process(database, privateId, original, json::array()),
              "private affinity-only batch failed");
            require(AffinityStore::getAffinityMap()[insoulforge::UserId{22}] == 5 &&
                      PersonMemoryStore::getForSenders(original) == profiles,
              "private score did not update globally or created unwanted memory");
            mode.store(Mode::MemoryOnly);
            require(co_await MemoryMaintenanceCoordinator::process(database, privateId, original, json::array()),
              "private memory-only batch failed");
            const auto privateProfiles = PersonMemoryStore::getForSenders(original);
            require(AffinityStore::getAffinityMap()[insoulforge::UserId{22}] == 5 &&
                      privateProfiles[0]["pending_entries"].size() == 2 &&
                      privateProfiles[0]["pending_entries"][1]["source_session"] == privateId.toString(),
              "private entries were not globally shared or altered affinity");

            mode.store(Mode::EventOnly);
            const auto eventBefore = requests.load();
            require(co_await MemoryMaintenanceCoordinator::process(
                      database, insoulforge::SessionId::group("100"), original, json::array()),
              "empty event extraction failed");
            require(
              requests.load() - eventBefore == 1 && storedSessionMemory(SessionId::group("100")) == sessionMemory(true),
              "empty extraction still generated a session event summary");
            const auto summaryCount =
              MemoryStore::conversationSummaries(MemoryStore::getShortTermMemory(insoulforge::SessionId::group("100")))
                .size();
            require(summaryCount == 3 &&
                      MemoryStore::conversationSummaries(MemoryStore::getShortTermMemory(privateId)).size() == 2,
              "summary-only extraction or session isolation failed");
            config.conversationSummaryMaxCount = 2;
            config.conversationSummaryMaxChars = 5; // 只约束提示词，不截断模型返回的完整摘要。
            auto dated = original;
            dated[0]["time"] = "2026-10-28 10:00:00";
            dated[1]["time"] = "2026-10-28 10:01:00";
            dated[2]["time"] = "2026-10-28 10:02:00";
            require(co_await MemoryMaintenanceCoordinator::process(
                      database, insoulforge::SessionId::group("100"), dated, json::array()),
              "dated summary batch failed");
            const auto summaries =
              MemoryStore::conversationSummaries(MemoryStore::getShortTermMemory(insoulforge::SessionId::group("100")));
            require(summaries.size() == 2 && summaries.back()["start_time"] == dated[0]["time"] &&
                      summaries.back()["end_time"] == dated[2]["time"] &&
                      summaries.back()["summary"] == "讨论了编程爱好和近期安排。" &&
                      MemoryStore::pendingEntries(MemoryStore::getShortTermMemory(
                        insoulforge::SessionId::group("100"))) == std::vector<std::string>{"原记忆"},
              "summary timestamp, retention or legacy separation failed");
            config.conversationSummaryMaxCount = 10;
            config.conversationSummaryMaxChars = 100;
            mode.store(Mode::AliasCorrection);
            require(co_await MemoryMaintenanceCoordinator::process(
                      database, insoulforge::SessionId::group("100"), original, json::array()),
              "alias correction failed");
            require(json::parse(MemoryStore::getShortTermMemory(
                      insoulforge::SessionId::group("100")))["aliases"][0]["names"] == json::array({"摄影佬"}) &&
                      MemoryStore::pendingEntries(MemoryStore::getShortTermMemory(
                        insoulforge::SessionId::group("100"))) == std::vector<std::string>{"原记忆"},
              "alias correction lost deferred historical memory");

            mode.store(Mode::DuplicateMemory);
            const auto deduplicated =
              co_await MemoryMaintenanceService::prepare(insoulforge::SessionId::group("100"), original, json::array());
            require(deduplicated && deduplicated->personEntries.size() == 1, "duplicate memory was appended twice");

            mode.store(Mode::Projection);
            auto many = json::array({nullptr, "invalid"});
            for (i32 index = 0; index < 305; ++index) {
                many.push_back({{"message_id", std::to_string(index)},
                  {"sender", {{"user_id", "11"}, {"name", "Alice"}, {"card", "群名片"}}},
                  {"segments", {{{"type", "text"}, {"text", "引号\"与换行\n"}}}},
                  {"assets", {{"images", {{{"source", {{"url", "https://example.com/private.png"}}}}}}}},
                  {"memories", {"stale-recalled-memory"}}, {"tool_history", {{{"name", "hidden"}}}}});
            }
            const auto normalProjection = MessageRecord::projectForAgent(many[2], false, true);
            require(normalProjection["sender"].contains("card") && normalProjection.contains("memories"),
              "normal reply projection unexpectedly strips memory or card");
            const auto savedConfig = SessionStore::getSessionConfig(insoulforge::SessionId::group("100"));
            auto withCard = savedConfig;
            withCard.sendGroupCard = true;
            SessionStore::saveSessionConfig(insoulforge::SessionId::group("100"), withCard);
            auto context = json::array({many[2]});
            require((co_await MemoryMaintenanceService::prepare(
                       insoulforge::SessionId::group("100"), std::move(many), std::move(context)))
                      .has_value(),
              "joint extraction lost batch records or leaked media sources");
            SessionStore::saveSessionConfig(insoulforge::SessionId::group("100"), savedConfig);

            PromptService::initialize(database);
            auto &registry = ToolRegistry::instance();
            require(registry.registerPlugin("contract.context",
                      [](ToolRegistry &staged) {
                          staged.registerTool({.name = "contract_context",
                                                .description = "fixture",
                                                .handler = [](json, ToolCallContext ctx) -> drogon::Task<std::string> {
                                                    const auto &snapshot = ctx.messageSnapshot;
                                                    if (snapshot.size() != 14 || snapshot[0] != "legacy text" ||
                                                        snapshot[1]["segments"][0]["text"] != std::string(501, 'x') ||
                                                        !MessageRecord::findImageSource(snapshot.back(), 0)) {
                                                        throw std::runtime_error(
                                                          "tool lost the complete frozen snapshot");
                                                    }
                                                    co_return "source";
                                                }},
                            ToolCategory::INFORMATION);
                      }),
              "context fixture tool registration failed");
            config.oneBotTransport = "http";
            config.qqHttpHost = endpoint;
            ChatModelConfig primaryExecutor{
              .api = {.baseUrl = endpoint, .path = "/executor-fixture", .model = "fixture"}};
            ChatModelConfig fallbackExecutor = primaryExecutor;
            fallbackExecutor.api.path = "/executor-fallback-fixture";
            config.executor = {primaryExecutor, fallbackExecutor};
            config.execution.maxToolRounds.store(3);
            MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("100"),
              {.personEntries = {{insoulforge::UserId{99}, "older sender must not be loaded"}}});
            auto chat = json::array({"legacy text"});
            for (i32 index = 0; index < 13; ++index) {
                const json record = {{"time", "2026-10-20 12:00:00"},
                  {"sender", {{"user_id", index == 0 ? "99" : (index % 2 ? "11" : "22")}}},
                  {"memories", {{{"content", "legacy recalled fact"}, {"similarity", 0.8}}}},
                  {"segments",
                    {{{"type", "text"}, {"text", std::string(501, 'x')}}, {{"type", "image"}, {"image_index", 0}}}},
                  {"assets", {{"images", {{{"recognition_status", "succeeded"}, {"description", "fixture image"},
                                           {"source", {{"url", "https://example.com/private.png"}}}}}}}}};
                chat.push_back(record);
            }
            const ChatRecordManager records(privateId, std::move(chat));
            auto executorMemory = sessionMemory();
            executorMemory["conversation_summaries"] = {{{"start_time", "2026-10-19 10:00:00"},
              {"end_time", "2026-10-19 10:10:00"}, {"summary", "讨论了部署方式，等待后续验证。"}}};
            MemoryStore::updateShortTermMemory(privateId, executorMemory.dump());
            auto &agent = AgentSystem::instance();
            require(agent.initialize(database, config.botName).has_value() &&
                      EventWorkflow::instance().initialize(database, config, agent).has_value(),
              "send fixture workflow initialization failed");
            const auto requireFinished = [](const SessionId &sessionId) {
                const auto history = EventWorkflow::instance().getSessionMessages(sessionId);
                require(history && !history->empty() && history->back()["execution_status"] == "no_reply",
                  "executor context validation must reach finish_turn");
            };
            ToolRuntime::invalidateFavoriteEmojiCache();
            co_await ExecutorAgent::execute(records);
            requireFinished(privateId);
            const ChatRecordManager groupRecords(insoulforge::SessionId::group("100"), records.getRecords());
            require(favoriteRequests == 1, "favorites fetched once across executor rounds and fallback");
            require(executorFallbackRequests == 1, "executor used the fallback with the frozen message prefix");
            ToolRuntime::invalidateFavoriteEmojiCache();
            co_await ExecutorAgent::execute(
              groupRecords, RouterDecision{.reason = "group strategy", .tone = "serious", .maxLength = 123});
            requireFinished(groupRecords.getSessionId());
            require(favoriteRequests == 2, "next execute refreshes changed favorites");
            ToolRuntime::invalidateFavoriteEmojiCache();
            co_await ExecutorAgent::execute(
              groupRecords, RouterDecision{.reason = "用户@提及", .maxLength = std::nullopt, .isPriority = true});
            requireFinished(groupRecords.getSessionId());
            require(favoriteRequests == 3, "empty favorites fetched for next execute");
            ToolRuntime::invalidateFavoriteEmojiCache();
            config.affinityEnabled = false;
            co_await ExecutorAgent::execute(
              groupRecords, RouterDecision{.reason = "group strategy", .tone = "serious", .maxLength = 123});
            requireFinished(groupRecords.getSessionId());
            require(favoriteRequests == 4, "failed favorites request does not prevent execution");
            config.affinityEnabled = true;
            config.executor = {{.api = {.baseUrl = endpoint, .path = "/executor-send-fixture", .model = "fixture"}}};
            co_await ExecutorAgent::execute(records);
            const auto delivered = EventWorkflow::instance().getSessionMessages(privateId);
            require(delivered && !delivered->empty() &&
                      delivered->back()["tool_history"][0]["name"] == "contract_context" &&
                      !delivered->back().contains("execution_status"),
              "sent message must retain tool history without no_reply");
            config.executor = {{.api = {.baseUrl = endpoint, .path = "/executor-finish-fixture", .model = "fixture"}}};
            co_await ExecutorAgent::execute(records);
            const auto silent = EventWorkflow::instance().getSessionMessages(privateId);
            require(silent && silent->size() == delivered->size() + 1 &&
                      silent->back()["execution_status"] == "no_reply" &&
                      silent->back()["tool_history"].back()["name"] == "finish_turn",
              "Executor must record finish_turn exactly once with its tool history");
            registry.unregisterPlugin("contract.context");
            registry.unregisterPlugin("builtin.info");
            require(registry.registerPlugin(
                      "contract.thinking", [](ToolRegistry &staged) { InfoToolsPlugin{}.registerTools(staged); }),
              "thinking fixture tool registration failed");
            require(!registry.hasTool("list_stickers"), "removed sticker listing tool is not registered");
            config.executorThinking = {{.api = {.baseUrl = endpoint, .path = "/thinking-fixture", .model = "fixture"}}};
            for (const auto &args:
              {json::object(), json{{"question", ""}}, json{{"question", " \t\n"}}, json{{"question", 42}}}) {
                const auto error = co_await registry.executeTool("deep_think", args, {.sessionId = privateId});
                require(error.find("非空 question") != std::string::npos && thinkingRequests == 0,
                  "invalid thinking question reached the model");
            }
            const auto thought = co_await registry.executeTool("deep_think", {{"question", thinkingQuestion}},
              {.sessionId = privateId, .messageSnapshot = records.getRecords()});
            require(thought == "【深度思考结果】\nx = 3" && thinkingRequests == 1,
              "thinking request leaked context or lost the question");
            const auto reasoning =
              co_await registry.executeTool("deep_think", {{"question", "reasoning"}}, {.sessionId = privateId});
            require(reasoning == "【深度思考结果】\nreasoning answer", "thinking reasoning fallback changed");
            for (const auto &question: {"failure", "empty"}) {
                const auto error =
                  co_await registry.executeTool("deep_think", {{"question", question}}, {.sessionId = privateId});
                require(error == "深度思考暂时不可用，请直接根据已有信息回复", "thinking failure handling changed");
            }
            registry.unregisterPlugin("contract.thinking");
            auto transitional = sessionMemory();
            transitional["pending_entries"] = {"旧事件", "旧偏好一", "旧偏好二"};
            MemoryStore::updateShortTermMemory(insoulforge::SessionId::group("600"), transitional.dump());
            MemoryStore::updateShortTermMemory(insoulforge::SessionId::group("700"),
              json{{"aliases", json::array()}, {"pending_entries", {"小王喜欢摄影", "某人的职业尚未关联用户 ID"}}}
                .dump());
            const auto beforeLegacy = PersonMemoryStore::getForSenders(original);
            mode.store(Mode::LegacyForget);
            require(co_await MemoryMaintenanceCoordinator::process(
                      database, insoulforge::SessionId::group("600"), original, json::array()) &&
                      MemoryStore::pendingEntries(MemoryStore::getShortTermMemory(insoulforge::SessionId::group(
                        "600"))) == std::vector<std::string>({"旧事件", "旧偏好一", "旧偏好二"}),
              "unconfigured embedding consumed historical memory");
            const auto beforeMigration = MemoryStore::getShortTermMemory(insoulforge::SessionId::group("600"));
            config.embedding = {{.baseUrl = endpoint, .path = "/embedding-fixture", .model = "fixture"}};
            mode.store(Mode::OutputEmbeddingFailure);
            require(!(co_await MemoryMaintenanceCoordinator::process(
                      database, insoulforge::SessionId::group("600"), original, json::array())) &&
                      MemoryStore::getShortTermMemory(insoulforge::SessionId::group("600")) == beforeMigration &&
                      PersonMemoryStore::getForSenders(original) == beforeLegacy,
              "failed migration consumed historical contents or committed person entries");
            mode.store(Mode::LegacyForget);
            for (const auto id: {SessionId::group("600"), SessionId::group("700")}) {
                require(co_await MemoryMaintenanceCoordinator::process(database, id, original, json::array()),
                  "historical migration failed");
                require(MemoryStore::pendingEntries(MemoryStore::getShortTermMemory(id)).empty() &&
                          LongTermMemoryStore::countMemories(id) > 0,
                  "historical contents were not converted into long-term memory");
                const auto count = LongTermMemoryStore::countMemories(id);
                const auto before = requests.load();
                require(co_await MemoryMaintenanceCoordinator::process(database, id, original, json::array()) &&
                          LongTermMemoryStore::countMemories(id) == count && requests.load() - before == 1,
                  "historical migration ran more than once");
            }
            require(PersonMemoryStore::getForSenders(original) == beforeLegacy,
              "historical session migration changed global person memory");

            // Whole-set replacement: repeated recalls are deduplicated; only supplied old IDs disappear.
            MemoryMaintenanceStore::apply(database, insoulforge::SessionId::group("800"),
              {.longTerm = {{.content = "11: 喜欢旧语言", .embedding = {1.0F, 0.0F}},
                 {.content = "11: 使用 C++", .embedding = {1.0F, 0.0F}},
                 {.content = "不相关的旧记忆", .embedding = {0.0F, 1.0F}}}});
            const auto old = LongTermMemoryStore::listMemories(insoulforge::SessionId::group("800"), 10, 0);
            mode.store(Mode::MemoryOnly);
            require(co_await MemoryMaintenanceCoordinator::process(
                      database, insoulforge::SessionId::group("800"), original, json::array()),
              "long-term replacement failed");
            const auto replaced = LongTermMemoryStore::listMemories(insoulforge::SessionId::group("800"), 10, 0);
            require(replaced.size() == 4 && std::ranges::all_of(old,
                                              [&](const auto &entry) {
                                                  const bool retained = std::ranges::any_of(
                                                    replaced, [&](const auto &next) { return next.id == entry.id; });
                                                  return retained == (entry.content == "不相关的旧记忆");
                                              }),
              "recalled old IDs survived or unrelated memory was removed");
            const auto snapshot = MemoryStore::getShortTermMemory(insoulforge::SessionId::group("800"));
            for (const auto failure: {Mode::ReconcileFailure, Mode::InvalidSessionMemory, Mode::LegacyInjection,
                   Mode::OutputEmbeddingFailure}) {
                mode.store(failure);
                require(!(co_await MemoryMaintenanceCoordinator::process(
                          database, insoulforge::SessionId::group("800"), original, json::array())) &&
                          LongTermMemoryStore::listMemories(insoulforge::SessionId::group("800"), 10, 0).size() ==
                            replaced.size() &&
                          MemoryStore::getShortTermMemory(insoulforge::SessionId::group("800")) == snapshot,
                  "failed reconciliation deleted existing memory");
            }
            mode.store(Mode::ManyShortTerm);
            require(co_await MemoryMaintenanceCoordinator::process(
                      database, insoulforge::SessionId::group("500"), original, json::array()) &&
                      LongTermMemoryStore::countMemories(insoulforge::SessionId::group("500")) == 20,
              "long-term entries were truncated to a former short-term limit");
            co_await testPersonConsolidation(endpoint);
            co_await testPersonNames(endpoint, nameRequests);
            exitCode = 0;
            std::cout << "All memory maintenance tests passed\n";
        } catch (const std::exception &error) {
            std::cerr << error.what() << '\n';
        }
        drogon::app().quit();
    }
} // namespace

auto main() -> int {
    if (!insoulforge::initializeTokenCounter(TEST_TOKENIZER_DIRECTORY)) {
        return 1;
    }
    const auto configPath = std::filesystem::temp_directory_path() /
                            ("insoulforge-joint-memory-" +
                              std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    require(Config::instance().initialize(configPath.string()).has_value(), "test configuration initialization failed");
    std::atomic mode{Mode::Success};
    std::atomic<i32> requests{0};
    std::atomic<i32> nameRequests{0};
    i32 executorRequests = 0;
    json frozenUser;
    json frozenStickers;
    json fallbackMessages;
    drogon::app().setLogLevel(trantor::Logger::kWarn).addListener("127.0.0.1", 0);
    drogon::app().registerHandler("/get_record",
      [](const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          ++voiceRequests;
          const auto body = json::parse(request->body());
          const auto file = getStr(body, "file");
          const auto response = drogon::HttpResponse::newHttpResponse();
          if (getStr(body, "out_format") != "wav" || !file.ends_with(".amr")) {
              response->setStatusCode(drogon::k400BadRequest);
          } else {
              const auto wav = file == "too-long.amr"    ? voiceWav(8000 * 120 + 1)
                               : file == "oversized.amr" ? std::string(8 * 1024 * 1024 + 1, 'x')
                                                         : voiceWav();
              const auto encoded = file == "broken.amr" ? std::string("bad!") : drogon::utils::base64Encode(wav);
              response->setBody(json{{"status", "ok"}, {"data", {{"base64", encoded}}}}.dump());
          }
          callback(response);
      },
      {drogon::Post});
    drogon::app().registerHandler("/fixture/asr",
      [](const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          const auto call = ++asrRequests;
          const auto response = drogon::HttpResponse::newHttpResponse();
          drogon::MultiPartParser parser;
          if (request->getHeader("authorization") != "Bearer fixture-asr-key" || parser.parse(request) != 0 ||
              parser.getFiles().size() != 1 || parser.getFiles().front().getItemName() != "file" ||
              parser.getFiles().front().fileContent() != voiceWav()) {
              response->setStatusCode(drogon::k400BadRequest);
          } else if (call == 3) {
              response->setStatusCode(drogon::k503ServiceUnavailable);
          } else {
              response->setBody(json{{"text", call == 1 ? " 语音正文 " : "  "}}.dump());
          }
          callback(response);
      },
      {drogon::Post});
    drogon::app().registerHandler("/thinking-fixture",
      [](const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          ++thinkingRequests;
          const auto body = json::parse(request->body());
          const auto &messages = body["messages"];
          const auto question = messages.back().value("content", "");
          const bool valid =
            messages.size() == 2 && messages[0]["role"] == "system" && messages[1]["role"] == "user" &&
            messages[0]["content"].get<std::string>().find(question) == std::string::npos &&
            (question == thinkingQuestion || question == "reasoning" || question == "failure" || question == "empty");
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          if (!valid || question == "failure") {
              response->setStatusCode(drogon::k400BadRequest);
          } else {
              json message = {{"role", "assistant"}, {"content", question == "empty" ? "" : "x = 3"}};
              if (question == "reasoning") {
                  message["content"] = nullptr;
                  message["reasoning_content"] = "reasoning answer";
              }
              response->setBody(json{{"choices", {{{"message", std::move(message)}}}}}.dump());
          }
          callback(response);
      },
      {drogon::Post});
    drogon::app().registerHandler("/person-consolidation-fixture",
      [](const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          ++personFixture.requests;
          const auto body = json::parse(request->body());
          const auto profile = json::parse(body["messages"][1]["content"].get<std::string>());
          const auto user_id = profile["user_id"].get<std::string>();
          const auto prompt = body["messages"][0]["content"].get<std::string>();
          if (prompt.find("人物记忆压缩器") != std::string::npos && personFixture.requests > 0 &&
              Config::instance().personCompressionTargetTokens == 10000 && prompt.find("100.0%") == std::string::npos) {
              throw std::runtime_error("manual compression ratio was not capped at 100 percent");
          }

          if (!profile.contains("relationship") || profile.contains("stable_memory")) {
              throw std::runtime_error("consolidation receives obsolete person schema");
          }
          if (user_id == "88001" && personFixture.injectNew.exchange(false)) {
              MemoryMaintenanceStore::apply(Database::instance(), insoulforge::SessionId::group("200"),
                {.personEntries = {{insoulforge::UserId{88001}, "请求期间新增"}}});
          }
          if (personFixture.editRelationship.exchange(false)) {
              const auto original = PersonMemoryStore::getPerson(insoulforge::UserId{user_id});
              auto edited = original;
              edited["relationship"] = {"人工修改关系"};
              PersonMemoryStore::updatePerson(insoulforge::UserId{user_id}, original, edited);
          }
          if (auto *service = personFixture.stopService.exchange(nullptr)) {
              service->stop();
              Database::instance().close();
          }
          if (auto *control = personFixture.cancelRequest.exchange(nullptr)) {
              control->cancel();
              Database::instance().close();
          }
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          if (user_id == "88003" && personFixture.fail) {
              response->setStatusCode(drogon::k400BadRequest);
              response->setBody("{}");
          } else {
              const auto content =
                personFixture.omitRelationship.exchange(false) ? R"({"profile":[],"recent_interactions":[]})"
                : user_id == "88002" && personFixture.fail
                  ? R"({"profile":"invalid"})"
                  : R"({"profile":["整理后的人物档案"],"relationship":["相处随意"],"recent_interactions":["待跟进的近期事项"]})";
              response->setBody(json{{"choices", {{{"message", {{"content", content}}}}}},
                {"usage", {{"prompt_tokens", 10}, {"completion_tokens", 5}, {"total_tokens", 15}}}}
                  .dump());
          }
          if (personFixture.delay) {
              drogon::app().getLoop()->runAfter(
                0.05, [callback = std::move(callback), response] { callback(response); });
          } else {
              callback(response);
          }
      },
      {drogon::Post});
    drogon::app().registerHandler("/get_stranger_info",
      [&nameRequests](
        const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          ++nameRequests;
          const auto user_id = json::parse(request->body())["user_id"].get<u64>();
          {
              std::lock_guard lock(nameFixture.mutex);
              ++nameFixture.requests[user_id];
          }
          const auto active = ++nameFixture.active;
          nameFixture.peak.store(std::max(nameFixture.peak.load(), active));
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          response->setBody(user_id == 991
                              ? json{{"status", "failed"}, {"retcode", 1}}.dump()
                              : json{{"status", "ok"},
                                  {"data", {{"nickname", user_id == 992 ? "" : "Fixture " + std::to_string(user_id)}}}}
                                  .dump());
          drogon::app().getLoop()->runAfter(user_id == 995 ? 5.5 : 0.1, [callback = std::move(callback), response] {
              --nameFixture.active;
              callback(response);
          });
      },
      {drogon::Post});
    drogon::app().registerHandler("/embedding-fixture",
      [&mode](const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          auto reply = drogon::HttpResponse::newHttpResponse();
          reply->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          const auto input = json::parse(request->body())["input"][0].get<std::string>();
          const bool failed = mode.load() == Mode::Success || input == "prepared embedding failure";
          reply->setBody(failed ? R"({"data":[]})" : R"({"data":[{"embedding":[1.0,0.0]}]})");
          callback(reply);
      },
      {drogon::Post});
    drogon::app().registerHandler("/maintenance-fixture",
      [&mode, &requests](
        const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          ++requests;
          const auto body = json::parse(request->body());
          const auto prompt = body["messages"][0]["content"].get<std::string>();
          const bool extraction = prompt.find("人物记忆提取器") != std::string::npos;
          const auto current = mode.load();
          const auto &config = Config::instance();
          const bool validLimits =
            extraction
              ? prompt.contains(std::format("不能为空，最多 {} 字", config.conversationSummaryMaxChars.load())) &&
                  prompt.contains(std::format("每条记忆最多 {} 字", config.personMemoryEntryMaxChars.load()))
              : prompt.contains(std::format("longTerm 每条最多 {} 字", config.longTermMemoryEntryMaxChars.load()));
          if (!validLimits) {
              auto reply = drogon::HttpResponse::newHttpResponse();
              reply->setStatusCode(drogon::k400BadRequest);
              callback(reply);
              return;
          }
          if (extraction) {
              const auto exampleHeading = prompt.find("### 完整示例\n\n");
              const auto exampleStart = exampleHeading + std::string("### 完整示例\n\n").size();
              const auto exampleEnd = prompt.find("\n\n示例只说明格式", exampleStart);
              json example;
              const bool validOutputFormat =
                exampleHeading != std::string::npos && exampleEnd != std::string::npos &&
                tryParseJson(prompt.substr(exampleStart, exampleEnd - exampleStart), example) && example.is_object() &&
                example.size() == (config.affinityEnabled ? 3 : 2) &&
                atOrNull(example, "conversation_summary").is_string() && atOrNull(example, "memories").is_array() &&
                example["memories"][0]["user_id"].is_string() && example["memories"][0]["entries"].is_array() &&
                prompt.contains("只返回一个合法的 JSON 对象") &&
                prompt.contains(config.affinityEnabled ? "以上三个字段都必须提供" : "以上两个字段都必须提供") &&
                prompt.contains("非空字符串数组") &&
                (config.affinityEnabled
                    ? atOrNull(example, "affinity_changes").is_array() && prompt.contains("-5 到 5 的非零整数")
                    : !prompt.contains("affinity_changes"));
              if (!validOutputFormat) {
                  auto reply = drogon::HttpResponse::newHttpResponse();
                  reply->setStatusCode(drogon::k400BadRequest);
                  callback(reply);
                  return;
              }
          }
          if (current == Mode::Projection && extraction) {
              const auto input = body["messages"][1]["content"].get<std::string>();
              const std::string heading = extraction ? "=== 待提取消息 ===\n" : "=== 待总结消息 ===\n";
              const std::string contextHeading = "\n=== 补充上下文（不得提取） ===\n";
              const auto begin = input.find(heading) + heading.size();
              const auto end = input.find(contextHeading, begin);
              const auto records = json::parse(input.substr(begin, end - begin));
              const auto contextBegin = end + contextHeading.size();
              const auto contextEnd = input.find(extraction ? "\n\n请输出" : "\n=== 新提取的记忆", contextBegin);
              const auto context = json::parse(input.substr(contextBegin, contextEnd - contextBegin));
              const auto validRecord = [](const json &record) {
                  return !record.contains("assets") && !record.contains("tool_history") &&
                         !record.contains("memories") && !record["sender"].contains("card") &&
                         record["sender"]["name"] == "Alice" && record["segments"][0]["text"] == "引号\"与换行\n";
              };
              if (records.size() != 305 || records[304]["message_id"] != "304" ||
                  !std::ranges::all_of(records, validRecord) || context.size() != 1 || !validRecord(context[0]) ||
                  prompt.find(extraction ? "昵称、群名片和 @ 名称只用于识别人" : "身份元数据只用于识别人") ==
                    std::string::npos ||
                  prompt.find(extraction ? "只有聊天正文明确说明称呼时才记录"
                                         : "只有聊天正文明确表达称呼约定时才记录别称") == std::string::npos ||
                  (extraction &&
                    (prompt.find("## 信息来源") == std::string::npos ||
                      prompt.find("机器人名称：" + json(Config::instance().botName).dump()) == std::string::npos))) {
                  auto reply = drogon::HttpResponse::newHttpResponse();
                  reply->setStatusCode(drogon::k400BadRequest);
                  callback(reply);
                  return;
              }
          }
          std::string output;
          if ((extraction && current == Mode::ExtractFailure) || (!extraction && current == Mode::ReconcileFailure)) {
              output = "invalid result";
          } else if (!extraction) {
              const auto input = json::parse(body["messages"][1]["content"].get<std::string>());
              auto aliases = input["aliases"];
              if (current == Mode::Success) {
                  aliases = sessionMemory()["aliases"];
              }
              if (current == Mode::AliasCorrection) {
                  aliases = {{{"user_id", "11"}, {"names", {"摄影佬"}}}};
              }
              auto entries = json::array();
              if (prompt.find("向量服务未配置") == std::string::npos) {
                  for (const auto *key: {"pending_entries", "recalled_memories"}) {
                      for (const auto &entry: input[key]) {
                          entries.push_back(entry);
                      }
                  }
              }
              if (current == Mode::InvalidSessionMemory) {
                  aliases = "invalid";
              }
              if (current == Mode::LegacyInjection) {
                  entries = {42};
              }
              if (current == Mode::OutputEmbeddingFailure) {
                  entries = {"prepared embedding failure"};
              }
              if (current == Mode::ManyShortTerm) {
                  entries = json::array();
                  for (int i = 0; i < 20; ++i) {
                      entries.push_back("entry " + std::to_string(i));
                  }
              }
              output = json{{"aliases", std::move(aliases)}, {"longTerm", std::move(entries)}}.dump();
          } else {
              json extracted = {{"memories", json::array()}, {"affinity_changes", json::array()},
                {"conversation_summary", "讨论了编程爱好和近期安排。"}};
              if (current == Mode::MissingSummary) {
                  extracted.erase("conversation_summary");
              }
              if (!Config::instance().affinityEnabled &&
                  (prompt.contains("好感度") || prompt.contains("affinity_changes"))) {
                  auto reply = drogon::HttpResponse::newHttpResponse();
                  reply->setStatusCode(drogon::k400BadRequest);
                  callback(reply);
                  return;
              }
              if (current != Mode::Empty && current != Mode::Projection && current != Mode::AffinityOnly &&
                  current != Mode::EventOnly && current != Mode::EventRetired && current != Mode::LegacyForget) {
                  extracted["memories"].push_back({{"user_id", "11"}, {"entries", {"喜欢编程"}}});
              }
              if (current != Mode::Empty && current != Mode::Projection && current != Mode::MemoryOnly &&
                  current != Mode::DuplicateMemory && current != Mode::EventOnly && current != Mode::AliasCorrection &&
                  current != Mode::EventRetired && current != Mode::LegacyForget && current != Mode::LegacyInjection) {
                  extracted["affinity_changes"].push_back({{"user_id", "22"}, {"delta", 2}});
              }
              if (current == Mode::StringIdentity) {
                  extracted["memories"][0]["user_id"] = "user:alpha";
                  extracted["affinity_changes"][0]["user_id"] = "00123";
              }
              if (current == Mode::AliasCorrection) {
                  extracted["memories"][0]["entries"] = {"以后只叫我摄影佬"};
              }
              if (current == Mode::InvalidQq) {
                  extracted["memories"][0]["user_id"] = "self";
              }
              if (current == Mode::ContextOnlyQq) {
                  extracted["memories"][0]["user_id"] = "33";
              }
              if (current == Mode::MalformedDelta) {
                  extracted["affinity_changes"][0]["delta"] = "2";
              }
              if (current == Mode::DuplicateAffinity) {
                  extracted["affinity_changes"].push_back(extracted["affinity_changes"][0]);
              }
              if (current == Mode::DuplicateMemory) {
                  extracted["memories"].push_back(extracted["memories"][0]);
              }
              if (!Config::instance().affinityEnabled && current == Mode::Empty) {
                  extracted.erase("affinity_changes");
              }
              output = extracted.dump();
          }
          const json response = {{"choices", {{{"message", {{"content", output}}}}}}};
          auto reply = drogon::HttpResponse::newHttpResponse();
          reply->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          reply->setBody(response.dump());
          callback(reply);
      },
      {drogon::Post});
    drogon::app().registerHandler("/fetch_custom_face_detail",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          const auto count = ++favoriteRequests;
          const auto names = count == 1   ? json::array({json{{"desc", escapedSticker}}})
                             : count == 2 ? json::array({json{{"desc", "renamed"}}})
                                          : json::array();
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          response->setBody(json{{"status", count == 4 ? "failed" : "ok"}, {"data", names}}.dump());
          callback(response);
      },
      {drogon::Post});
    drogon::app().registerHandler("/send_private_msg",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setBody(R"({"status":"ok","retcode":0,"data":{"message_id":123456}})");
          callback(response);
      },
      {drogon::Post});
    drogon::app().registerHandler("/executor-send-fixture",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setBody(
            R"({"choices":[{"message":{"role":"assistant","tool_calls":[{"id":"context","type":"function","function":{"name":"contract_context","arguments":"{}"}},{"id":"send","type":"function","function":{"name":"send_message_and_finish","arguments":"{\"content\":\"已发送测试\"}"}}]}}]})");
          callback(response);
      },
      {drogon::Post});
    drogon::app().registerHandler("/executor-finish-fixture",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setBody(
            R"({"choices":[{"message":{"role":"assistant","tool_calls":[{"id":"finish","type":"function","function":{"name":"finish_turn","arguments":"{}"}}]}}]})");
          callback(response);
      },
      {drogon::Post});
    drogon::app().registerHandler("/executor-fixture",
      [&executorRequests, &frozenUser, &frozenStickers, &fallbackMessages](
        const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          ++executorRequests;
          const auto body = json::parse(request->body());
          const auto &messages = body["messages"];
          const auto context = json::parse(messages[1]["content"].get<std::string>());
          const auto stickers = json::parse(messages[0]["content"].get<std::string>().substr(
            messages[0]["content"].get<std::string>().rfind("\n") + 1));
          const auto expectedNames = executorRequests <= 2   ? json::array({escapedSticker})
                                     : executorRequests == 3 ? json::array({"renamed"})
                                                             : json::array();
          const bool validStickers = messages[0]["role"] == "system" && messages[1]["role"] == "user" &&
                                     stickers == json{{"available_stickers", expectedNames}};
          std::vector<std::string> keys;
          for (const auto &[key, value]: context.items()) {
              keys.push_back(key);
          }
          const auto &session = context.at("current_session");
          const bool isPrivate = session["type"] == "private";
          const auto &currentDate = context.at("current_date");
          const auto now = std::chrono::system_clock::now();
          const auto matchesLocalDate = [&currentDate](const std::chrono::system_clock::time_point time) {
              const auto local = localTime(std::chrono::system_clock::to_time_t(time));
              constexpr auto weekdays =
                std::array{"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
              return currentDate.at("date") ==
                       std::format("{:04}-{:02}-{:02}", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday) &&
                     currentDate.at("weekday") == weekdays[local.tm_wday];
          };
          bool validDate =
            !currentDate.contains("time") && (matchesLocalDate(now) || matchesLocalDate(now - std::chrono::minutes{1}));
          const auto &lunar = currentDate.at("lunar");
          validDate = validDate && lunar.at("year").is_number_integer() && lunar.at("month").is_number_integer() &&
                      lunar.at("day").is_number_integer() && lunar.at("is_leap_month").is_boolean() &&
                      !lunar.contains("hour_ganzhi") && !lunar.contains("double_hour");
          for (const auto key: {"zodiac", "year_ganzhi", "month_ganzhi", "day_ganzhi", "moon_phase"}) {
              validDate = validDate && !lunar.at(key).get<std::string>().empty();
          }
          std::vector<std::string> expected = {"current_session", "current_date", "session_memory",
            "conversation_summaries", "earlier_messages", "person_memories", "shared_conversations", "recent_messages",
            "new_messages", "sent_messages"};
          if (!isPrivate) {
              expected.push_back("response_requirements");
          }
          expected.push_back("execution_state");
          const auto state = context;
          bool valid = validStickers && validDate && !session.contains("current_date") && keys == expected &&
                       messages[0]["role"] == "system" &&
                       state["execution_state"]["current_round"] == (isPrivate ? executorRequests : 1) &&
                       context["person_memories"].size() == 1 && context["person_memories"][0]["user_id"] == "11" &&
                       context["person_memories"][0]["pending_entries"].size() == 3 &&
                       context["shared_conversations"].empty() && !context.contains("activities");
          valid =
            valid && (isPrivate ? context["conversation_summaries"].size() == 1 &&
                                    context["conversation_summaries"][0]["summary"] == "讨论了部署方式，等待后续验证。"
                                : !context["conversation_summaries"].empty());
          auto expectedSessionMemory = sessionMemory();
          if (!isPrivate) {
              expectedSessionMemory["aliases"][0]["names"] = json::array({"摄影佬"});
          }
          valid = valid && context["session_memory"] == expectedSessionMemory &&
                  (isPrivate ? context["current_session"]["user_id"] == "22"
                             : context["current_session"]["group_id"] == "100") &&
                  context["earlier_messages"].size() == 2 && context["earlier_messages"][0] == "legacy text" &&
                  context["earlier_messages"][1]["segments"][0]["text"] == std::string(500, 'x') + "…" &&
                  context["recent_messages"].size() == 12 &&
                  context["recent_messages"][0]["segments"][0]["text"] == std::string(501, 'x');
          for (const auto key: {"earlier_messages", "recent_messages"}) {
              for (const auto &record: context[key]) {
                  if (record.is_string()) {
                      continue;
                  }
                  valid = valid && !record.contains("memories") &&
                          record["recalled_memories"] == json::array({"legacy recalled fact"}) &&
                          record["time"] == "2026-10-20 12:00:00" && !record.contains("assets") &&
                          !record.dump().contains("https://example.com/private.png") &&
                          record["segments"][1]["description"] == "fixture image";
                  if (!Config::instance().affinityEnabled) {
                      valid = valid && !record["sender"].contains("affinity");
                  } else if (record["sender"]["user_id"] == "22") {
                      valid = valid && record["sender"]["affinity"] == 5;
                  }
              }
          }
          for (const auto &entry: context["person_memories"][0]["pending_entries"]) {
              valid = valid && entry.contains("created_at") && !entry.contains("time") &&
                      !entry["created_at"].get<std::string>().empty();
          }
          const auto systemPrompt = messages[0]["content"].get<std::string>();
          valid = valid && systemPrompt.contains("new_messages 是我收到、还没纳入任何一轮回复生成的消息") &&
                  systemPrompt.contains("sent_messages 是我在最近一条收到的消息之后发出的消息") &&
                  systemPrompt.contains("reply_to 指向被引用消息的 message_id") &&
                  !systemPrompt.contains("bot_silence");
          if (!Config::instance().affinityEnabled) {
              valid = valid && !systemPrompt.contains("affinity") && !systemPrompt.contains("好感度");
          }
          const auto formatBegin = systemPrompt.find("## 聊天记录格式说明");
          const auto exampleBegin = systemPrompt.find("```json\n", formatBegin) + std::string("```json\n").size();
          const auto exampleEnd = systemPrompt.find("\n```", exampleBegin);
          const auto example = json::parse(systemPrompt.substr(exampleBegin, exampleEnd - exampleBegin));
          std::vector<std::string> exampleKeys;
          for (const auto &[key, value]: example.items()) {
              exampleKeys.push_back(key);
          }
          auto exampleExpected = expected;
          exampleExpected.pop_back(); // 执行状态由每轮请求动态注入，不属于静态示例。
          exampleExpected.push_back("activities"); // 静态示例说明可选的 Activity 状态字段。
          valid = valid && exampleKeys == exampleExpected;
          if (isPrivate) {
              valid =
                valid && !context.contains("response_requirements") && systemPrompt.contains("这是私聊，直接回复即可");
          } else {
              const auto &requirements = context["response_requirements"];
              const bool mention = requirements["reply_reason"] == "用户@提及";
              const auto expectedRequirements =
                mention ? json{{"tone", "friendly"}, {"reply_reason", "用户@提及"}}
                        : json{{"tone", "serious"}, {"max_length", 123}, {"reply_reason", "group strategy"}};
              valid = valid && requirements == expectedRequirements && !systemPrompt.contains("这是私聊，直接回复即可");
          }
          if (executorRequests == 1) {
              frozenUser = context;
              frozenUser.erase("execution_state");
              frozenStickers = messages[0];
              // A cache invalidation between tool rounds must not mutate this generation's prefix.
              ToolRuntime::invalidateFavoriteEmojiCache();
          } else if (isPrivate) {
              auto stableContext = context;
              stableContext.erase("execution_state");
              valid = valid && messages[0] == frozenStickers && stableContext == frozenUser && messages.size() == 4 &&
                      messages[3]["role"] == "tool" && messages[3]["content"] == "source";
          }
          auto reply = drogon::HttpResponse::newHttpResponse();
          reply->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          if (!valid || executorRequests == 2) {
              if (valid) {
                  fallbackMessages = messages;
              }
              reply->setStatusCode(drogon::k400BadRequest);
          } else {
              json message = {{"role", "assistant"},
                {"tool_calls", {{{"id", "finish"}, {"type", "function"},
                                 {"function", {{"name", "finish_turn"}, {"arguments", "{}"}}}}}}};
              if (executorRequests == 1) {
                  message["tool_calls"] = {{{"id", "fixture-call"}, {"type", "function"},
                    {"function", {{"name", "contract_context"}, {"arguments", "{}"}}}}};
              }
              reply->setBody(json{{"choices", {{{"message", std::move(message)}}}}}.dump());
          }
          callback(reply);
      },
      {drogon::Post});
    drogon::app().registerHandler("/executor-fallback-fixture",
      [&fallbackMessages](
        const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          ++executorFallbackRequests;
          const auto body = json::parse(request->body());
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          if (fallbackMessages.empty() || body["messages"] != fallbackMessages) {
              response->setStatusCode(drogon::k400BadRequest);
          } else {
              response->setBody(json{
                {"choices",
                  {{{"message", {{"tool_calls", {{{"id", "finish"}, {"type", "function"},
                                                  {"function", {{"name", "finish_turn"}, {"arguments", "{}"}}}}}}}}}}}}
                  .dump());
          }
          callback(response);
      },
      {drogon::Post});
    auto clientThread = trantor::EventLoopThread{};
    clientThread.run();
    i32 exitCode = 1;
    drogon::app().registerBeginningAdvice([&] {
        const auto endpoint = "http://127.0.0.1:" + std::to_string(drogon::app().getListeners().front().toPort());
        clientThread.getLoop()->queueInLoop([&, endpoint] {
            drogon::async_run([&, endpoint]() -> drogon::Task<> {
                co_await runTests(endpoint, mode, requests, nameRequests, exitCode);
                clientThread.getLoop()->quit();
            });
        });
    });
    drogon::app().run();
    clientThread.wait();
    Database::instance().close();
    std::filesystem::remove(configPath);
    return exitCode;
}
