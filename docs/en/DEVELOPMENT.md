# InSoulForge development guide

This guide covers local builds, architecture, debugging, and contributions. For servers use the [Docker Compose guide](DEPLOYMENT.md). See also the [user guide](USAGE.md) and [coding style](CODING_STYLE.md).

## Requirements

The [Dockerfile](../../Dockerfile) builder stage defines the reproducible release environment. CMake configuration fails if required dependencies are missing.

| Dependency | Requirement | Purpose |
| --- | --- | --- |
| CMake | 4.3+ | Build system |
| C++ compiler | C++23, GCC 13+ or equivalent Clang and standard library | Backend and `<format>` |
| npm | Node.js 18+ | Located during configuration. The application target builds the frontend. |
| Git | GitHub access | Pinned Drogon and Trantor |
| c-ares, zlib | Development packages | Async DNS and compression |
| SQLite3, OpenSSL | Development packages | Storage and cryptography |
| libpng, libjpeg, giflib | Development packages | Image and GIF decoding |

Ninja is optional and matches the Docker build. CMake uses `FetchContent` for pinned sources. The first configuration needs GitHub access. Keep the build tree’s `_deps` cache out of version control. For offline builds point the following overrides to matching extracted sources.

- **llama.cpp** uses a SHA-256-verified commit archive and static CPU libraries without tools, servers, tests, or GPU backends. No Rust, Python, GPU SDK, or Git history is required. Use `-DFETCHCONTENT_SOURCE_DIR_LLAMA_CPP=/path/to/llama.cpp`. When updating, change the URL and `URL_HASH` in [Dependencies.cmake](../../cmake/Dependencies.cmake) and verify builds.
- **spdlog** uses a pinned SHA-256-verified archive and `SPDLOG_USE_STD_FORMAT`. Use `-DFETCHCONTENT_SOURCE_DIR_SPDLOG=/path/to/spdlog`.
- **nlohmann/json** uses the verified 3.12.0 multi-header release with implicit conversions disabled. Use `-DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=/path/to/json`.
- **JsonCpp** 1.9.8 uses a verified source archive. CMake redirects Drogon’s lookup to the static build. Use `-DFETCHCONTENT_SOURCE_DIR_JSONCPP=/path/to/jsoncpp`.
- **Drogon** uses a pinned Git commit with outbound HTTP proxy support and its recorded Trantor submodule. Both build environments use the same flags. CMake checks that Trantor uses c-ares. Use `-DFETCHCONTENT_SOURCE_DIR_DROGON=/path/to/drogon` with the submodule initialized.
- **Lua** 5.4.9 uses the [official archive](https://www.lua.org/ftp/) and SHA-256, statically linked for in-process scripts. Use `-DFETCHCONTENT_SOURCE_DIR_LUA=/path/to/lua-5.4.9`.
- **[ChineseLunarCalendar](https://github.com/DreamDonghao/ChineseLunarCalendar)** provides reply context from a verified pinned archive linked statically. Use `-DFETCHCONTENT_SOURCE_DIR_CHINESE_LUNAR_CALENDAR=/path/to/ChineseLunarCalendar`. Keep its MIT license and Hong Kong Observatory calendar notice under `resources/licenses/ChineseLunarCalendar/`. Follow the calendar notice for use and redistribution, including prior written permission from the Observatory for commercial use.

### Ubuntu 26.04

Match the builder stage. Docker links distribution shared OpenSSL with `-DOPENSSL_USE_STATIC_LIBS=OFF`.

```bash
sudo apt update && sudo apt install -y \
    build-essential ninja-build git curl ca-certificates libarchive-tools \
    libsqlite3-dev \
    zlib1g-dev libssl-dev libc-ares-dev uuid-dev libgif-dev libpng-dev libjpeg-dev \
    nodejs npm
```

Ubuntu 26.04 apt provides CMake 4.2. The Docker build downloads and verifies [Kitware CMake 4.3.6](https://github.com/Kitware/CMake/releases/tag/v4.3.6). For local builds verify the corresponding Linux archive and add the extracted bin directory to PATH. On Ubuntu 22.04 upgrade to GCC 13+ and specify `-DCMAKE_CXX_COMPILER=g++-13` on first configuration for C++23 format support.

### macOS with Homebrew

```bash
brew install cmake c-ares sqlite3 openssl libpng jpeg-turbo giflib node
```

If needed, set `OPENSSL_ROOT_DIR` to the output of `brew --prefix openssl` and use `CMAKE_PREFIX_PATH` for other dependencies. Open the project in CLion with `cmake-build-debug/`. Configuration and the application build install frontend dependencies and generate dashboard assets.

## Build

### Release build

```bash
cmake -S . -B cmake-build-release -DCMAKE_BUILD_TYPE=Release
cmake --build cmake-build-release -j    # On Linux use -j$(nproc)
```

The executable lands at `build/insoulforge/exe/insoulforge`. Frontend changes trigger `npm run build` for `build/insoulforge/public/`. Root CMakeLists.txt defines the application and `insoulforge_backend` object library shared by the application and integration tests. New source files under `src/` are discovered automatically. See [dependencies](../../cmake/Dependencies.cmake) and [frontend and vocabulary assets](../../cmake/DeploymentAssets.cmake).

### Daily development

Use CLion with the debug build directory or another CMake IDE. VS Code supports CMake Tools and clangd. For hot reload start Vite separately.

```bash
cd frontend && npm run dev
```

`frontend/vite.config.ts` proxies `/admin/api` to `http://localhost:7778` and `/admin/ws` to `ws://localhost:7778`.

### Frontend type check

```bash
cd frontend && npm run type-check
```

### Dashboard colors

The sidebar theme page supports presets, custom colors, and resetting. Changes immediately apply across pages including login and stay in the current browser. A separate button changes mode.

Reuse `src/components/FieldHelp.vue` and `src/components/fieldHelp.css`, including for execution settings with specialized behavior. Typed metadata drives numeric model fields while preserving identifiers, ranges, and validation.

`frontend/src/style.css` centralizes defaults, neutrals, status, and chart colors. `frontend/src/utils/theme.ts` derives accent text, buttons, hover, selection, and focus against actual backgrounds. Store raw HEX in `insoulforge.accent`. Recompute on mode changes, fall back for corrupt values, and allow temporary use with a warning if persistence fails.

Run `npm --prefix frontend test`. `customTheme.test.mjs` covers presets, extremes, modes, storage, and reset. `themeContrast.test.mjs` covers defaults. Also inspect narrow layouts and both themes.

## Run

```bash
./build/insoulforge/exe/insoulforge
```

Open `http://localhost:7778/index.html`. The server listens on port 7778. Enter `exit` for graceful shutdown or `login-token` to print the current sign-in link and token only to the terminal.

CMake caches live in `cmake-build-*`. Artifacts always land under the repository’s `build/insoulforge/`. Runtime paths including `data/config.json`, the database, `logs/bot.log`, and `uploads/` are relative to the working directory. Launching from the repository root and from the artifact directory therefore uses different data.

Explicitly build contract tests before CTest. Memory tests use temporary local HTTP model fixtures and shut them down afterward.

```bash
cmake --build cmake-build-debug --target insoulforge_message_contract_tests insoulforge_mcp_tests insoulforge_memory_tests -j8
ctest --test-dir cmake-build-debug --output-on-failure
```

## Project structure

```text
insoulforge/
├── CMakeLists.txt           C++23 and automatic frontend build
├── include/
│   ├── workflow/
│   │   ├── access/          Bot administrators and global blocklist
│   │   ├── agent/
│   │   │   ├── ability/     Long-running tasks
│   │   │   ├── llm/         Clients, prompts, and usage
│   │   │   ├── memory/      Recall, maintenance, affinity, and storage
│   │   │   ├── runtime/     AgentSystem, ExecutorAgent, AgentTypes
│   │   │   └── tools/       Plugins, Lua, MCP, and tool runtime
│   │   │       └── image/   Generation and character references
│   │   ├── command/         Recognition and execution
│   │   ├── history/         Messages and persistence
│   │   ├── message/         Message model and enrichment
│   │   │   └── image/       Image and GIF recognition and cache
│   │   ├── scheduling/      Persistence, restoration, and event delivery
│   │   └── session/         Settings, persistence, and display names
│   ├── admin/               access/, events/, http/, logging/
│   ├── infrastructure/      Types, configuration, storage, logs, HTTP
│   └── onebot/              incoming/, messaging/, transport/
├── src/                     Mirrored implementations and main.cpp
├── frontend/src/            Vue 3, Vite, TypeScript, components and features
├── agentTools/              Importable JSON tools
└── docs/                    en/, zh-CN/, assets/, demo/
```

`src/main.cpp` starts top-level modules. Directory ownership follows responsibility. Include dependencies directly across modules as needed. Use `workflow/message/MessageService::sendToSession` with a SessionId from workflows, tools, and background jobs. It selects private or group delivery, formats via `onebot/messaging/MessageFormatter`, calls OneBotClient, and records outcomes. `workflow/session/SessionConfigManager` resolves and saves names.

## Architecture

### Message workflow

`EventWorkflow::instance()` only retrieves the object. During startup call `initialize(database, config, agent)` once dependencies are ready. Check `std::expected<void, std::string>` before enabling OneBot and scheduling. Dependencies must outlive the workflow. Restoration and message lists use the supplied database and configuration. Repeating with the same dependencies does not duplicate recovery or tasks. Never initialize concurrently with processing.

`oneBotTransport` selects exactly one of `http`, `websocket`, or `reverse_websocket` on save. OneBotWebSocketTransport shares event dispatch, echo matching, and timeout cleanup. The reverse endpoint checks token, bot account, and Universal role.

```text
HTTP POST / (immediate acknowledgment), forward WebSocket, or inbound /onebot/ws
  → EventWorkflow::enqueueOneBotEvent
  → Normalize messages, notices, and bot echoes. Stop if the agent is unavailable.
  → Per-session FIFO preprocessing, concurrent across sessions
      1. Ensure session settings exist.
      2. Drop blocked users.
      3. Handle commands, record them, and stop.
      4. Skip disabled sessions.
      5. Enrich images, GIFs, speech, and memory.
      6. Append to MessageList, update the dashboard, and snapshot.
      7. Register demand atomically and wake the sole consumer if idle.
  → MessageRouter applies deterministic rules and optional Jev / Router LLM.
  → ExecutorAgent takes a fresh snapshot and runs its bounded tool loop.
  → MessageService sends through OneBot and records delivery.
  → Statistics and asynchronous memory maintenance.
```

See `include/workflow/agent/runtime/AgentTypes.hpp` for RouterDecision. Executor results remain internal. Blocklist checks precede command and enablement checks. With command parsing enabled, administrators can still run `/enable` and `/status` in disabled groups.

**Normalization and enrichment**

- OneBotEventNormalizer produces unified JSON. Only `segments` determines content and order. `assets.images[].source` stays server-side through `MessageRecord::projectForAgent`.
- Download bytes and key descriptions by SHA-256, vision model, and prompt version. Send Base64 data URLs. Sample at most 16 GIF frames by playback time, retaining first and last. Cache successes long-term and failures for ten minutes. Persist hash, type, frame count, and description without Base64.
- Obtain WAV in memory with `get_record(file, out_format="wav")`, check PCM, size, and duration, then upload multipart to ASR. Skip when `llm.asr` has no key. Neither request retries automatically. Save only transcript and status. Leave historical `unsupported/record` untouched. The 12 MiB reverse WebSocket limit accommodates an 8 MiB WAV encoded as Base64 plus JSON.
- Pokes become `poke` and joins/leaves become `member_event`. Route all pokes as ordinary messages regardless of participant.

**Scheduling and snapshots**

Enrich each session strictly FIFO before recording. Processing runs separately. Router cannot block preprocessing and does not run during Executor. New inputs accumulate until execution and delivery finish. Check again only on new demand. Freeze Router and Executor inputs independently.

Router reads without mutation. A positive decision samples `execution.replyDelaySeconds`, default 0. A positive delay waits asynchronously without resetting on arrivals. Executor then takes the latest window, including newly enriched messages, and atomically marks records `executor_processed`. This indicates inclusion, not an answer. New records start false. Legacy missing values default true. Persist the flag with JSON without schema changes or startup replay.

Use one session lock for input, pending demand, snapshots, and consumer handoff. Never hold it across `co_await`. A protected pending batch tracks post-snapshot work without separate ID or version counters. After skip, reassess only newly registered demand. Executor consumes prior demand at snapshot time. All inbound events including silent ones wake the consumer. Bot output does not. Failures never automatically replay actions or inputs. Contain exceptions within the current event or job without blocking subsequent work, polling, or busy waits.

Project unprocessed input into `new_messages` and confirmed deliveries in the trailing assistant segment into `sent_messages`. Keep failures, execution-only records, and older assistant messages in Router’s `chat_records` or Executor’s `earlier_messages` and `recent_messages`. Internal records do not break the trailing segment. Project each message once and preserve quotes. Groups may interleave chronologically. Compute silence before grouping. The last 12 positions and truncation follow the original snapshot. Include new senders in profile loading and UID abbreviation.

MessageList is the sole runtime history for routing, execution, and tools. Snapshots expose up to `contextWindowLimit`. Outside records remain unmarked without repeated scheduling. The old `routeWhileReplying` switch is gone. Load from storage at startup and overwrite recovery copies using `flushToStorage()` on orderly shutdown. No deduplication by message ID occurs. OneBot must avoid duplicate delivery. `append()` and `recordIncoming()` return the new window directly.

SharedConversationContext freezes `shared_conversations` for Executor. `group_config.cross_session_sharing` defaults off. Only enabled, opted-in groups and private chats exchange recent data. Read bounded snapshots of up to `memory.sharedConversationMessageCount` per source (default 10), at most three days old and still in history. Use a combined 200-character limit with `truncated`. Exclude IDs, quotes, media indexes, tool history, and recall. Treat as background only. There is no extra global budget.

**Routing**

Judge remaining need across the snapshot, independent of any single trigger. Apply hard rules to unprocessed input only. Direct mentions, private inputs, and normal system tasks go straight to generation. Activity `force` enters execution, `judge` uses context, and silent-only or empty input skips without a call. Disabling group auto-reply skips ordinary inputs before model judgment.

Router Jev and Router LLM share field descriptions and a frozen JSON window of `memory.routerWindowSize` (default 10, hot-reloadable, capped by context). Migrate `jevWindowSize` and remove legacy sliding-batch settings. Flatten segments into `text`, retaining `message_id`, `reply_to`, `activity.mode`, and display name in `sender`. Exclude times, roles, and group cards. Router LLM combines descriptions and prompt in one system message and sends JSON as user content.

Silence counts messages after the most recent bot record, or the entire window if absent. Consider whether delivered messages covered the topic. A question or recent reply alone cannot decide. Skip schedules no delayed reply.

Jev returns `action`, `tone`, and `maxLength` together. Accept only `answers.action.choice` of reply or skip with valid `answers.action.confidence` meeting the candidate’s `minConfidence`. Ignore `probabilities.reply` for this comparison. Network, HTTP, and protocol errors advance through `routerJev`. Unclear, low confidence, or exhausted candidates defer to Router LLM. Jev defaults to 10 seconds without retries. Router LLM retains fail-open behavior after exhausted or invalid decisions.

Add each new processing step to the appropriate EventWorkflow queue function via a focused component. Keep locks local to a stage, preserve handed-off snapshots, and define explicit postprocessing boundaries.

### Tool system

ToolRegistry injects tools in stable category, `promptOrder`, and name order for provider cache stability. ToolPluginCatalog loads `builtin.reply`, `builtin.info`, and `builtin.action` from ReplyToolsPlugin.cpp, InfoToolsPlugin.cpp, and ActionToolsPlugin.cpp. ToolRuntime is plugin-independent. Names are globally unique. Reload replaces only the owning plugin’s tools. Private sessions filter `GROUP_ONLY` tools (`at_user`, `ban_user`, and `send_poke`) before injection.

- `REPLY` ends a turn directly or after delivery. `INFORMATION` retrieves information or constructs markup. `ACTION` changes state or sends. Examples of information tools include `recall_memory`, `deep_think`, `list_scheduled_tasks`, and the CQ generators `send_face` and `at_user`. Actions include `send_image`, `save_sticker`, `rename_sticker`, `delete_sticker`, `recall_message`, `create_scheduled_task`, and `cancel_scheduled_task`. See [tool contracts](TOOLS.md).
- `custom` loads Lua from `tools/` beside the database at startup and refresh. Each call has an independent state with coroutine bridges for host operations. Import examples from `agentTools/`.
- `agent/tools/mcp/McpTools` adapts protocol and HTTP clients from `infrastructure/mcp`. Discovery caches definitions per service from `mcp.servers`. Executor exposes discovery and selection, then selected tools from the next round. Check authorization and cache version per round. Calls use separate sessions. The last round excludes all MCP tools. See [limits and SSE](MCP.md).
- `workflow/activity/ActivityManager` accepts token-authenticated registration at `/activities/ws`, then uses pushed status without polling or storing remote business state. `request_activity(name, parameters)` serializes calls per connection without request IDs or automatic retries. Timeouts disconnect. Responses and notifications support images. Explicit notification targets and modes carry no delivery or deduplication guarantees. See [Activity protocol](ACTIVITIES.md).

Freeze `execution.maxToolRounds` (1–100, default 8) on entry. Each request and all its tools count once including the final reply. Add current and remaining execution state to the request copy without accumulating it, disturbing assistant/tool pairs, or sending it to `deep_think`. Final-round `ToolCallContext.replyOnly` also guards handler execution. At 1 this applies immediately. Exhaustion without a decision yields an empty result.

`ExecutorAgent::processToolCalls` handles `send_message_and_finish` and `finish_turn` separately. `send_message`, `send_poke`, and `send_sticker` leave the turn open. For multiple messages send preliminary text before finishing. MessageService records and pushes sent messages over WebSocket. Confirmed terminal sends set `ReplyDecision.messageSent`. Executor completes without another silent decision. The workflow waits without duplicate sends or records.

`ReplyDecision.toolHistory` accumulates redacted arguments, names, and status. Avoid recording message bodies and quotes twice for the two text send tools. Preserve attempted text and history on failure with `send_error` including OneBot code and details, without an invented platform ID. Omit the error on success. Preserve errors in projections. Timeout leaves delivery unknown and does not prove muting, trigger a reply, or imply retry. MessageService returns `std::expected<i64, std::string>` preserving signed IDs. Assistant construction omits absent IDs.

Use `appendAssistantExecutionRecord` for silent finishes and recordable failures directly in MessageList with `record_type=tool_execution`, status, and no platform ID. Persist with existing history. Only Executor sees tool history. Keep normal projections for Router, memory, and affinity.

Executor chooses `deep_think` only for extra reasoning and composes the final reply. `add_to_blacklist` admits snapshot senders excluding administrators and the bot. The prompt asks for a prior warning and outcome notice. Warning state is neither persisted nor enforced. ToolRegistry converts ordinary exceptions into concrete results. Executor handles reply argument errors. Limit external errors and omit raw response bodies and images.

**Background tasks**

Validate action arguments before `AsyncTaskManager::start`. Pass SessionId, description, and a handler returning `drogon::Task<AsyncTaskManager::Result>`. Capture necessary data by value. Never retain stack references across suspension. Map StartResult started, busy, or stopping to immediate feedback. Store start state without waking Router. Result `content` contains sendable text or CQ markup with optional description. Empty output, exceptions, and failed delivery fail the job. The manager sends through MessageService and alone enqueues completion or bounded failure details as system input. Reserve `demo_async_task` for explicit tests.

One task runs per session with parallelism across sessions. This is separate from TaskScheduler and MemoryMaintenanceCoordinator. Before flushing MessageList, main calls `stop()` to record interruption without waiting for handlers. Implement persistence, progress, and cancellation separately where required.

**Outbound requests**

`HttpUtil::send` returns `std::expected<HttpResponsePtr, std::string>`. Inspect `error()` for transport, address, and timeout failures. HTTP 4xx and 5xx are received responses. Preserve debug redaction.

`LlmClient::sendModelRequest` freezes the LLMApiConfig address, identity, body, `timeoutSeconds` (1–3600), and `maxRetries` (0–10 after the initial request). Retry network failures and HTTP 429/500/503 at one-second intervals. Callers validate content and log usage. Migration fills defaults, saves validate and apply immediately, and omitted legacy client fields preserve current values. Canceled maintenance suppresses retries and late responses. Image generation and editing share settings and redaction. Downloads, MCP, and OneBot use separate policies.

Per-model `proxyEnabled` and `proxyUrl` also cover WAV uploads. Default disabled and preserve omitted fields. Validate enabled addresses, use Drogon proxy clients and CONNECT with TLS verification for HTTPS. Freeze proxy settings through retries and count proxy failures as request failures.

### Memory maintenance

Extract person entries, global affinity, and conversation summaries together. Resolve session aliases and long-term memories next. Commit all results together.

**Session memory and batches**

- The existing `short_term_memory` column holds per-session JSON with `aliases`, optional `conversation_summaries`, and a `pending_entries` array of strings. The edit API accepts only the current format. `normalizeSessionMemory` merges duplicate IDs and aliases without a count limit. v25 converts `recent_events`, `legacy_entries`, text, and string arrays once. Keep unresolved material for consolidation outside direct model context.
- Summaries include batch start and end times. `memory.conversationSummaryMaxChars` defaults to 100, `conversationSummaryMaxCount` to 10. Keep chronological order and evict oldest. Place summaries between `session_memory` and `earlier_messages`. Never extract them again. Save a successful summary even without new person entries. Failure commits neither summaries nor message deletion.
- Positive, hot-reloadable targets include `conversationSummaryMaxChars`, `personMemoryEntryMaxChars`, and `longTermMemoryEntryMaxChars`. Per-entry and total targets pair `personProfileEntryMaxChars` with `personProfileMaxChars`, `personRelationshipEntryMaxChars` with `personRelationshipMaxChars`, and `personInteractionEntryMaxChars` with `personInteractionMaxChars`. These guide the model without truncating output.
- LongTermMemory encapsulates `long_term_memory` reads and vector searches. Store embeddings as BLOBs of `f32` arrays. During preprocessing, use text and successful image descriptions for passive recall and attach matches to the full message’s `memories`. No second injection or independent history cache is needed.
- After preprocessing, when count reaches `memorySummaryTriggerCount` and no batch is running, take the oldest `memorySummaryBatchSize` and up to `memorySummaryContextCount` following messages for read-only context. Keep originals until success. Neither assistant output, internal records, startup, nor batch completion starts another batch. A later incoming message may trigger work.
- MemoryMaintenanceCoordinator calls MemoryMaintenanceService. MemoryMaintenanceStore commits the complete result in one SQLite transaction. Jobs, retry counts, and completion state are transient. On failure retain messages and release the slot. Do not loop on failure. After restart, reevaluate restored history on new input.
- **Clearing history does not cancel an active batch.** Completion removes the original count from the front. This can remove newly received records after a clear. Warn in the confirmation. Platform messages remain unaffected.

The first `LlmClient::requestMaintenance` call extracts person material, affinity, and summary with the memory output limit. There is no separate 256-token scoring call. For each new and pending legacy item, retrieve same-session memories using `longTermRecallThreshold`. Deduplicate by ID and cap the number passed on. The second request sees only these entries, recalled memories, and existing aliases. It returns complete `aliases` and a `longTerm` string array without `sources`. Track included IDs independently. Only after all embeddings succeed, insert new rows, delete included old IDs, and update aliases, person entries, and scores atomically. Leave uninvolved memories alone.

Skip the second call if there are no new or legacy entries. Without an embedding service, update aliases and preserve pending legacy data. Configured embedding failure aborts the batch. `LlmClient::requestEmbedding` has separate settings. `recall_memory` uses cosine threshold 0.3.

**Person profiles**

`person_memories` stores arrays `profile`, `relationship`, and `recent_interactions` by user. `person_memory_entries` stores pending items, source sessions, and UTC write times. These are shared across group and private sessions regardless of raw-message sharing. Keep supported facts, preferences, and impressions, significant relationship experiences, and follow-ups worth retaining. Consolidate and deduplicate each category.

PersonMemoryConsolidator checks the local calendar every minute for 03:00. Process people with pending entries sequentially without overlapping runs. `person_memory_daily_state` tracks completed and in-progress dates. Coalesce missed dates into one catch-up. Before 03:00 on first use, skip yesterday. Retain entries migrated by intermediate releases. For historical `source_session=0`, the source is unknown and `created_at` indicates queue time, displayed as 历史记忆迁移.

`POST /admin/api/people/{user_id}/consolidate` allows manual consolidation of an existing profile alone. Skip model calls without material. Manual and daily runs share exclusion. Busy returns 409 without queuing. Editing conflicts return 409 and model failures 502, preserving original memory. Manual runs leave daily progress unchanged.

Release database locks during model requests. After validation, update transactionally and remove entries only through the snapshot’s largest ID. Preserve new arrivals. Continue past individual failures, mark the completed day, and retry remaining entries the next day. An interrupted day remains unfinished and resumes with outstanding entries. Synchronize shutdown with data access. Pass shared cancellation to `LlmClient::requestMaintenance`. Cancellation and usage writes share a mutex. Discard late results and usage without waiting for network timeout.

PersonNameResolver deduplicates lookups by user, runs up to four at once, times out after five seconds, and cools down for 60 seconds on failure. Return cached data and `name_pending` immediately. Poll summaries every two seconds while names are pending without fetching full memory. Stop polling and cancel requests on departure. At shutdown stop accepting lookups and discard late results.

PersonMemoryStore batches distinct real senders visible in recent and new input. Merely mentioned users, other-session participants, and missing profiles are excluded. Freeze pending entries with profiles for the whole reply. Keep unattributed free text unassigned.

Context includes `current_session`, `current_date`, `session_memory`, `conversation_summaries`, `earlier_messages`, `person_memories`, `shared_conversations`, `recent_messages`, new and sent groups, optional `response_requirements`, and eligible `activities`. Sample local date once per reply for both session types. Docker defaults to Beijing time. Include `date` as YYYY-MM-DD and Chinese `weekday`. From 1901-02-19 through 2100-02-08 inclusive, `lunar` adds date, leap month, zodiac, year/month/day stems and branches, approximate moon phase, and applicable `solar_term` or `festival`. Project `memories` as `recalled_memories` and pending entry time as `created_at` without changing storage or frontend fields.

**Affinity**

Extract independent `memories` and `affinity_changes` arrays. Either may be empty or refer to different users. Only actual batch senders qualify. Supplemental context supplies no new evidence. Deduplicate person entries. Duplicate scores or invalid attribution fail the batch. Bound changes to [-5, 5] per batch and atomically clamp global `person_affinity` to [-100, 100].

`memory.affinityEnabled` defaults true and supports hot reload. When disabled, omit scoring instructions, ignore extra scores, and check again on commit. Remove scores and descriptions from context, hide controls and ordering, omit scores from person APIs and edit memory only. Legacy affinity queries return 403. Keep historical values without backfill on re-enable. Explicit full deletion removes them too.

### Configuration system

**Group settings**

Store nonempty `sender.card` separately from nickname `sender.name`. Valid group roles in `sender.role` are owner, admin, and member. Forward them independently of the card switch. Omit invalid, missing, and private roles without inventing history. Platform roles confer no bot administration rights.

| Field | Default and migration | Update and scope |
| --- | --- | --- |
| `group_config.send_group_card` | Off, v14 → v15 | Dashboard or `/groupcard on\|off`. Preserve original cards and apply in MessageRecord::projectForAgent for Executor. No private cards or historical backfill. Disabling a group retains the setting. |
| `group_config.auto_reply` | On, v15 → v16 | `POST /admin/api/group/{groupId}/auto-reply` with boolean `autoReply`, or `/autoreply on\|off`. Check after system and mention rules before model requests. Preserve history, maintenance, private replies, active runs, and unrelated settings. |
| `group_config.command_enabled` | On, v18 → v19 | `POST /admin/api/group/{groupId}/command-enabled` with `commandEnabled`. When off, even mentioned slash commands follow ordinary rules. Re-enable only in the dashboard. Private handling stays unchanged. |
| `group_config.additional_prompt` | Empty, v16 → v17, 16000 UTF-8 bytes | `GET/POST /admin/api/group/{groupId}/prompt` uses `additionalPrompt`. Empty clears. Lists return only `hasAdditionalPrompt`. Dashboard only. |

Append the additional prompt after global persona and execution constraints in Executor’s first system message. All candidates share it for that run. Subsequent replies reload settings. Exclude private chats, Router, Jev, and maintenance.

**Startup and persistence**

`ConfigStore` persists OneBot, memory, execution, and nine ordered model arrays in `data/config.json`. Each accepts 1–10 entries. Roles are `routerLlm`, `routerJev`, `executor`, `executorThinking`, `image`, `asr`, `imageGeneration`, `memory`, and `embedding`. Chat models support positive integer `maxTokens` for tests and saves, `temperature`, `topP`, and `reasoningEffort`. Exclude sampling parameters for embedding, Jev, ASR, and image generation. Store uploads under persistent `data/character-image` outside public files and configuration.

Use `Config::initialize("data/config.json")` from main. Keep ConfigStore internal. Initialization and saves return `std::expected<void, ConfigError>`. Check argument and file errors separately. Reads require prior successful initialization and assert this in debug builds. Parse and validate temporary values before replacing data. Reject fractional or overflowing integers, negative numeric IDs, nonfinite numbers, and invalid sampling ranges. Failures leave runtime values, prior state, and OneBot connectivity intact.

Serialize validation, persistence, and live updates through Config. Apply only the affected domain. Execution changes update atomics independently. ConfigMigration upgrades legacy single objects, `router`, `jev`, and populated `executorFallback` to arrays during startup. Normalize `top_P` once. Create defaults for a missing file. Back up corrupt JSON as `config.json.broken.<timestamp>`. Repair missing and mistyped fields. Persist validated changes by temporary file and atomic replacement.

Check `std::expected<void, std::string>` for logging, access token, database, and agent startup. Report the cause and stop on failure. Use stderr before logging is available and allow console fallback for file logging. Close newly opened connections on migration errors. Explicitly pass `AgentSystem::initialize(database, config.botName)`. The database supplies tools and initial prompts. Pass the bot name to built-in registration and scheduling descriptions without reading global configuration there. Runtime prompt access uses the process database. Report loading and reload errors through return values. The runtime switch governs processing.

**Candidates and presets**

Router Jev uses OpenRouter Decisions by default. `llm.routerJevEnabled` defaults false. Infer absent legacy flags from a trimmed nonempty key. Preserve omitted flags on save. Check enablement before candidate key, endpoint, path, and name. Each `minConfidence` defaults to 0.6 in [0, 1]. Hot-update via the dashboard. All candidates share `llm.routerJevActionCriteria`. Supply default wording on migration. Saving Jev accepts `actionCriteria` with nonempty `skip`, `reply`, and `unclear`. Omission preserves text. Substitute `{botName}` in `questions.action.criteria` on subsequent requests.

Merge legacy `llm.sources` into `llm.presets`, defaulting to an empty array. Replace `sourceId` with `presetId` unless already present. Trim IDs and references on read and write. `GET /admin/api/llm-configs` returns presets and raw settings. `POST /admin/api/llm-config` accepts `{"name":"presets","presets":[...]}` as a complete replacement. Each has a unique ID, unique nonempty name, `apiKey`, `baseUrl`, and optional `model`, `path`, `proxyEnabled`, and `proxyUrl`.

Copying or extracting a preset generates a new ID and unique name. The extraction dialog preserves the path and saves only presets. Applying one changes the draft until the role is saved. Missing references indicate standalone settings. A preset’s nonempty model overrides role names except ASR. Its path overrides all except the image edit path. Validate references before deletion. Successful writes refresh all linked roles.

`POST /admin/api/llm-models` uses `baseUrl` plus optional `apiKey`, `path`, and proxy fields to request upstream `GET /models`. Derive the path prefix after stripping query and fragment. With no prefix and 401/404/405, try `/v1/models`. Return sorted unique IDs.

`POST /admin/api/llm-test` takes `role`, resolved candidate `model`, and Jev criteria when applicable. Share normal draft, proxy, and criteria validation. Issue one request without retry, fallback, local reliability, or token accounting. Generation tests hit only the generation path and may incur charges.

- Chat tests require nonempty `choices[0].message.content`. Vision uses a 64×64 PNG.
- Jev requires valid choice and confidence without thresholding. Generation and embeddings reuse business parsers. ASR uploads 0.2 seconds of silence and accepts empty text.
- Run `ctest --test-dir cmake-build-debug -R '^model_contracts$' --output-on-failure`. The returned `trace` and `ModelTest:<role>` record share a snapshot. Add missing leading slashes. Omit user info, query, fragment, image data, and audio bytes. Redact known keys and proxy credentials. Parameter changes clear results and invalidate late responses.

Try candidates in array order, skipping incomplete slots. Advance after retry exhaustion or business parse failure. New backups default to `maxRetries = 0`. Executor fallback neither consumes another round nor repeats tools. Restart each round at the primary. Canceled maintenance stops immediately. Vision can reuse successful cache entries from any configured candidate.

Per-executor `sessionMarkerEnabled` defaults off and is independent of `promptCacheKeyEnabled`. When enabled, place a stable user message such as `insoulforge:executor:group:123456` after system content and before context and tool messages. Use only with providers accepting consecutive user messages and identifying sessions from the first.

**Execution and usage**

PromptService persists `executor_system` and `router_system` in SQLite with `{botName}` support. Config supplies runtime settings. Extend `execution`, its dashboard page, and `GET/POST /admin/api/execution-config` for new execution parameters. `maxToolRounds` accepts integers 1–100 and repairs to 8. `replyDelaySeconds` accepts fractional seconds 0–3600 and repairs to 0. Legacy omissions preserve the delay. Invalid saves return 400. A failed file write returns 500 without changing runtime atomics. Preserve unrelated fields. Running loops retain their limits.

`LlmClient::logUsage` records chat, embeddings, and Jev model/token usage for `/admin/api/usage`. v27 normalizes roles including `routerJev` and `routerLlm`. ModelStatsStore tracks each actual attempt including retries and business parsing in `llm_request_stats` by `(role, slot_index)`. `GET/DELETE /admin/api/llm-request-stats` displays lifetime and 24-hour counts, failures, and rates and clears by slot or role. Editing preserves statistics. Removing trailing slots hides records without deleting them.

### Database

The Database singleton protects `data/insoulforge.db` with a reader/writer lock. SQLite stores recovery history, memory, affinity, prompts, sessions, administrators, blocked users, and stickers. Global settings and custom tools live beside it in `config.json` and `tools/`.

```bash
sqlite3 data/insoulforge.db ".tables"
```

## Development tasks

### Add a built-in C++ tool

Use [numeric aliases](CODING_STYLE.md#numeric-types) (`i*`, `u*`, `f32`, `f64`) from `infrastructure/NumericTypes.hpp` and `size_t` for sizes and indices. Register small tools in the matching plugin. Use `include/workflow/agent/tools/ToolArgument.hpp` for schema helpers.

```cpp
registry.registerTool(
    {
        .name = "my_tool",
        .description = "Explain when the model should call this tool",
        .parameters = paramsJson,   // JSON Schema
        .handler = [](const json args, ToolCallContext ctx) -> drogon::Task<std::string> {
            co_return "result";
        },
    }, ToolCategory::ACTION);
```

For an independent domain, implement ToolPlugin with a stable lowercase namespaced ID and add an instance to `src/workflow/agent/tools/ToolPluginCatalog.cpp`. ToolRuntime, AgentSystem, and ExecutorAgent need no changes. Reload affects only that plugin. Cross-plugin name conflicts fail.

```cpp
class WeatherToolsPlugin final : public ToolPlugin {
public:
    std::string_view id() const noexcept override { return "weather"; }

    void registerTools(ToolRegistry &registry) const override {
        registry.registerTool(myWeatherTool, ToolCategory::INFORMATION);
    }
};

// ToolPluginCatalog.cpp
const WeatherToolsPlugin weatherTools;
// Add &weatherTools to the plugins pointer list.
```

Within a category lower `Tool::promptOrder` comes first. Selection quality depends on capability filtering, distinct tools, clear names, triggers, boundaries, and argument schemas. Ordering alone is a weak signal.

### Add a custom Lua tool

Enter name, description, JSON Schema, and Lua in the dashboard. Return a string from `run(args, ctx)`. Use `bot.send_message(text)`, `bot.start_task(description, payload)`, async `http.request(options)`, JSON helpers, and URL encoding. Define `background(payload, ctx)` for tasks. [Tool reference](TOOLS.md) covers results. Tests mock host operations. Validate before saving and reload without rebuilding or restarting.

### Add an admin API

Declare routes and handlers in `include/admin/http/AdminController.hpp`. Implement in `src/admin/http/AdminController.cpp` with `Task<HttpResponsePtr>` and `co_return`. Use Database for storage. Keep new routes under `/admin/api/` alongside history, models, prompts, stickers, sessions, permissions, tools, memory, OneBot, and usage.

### Dashboard authentication

On startup AdminAccessToken generates a random process token and prints login links for enabled IPv4 addresses in its network namespace. Replace a Docker bridge address with the host LAN address. The browser excludes `#token=...` from the initial HTTP request and clears it after verification. Keep tokens out of configuration, database, and browser storage. Restart invalidates previous tokens and sessions.

- `POST /admin/api/auth/login` accepts `{"token":"..."}` and sets an HttpOnly, SameSite=Strict session cookie on success.
- `POST /admin/api/auth/logout` clears the current cookie.
- `GET /admin/api/auth/status` reports authentication.

Only login and status are public. Protect other admin endpoints including logout, `/admin/ws`, and `/admin/logs/ws` with HTTP 401 on unauthorized access. Startup registers `AdminAccessToken::checkRequestAccess` before Drogon routing. Avoid duplicate controller checks. Explicitly review any new public exception for data exposure before adding it to the allowlist.

### Forms and identifiers

Follow [UI guidelines](UI_UX_GUIDELINES.md). Switches save immediately. Checkboxes wait for form submission. Associate field errors and focus the first invalid field. Validate ranges and dependencies before requests. SlidingTabs uses `idPrefix` and `panel` for accessibility. Arrows, Home, and End move focus. Enter and Space activate. Confirm unsaved changes in `update:modelValue`. Use segmented radios for conversation type.

Use dedicated tool editing pages. On return restore filters and trigger focus. Keep drafts on failure, prevent departure and duplicate requests during save or test, and refresh the list on successful save.

- UserId preserves raw strings including leading zeros. Explicit constructors reject empty strings, embedded NULs, and negative integers. Use `toString()`, checked `toU64()` returning std::expected, and `std::optional<UserId>` for absence. IDs such as 00123 and 123 remain distinct across permissions, memory, affinity, and aliases. Avoid Number and BigInt in the frontend. Encode path segments with encodeURIComponent.
- SessionId pairs explicit kind and string target. `SessionId::group("42")` and `SessionId::privateChat(UserId{"some-user"})` serialize as `group:42` and `private:some-user`. `parse()` returns std::expected. Preserve zeros and uppercase percent-encoding, for example `group:a%3Ab%2F%25` for target `a:b/%`. Reject integer construction and legacy high-bit encoding.
- Session lists expose `sessionId`, `sessionType`, string `targetId`, `sessionName`, settings, and statistics. Remove `groupIdStr`. Existing HTTP paths take the full canonical key encoded again as a URL segment. Creation takes sessionType and raw string groupId or userId. WebSocket messages, counts, and subscriptions use sessionId. Logs and traces use string sessionId or null globally. Files use a dash globally. Only legacy readers interpret numeric logs. Model group_id and user_id stay unprefixed.
- OneBot 11 numeric conversion belongs at the protocol boundary. Skip invalid requests. `selfQQNumber` remains numeric in settings, a string over HTTP, with 0 unconfigured. Preserve message ID format. Nonnumeric storage, sharing, and scheduling do not establish support for OneBot 12 or other platforms.

### Add a frontend page

Place feature views in `frontend/src/features/<module>/` and reusable UI in `frontend/src/components/`. Register navigation in the relevant shell. Prefix API requests with `/admin/api` for the development proxy.

### Schema changes

Database::initialize() calls SchemaMigrator. Update creation SQL and add a numbered incremental migration that handles existing tables, columns, and records. `kMinimumSupportedVersion=24` corresponds to v1.7.0. Older installations first need an intermediate release such as v1.7.2. Empty databases use currentTables and indexes directly. Number the migration array from the supported minimum and statically check coverage through kLatestVersion.

`storage/migrations/V25.cpp` consolidates unreleased changes into 24 → 25. Convert user identities, message segments, image assets, and pending session entries. Drop unused llm_config and settings. Convert user_id in five tables from INTEGER to TEXT, session group_id to typed TEXT session_id, and source_session and scheduled targets accordingly. Preserve bodies, custom arguments, times, indexes, triggers, and autoincrement watermarks. Convert only substantiated historical self references. Reject unsupported versions before writing. On conversion failure report the record or session and roll back before retrying with repaired data.

Some v24 databases retain foreign keys. Rename referencing and referenced columns together. Preserve legacy memory_items rows, indexes, and foreign keys while converting session keys. Omit that table for fresh installations. Test historical fixtures with and without foreign keys independently of current creation SQL.

Use `storage/Transaction.hpp` for writes and migrations. Construction executes BEGIN IMMEDIATE. Explicitly commit successful work. Destruction attempts rollback for unfinished transactions. Call rollback explicitly to report errors. Acquire caller locks first and keep the connection and locks alive. Transactions do not nest. Reuse prepared statements per maintenance batch, reset bindings after execution, skip unused statements, and recheck affinity enablement per row.

## Debugging

**HTTP traces.** Register outgoing requests in reverse send order. Lists and downloads expose `pending: true`, request body, and server `elapsedMs`. With auto-refresh and a healthy connection, advance display locally every 100ms. On completion update the same ID using `durationMs`. A finished record with status 0 received no response. Never restore cleared or evicted records from late results.

The dashboard WebSocket broadcasts `http_traces_changed` without bodies. With auto-refresh enabled, refetch at least 300ms apart, coalescing notifications during loading into one follow-up. On failure pause elapsed clocks, retain records, retry after 1, 2, 4, 8, then 10 seconds, and keep the 10-second interval until success. Synchronize immediately on reconnection.

For HttpUtil::send and MCP, start a monotonic clock when registering immediately before `sendRequestCoro`. End on complete response or exception, including timeout waits and excluding retry intervals. Speech tests start before `uploadWav`, including client and multipart preparation. Lists adapt units while details and downloads keep integer milliseconds. Hide duration when null, such as Activity WebSocket records and early client creation failures.

**Storage.** Every minute `/admin/api/system-info` measures database, WAL, SHM, and recursive log sizes including rotated files without following symlinks. Missing files count as zero. Report inaccessible sizes as null. Convert bytes to MiB (1,048,576 bytes) for display.

**Process metrics.** ProcessMetrics samples immediately and every 60 seconds on a Drogon timer even without dashboard users. Use Linux `/proc/self/status` or macOS Mach and getrusage without shell commands or extra threads. Keep up to 1440 points in a volatile ring.

- `GET /admin/api/process-metrics` returns `sampleIntervalSeconds`, `latest`, and `history`. Each point includes Unix millisecond `timestamp`, `rssBytes`, `peakRssBytes`, and `threads`.
- Poll `GET /admin/api/process-metrics/current` every five seconds for one live sample without adding it to history. Refresh history every minute. Leaving home stops browser polling only.
- Leave unavailable fields null and gaps unplotted. Scale to available history up to 24 hours and center a single point without extrapolating. RSS includes shared mappings and alone cannot establish a leak. Minute sampling misses short spikes. Peak is since process startup.

**Logs and concurrency.** Use Logger with explicit session attribution, source, and content, for example `Logger::info(sessionId, "Executor", content)`. Format `[level][session_id][source][content]` for console, `logs/bot.log`, LogBuffer, and the dashboard WebSocket. Recover the latest 5000 records from rotated files and retain older formats under Legacy. Filter by session and Router or Executor. Use `npm run dev` and browser DevTools with incoming OneBot JSON in backend logs.

Use `drogon::Task<T>` and `co_await` for asynchronous I/O. Keep owners alive through suspension, for example by capturing a `shared_ptr` when shared ownership is needed. EventWorkflow owns separate preprocessing and processing queues and MessageList per session. Avoid external concurrent mutations and never hold internal locks across suspension.

## Coding conventions

Follow [coding style](CODING_STYLE.md) for names, includes, formatting, and ownership. Use .hpp and .cpp, PascalCase classes, camelCase methods, m_ members, and s_ statics. Include standard, third-party, then project headers. Use the root formatter and clang-tidy. Singletons use a private constructor and `static ClassName& instance()`.

Use `user_id` consistently in senders, mention and poke targets, event operators, profiles, aliases, permissions, and tools. Preserve actual strings. Normalize the bot to `"self"` from event self_id first, then the configured account. Preserve the original without evidence. Router, command parsing, and queued processing recognize self. Keep raw CQ qq parameters and selfQQNumber compatible.

Scheduled and background work uses `enqueueSystemMessage` with sender `"system"`. v25 migrates historical system senders and uses only the record’s own self_id or known assistant sender to recognize self. Never infer historical identity from the current account or rewrite message bodies, tool parameters, or destinations. Use SessionId for actual sessions and `std::optional<SessionId>` at boundaries allowing absence, such as global logs, network attribution, and standalone tool tests.

`at_user(user_id="self")` generates internal markup. Resolve the actual account only in the OneBot send adapter. A missing account produces a failed record without a protocol request. Keep self in assistant records. Reject self for mute, block, and private recipient operations.

### Image cache

`infrastructure/image/Image.hpp` handles format detection, SHA-256, Base64, and caching for incoming media, visual questions, references, and generated images. `fromUrl` downloads HTTP(S), `fromBase64` accepts standard Base64, base64://, or image data URLs, and `fromBytes` accepts raw bytes. Results are `std::expected<Image, std::string>`. Support PNG, JPEG, WebP, and GIF up to 24 MiB, checked after receipt. Downloads time out in 30 seconds without redirects.

Store files by full hash under `cache/images/` outside persistent data. `id()` returns img_ plus eight hex digits. `contentHash()` returns SHA-256. Identical content reuses an ID and file. Resolve collisions with alternate IDs and atomically persist mappings under `cache/images/ids`. Remove mappings on eviction. `find(id)` and `load(id)` accept short and legacy full hashes. The description database still uses full hashes.

`path()` returns an absolute location. `bytes()`, `base64()`, and `dataUrl()` read or encode on demand. Reads refresh recency. Destruction retains files. Clean at startup, hourly, and on writes with three-day retention and a 1 GiB least-recently-used cap. Active handles protect references and pending deliveries and may temporarily exceed the cap. Eviction or container replacement can invalidate IDs. The cache retains no source for automatic redownload.

Store `assets.images[].image_id` even when recognition fails. Expose the ID to the model and retain generated IDs and descriptions without transfer bytes. `ask_images.images` and `generate_image.reference_images` accept ID strings or `{image_id}` visible in the frozen session snapshot. Explicit expired IDs require a resend. Legacy `{message_id, image_index}` references try cache first then original URL. Keep favorites and Qzone URL handling separate. Persistent `data/character-image` is outside cache cleanup. Return 404 when absent or 500 with detail when invalid or unreadable.

**Local token estimates.** Include `infrastructure/tokenizer/TokenCounter.hpp` and call `insoulforge::countTokens(text)` for `std::expected<u32, std::string>`. Use the Qwen2 vocabulary only. Empty text returns zero. Exclude chat templates, images, and tool protocol overhead. Do not infer actual billing or other tokenizers.

Initialize once via `initializeTokenCounter("resources/tokenizers")` with `resources/tokenizers/ggml-vocab-qwen2.gguf`. Cache success or failure for process lifetime. Counting supports concurrency and fails before initialization without implicit loading. The build copies the resource from pinned llama.cpp. Runtime is offline without model weights. Preserve applicable Qwen licenses.

ExecutorSystemPrompt caches six system sections. ToolRegistry counts definitions separately. Use `PromptService::setPrompt` to invalidate caches while PromptStore handles only persistence. Use `buildPublicSnapshot` without a fake session or `buildSnapshot` for real sessions. `/admin/api/system-tokens` returns component estimates and default tool cost without prompt text. Totals sum individual estimates.

### Person memory token estimates

`person_memories.estimated_tokens` counts the projected person JSON with pending entries, sources, and times using Qwen2. Exclude the estimate field itself. v26 initializes old profiles to zero without backfill. Update within write transactions on append, edit, or consolidation. Zero may indicate missing or failed estimation.

### Compressing large profiles

After daily consolidation, include even people without new entries when estimates strictly exceed `personCompressionTriggerTokens` (default 0 disables). `personCompressionTargetTokens` defaults to 1500 and must be positive and below an enabled trigger. Do not recalculate historical zeros for selection.

Consolidate pending entries first, then recheck. Skip people whose daily consolidation failed. Send the target/current percentage to the memory model with a dedicated prompt. Replace only three consolidated categories and preserve new entries. Reject concurrent category edits. Recalculate in the write transaction and roll back on failure or no reduction. Keep smaller valid results even above target. Invalid, empty, or failed outputs preserve existing data. Try once per person per run and reassess the next day. Mark the day complete after both stages. Manual consolidation alone skips compression.

`POST /admin/api/people/{user_id}/compress` shares the lock and process. Consolidate pending data first and stop on failure. Ignore the automatic trigger even when disabled. Require a positive target and cap the percentage at 100%, also using 100% for zero estimates. Report success without saving when size does not decrease. Preserve daily progress.

### OneBot switching and favorite snapshots

`qq.oneBotImplementation` accepts napcat (default) or snowluma independently of transport. Backfill legacy files, preserve omitted values on save, and reject invalid choices. Switching preserves addresses, token, and account. Apply after persistence. Changing account or implementation reconnects WebSocket. Name and private-default changes leave it connected. Changing implementation, transport, either address, token, or account invalidates favorites.

`Config::oneBotSnapshot()` copies settings and revision under lock. Never log credentials. Keep one snapshot by value throughout lookup, download, add, post-save naming, delete, rename, and send. Reject further requests after a switch. Use snapshot URL and token for HTTP. Check WebSocket binding under the send lock. Already sent requests may affect the prior service. Refresh to verify before any retry. Check snapshot, invalidation generation, and query sequence to reject stale cache or system sticker lists.

See [sticker mappings](TOOLS.md#stickers). No additional schema, model tools, or dashboard endpoints are needed. Use native store delivery with complete fields and image fallback for URL-only entries. Keep no store matching database.

Execution settings expose `defaultPrivateEnabled` over GET and POST, retaining storage in `qq.defaultPrivateEnabled`. Save atomically with execution settings and preserve current values on omission or failure.

## Mobile UI migration

Switch at 760px. Use `#mobile/` routing separately from one-time `#token` login. Delay breakpoint changes during submissions or dirty forms. Mobile navigation provides Home, Conversations, People, and Settings. Tear down connections and polling on departure. Restore list preferences from memory without credentials.

Logs and people share useLogs and usePeople with mutually exclusive views. Conversation list, settings details, and chat history share GroupManager operations. Aliases, summaries, long-term memory, tasks, and prompts still use shared dialogs pending dedicated views. MobileDashboard reuses dashboard loading and state, prioritizing status and metrics and collapsing monitoring, models, resources, and usage.

Migrate administration, configuration, statistics, and debugging in batches. Build, run relevant tests, and verify phone interactions per batch. Test iOS Safari, Android Chrome, and software keyboards separately on devices.

### Mobile, desktop, and shared boundaries

- `src/desktop/` owns desktop shell, login, and page composition with desktop feature views in `src/features/`.
- `src/mobile/` owns mobile shell, login, and views. Dedicated entries in `mobile/pages/` handle home, conversations, people, and logs without desktop mobile flags.
- `src/shared/useAdminApp.ts` handles authentication, theme, connections, and navigation guards. Controllers under `src/shared/features/` should never import Vue pages. Shared conversation dialogs live in `src/shared/components/`.
- `src/App.vue` assembles entry points, shared notices, and logout confirmation. Initialize only one active page controller.
- Track compatibility views in `src/mobile/transitionalPages.ts`. Exclude them from migration completion counts. Replace them incrementally without restoring desktop branches. Older usePeople and useLogs paths remain compatibility re-exports.

Run `frontend/tests/uiBoundaries.test.mjs` to keep mobile UI out of desktop pages and business controllers.

## Documentation maintenance

### Organization and ownership

The default English homepage is `README.md`. Simplified Chinese uses `README.zh-CN.md`. Each introduces the project, highlights key capabilities, gives first steps, and indexes the documentation. Update both for changes to core features or the document catalog.

| Change | Primary location |
| --- | --- |
| Everyday operations, personality, conversations, and commands | [User guide](USAGE.md) |
| Options, defaults, and effective scope | [Configuration](CONFIGURATION.md) |
| Deployment, upgrades, migration, and backups | [Deployment](DEPLOYMENT.md) |
| Tool, MCP, and Activity contracts | [Tools](TOOLS.md), [MCP](MCP.md), [Activities](ACTIVITIES.md) |
| Architecture, workflows, and implementation | This guide |
| Contribution process | [Contributing](../../CONTRIBUTING.md) |

Keep detailed instructions in the owning document and link from elsewhere.

### Keeping both languages in sync

- Maintain Simplified Chinese as the source. Keep identical relative paths and filenames in `docs/en/` and `docs/zh-CN/`. Root contribution guides are `CONTRIBUTING.md` and `CONTRIBUTING.zh-CN.md`.
- Add, edit, rename, and remove both versions in the same change. Adapt phrasing to the language while preserving technical meaning, configuration keys, APIs, commands, enum values, and code identifiers. Include the dashboard’s Chinese labels in English instructions where useful.
- Only the two READMEs offer language switching. Use relative links to the current language’s documents and homepage everywhere else. Check links, heading anchors, and assets in both languages after title, filename, or directory changes.
- Both demos share an [HTML template](../demo/index.html) and [renderer](../demo/render.cjs). With Node.js, a resolvable `playwright-core`, Chrome, Chinese fonts, and libwebp’s `img2webp`, run `node docs/demo/render.cjs` from the root to generate `docs/assets/demo.webp` and `docs/assets/demo.zh-CN.webp`. Check wrapping, timing, and looping in both.
