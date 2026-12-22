# Configuration reference

[Home](../../README.md) · [User guide](USAGE.md) · [OneBot](#onebot-settings) · [Models](#model-settings) · [Execution](#execution-settings) · [Memory and context](#memory-and-context)

## Configuration file and sign-in

InSoulForge stores model, OneBot, memory, and execution settings in `data/config.json`. At startup it creates a missing file and repairs missing or mistyped fields. Git ignores this file. The Docker bind mount `/opt/insoulforge/data:/app/data` persists it.

The dashboard token stays out of `config.json`, application log files, and the runtime log viewer. Retrieve the token or sign-in link from startup output or container stdout. Keep it private and out of version control.

In an interactive service terminal, enter `login-token` to display the current token and link again without rotating the token or restarting.

## OneBot settings

| Field | Meaning |
| --- | --- |
| Implementation | NapCat (default) or SnowLuma, effective on save |
| Access Token | OneBot API credential |
| Bot user ID | The bot’s own user ID |
| Transport | HTTP, forward WebSocket, or reverse WebSocket |
| HTTP service URL | HTTP API endpoint for HTTP mode |
| WebSocket service URL | Server address for forward WebSocket |
| Bot name | Display name in groups |

`qq.oneBotImplementation` accepts `napcat` and `snowluma`. Older settings default to NapCat. Switching implementations preserves addresses and tokens. HTTP also needs event POSTs. Reverse WebSocket requires an Access Token and an incoming connection to `/onebot/ws`. See [connection setup](DEPLOYMENT.md#5-connect-your-onebot-service).

Changing implementation, account, or connection invalidates the favorites cache. Multi-step operations stop subsequent requests and ask you to refresh and retry. The adapter maps rename, deletion, and list fields. SnowLuma can send native store stickers, but its favorites list lacks complete store metadata. URL-only favorites are sent as images. See [stickers](TOOLS.md#stickers).

## Model settings

In 模型配置, choose a role, configure its endpoint or select a [model preset](#model-presets), and save each role separately. Each supports ordered primary and fallback candidates.

| Role | Use |
| --- | --- |
| Response generation (回复生成, Executor) | Compose replies and call tools. Start here for direct mentions and private chat. |
| [Reply decisions](#reply-decisions) (回复决策, Router LLM) | Decide whether to join ordinary group conversations |
| Router Jev | Optionally evaluate group messages before Router LLM |
| Memory maintenance (记忆维护) | Extract and consolidate memories and evaluate affinity |
| [Embeddings](#embeddings-and-long-term-memory) | Store and retrieve long-term memory |
| [Deep reasoning](#deep-reasoning) | Solve complex questions |
| [Image recognition](#image-recognition) | Describe images, analyze GIFs, and answer visual questions |
| [Speech recognition](#speech-recognition) | Transcribe incoming audio |
| [Image generation](#image-generation) | Generate from text or edit reference images |

### Model presets

Under 模型配置 → 模型预设, enter a preset name, API key, and endpoint. Model name, request path, and outbound proxy are optional. From a role page, 保存为预设 opens a dialog with current connection settings and a path you can clear. Uncheck 保存后在当前模型中使用 to create the preset without selecting it. Other unsaved edits such as temperature and token limits stay in the form.

With an endpoint set, 获取模型 lets you search the upstream catalog, select a model, or copy the list as JSON. This supports outbound proxies. If the provider has no catalog, enter the name manually.

测试请求 makes a real request with the candidate’s unsaved settings. Candidate selection and parameters are locked until it finishes. Changing effective settings clears the old result. 查看请求详情 shows redacted messages. 请求调试 holds history. Tests do not count toward local reliability or token statistics, but providers may charge for them. Image generation tests produce an actual image.

Select a preset for each candidate and save. A preset model name applies to linked candidates except speech recognition. Leave it blank to choose names per role. 复制预设 creates an independent copy and selects the model name for editing without changing existing associations.

Leave the preset path empty to use each role’s own path, useful when chat and embeddings share a server. A nonempty path overrides linked request paths except the image editing path.

Saving edits affects future requests from all linked models. Existing independent models remain independent by default. 转为单独填写 copies preset values into the candidate for separate editing. Saving a switch to a preset clears the previous independent key, endpoint, and proxy. Before deleting a preset, switch each linked candidate to another preset or independent settings and save.

### Reply decisions

Private messages and direct mentions in enabled sessions enter generation directly. Only ordinary messages in groups with automatic replies enabled need model judgment.

[Jev](https://docs.typesafe.ai/introduction) is TypeSafe’s System One structured decision model. It returns choices, probabilities, and confidence. InSoulForge can use it for frequent decisions and defer uncertain cases to Router LLM. Latency and cost depend on traffic, threshold, and fallback frequency.

Under 模型配置 → 回复决策, enable Router Jev and save API Key, Base URL, Path, and Model. Defaults are `https://openrouter.ai/api/alpha`, `/decisions`, and `~typesafe/jev-latest`. Jev uses the Decisions API rather than a chat endpoint. New installations leave it off. Disabling preserves the key. Disabled or incomplete settings use Router LLM.

Jev handles only eligible group inputs after deterministic rules. Mentions, private chats, and system tasks keep their existing handling. Router LLM handles failed or `unclear` decisions and missing, invalid, or low `answers.action.confidence`. The minimum defaults to 0.60 and applies immediately to `confidence`, independently of `probabilities.reply`.

In Router Jev → 回复判定文案, edit the three conditions for skip, reply, and uncertain. All Jev candidates share them starting with the next decision. `{botName}` expands to the current bot name.

### Timeouts, retries, and proxies

Set integer `timeoutSeconds` (1–3600) and `maxRetries` (0–10) per candidate. Retries exclude the first attempt. Each attempt has its own timeout. A retry waits one second.

| Role | Seconds | Retries |
| --- | ---: | ---: |
| Router LLM, response generation, deep reasoning | 90 | 3 |
| Image recognition | 90 | 0 |
| Memory maintenance, image generation | 180 | 0 |
| Embeddings | 30 | 0 |
| Jev | 10 | 0 |

Retry only network failures and HTTP 429, 500, or 503. Other statuses and malformed successful responses do not trigger a retry. In-flight attempts and retries keep their original settings. These local controls neither reach the provider nor override upstream timeouts. A timed-out image may still complete and a retry may generate another bill. Fallback candidates use their own settings after the primary exhausts its attempts.

启用出站代理 enables an unauthenticated HTTP proxy per model, such as `http://proxy.example.com:8080`. HTTPS requires CONNECT. Saving affects future requests. Direct access is the default. Switching off retains the address.

### Deep reasoning

深度思考 selects the model used by `deep_think` for calculations, multi-step reasoning, or technical analysis. Only the question, constraints, and material explicitly supplied in `question` reach it. Chat history is not automatically included.

### Speech recognition

Enter a DeepSeek API key in 模型配置 → 语音识别. The defaults are `https://api.deepseek.com`, `/v1/tools/asr`, and 90 seconds. A blank key disables transcription. OneBot must report segment arrays and return transcoded WAV Base64 from `get_record`. Enabled sessions upload audio to the service and save transcript and status. Failure still allows other message segments to proceed. See the [DeepSeek speech API](https://api-docs.deepseek.com/zh-cn/guides/asr/).

### Image recognition

Select a model that accepts images. When a generic description falls short, `ask_images` can compare originals, extract text, or answer questions about sampled GIF frames without overwriting the generic cache.

The backend downloads media and checks SHA-256, model, and prompt version. Static images use Base64 data URLs. GIFs supply up to 16 frames in one request, evenly sampled by playback time including both ends. Messages and agent context use recognition results without URLs or Base64. Administrators can run `/clearimagecache`.

### Image generation

In 模型配置 → 图片生成 select the API format.

- OpenAI / CLIProxyAPI uses `/images/generations` without references and `/images/edits` with references by default. JSON carries originals in `images[].image_url`.
- OpenRouter uses one path, usually `/images`, with `input_references`.

Avoid repeating `/v1` when already in Base URL. New settings default to OpenAI. Legacy settings without `apiType` keep OpenRouter format until switched manually. Running jobs keep their original configuration.

One long-running task may run per session, independently of memory maintenance. Completion sends results to the originating session and triggers follow-up via a system message. Errors during execution or delivery also become system messages. Restart does not restore jobs. See [background tools](TOOLS.md#background-tasks) for reference images and formats.

## Execution settings

Under 执行配置 → 回复时机 set a delay between a positive decision and generation, default zero seconds. Under 私聊, 新私聊默认启用 (`qq.defaultPrivateEnabled`) affects only new private chats. Manage existing ones in 会话管理.

### Maximum iterations

`execution.maxToolRounds` accepts integers from 1 to 100 and defaults to 8. A round includes one Executor request and all its tool calls. The final response also takes a round. Exhaustion without a reply logs an error and ends the run.

The model sees current and remaining rounds at the end of each request. This state stays out of chat history. The last round allows only `send_message_and_finish` and `finish_turn`. Other returned tools cannot execute. At 1 this applies from the start.

Saving affects future runs without restart. Startup fills missing values and rewrites fractional or out-of-range values as 8. Incoming messages continue preprocessing and entering history during a reply. After delivery, the bot considers new input alongside sent messages. See [message workflow](DEVELOPMENT.md#message-workflow).

## Memory and context

Configure the following under 记忆与上下文.

| Setting | Default and effect |
| --- | --- |
| Affinity | On. Disabling stops scoring and writes, omits scores from context, and hides sorting and editing. Person memory continues. Re-enabling restores old scores without backfill. Deleting all person data also deletes scores. |
| Recent context | Up to 100 complete messages for Router and the agent |
| Shared messages | 10 per other participating conversation |
| Summary trigger | Start a batch when at least 100 full messages remain after preprocessing |
| Batch size | Process the oldest 50 for memory and affinity, removing them only on success. Cannot exceed the trigger. |
| Supplemental context | Next 10 messages, read-only, excluded from extraction and deletion |
| Conversation summaries | Target 100 characters each, retain 10 per session across restarts. Order by time before recent history. Summaries never re-enter extraction. |
| Length targets | Hot-edit targets for summaries, person entries, long-term memory, profiles, relationships, and recent interactions. The last three support per-item and aggregate targets. Model output may exceed targets without truncation. |
| Maintenance output | `maxTokens` defaults to 4000 under 模型配置 → 记忆维护. Older settings migrate automatically. |
| Router window | Latest 10 messages shared by Jev and Router LLM, bounded by recent context and effective on save |
| Long-term merge threshold | 0.65 similarity for deduplication |
| Long-term injection threshold | 0.45 similarity for passive recall during preprocessing |

One asynchronous batch runs per session. Commit summary and affinity together, then remove old messages. Failure preserves messages for a later trigger. The job itself is transient. After restart the next message prompts another check.

### Embeddings and long-term memory

Configure an OpenAI-compatible embedding endpoint in 模型配置 → 向量化. Use the same model for all candidates to keep dimensions and vector space consistent. New material merges with recalled memories before embedding. Incoming messages receive relevant memories, and `recall_memory` supports explicit cosine similarity queries. Without embeddings, long-term storage and retrieval stop, aliases still update, and legacy material remains pending.

### Person memory

Profiles and affinity follow users across group and private chats. Extracted entries await daily consolidation starting at 03:00 server local time. Docker uses container time (`TZ`). The scheduler checks every minute.

Profiles merge facts, preferences, and supported impressions. Relationships record familiarity, interaction style, and significant experiences. Recent interactions retain follow-ups and fade gradually without a fixed age. Consolidation removes duplicates and revises entries on clear evidence.

Skip people without new entries. Success removes only the processed snapshot. New arrivals remain pending. Failure preserves the profile and entries, continues with other people, and retries the next day. Persistent progress supports resumption and one catch-up after downtime. On first startup, wait until 03:00 or start immediately if it has passed.

See [manual review](USAGE.md#review-and-organize-memories) and [maintenance internals](DEVELOPMENT.md#memory-maintenance).

### Cross-conversation sharing

跨会话共享 defaults to off per group or private session. Only enabled participants exchange recent messages. Each excludes itself. Participating private messages become visible to other participants.

Executor freezes `shared_conversations` at reply start. It includes runtime messages from the last three days still present after summarization. Combined readable segments are capped at 200 Unicode characters per message with a `truncated` flag. Exclude IDs, quote targets, image indexes, tool history, recalled memories, failed sends, and internal system records. There is no additional global budget. Size participation and message counts for the model.

Independently, `get_group_messages(group_id)` can query all in-memory messages of any enabled group regardless of sharing, count, or age. The same 200-character cap applies. It never queries database or platform history. Disable this tool in 工具配置 to prevent active lookups.
