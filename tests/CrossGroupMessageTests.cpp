/// @brief 使用本地 OneBot 验证消息工具的目标校验、发送及记录归属。
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include <drogon/drogon.h>
#include <openssl/evp.h>
#include <trantor/net/EventLoopThread.h>

#include <infrastructure/SessionId.hpp>
#include <infrastructure/config/Config.hpp>
#include <infrastructure/http/HttpUtil.hpp>
#include <infrastructure/image/Image.hpp>
#include <infrastructure/storage/Database.hpp>
#include <workflow/EventWorkflow.hpp>
#include <workflow/access/BlacklistStore.hpp>
#include <workflow/agent/runtime/AgentSystem.hpp>
#include <workflow/agent/tools/ToolRegistry.hpp>
#include <workflow/agent/tools/image/CharacterImageStore.hpp>
#include <workflow/agent/tools/image/ImageGenerationService.hpp>
#include <workflow/history/ChatRecordStore.hpp>
#include <workflow/history/SharedConversationContext.hpp>
#include <workflow/message/MessageContentEnricher.hpp>
#include <workflow/message/MessageService.hpp>
#include <workflow/message/image/ImageDescriptionService.hpp>
#include <workflow/message/image/ImageDescriptionStore.hpp>
#include <workflow/session/SessionStore.hpp>

namespace {
    using namespace insoulforge;
    struct Fixture {
        std::mutex mutex;
        std::vector<json> sends;
        std::vector<json> imageRequests;
        std::vector<json> visionRequests;
        std::atomic<i32> stickerQueries{0};
        std::atomic<i32> modelQueries{0};
        std::atomic_bool fail{false};
        std::atomic<i32> qzoneRight{1};
        std::atomic_bool failImage{false};
        std::atomic<i32> visionMode{0};

        auto visions() -> std::vector<json> {
            std::lock_guard lock(mutex);
            return visionRequests;
        }

        auto images() -> std::vector<json> {
            std::lock_guard lock(mutex);
            return imageRequests;
        }

        auto messages() -> std::vector<json> {
            std::lock_guard lock(mutex);
            return sends;
        }
    } fixture;

    void require(const bool value, const std::string &message) {
        if (!value) {
            throw std::runtime_error(message);
        }
    }

    auto imageBytes() -> std::string {
        const std::string encoded =
          "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAusB9Y9d1QAAAABJRU5ErkJggg==";
        std::string bytes(encoded.size() / 4 * 3, '\0');
        const auto length = EVP_DecodeBlock(reinterpret_cast<unsigned char *>(bytes.data()),
          reinterpret_cast<const unsigned char *>(encoded.data()), static_cast<int>(encoded.size()));
        bytes.resize(static_cast<size_t>(length) - 2);
        return bytes;
    }

    auto gifBytes() -> std::string {
        const std::string encoded = "R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7";
        std::string bytes(encoded.size() / 4 * 3, '\0');
        const auto length = EVP_DecodeBlock(reinterpret_cast<unsigned char *>(bytes.data()),
          reinterpret_cast<const unsigned char *>(encoded.data()), static_cast<int>(encoded.size()));
        bytes.resize(static_cast<size_t>(length));
        // Repeat the complete frame block after the header and global color table.
        const auto frame = bytes.substr(19, bytes.size() - 20);
        bytes.insert(bytes.size() - 1, frame);
        return bytes;
    }

    auto testImageQuestions(const std::string endpoint) -> drogon::Task<> {
        auto &config = Config::instance();
        config.image = {
          {.api = {.apiKey = "fixture", .baseUrl = endpoint, .path = "/vision-question", .model = "vision-fixture"}}};
        auto &registry = ToolRegistry::instance();
        const auto sentBefore = fixture.messages().size();
        const json record = {{"message_id", "6001"}, {"segments", {{{"type", "text"}, {"text", "secret chat"}}}},
          {"assets",
            {{"images",
              {{{"description", "stale summary"}, {"source", {{"url", endpoint + "/reference.png"}}}},
                {{"description", "stale gif summary"}, {"source", {{"url", endpoint + "/reference.gif"}}}}}}}}};
        const ToolCallContext context{
          .sessionId = insoulforge::SessionId::group("600"), .messageSnapshot = json::array({record})};
        const json image = {{"message_id", "6001"}, {"image_index", 0}};
        json args = {{"question", "图片上的小字是什么？"}, {"images", json::array({image})}};
        for (const auto &invalid: {json::object(), json{{"question", " \t"}, {"images", {image}}},
               json{{"question", 12}, {"images", {image}}}, json{{"question", "test"}},
               json{{"question", "test"}, {"images", json::array()}}, json{{"question", "test"}, {"images", {42}}},
               json{{"question", "test"}, {"images", {{{"message_id", "6001"}, {"image_index", -1}}}}}}) {
            const auto error = co_await registry.executeTool("ask_images", invalid, context);
            require(!error.starts_with("【原图问答结果】") && fixture.visions().empty(),
              "invalid image question reached the model");
        }
        require(registry.saveBuiltinToolConfig("ask_images", {{"enabled", false}}).has_value(),
          "image question tool is not configurable");
        const auto disabled = co_await registry.executeTool("ask_images", args, context);
        require(disabled.contains("工具已关闭"), "disabled image question tool ran");
        require(registry.saveBuiltinToolConfig("ask_images", {{"enabled", true}}).has_value(), "tool enable failed");
        auto error =
          co_await registry.executeTool("ask_images", args, {.sessionId = insoulforge::SessionId::group("601")});
        require(error.contains("未找到该会话"), "image question read another session");
        const auto model = config.image[0].api.model;
        config.image[0].api.model.clear();
        error = co_await registry.executeTool("ask_images", args, context);
        require(error.contains("尚未配置"), "missing vision configuration was ignored");
        config.image[0].api.model = model;

        // The existing description cache remains active, but must never answer a specific question.
        require((co_await ImageDescriptionService::describe(
                   endpoint + "/reference.png", insoulforge::SessionId::group("600")))
                  .has_value(),
          "automatic description failed");
        require((co_await ImageDescriptionService::describe(
                   endpoint + "/reference.png", insoulforge::SessionId::group("600")))
                    .has_value() &&
                  fixture.visions().size() == 1,
          "automatic description cache stopped working");
        for (const auto *question: {"图片上的小字是什么？", "第二个问题，不应复用上次答案"}) {
            args["question"] = question;
            const auto answer = co_await registry.executeTool("ask_images", args, context);
            require(answer == "【原图问答结果】\nvision answer", "image question failed");
            const auto request = fixture.visions().back();
            const auto &messages = request["messages"];
            require(messages.size() == 2 && messages[0]["role"] == "system" && messages[1]["role"] == "user" &&
                      messages[1]["content"][0]["text"] == question &&
                      messages[1]["content"][2]["image_url"]["url"] ==
                        *ImageDescriptionService::staticImageDataUrl(imageBytes()) &&
                      !messages.dump().contains("stale summary") && !messages.dump().contains("secret chat") &&
                      !messages.dump().contains("300字"),
              "question request lost pixels or leaked chat/summary");
            require(HttpUtil::redactImagePayloads(request)["messages"][1]["content"][2]["image_url"]["url"] ==
                      "[图片数据已省略]",
              "question trace leaks image data");
        }
        require(fixture.visions().size() == 3, "different questions reused description/answer cache");
        args["images"].push_back({{"message_id", "6001"}, {"image_index", 1}});
        args["images"].push_back(image);
        const auto mixed = co_await registry.executeTool("ask_images", args, context);
        require(mixed.starts_with("【原图问答结果】"), "mixed GIF question failed");
        const auto content = fixture.visions().back()["messages"][1]["content"];
        require(content.size() == 8 && content[1]["text"] == "图片 1（静态原图）" &&
                  getStr(content[3], "text").starts_with("图片 2（GIF") && content[4]["text"] == "图片 2，帧 1/2" &&
                  content[6]["text"] == "图片 2，帧 2/2",
          "image/frame order or deduplication changed");
        for (const auto mode: {1, 2}) {
            fixture.visionMode = mode;
            error = co_await registry.executeTool("ask_images", args, context);
            require(error.contains("原图问答失败"), "failed/empty vision response reported an answer");
        }
        fixture.visionMode = 0;
        auto broken = record;
        broken["assets"]["images"][1]["source"]["url"] = endpoint + "/missing.png";
        const auto beforeFailure = fixture.visions().size();
        error = co_await registry.executeTool("ask_images", args,
          {.sessionId = insoulforge::SessionId::group("600"), .messageSnapshot = json::array({broken})});
        require(error.contains("图片 2 下载失败") && fixture.visions().size() == beforeFailure,
          "missing image was ignored or replaced with a description");
        require(fixture.messages().size() == sentBefore, "image question sent a message directly");
        require((co_await ImageDescriptionService::describe(
                   endpoint + "/reference.png", insoulforge::SessionId::group("600")))
                    .has_value() &&
                  fixture.visions().size() == beforeFailure,
          "image questions altered the automatic description cache");
        // Receiving an image must cache pixels and expose an ID even when vision is disabled.
        config.image[0].api.model.clear();
        auto enriched = co_await MessageContentEnricher::enrichImages(record, SessionId::group("600"));
        config.image[0].api.model = model;
        const auto cachedId = getStr(enriched["assets"]["images"][0], "image_id");
        require(!cachedId.empty() && enriched["assets"]["images"][0]["recognition_status"] == "failed",
          "received image ID depends on recognition success");
        const ToolCallContext cachedContext{
          .sessionId = SessionId::group("600"), .messageSnapshot = json::array({enriched})};
        const json cachedArgs = {
          {"question", "read pixels"}, {"images", json::array({cachedId, json{{"image_id", cachedId}}})}};
        const auto cachedAnswer = co_await registry.executeTool("ask_images", cachedArgs, cachedContext);
        require(cachedAnswer.starts_with("【原图问答结果】") &&
                  fixture.visions().back()["messages"][1]["content"].size() == 3,
          "ID questions lost pixels or duplicated references");
        const auto visionsBeforeInvisible = fixture.visions().size();
        require(!(co_await registry.executeTool("ask_images", cachedArgs, {.sessionId = SessionId::group("601")}))
                    .starts_with("【原图问答结果】") &&
                  fixture.visions().size() == visionsBeforeInvisible,
          "invisible cached ID reached vision");
        const json sendById = {{"image_id", cachedId}};
        const auto beforeSend = fixture.messages().size();
        require(
          (co_await registry.executeTool("send_image", sendById, cachedContext)).contains("已发送"), "ID send failed");
        require(fixture.messages().size() == beforeSend + 1 &&
                  getStr(fixture.messages().back(), "message") ==
                    "[CQ:image,file=base64://" + Image::encode(imageBytes()) + "]",
          "ID send did not directly send Base64");
        const auto checkSentDescription = [&](const std::string &expected) {
            const auto records = EventWorkflow::instance().getSessionMessages(SessionId::group("600"));
            require(records && !records->empty(), "sent image record missing");
            const auto &sent = records->back();
            require(sent["segments"][0]["description"] == expected && sent["segments"][0]["image_id"] == cachedId &&
                      sent["assets"]["images"][0]["description"] == expected &&
                      sent["assets"]["images"][0]["image_id"] == cachedId,
              "sent image description or ID was not recorded");
        };
        checkSentDescription("vision answer");
        const auto beforeCachedSend = fixture.visions().size();
        co_await registry.executeTool("send_image", sendById, cachedContext);
        require(fixture.visions().size() == beforeCachedSend, "send bypassed DB description cache");
        checkSentDescription("vision answer");

        (void) ImageDescriptionStore::clearAll();
        for (const auto &location: {"assets", "segments"}) {
            for (const auto &status: {"succeeded", "generated"}) {
                json entry = {{"type", "image"}, {"image_id", cachedId}, {"recognition_status", status},
                  {"description", "一只白猫"}};
                json snapshot = {{"session_id", SessionId::group("600").toString()}};
                if (std::string_view(location) == "assets") {
                    snapshot["assets"]["images"] = json::array({entry});
                } else {
                    snapshot["segments"] = json::array({entry});
                }
                const auto beforeReuse = fixture.visions().size();
                co_await registry.executeTool("send_image", sendById,
                  {.sessionId = SessionId::group("600"), .messageSnapshot = json::array({snapshot})});
                require(fixture.visions().size() == beforeReuse, "snapshot description triggered vision");
                checkSentDescription("一只白猫");
            }
        }
        // A failed description is not reusable; the missing cache must invoke vision.
        const auto beforeVision = fixture.visions().size();
        co_await registry.executeTool("send_image", sendById, cachedContext);
        require(fixture.visions().size() == beforeVision + 1, "missing description did not invoke vision");
        checkSentDescription("vision answer");
        for (const auto &entry:
          {json{{"recognition_status", "failed"}, {"description", "错误描述"}},
            json{{"recognition_status", "succeeded"}, {"description", " \t\n"}}, json{{"description", "无状态描述"}}}) {
            (void) ImageDescriptionStore::clearAll();
            auto invalid = enriched;
            auto &asset = invalid["assets"]["images"][0];
            asset = entry;
            asset["image_id"] = cachedId;
            const auto beforeInvalid = fixture.visions().size();
            co_await registry.executeTool("send_image", sendById,
              {.sessionId = SessionId::group("600"), .messageSnapshot = json::array({invalid})});
            require(fixture.visions().size() == beforeInvalid + 1, "invalid description was reused");
            checkSentDescription("vision answer");
        }
        for (const auto mode: {1, 2}) {
            (void) ImageDescriptionStore::clearAll();
            fixture.visionMode = mode;
            const auto beforeFallback = fixture.messages().size();
            co_await registry.executeTool("send_image", sendById, cachedContext);
            require(fixture.messages().size() == beforeFallback + 1, "description failure prevented send");
            checkSentDescription("图片描述不可用");
        }
        fixture.visionMode = 0;
        const auto beforeRejectedSend = fixture.messages().size();
        co_await registry.executeTool("send_image", {{"url", endpoint + "/reference.png"}}, cachedContext);
        co_await registry.executeTool("send_image", sendById, {.sessionId = SessionId::group("601")});
        co_await registry.executeTool(
          "send_image", {{"image_id", cachedId}, {"url", endpoint + "/reference.png"}}, cachedContext);
        require(fixture.messages().size() == beforeRejectedSend, "invalid or invisible IDs were sent");
    }

    auto testImageGeneration(const std::string endpoint) -> drogon::Task<> {
        auto &config = Config::instance();
        config.imageGeneration = {ImageGenerationConfig{}};
        config.imageGeneration[0].apiType = "openrouter";
        config.imageGeneration[0].baseUrl = endpoint;
        config.imageGeneration[0].path = "/image-generation";
        config.imageGeneration[0].apiKey = "fixture";
        config.imageGeneration[0].model = "fixture";
        for (const auto &references: {std::vector<std::string>{}, std::vector<std::string>{"first"},
               std::vector<std::string>{"first", "second", "third"}}) {
            const auto result = co_await ImageGenerationService::generate(
              "test", "1024x1024", insoulforge::SessionId::group("500"), references);
            require(result.image && result.source == result.image->id() &&
                      result.message.starts_with("[CQ:image,file=base64://"),
              "generated cache ID or Base64 delivery lost");
            const auto request = fixture.images().back();
            require(request["size"] == "1024x1024", "image size was lost");
            if (references.empty()) {
                require(!request.contains("input_references"), "text generation unexpectedly attached references");
            } else {
                require(request["input_references"].size() == references.size(), "references were dropped");
                for (size_t index = 0; index < references.size(); ++index) {
                    require(request["input_references"][index]["image_url"]["url"] == references[index],
                      "reference order changed");
                }
            }
        }
        fixture.failImage = true;
        bool failed = false;
        try {
            co_await ImageGenerationService::generate("test", "1024x1024", insoulforge::SessionId::group("500"));
        } catch (const std::exception &) {
            failed = true;
        }
        require(failed, "upstream rejection was silently ignored");
        fixture.failImage = false;

        config.imageGeneration[0].apiType = "openai";
        config.imageGeneration[0].path = "/v1/images/generations";
        config.imageGeneration[0].editPath = "/custom/images/edits";
        for (const auto &references: {std::vector<std::string>{}, std::vector<std::string>{"first"},
               std::vector<std::string>{"first", "second", "third"}}) {
            co_await ImageGenerationService::generate(
              "test", "1024x1024", insoulforge::SessionId::group("500"), references);
            const auto request = fixture.images().back();
            require(!request.contains("input_references"), "OpenAI request used OpenRouter references");
            require(request["_testPath"] == (references.empty() ? "/v1/images/generations" : "/custom/images/edits"),
              "OpenAI did not switch generation/edit paths");
            if (references.empty()) {
                require(!request.contains("images"), "OpenAI text generation included images");
            } else {
                require(request["images"].size() == references.size(), "OpenAI dropped references");
                for (size_t index = 0; index < references.size(); ++index) {
                    require(request["images"][index] == json{{"image_url", references[index]}},
                      "OpenAI image_url must be a string in reference order");
                }
            }
        }

        auto &registry = ToolRegistry::instance();
        const json record = {
          {"message_id", "5001"}, {"assets", {{"images", {{{"source", {{"url", endpoint + "/reference.png"}}}},
                                                           {{"source", {{"url", endpoint + "/reference.png"}}}}}}}}};
        ChatRecordStore::addChatRecord(insoulforge::SessionId::group("500"), "user", record.dump());
        const json args = {
          {"prompt", "参考图片"}, {"reference_images", {{{"message_id", "5001"}, {"image_index", 0}}}}};
        auto error =
          co_await registry.executeTool("generate_image", args, {.sessionId = insoulforge::SessionId::group("501")});
        require(error.contains("未找到该会话"), "references leaked across sessions");
        json invalid = args;
        invalid["reference_images"][0]["image_index"] = 2;
        error =
          co_await registry.executeTool("generate_image", invalid, {.sessionId = insoulforge::SessionId::group("500")});
        require(error.contains("没有可下载"), "missing source was silently ignored");

        // Isolate the relative character-image store from any developer data.
        const auto originalPath = std::filesystem::current_path();
        const auto temporary =
          std::filesystem::temp_directory_path() /
          ("insoulforge-image-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(temporary);
        std::filesystem::current_path(temporary);
        require(CharacterImageStore::save(imageBytes()).has_value(), "character image fixture could not be saved");
        auto mixed = args;
        mixed["use_self_reference"] = true;
        mixed["reference_images"][0]["message_id"] = "5002";
        mixed["reference_images"].push_back({{"message_id", "5001"}, {"image_index", 1}});
        mixed["reference_images"].push_back(mixed["reference_images"][0]);
        auto snapshotRecord = record;
        snapshotRecord["message_id"] = "5002";
        const auto sentBefore = fixture.messages().size();
        const auto started = co_await registry.executeTool("generate_image", mixed,
          {.sessionId = insoulforge::SessionId::group("500"), .messageSnapshot = json::array({snapshotRecord})});
        require(started.contains("已启动"), "mixed reference task did not start");
        for (int attempt = 0; attempt < 200 && fixture.messages().size() == sentBefore; ++attempt) {
            co_await drogon::sleepCoro(drogon::app().getLoop(), 0.01);
        }
        require(fixture.messages().size() == sentBefore + 1, "generated image was not delivered");
        const auto request = fixture.images().back();
        require(request["images"].size() == 3 && request["_testPath"] == "/custom/images/edits" &&
                  getStr(request, "prompt").starts_with("第一张参考图是你的角色形象图"),
          "mixed references lost the character image or retained duplicate chat references");
        for (const auto &reference: request["images"]) {
            require(reference["image_url"] == *ImageDescriptionService::staticImageDataUrl(imageBytes()),
              "references were not converted to image data URLs");
        }
        co_await drogon::sleepCoro(drogon::app().getLoop(), 0.02);
        std::filesystem::current_path(originalPath);
        std::filesystem::remove_all(temporary);
        config.imageGeneration[0].apiType = "openrouter";
        config.imageGeneration[0].path = "/image-generation";

        // A failed download must release the task slot without sending a text-only generation request.
        auto broken = record;
        broken["assets"]["images"][0]["source"]["url"] = endpoint + "/missing.png";
        const auto imageRequestsBefore = fixture.images().size();
        const auto failedStart = co_await registry.executeTool("generate_image", args,
          {.sessionId = insoulforge::SessionId::group("502"), .messageSnapshot = json::array({broken})});
        require(failedStart.contains("已启动"), "download failure fixture did not start");
        bool restarted = false;
        for (int attempt = 0; attempt < 200; ++attempt) {
            const auto next = co_await registry.executeTool("generate_image", args,
              {.sessionId = insoulforge::SessionId::group("502"), .messageSnapshot = json::array({record})});
            if (next.contains("已启动")) {
                restarted = true;
                break;
            }
            require(next.contains("在执行"), "failed download left an unexpected task state");
            co_await drogon::sleepCoro(drogon::app().getLoop(), 0.01);
        }
        require(restarted, "failed download did not release the task slot");
        for (int attempt = 0; attempt < 200 && fixture.messages().size() == sentBefore + 1; ++attempt) {
            co_await drogon::sleepCoro(drogon::app().getLoop(), 0.01);
        }
        require(fixture.messages().size() == sentBefore + 2 && fixture.images().size() == imageRequestsBefore + 1 &&
                  fixture.images().back()["input_references"].size() == 1,
          "download failure generated an image or subsequent single-reference generation failed");
        co_await drogon::sleepCoro(drogon::app().getLoop(), 0.02);
        const auto cached = Image::fromBytes(imageBytes());
        require(cached.has_value(), "ID generation fixture cache failed");
        auto idRecord = record;
        idRecord["assets"]["images"][0]["image_id"] = cached->id();
        const json idArgs = {{"prompt", "edit ID"}, {"reference_images", json::array({cached->id()})}};
        const auto beforeIdGeneration = fixture.messages().size();
        require((co_await registry.executeTool("generate_image", idArgs,
                   {.sessionId = SessionId::group("503"), .messageSnapshot = json::array({idRecord})}))
                  .contains("已启动"),
          "ID generation task rejected visible image");
        for (int attempt = 0; attempt < 200 && fixture.messages().size() == beforeIdGeneration; ++attempt) {
            co_await drogon::sleepCoro(drogon::app().getLoop(), 0.01);
        }
        require(fixture.messages().size() == beforeIdGeneration + 1 &&
                  fixture.images().back()["input_references"][0]["image_url"]["url"] == *cached->dataUrl(),
          "ID generation lost reference pixels");
        const auto generatedRecords = EventWorkflow::instance().getSessionMessages(SessionId::group("503"));
        require(generatedRecords && generatedRecords->dump().contains(cached->id()) &&
                  !generatedRecords->dump().contains("base64://"),
          "generated delivery records lost image IDs or persisted transport data");
        co_await drogon::sleepCoro(drogon::app().getLoop(), 0.02);
    }

    auto testPrivateTargets() -> drogon::Task<> {
        auto &registry = ToolRegistry::instance();
        auto &workflow = EventWorkflow::instance();
        auto &config = Config::instance();
        const auto target = SessionId::privateChat(insoulforge::UserId{702});
        const auto source = SessionId::privateChat(insoulforge::UserId{703});
        SessionStore::enableSession(target);
        SessionStore::enableSession(SessionId::privateChat(insoulforge::UserId{701}));
        SessionStore::disableSession(SessionId::privateChat(insoulforge::UserId{701}));
        const auto sentBefore = fixture.messages().size();
        const auto stickerQueriesBefore = fixture.stickerQueries.load();
        const auto invalidIds = json::array({nullptr, false, 702, "", " ", "0", "-1", "+702", "702x", "702.0",
          "18446744073709551616", target.toString(), "system", "700", "701", "200"});
        for (const auto *tool: {"send_message", "send_sticker"}) {
            for (const auto &id: invalidIds) {
                const json args = {{"content", "test"}, {"name", "fixture"}, {"user_id", id}};
                const auto error =
                  co_await registry.executeTool(tool, args, {.sessionId = insoulforge::SessionId::group("100")});
                require(error.contains("user_id") || error.contains("未在后台启用"),
                  "private target rejection mismatch: tool=" + std::string(tool) + " user_id=" + id.dump() +
                    " result=" + error);
            }
            const auto conflict = co_await registry.executeTool(tool,
              {{"content", "test"}, {"name", "fixture"}, {"group_id", "200"}, {"user_id", "702"}},
              {.sessionId = insoulforge::SessionId::group("100")});
            require(conflict.contains("不能同时"), "ambiguous target was sent");
            BlacklistStore::add(insoulforge::UserId{702});
            const auto blocked =
              co_await registry.executeTool(tool, {{"content", "test"}, {"name", "fixture"}, {"user_id", "702"}},
                {.sessionId = insoulforge::SessionId::group("100")});
            BlacklistStore::remove(insoulforge::UserId{702});
            require(blocked.contains("黑名单"), "blacklisted private target accepted");
        }
        require(fixture.messages().size() == sentBefore && fixture.stickerQueries == stickerQueriesBefore &&
                  !SessionStore::isSessionEnabled(SessionId::privateChat(insoulforge::UserId{700})) &&
                  !workflow.getSessionMessages(target),
          "rejected target performed network requests or enabled a private session");
        const auto callerRecords = workflow.getSessionMessages(insoulforge::SessionId::group("100"))->size();
        for (const auto caller: {insoulforge::SessionId::group("100"), source}) {
            for (const auto *tool: {"send_message", "send_sticker"}) {
                const auto result = co_await registry.executeTool(tool,
                  {{"content", "cross-private text"}, {"name", "fixture"}, {"user_id", "702"}}, {.sessionId = caller});
                require(
                  result.contains("目标私聊 702") && (result.contains("消息已发送") || result.contains("已发送表情")),
                  "private send omitted target or failed");
            }
        }
        const auto sends = fixture.messages();
        for (size_t index = sentBefore; index < sends.size(); ++index) {
            require(sends[index]["user_id"] == 702 && !sends[index].contains("group_id"),
              "private send used internal session ID or group endpoint");
        }
        require(workflow.getSessionMessages(target)->size() == 4 && !workflow.getSessionMessages(source) &&
                  workflow.getSessionMessages(insoulforge::SessionId::group("100"))->size() == callerRecords,
          "private sends were copied into the calling session");
        constexpr u64 largeQQ = 9007199254740993ULL;
        SessionStore::enableSession(SessionId::privateChat(insoulforge::UserId{largeQQ}));
        const auto large =
          co_await registry.executeTool("send_message", {{"content", "large QQ"}, {"user_id", std::to_string(largeQQ)}},
            {.sessionId = insoulforge::SessionId::group("100")});
        require(large.contains(std::to_string(largeQQ)) && fixture.messages().back()["user_id"] == largeQQ,
          "private target lost integer precision");
        fixture.fail = true;
        const auto beforeFailure = fixture.messages().size();
        for (const auto *tool: {"send_message", "send_sticker"}) {
            const auto error =
              co_await registry.executeTool(tool, {{"content", "failed"}, {"name", "fixture"}, {"user_id", "702"}},
                {.sessionId = insoulforge::SessionId::group("100")});
            require(
              error.contains("目标私聊 702") && error.contains("未确认成功"), "failed private send reported success");
        }
        require(fixture.messages().size() == beforeFailure + 2, "failed private sends were retried");
        fixture.fail = false;
        config.oneBotTransport = "websocket";
        const auto disconnected = co_await registry.executeTool("send_message",
          {{"content", "unconfirmed"}, {"user_id", "702"}}, {.sessionId = insoulforge::SessionId::group("100")});
        require(disconnected.contains("未确认成功") && fixture.messages().size() == beforeFailure + 2,
          "disconnected private send fell back to HTTP");
        config.oneBotTransport = "http";
        workflow.flushMessageListsToStorage();
        const auto records = workflow.getSessionMessages(target);
        require(records->size() == 7 && records->back().contains("send_error") &&
                  ChatRecordStore::getChatRecords(Database::instance(), target).size() == 7,
          "private send records were lost or persisted under the wrong session");
        co_await drogon::sleepCoro(drogon::app().getLoop(), 0.02);
        require(fixture.modelQueries == 0, "outgoing private message triggered another reply");
    }

    auto testGroupMessageQuery() -> drogon::Task<> {
        auto &workflow = EventWorkflow::instance();
        auto &registry = ToolRegistry::instance();
        auto &config = Config::instance();
        const auto oldWindow = config.contextWindowLimit;
        config.contextWindowLimit = 3;
        SessionStore::enableSession(insoulforge::SessionId::group("400"));
        SessionStore::updateSessionName(insoulforge::SessionId::group("400"), "查询测试群");
        json expected = json::array();
        std::string longText;
        for (int index = 0; index < 250; ++index) {
            longText += "测";
        }
        for (int index = 0; index < 25; ++index) {
            json record = {{"time", "2020-01-01 00:00:00"},
              {"sender", {{"user_id", "11"}, {"name", "Alice"}, {"card", "hidden card"}}},
              {"message_id", std::to_string(1000 + index)}, {"reply_to", "999"}, {"memories", {"hidden memory"}},
              {"tool_history", {{{"name", "hidden"}}}},
              {"segments", {{{"type", "text"}, {"text", index == 0 ? longText : std::to_string(index)}}}}};
            if (index == 24) {
                record["segments"].push_back({{"type", "image"}, {"image_index", 0}});
                record["assets"] = {{"images", {{{"recognition_status", "succeeded"}, {"description", "a cat"},
                                                 {"source", {{"url", "https://example.com/private.png"}}}}}}};
            }
            expected.push_back(*SharedConversationContext::projectMessage(record));
            workflow.appendDeliveredAssistantMessage(insoulforge::SessionId::group("400"), record);
        }
        const auto rawRecords = *workflow.getSessionMessages(insoulforge::SessionId::group("400"));
        auto excluded = rawRecords[1];
        excluded["message_id"] = "2001";
        excluded["sender"]["user_id"] = "system";
        workflow.appendSystemStatusMessage(insoulforge::SessionId::group("400"), excluded);
        excluded = rawRecords[1];
        excluded["message_id"] = "2002";
        excluded["send_error"] = "not delivered";
        workflow.appendAssistantExecutionRecord(insoulforge::SessionId::group("400"), excluded);
        excluded = rawRecords[1];
        excluded["message_id"] = "2003";
        excluded["record_type"] = "tool_execution";
        workflow.appendAssistantExecutionRecord(insoulforge::SessionId::group("400"), excluded);

        const auto before = workflow.getSessionMessages(insoulforge::SessionId::group("400"));
        require(before->size() == 28, "query fixture did not retain excluded records");
        const auto caller = SessionId::privateChat(insoulforge::UserId{999});
        const json args = {{"group_id", "400"}};
        const auto result = co_await registry.executeTool("get_group_messages", args, {.sessionId = caller});
        const auto output = json::parse(result);
        require(output["session"] == json({{"type", "group"}, {"group_id", "400"}, {"group_name", "查询测试群"}}) &&
                  output["messages"] == expected && output["messages"].size() == 25,
          "query was limited by age, sharing count, context window, or returned wrong projection order");
        require(output["messages"][0]["truncated"] == true &&
                  output["messages"][0]["segments"][0]["text"].get<std::string>().size() == 600 &&
                  !result.contains("hidden") && !result.contains("message_id") && !result.contains("reply_to") &&
                  !result.contains("image_index") && !result.contains("private.png") &&
                  output["messages"][24]["segments"][1]["description"] == "a cat",
          "query leaked metadata or broke UTF-8 truncation or image summaries");
        require(workflow.getSessionMessages(insoulforge::SessionId::group("400")) == before &&
                  !workflow.getSessionMessages(caller),
          "query changed target records or created calling session");
        require(!SessionStore::getSessionConfig(insoulforge::SessionId::group("400")).crossSessionSharing &&
                  !SessionStore::getSessionConfig(caller).crossSessionSharing,
          "query unexpectedly changed sharing flags");

        SessionStore::enableSession(insoulforge::SessionId::group("401"));
        ChatRecordStore::addChatRecord(
          Database::instance(), insoulforge::SessionId::group("401"), "user", rawRecords[1].dump());
        const json emptyArgs = {{"group_id", "401"}};
        const auto empty = co_await registry.executeTool(
          "get_group_messages", emptyArgs, {.sessionId = insoulforge::SessionId::group("100")});
        require(
          json::parse(empty)["messages"].empty() && !workflow.getSessionMessages(insoulforge::SessionId::group("401")),
          "query read database history or created absent session");
        SessionStore::enableSession(insoulforge::SessionId::group("402"));
        auto filtered = rawRecords[1];
        filtered["send_error"] = "failed";
        workflow.appendAssistantExecutionRecord(insoulforge::SessionId::group("402"), filtered);
        const json filteredArgs = {{"group_id", "402"}};
        const auto onlyFiltered = co_await registry.executeTool(
          "get_group_messages", filteredArgs, {.sessionId = insoulforge::SessionId::group("100")});
        require(json::parse(onlyFiltered)["messages"].empty(), "filtered-only session must return an empty array");

        require(registry.saveBuiltinToolConfig("get_group_messages", {{"enabled", false}}).has_value(),
          "query tool missing builtin configuration");
        const auto disabled = co_await registry.executeTool(
          "get_group_messages", args, {.sessionId = insoulforge::SessionId::group("100")});
        require(disabled.contains("工具已关闭"), "disabled query tool was executed");
        require(registry.saveBuiltinToolConfig("get_group_messages", {{"enabled", true}}).has_value(),
          "query tool could not be enabled again");
        SessionStore::disableSession(insoulforge::SessionId::group("400"));
        const auto forbidden = co_await registry.executeTool(
          "get_group_messages", args, {.sessionId = insoulforge::SessionId::group("100")});
        require(forbidden.contains("未在后台启用") && !forbidden.contains("Alice"),
          "disabled target leaked retained records");
        config.contextWindowLimit = oldWindow;
    }

    auto testSelfReferences(const std::string endpoint) -> drogon::Task<> {
        auto &config = Config::instance();
        const auto previousSelf = config.selfQQNumber;
        config.selfQQNumber = 42;
        config.oneBotTransport = "http";
        config.qqHttpHost = endpoint;
        const auto session = SessionId::group("990");
        auto &registry = ToolRegistry::instance();
        const auto mention = co_await registry.executeTool("at_user", {{"user_id", "self"}}, {.sessionId = session});
        require(mention == "[CQ:at,qq=self]", "at_user did not preserve symbolic self");
        const auto sent = co_await MessageService::sendToSession(session, "42 self " + mention + " [CQ:at,qq=43]");
        require(sent && fixture.messages().back()["message"] == "42 self [CQ:at,qq=42] [CQ:at,qq=43]" &&
                  fixture.messages().back()["group_id"] == 990,
          "OneBot boundary failed to resolve only the self mention");
        const auto records = EventWorkflow::instance().getSessionMessages(session);
        require(records && records->back()["sender"]["user_id"] == "self" &&
                  records->back()["segments"][1]["target"]["user_id"] == "self" &&
                  records->back()["segments"][3]["target"]["user_id"] == "43",
          "outgoing record leaked the numeric bot identity or changed another user");
        const auto before = fixture.messages().size();
        for (const auto &id: {"self", "42"}) {
            const auto denied = co_await registry.executeTool("ban_user", {{"user_id", id}}, {.sessionId = session});
            require(denied.contains("失败"), "ban_user accepted the bot identity");
        }
        config.selfQQNumber = 0;
        const auto unknown = co_await MessageService::sendToSession(session, mention);
        require(!unknown && unknown.error().find("self") != std::string::npos && fixture.messages().size() == before,
          "unknown self identity was guessed or sent to OneBot");
        const auto failed = EventWorkflow::instance().getSessionMessages(session);
        require(failed && failed->back().contains("send_error"), "unresolved self send was not recorded as failed");
        config.selfQQNumber = previousSelf;
    }

    auto runTests(const std::string endpoint, i32 &exitCode) -> drogon::Task<> {
        try {
            auto &db = Database::instance();
            auto &config = Config::instance();
            require(db.initialize(":memory:").has_value(), "database initialization failed");
            config.oneBotTransport = "http";
            config.qqHttpHost = endpoint;
            const ChatModelConfig unexpected{
              .api = {.baseUrl = endpoint, .path = "/unexpected-model", .model = "fixture"}};
            config.routerLlm = {unexpected};
            config.executor = {unexpected};
            config.memory = {unexpected};
            auto &agent = AgentSystem::instance();
            require(agent.initialize(db, "test-bot").has_value(), "agent initialization failed");
            auto &workflow = EventWorkflow::instance();
            require(workflow.initialize(db, config, agent).has_value(), "workflow initialization failed");
            auto &registry = ToolRegistry::instance();
            SessionStore::enableSession(insoulforge::SessionId::group("200"));
            SessionStore::enableSession(insoulforge::SessionId::group("201"));
            SessionStore::disableSession(insoulforge::SessionId::group("201"));
            require(!SessionStore::getSessionConfig(insoulforge::SessionId::group("100")).crossSessionSharing &&
                      !SessionStore::getSessionConfig(insoulforge::SessionId::group("200")).crossSessionSharing,
              "sharing fixture must be disabled");
            for (const auto *name: {"send_message", "send_sticker", "get_group_messages"}) {
                require(registry.hasTool(name), std::string("required tool missing: ") + name);
            }
            for (const auto &tool: registry.getTools({})) {
                const auto &definition = tool["function"];
                if (definition["name"] == "send_message" || definition["name"] == "send_sticker") {
                    require(definition["parameters"]["properties"]["group_id"]["type"] == "string" &&
                              definition["parameters"]["properties"]["user_id"]["type"] == "string" &&
                              definition["parameters"]["required"].size() == 1,
                      "group_id must be optional string");
                }
                if (definition["name"] == "get_group_messages") {
                    require(definition["parameters"]["properties"]["group_id"]["type"] == "string" &&
                              definition["parameters"]["required"] == json::array({"group_id"}),
                      "query requires a string group_id");
                }
            }
            const auto specialSession = SessionId::group("room:a/%测试");
            const auto routeRequest = drogon::HttpRequest::newHttpRequest();
            routeRequest->setMethod(drogon::Post);
            routeRequest->setPath("/session-key/" + drogon::utils::urlEncode(specialSession.toString()));
            routeRequest->setPathEncode(false); // 与浏览器 fetch 相同，不再次编码已经编码的路径。
            const auto routeClient = drogon::HttpClient::newHttpClient(endpoint);
            const auto route = co_await routeClient->sendRequestCoro(routeRequest, 5.0);
            require(route && route->statusCode() == drogon::k200OK &&
                      json::parse(route->body())["sessionId"] == specialSession.toString(),
              "HTTP route changed a canonical ID containing escaped delimiters");
            const auto invalidIds =
              json::array({nullptr, false, 200, "", " ", "0", "-1", "+200", "200x", "200.0", "18446744073709551616",
                SessionId::privateChat(insoulforge::UserId{200}).toString(), "system", "201", "999"});
            for (const auto *tool: {"send_message", "send_sticker", "get_group_messages"}) {
                for (const auto &id: invalidIds) {
                    const json args = {{"content", "test"}, {"name", "fixture"}, {"group_id", id}};
                    const auto result =
                      co_await registry.executeTool(tool, args, {.sessionId = insoulforge::SessionId::group("100")});
                    require(
                      result.find("group_id") != std::string::npos || result.find("未在后台启用") != std::string::npos,
                      "group target rejection mismatch: tool=" + std::string(tool) + " group_id=" + id.dump() +
                        " result=" + result);
                }
            }
            require(
              fixture.messages().empty() && fixture.stickerQueries == 0, "invalid target performed network requests");
            const auto missing = co_await registry.executeTool(
              "get_group_messages", json::object(), {.sessionId = insoulforge::SessionId::group("100")});
            require(missing.contains("group_id"), "query silently defaulted missing target");
            co_await testGroupMessageQuery();
            require(fixture.messages().empty() && fixture.stickerQueries == 0 && fixture.modelQueries == 0,
              "memory query performed network or model requests");

            auto result =
              co_await registry.executeTool("send_message", {{"content", "cross-group text"}, {"group_id", "200"}},
                {.sessionId = insoulforge::SessionId::group("100")});
            require(result.find("目标群 200") != std::string::npos && result.find("消息已发送") != std::string::npos,
              "cross-group text result omitted destination or success");
            result = co_await registry.executeTool("send_sticker", {{"name", "fixture"}, {"group_id", "200"}},
              {.sessionId = insoulforge::SessionId::group("100")});
            require(result.find("目标群 200") != std::string::npos && result.find("已发送表情") != std::string::npos,
              "cross-group sticker did not send");
            require(!workflow.getSessionMessages(insoulforge::SessionId::group("100")) &&
                      workflow.getSessionMessages(insoulforge::SessionId::group("200"))->size() == 2,
              "cross-group messages were copied into the calling session");

            const auto privateSession = SessionId::privateChat(insoulforge::UserId{300});
            for (const auto session: {insoulforge::SessionId::group("100"), privateSession}) {
                result =
                  co_await registry.executeTool("send_message", {{"content", "local text"}}, {.sessionId = session});
                require(result.find("消息已发送") != std::string::npos, "default text destination changed");
                result = co_await registry.executeTool("send_sticker", {{"name", "fixture"}}, {.sessionId = session});
                require(result.find("已发送表情") != std::string::npos, "default sticker destination changed");
            }
            result = co_await registry.executeTool(
              "send_message", {{"content", "private-to-group"}, {"group_id", "200"}}, {.sessionId = privateSession});
            require(result.find("目标群 200") != std::string::npos, "private session cannot send to enabled group");
            const auto sent = fixture.messages();
            require(sent.size() == 7 && sent[0]["group_id"] == 200 && sent[0]["message"] == "cross-group text" &&
                      sent[1]["group_id"] == 200 &&
                      getStr(sent[1], "message").find("sub_type=1") != std::string::npos &&
                      sent[2]["group_id"] == 100 && sent[3]["group_id"] == 100 && sent[4]["user_id"] == 300 &&
                      sent[5]["user_id"] == 300 && sent[6]["group_id"] == 200,
              "OneBot requests used incorrect destinations or sticker format");

            for (const auto right: {1, 4, 64}) {
                fixture.qzoneRight = right;
                json args = {{"content", "visibility fixture"}};
                if (right != 1) {
                    args["ugc_right"] = right;
                }
                result = co_await registry.executeTool(
                  "send_qzone_msg", args, {.sessionId = insoulforge::SessionId::group("100")});
                require(result.find("fixture-tid") != std::string::npos,
                  "qzone default or explicit visibility was not passed to OneBot");
            }
            fixture.fail = true;
            for (const auto *tool: {"send_message", "send_sticker"}) {
                result = co_await registry.executeTool(tool,
                  {{"content", "failed text"}, {"name", "fixture"}, {"group_id", "200"}},
                  {.sessionId = insoulforge::SessionId::group("100")});
                require(
                  result.find("目标群 200") != std::string::npos && result.find("未确认成功") != std::string::npos,
                  "failed send reported success or omitted target");
            }
            require(fixture.messages().size() == 9, "failed sends were automatically retried");
            config.oneBotTransport = "websocket";
            result = co_await registry.executeTool("send_message", {{"content", "unconfirmed"}, {"group_id", "200"}},
              {.sessionId = insoulforge::SessionId::group("100")});
            require(result.find("未确认成功") != std::string::npos && fixture.messages().size() == 9,
              "disconnected send retried via HTTP or reported success");
            const auto targetRecords = workflow.getSessionMessages(insoulforge::SessionId::group("200"));
            require(targetRecords && targetRecords->size() == 6 && targetRecords->back().contains("send_error") &&
                      workflow.getSessionMessages(insoulforge::SessionId::group("100"))->size() == 2 &&
                      workflow.getSessionMessages(privateSession)->size() == 2,
              "failed or successful records were placed in wrong session");
            workflow.flushMessageListsToStorage();
            require(ChatRecordStore::getChatRecords(db, insoulforge::SessionId::group("200")).size() == 6,
              "target records were not persisted");
            co_await drogon::sleepCoro(drogon::app().getLoop(), 0.05);
            require(fixture.modelQueries == 0, "outgoing message triggered automatic model reply or summary");
            fixture.fail = false;
            config.oneBotTransport = "http";
            co_await testPrivateTargets();
            co_await testImageGeneration(endpoint);
            co_await testImageQuestions(endpoint);
            co_await testSelfReferences(endpoint);
            exitCode = 0;
            std::cout << "All cross-group message tests passed\n";
        } catch (const std::exception &error) {
            std::cerr << error.what() << '\n';
        }
        drogon::app().quit();
    }
} // namespace

auto main() -> int {
    const auto configPath = std::filesystem::temp_directory_path() /
                            ("insoulforge-cross-group-" +
                              std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    require(Config::instance().initialize(configPath.string()).has_value(), "config initialization failed");
    drogon::app().setLogLevel(trantor::Logger::kWarn).addListener("127.0.0.1", 0);
    drogon::app().registerHandler("/session-key/{key}",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback,
        std::string key) {
          const auto id = SessionId::parse(key);
          auto response = jsonResponse(id ? json{{"sessionId", id->toString()}} : json{{"error", id.error()}});
          if (!id) {
              response->setStatusCode(drogon::k400BadRequest);
          }
          callback(response);
      },
      {drogon::Post});
    drogon::app().registerHandler("/reference.png",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setBody(imageBytes());
          callback(response);
      },
      {drogon::Get});
    drogon::app().registerHandler("/reference.gif",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setBody(gifBytes());
          callback(response);
      },
      {drogon::Get});
    drogon::app().registerHandler("/vision-question",
      [](const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          {
              std::lock_guard lock(fixture.mutex);
              fixture.visionRequests.push_back(json::parse(request->body()));
          }
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          if (fixture.visionMode == 1) {
              response->setStatusCode(drogon::k400BadRequest);
          }
          const json body = {{"choices",
            {{{"message", {{"role", "assistant"}, {"content", fixture.visionMode == 2 ? "" : "vision answer"}}}}}}};
          response->setBody(body.dump());
          callback(response);
      },
      {drogon::Post});
    for (const auto *path: {"/image-generation", "/v1/images/generations", "/custom/images/edits"}) {
        drogon::app().registerHandler(path,
          [](const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
              {
                  std::lock_guard lock(fixture.mutex);
                  auto body = json::parse(request->body());
                  body["_testPath"] = request->path();
                  fixture.imageRequests.push_back(std::move(body));
              }
              auto response = drogon::HttpResponse::newHttpResponse();
              response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
              if (fixture.failImage) {
                  response->setStatusCode(drogon::k400BadRequest);
              }
              const json imageData = request->path() == "/v1/images/generations"
                                       ? json{{"url", "http://" + request->getHeader("host") + "/reference.png"}}
                                       : json{{"b64_json", insoulforge::Image::encode(imageBytes())}};
              response->setBody(json{{"data", {imageData}}}.dump());
              callback(response);
          },
          {drogon::Post});
    }
    for (const auto *path: {"/send_group_msg", "/send_private_msg"}) {
        drogon::app().registerHandler(path,
          [](const drogon::HttpRequestPtr &request, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
              json body;
              {
                  std::lock_guard lock(fixture.mutex);
                  fixture.sends.push_back(json::parse(request->body()));
                  body = fixture.fail ? json{{"status", "failed"}, {"retcode", 1200}, {"message", "fixture failure"}}
                                      : json{{"status", "ok"}, {"data", {{"message_id", fixture.sends.size()}}}};
              }
              const auto response = drogon::HttpResponse::newHttpResponse();
              response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
              response->setBody(body.dump());
              callback(response);
          },
          {drogon::Post});
    }
    drogon::app().registerHandler("/fetch_custom_face_detail",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
          ++fixture.stickerQueries;
          auto response = drogon::HttpResponse::newHttpResponse();
          response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          response->setBody(R"({"status":"ok","data":[{"desc":"fixture","url":"https://example.com/sticker.png"}]})");
          callback(response);
      },
      {drogon::Post});
    drogon::app().registerHandler("/send_qzone_msg",
      [](const drogon::HttpRequestPtr &request,
        std::function<void(const drogon::HttpResponsePtr &)> &&callback) -> void {
          const auto params = json::parse(request->body());
          const auto response = drogon::HttpResponse::newHttpResponse();
          response->setContentTypeCode(drogon::CT_APPLICATION_JSON);
          response->setBody(params["ugc_right"] == fixture.qzoneRight.load()
                              ? R"({"status":"ok","data":{"tid":"fixture-tid"}})"
                              : R"({"status":"failed","retcode":400})");
          callback(response);
      },
      {drogon::Post});
    drogon::app().registerHandler("/unexpected-model",
      [](const drogon::HttpRequestPtr &, std::function<void(const drogon::HttpResponsePtr &)> &&callback) -> void {
          ++fixture.modelQueries;
          const auto response = drogon::HttpResponse::newHttpResponse();
          response->setStatusCode(drogon::k400BadRequest);
          callback(response);
      },
      {drogon::Post});
    trantor::EventLoopThread clientThread;
    clientThread.run();
    i32 exitCode = 1;
    drogon::app().registerBeginningAdvice([&] -> void {
        const auto endpoint = "http://127.0.0.1:" + std::to_string(drogon::app().getListeners().front().toPort());
        clientThread.getLoop()->queueInLoop([&, endpoint] -> void {
            drogon::async_run([&, endpoint]() -> drogon::Task<> {
                co_await runTests(endpoint, exitCode);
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
