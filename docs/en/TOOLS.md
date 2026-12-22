# Tool reference

Executor (`ExecutorAgent`) handles model calls and tools in one agent loop. In-process plugins register through `ToolRegistry` under `src/workflow/agent/tools/plugins/`.

| Category | File | Behavior |
| --- | --- | --- |
| `REPLY` | `ReplyToolsPlugin.cpp` | Finish directly or after successful delivery |
| `INFORMATION` | `InfoToolsPlugin.cpp` | Read data or obtain answers |
| `ACTION` | `ActionToolsPlugin.cpp` | Perform operations with side effects |

`execution.maxToolRounds` in 执行配置 defaults to 8 and accepts 1–100. Each model request with all its tool calls counts once, including generation of the final reply. Saving affects future executions. Exhaustion without a reply logs an error and ends execution without a synthetic fallback.

Current and remaining rounds appear at the end of each request only. The final round offers only `send_message_and_finish` and `finish_turn`. Setting 1 makes the entire run reply-only. Tool result logging remains active.

`ToolPluginCatalog` explicitly loads `builtin.reply`, `builtin.info`, and `builtin.action`. The `custom` plugin registers Lua as `ACTION` because scripts can send messages or write to external services. No cross-plugin overrides are allowed. Refresh replaces only custom entries.

Injection sorts by category, `promptOrder`, then name. Private chats omit `at_user`, `ban_user`, and `send_poke`. Handlers also check the session. `ExecutorAgent::processToolCalls` intercepts reply tools to update the decision directly. Their placeholder handlers bypass `ToolRegistry::executeTool`.

Executor never sends plain model output directly. If no tool is called, it requests a terminating tool. Corrections consume rounds. On the final round, missing calls fail without another request.

## Sending messages and ending a turn

| Tool | Arguments | Effect |
| --- | --- | --- |
| `send_message` | `content`, `quote_message_id?`, `group_id?`, `user_id?` | Send and continue, optionally targeting another enabled conversation |
| `send_message_and_finish` | `content`, `quote_message_id?` | Send to the current session and finish on success |
| `finish_turn` | None | End immediately without sending |

Use a visible current-session `message_id` for a quote. Unknown or failed delivery goes back to the model within the round limit. Final-round failure records incomplete execution. After the first valid terminal decision, remaining calls in that batch are skipped.

## INFORMATION

| Tool | Arguments | Effect |
| --- | --- | --- |
| `get_group_messages` | `group_id` | Given a numeric string, return `session` and all shareable in-memory `messages` from an enabled group, oldest first, up to 200 Unicode characters each |
| `recall_memory` | `query` | `LongTermMemory::searchMemory` uses brute-force cosine similarity with threshold 0.3 and top 3. Distinguish results, no match, and temporary unavailability. |
| `deep_think` | `question` | Use `executorThinking` with only the complete question, evidence, and intermediate results supplied explicitly |
| `list_scheduled_tasks` | None | Show pending IDs, times, and notes for the current session before cancellation |

`get_group_messages` also works from private conversations. It ignores sharing switches, automatic item counts, three-day limits, and context windows. It never reads the database or platform history and cannot recover summarized-away records. An enabled group without records yields an empty array without creating a session. As with automatic sharing, exclude system, internal, and failed messages, IDs, quote targets, image references, tool history, and recalled memories. Disable the tool separately to prevent active queries.

## ACTION

### Intermediate messages

`send_message` leaves work open until a terminating tool. Like `send_sticker`, it accepts either `group_id` or `user_id` as a numeric string. Omit both for the current conversation. Use the plain user identifier for private chats. Explicit targets must be enabled and private recipients cannot be blocked. Unknown sessions are never enabled automatically.

Group-to-private, private-to-group, and private-to-private sends are independent of sharing. No automatic retries follow failures or timeouts. Results report target and status. Only the destination records the send and it does not trigger automatic replies there.

### Stickers

Select NapCat or SnowLuma under OneBot 配置 → 实现类型. The adapter normalizes favorites while preserving tool and dashboard interfaces.

| Operation | NapCat | SnowLuma |
| --- | --- | --- |
| `fetch_custom_face_detail` | Sticker `eId`, resource `resId` | Sticker `emoji_id`, resource `resId` |
| `delete_custom_face` | `res_id` | `emoji_id` (matches `resId` in the referenced version) |
| Rename | `set_custom_face_desc` with `emoji_id/res_id/md5/desc` | `modify_custom_face` with `emoji_id/desc` |
| Add | `add_custom_face.file` takes a path on the protocol host | Same endpoint with POSIX absolute paths converted to `file://` sources |

Both use `download_file.url/base64` and returned `data.file`. Pokes and Qzone share interfaces. Native store delivery requires `is_mark_face`, sticker ID, pack ID, and key. Otherwise use an available URL or fail. SnowLuma supports native delivery even though its favorites response omits some fields. No extra store metadata is harvested from messages.

The 2026-11-06 review used [NapCat favorites](https://github.com/NapNeko/NapCatQQ/blob/main/packages/napcat-onebot/action/extends/CustomFace.ts), [SnowLuma v2.4.0 extensions](https://github.com/SnowLuma/SnowLuma/blob/v2.4.0/packages/onebot/src/actions/extended.ts), and [SnowLuma Qzone](https://github.com/SnowLuma/SnowLuma/blob/main/packages/onebot/src/actions/qzone.ts). Validation used mock OneBot services. Live interoperability remains unverified.

| Tool | Arguments | Effect |
| --- | --- | --- |
| `send_face` | `id` | Return native QQ face CQ markup for the outgoing content |
| `send_image` | `image_id` | Send a cached image as Base64 to this session. Require a visible ID. Record its ID and valid description or try recognition/cache, falling back to an unavailable marker without suppressing delivery. |
| `send_sticker` | `name`, `group_id?`, `user_id?` | Send a standalone message using `[CQ:mface]` or `[CQ:image,sub_type=1]`. Record in the target session and push to WebSocket. |
| `save_sticker` | `message_id`, `image_index`, `name` | Resolve a user image by zero-based index. Try `get_image` then `download_file`. After `add_custom_face`, compare `res_id` sets and name the new item. Unconfirmed additions or names return partial success. |
| `rename_sticker` | `name`, `new_name` | Edit the description |
| `delete_sticker` | `name` | Remove the favorite |

Disambiguate duplicate names in the dashboard first. Changes call `invalidateFavoriteEmojiCache()`. Each generation adds a system message such as `{"available_stickers":["wave"]}` after the primary system prompt. Empty or failed retrieval yields an empty array. Use those names. The list stays fixed across rounds and fallbacks until the next generation.

### Users and groups

| Tool | Arguments | Effect |
| --- | --- | --- |
| `at_user` | `user_id` | Generate group mention CQ markup. Use `"self"` for the bot or `"all"` for everyone. |
| `ban_user` | `user_id`, `duration?` | Mute for 600 seconds by default, 0 to unmute. Judge severity independently. Suggested ranges are 60–300, 600–1800, and 3600+ seconds. |
| `add_to_blacklist` | `user_id` | Block future incoming messages globally, including in private chats |
| `send_poke` | `user_id` | Poke a group member. On success append a `poke` segment without message ID and send a WebSocket update so future turns see the target. |
| `recall_message` | `message_id` | Use `reply_to` for a quoted message or `message_id` for the message itself |

`send_face` and `at_user` generate CQ codes only. Both are `INFORMATION` tools owned by `builtin.action`. Include the returned code in `send_message_and_finish` content.

`OneBotEventNormalizer` converts `notice_type=notify, sub_type=poke` into queued input for `EventWorkflow`. Disabled sessions skip it. Enabled sessions store a separate poke segment and Router judges it as ordinary input. Joins and leaves use `member_event` through the same workflow.

Blocking requires a sender seen in the current snapshot. Reject administrators and the bot, and avoid duplicates. The prompt requires warning with `send_message_and_finish`, ending that turn, then blocking only after repeated similar abuse and reporting success. The backend neither persists a warning flag nor enforces the warning sequence. Administrators can use commands or the dashboard.

### Scheduled tasks

- `create_scheduled_task(time, content, daily?)` takes an absolute `YYYY-MM-DD HH:MM:SS` in server local time from `execution_state.current_time`, more than 10 seconds ahead and at most one year away. Supply a note of up to 500 characters for the model. At runtime `botName` is injected. The due system event returns to the originating conversation for a fresh reply. Use `daily=true` for daily repetition.
- `cancel_scheduled_task(task_id)` cancels pending or daily tasks. Obtain unknown IDs via `list_scheduled_tasks`.

### Built-in tool settings

In 工具配置 → 内置工具, enable or disable individual tools, edit model-facing descriptions, or restore defaults. `builtinTools` in `data/config.json` persists changes immediately. Disabled tools disappear from subsequent requests and new calls are rejected. Running work continues. Keep needed reply tools enabled. Manage Lua under 自定义工具 and remote tools under MCP 服务.

### Qzone posts

Use `send_qzone_msg(content, images?, ugc_right?)` only for explicit requests to post on the bot account’s Qzone. Require nonempty content and up to nine HTTP(S) image URLs, excluding paths and Base64. Visibility is 1 for everyone (default), 4 for friends, or 64 for self.

This uses a [NapCat extension](https://github.com/NapNeko/NapCatQQ/pull/1965) outside standard OneBot 11. SnowLuma supports the same parameters and `tid`. Reuse the configured connection and token without extra Qzone cookies. Return the post ID or detailed errors in tool history. A timeout or missing ID leaves publication uncertain. Check Qzone before another attempt. There is no automatic retry.

### Background tasks

| Tool | Parameters | Behavior |
| --- | --- | --- |
| `demo_async_task` | None | Explicit testing only. Send a fixed acknowledgment after about three seconds without generating images. |
| `generate_image` | `prompt`, `size?`, `use_self_reference?`, `reference_images?` | Generate or edit an image, default `2048x2048`. Accept image IDs, `{image_id}`, or legacy `{message_id,image_index}`, optionally with a character reference. |

Only one such job runs per session, with parallelism across sessions. Busy responses return the existing job ID. The model decides whether to announce acceptance. Start records do not trigger replies. `MessageService` sends results directly to the original session. After recording the delivered image and description, a system message starts follow-up processing. Execution or delivery failure produces only a system message with up to 500 characters of detail. Graceful shutdown records interruption. Jobs are in memory only and cannot resume after restart.

Set 模型配置 → 图片生成. Defaults are `https://api.openai.com/v1`, `/images/generations`, `gpt-image-2.5-flare`, and a blank key. The backend validates size format and passes it through. Actual supported sizes depend on the provider.

The former `edit_image` is part of `generate_image`. Resolve visible session references and convert them to data URLs in memory. Supported static formats are PNG, JPEG, and WebP. Resend originals whose source is missing or expired. Upload a character under 提示词 → 角色形象. The file lives in `data/character-image` and becomes the first reference only for `use_self_reference=true`. Missing or damaged references fail before starting. Describe changes in scene, action, or expression. Preserve appearance unless requested otherwise. Ordinary chat models do not receive character bytes.

- `apiType=openai` uses `path` (default `/images/generations`) without references or `editPath` (default `/images/edits`) with JSON `{"images":[{"image_url":"data:image/...;base64,..."}]}`. OpenAI / CLIProxyAPI endpoints must support this format. Multipart-only endpoints require adaptation.
- `apiType=openrouter` uses `path` (typically `/images`) with `{"input_references":[{"type":"image_url","image_url":{"url":"data:image/...;base64,..."}}]}`.

New settings use OpenAI. Older entries missing `apiType` keep OpenRouter and existing endpoints until switched manually. Avoid duplicating `/v1`. Results accept URLs, data URLs, raw Base64, or `data[0].b64_json`. Keep Base64 out of history and logs. Reuse image recognition and its hash cache. Store descriptions on delivered assistant image segments for Router, Executor, and memory recall. If recognition fails, deliver with a fallback description clearly attributed to the prompt.

Default timeout is 180 seconds with no retries. Retrying can bill twice. See [request settings](CONFIGURATION.md#timeouts-retries-and-proxies). Verify provider and OneBot connectivity in deployment.

## Activity requests

`builtin.activity` registers the `ACTION` tool `request_activity(name, parameters)`. Choose an online enabled service by name and follow its `instructions` for the parameter object. Both reads and writes use this path. The host injects no identity or business fields and passes through custom results. Requests serialize per connection. Disconnect or timeout leaves the result uncertain without retries. Attachments expose `image_id` for later tools without automatic recognition or delivery. `active` controls ongoing context only. See [Activity development](ACTIVITIES.md).

## Custom tool storage

Tools live beside the database under `tools/`, normally `/app/data/tools/` in the persisted data mount.

```text
data/tools/
├── fetch_webpage/
│   ├── tool.json
│   └── main.lua
└── search_web/
    ├── tool.json
    └── main.lua
```

Match each directory to its tool name using 1–64 ASCII letters, digits, underscores, or hyphens. Store definitions in `tool.json` and Lua code in `main.lua`.

```json
{
  "id": 1,
  "name": "fetch_webpage",
  "description": "Read a web page",
  "parameters": {"type": "object", "properties": {"url": {"type": "string"}}, "required": ["url"]},
  "executorType": "lua",
  "readme": "Tool instructions",
  "enabled": true
}
```

Keep `id` unique and positive. The dashboard allocates it using the high-water mark in `.next-id`. Preserve that file. Store `parameters` as a JSON object. Legacy HTTP/Python tools remain on disk but are logged and skipped. Rewrite them in Lua.

The dashboard supports creating, editing, toggling, deleting, and single-file import/export. Refresh or restart after manual changes. Running calls retain the old script snapshot. Each file is limited to 1 MiB. Invalid directories are logged and skipped independently. Symlinks for directories, definitions, and scripts are prohibited.

Writes stage under `.pending-<id>`, retaining the previous version under `.backup-<id>` for rollback. Reads clean unpublished stages and recover or discard backups. Reserve these names for the application. Avoid concurrent writers, including manual edits during dashboard saves.

Historical migration v12 → v13 dropped `custom_tools` without exporting its contents. Export with the old dashboard before upgrading and import again afterward. Other business data was unaffected. v13 → v14 removed `custom_tool_python`. Back up the database and `tools/` together, preferably the entire `data/` folder.

## Import existing tools

Select a JSON file from [agentTools](../../agentTools/) and import it under 工具配置 → 导入. Check configuration before enabling.

| File | Purpose | Dependency |
| --- | --- | --- |
| `random.json` | Random numbers | None |
| `get_weather.json` | Current weather | None |
| `fetch_webpage.json` | Dynamic webpage reading | PageWeave |
| `search_web.json` | Bing results page | PageWeave |
| `deepseek_search.json` | Web search with optional page content | DeepSeek API key |
| `deepseek_fetch.json` | Page content as Markdown | DeepSeek API key |

Check the [PageWeave endpoint](#pageweave-web-tools) or set the [DeepSeek key](#deepseek-web-tools). Repository updates leave imported scripts alone. Edit existing entries or remove and reimport them.

## Custom Lua tools

Define `run(args, ctx)` returning a string. Arguments mirror JSON. `ctx.session_id` is a canonical string such as `group:123456` or `private:some-user` with percent-encoded special characters. Do not use `tonumber(ctx.session_id)`. `ctx.is_private` indicates private chat. Standalone tests use `json.null` and false. Calls have independent Lua states without persistent globals.

```lua
function run(args, ctx)
    local result = bot.send_message(args.text)
    if not result.ok then
        return "Send failed: " .. result.error
    end
    return "Sent, message ID: " .. result.message_id
end

function background(payload, ctx)
    return "Background task finished: " .. payload.text
end
```

`bot.send_message(text)` waits for OneBot and returns `{ok=true, message_id="..."}` or `{ok=false, error="..."}`. `bot.start_task(description, payload)` requires `background(payload, ctx)` and returns `{status="started"|"busy"|"stopping", task_id="..."}`. AsyncTaskManager sends the returned text to the original session. Only one job runs per session. Dashboard tests simulate sends and starts.

Edits reload immediately for subsequent calls. Scripts cannot access files, processes, or arbitrary C++ objects. Script size, memory, instructions, and duration are bounded. Restrict authorship to trusted administrators. These limits cannot isolate untrusted code.

### HTTP, JSON, and URLs

- `http.request(options)` is asynchronous. Require an HTTP(S) `url` without credentials. `method` defaults to GET. POST, PUT, PATCH, DELETE, HEAD, and OPTIONS are supported.
- `options.headers` maps strings to strings. Supply raw string `body`. No automatic JSON encoding. `timeout_ms` defaults to 30000, range 1–120000.
- A received response yields `{ok=true, status=200, headers={}, body="..."}`. Inspect status even for 4xx/5xx. Invalid parameters and transport failures return `{ok=false, error="..."}`. Redirects are not followed.
- Request and returned response bodies each allow 1 MiB. Response size is checked after receipt, so receive-time memory is unbounded by this check.
- `json.encode(value)` and `json.decode(text)` raise errors catchable via `pcall`. Use `json.null` for null. Decoded arrays retain array type. An empty table encodes to `{}`. For an empty array use `json.decode("[]")`.
- `url.encode(text)` encodes query values with plus for spaces and percent escapes for other special characters. Avoid using it on complete URLs or path segments.

```lua
function run(args, ctx)
    local result = http.request({
        url = "https://api.example.com/search?q=" .. url.encode(args.query),
        headers = { Accept = "application/json" }
    })
    if not result.ok then return "Request failed: " .. result.error end
    if result.status < 200 or result.status >= 300 then
        return "HTTP " .. result.status .. ": " .. result.body
    end
    return result.body
end
```

Tests validate parameters and simulate HTTP 200 with empty headers and an echoed body or empty string. HTTP, message sends, and task starts share a 32-call ceiling. JSON and URL conversion consume instructions and memory but no calls. HTTP can reach internal container services. It provides no SSRF isolation.

## PageWeave web tools

Import `agentTools/fetch_webpage.json` and `agentTools/search_web.json`. They use asynchronous Lua HTTP without Python or additional packages.

| Tool | Arguments | Behavior |
| --- | --- | --- |
| `fetch_webpage` | `url`, `content_scope?`, `max_chars?`, `remove_images?`, `remove_links?` | Read dynamic pages. Default to full-page Markdown, 12000 characters, retain links and remove images. |
| `search_web` | `query`, `max_chars?` | Encode the query, open `https://www.bing.com/search?q=...`, wait for `#b_results`, then read page Markdown |

Missing schemes default to HTTPS, including `//example.com`, ports, and fragments. Only HTTP(S) is accepted. Reject credentials, whitespace, control characters, and backslashes. No HTTP fallback. PageWeave enforces destination network policy.

`remove_links` defaults to false for citations. Output includes title, final URL, Markdown, and notices for truncation, body fallback, or observation limits. HTTP failures include status, PageWeave code, reason, and request ID. Search reads the results page only. Challenges, restrictions, or markup changes may prevent extraction even when results exist.

### Setup and deployment

1. Verify `http://172.31.100.240:7779/health/ready` from the container or substitute your service address.
2. Set `endpoint` to the actual URL, default `http://172.31.100.240:7779/extract`.
3. Import and enable both tools. Edit or replace same-name copies.
4. Test real calls with `{"url":"example.com"}` and `{"query":"InSoulForge GitHub"}`.

Requests time out after 30 seconds without retries. Container loopback points to the container itself. Dashboard tests mock HTTP. Verify connectivity with real calls. C++ `message_contracts` checks scripts and parameter contracts.

## DeepSeek web tools

Import `agentTools/deepseek_search.json` and `agentTools/deepseek_fetch.json` independently of PageWeave.

| Tool | Arguments | Behavior |
| --- | --- | --- |
| `deepseek_search` | `query`, `count?`, `need_content?`, `ori_question?`, `localization?` | Five results with summaries by default, optionally including page bodies |
| `deepseek_fetch` | `url` | Title and Markdown, defaulting to HTTPS |

Set each script’s `api_key` before enabling. Keep secrets out of model arguments and version control. Defaults use `https://api.deepseek.com/v1/tools/search` and `/v1/tools/fetch`. Chat proxies may lack these endpoints. Async requests time out after 60 seconds without retries. Return network and HTTP/API errors to the model. Preserve source, summary, and score fields. Site policy may limit fetching or require browser rendering. Update imported copies manually. See [DeepSeek documentation](https://api-docs.deepseek.com/zh-cn/guides/search/).

Each result including metadata and truncation notices allows 20000 Unicode characters. Cut at UTF-8 boundaries and indicate truncation. Truncated JSON may be incomplete. Multiple rounds can exceed context capacity. The Lua 1 MiB response limit still raises an error before text truncation.

## Shared conventions

- **History** records `tool_history` in order with `name`, `arguments`, and `status`. Keep `send_message` and `send_message_and_finish` content and quote targets in `segments` and `reply_to` without duplicate history. Return their argument errors only within the current run. Record queries, actions, and `finish_turn`. Attach history to delivered messages. Silent finishes create internal records without platform messages, IDs, or new triggers. Preserve failures as `failed` or `send_failed` after calls, exhaustion, or delivery failure.
- MessageList persists history for Executor only. Router and maintenance omit arguments. Remove common credentials, image data, and full results. Mark arguments over 2048 bytes as omitted. `decision` indicates a finish decision, `rejected` a last-round denial, and `returned` only handler completion. Verify business outcomes separately.
- **Logging and errors** record tool names and debug results without script source. Normal results return as `tool` messages. ToolRegistry converts exceptions to summaries of at most 500 characters. Executor handles reply argument errors. Lua scripts interpret transport failures and raw responses. Boolean-only OneBot failures yield generic messages. Later job failures arrive via system messages.
- **Context** uses `(json args, ToolCallContext)`. Use `ctx.requireSession()` for a required SessionId, `ctx.sessionId` for optional attribution, and `ctx.messageSnapshot` for frozen media lookup. Guard group operations against absent and private sessions.
- **Arguments** come from `sender.user_id`, `message_id`, `segments[].image_index`, or `reply_to`. Only the server reads `assets.images` file/URL fields. Use `argString`, `getInt`, `getUInt`, and `getBool` from `include/infrastructure/JsonUtil.hpp`. Return actionable errors for missing input.
- **Registration** uses `include/workflow/agent/tools/plugins/*ToolsPlugin.hpp` and `include/workflow/agent/tools/ToolArgument.hpp`. See [development](DEVELOPMENT.md).

Image IDs use `img_` plus eight hexadecimal digits. Legacy full SHA-256 IDs remain readable. `ask_images(question, images)` accepts ordered ID strings, `{image_id}`, or legacy `{message_id, image_index}`. Require current snapshot visibility. Ask for a resend after expiry. Legacy references try cache then the original URL. Sample GIFs by playback time.

### Manage QQ favorites in the dashboard

收藏表情 manages the bot account’s actual favorites outside the local image cache. Local upload is the default. Alternatively enter a direct HTTP(S) image URL without credentials, up to 4096 characters. No chat ID is required. Exclude sharing pages, raw Base64 input, and admin server paths. Edit the name afterward.

All routes require authenticated administrator sessions.

| Method and path | Request | Action |
| --- | --- | --- |
| `POST /admin/api/emoji/add` | `{"url":"https://example.com/image.gif"}` | Download and add, then refresh |
| `POST /admin/api/emoji/add` | One `image` file in `multipart/form-data` | Upload and add |
| `POST /admin/api/emoji/delete` | `{"res_id":"<resource ID>"}` | Confirm and delete by resource ID across the account using `delete_custom_face.res_id` |

Return `{"success":true,"message":"…"}` or `{"success":false,"error":"…"}`. ToolRuntime shares deletion with `delete_sticker`. Invalidate FavoriteEmojiCache after changes and even uncertain add/delete failures. Refresh from the real list after success. Never add after a failed download.

QQ must be online and support the relevant extension. Limits, duplicate handling, and sync delays depend on QQ. Acceptance cannot guarantee a distinct new entry. Verify by refresh. The list requests up to 200 entries and may appear empty when offline, unsupported, or failed. Store sticker display and deletion depend on returned capabilities. Ordinary images cannot be assumed to become store stickers.

Uploads require a single nonempty `image` up to 8 MiB. `Image::mimeType` checks byte signatures for GIF including animation, PNG, JPEG, and WebP, independent of extension and client MIME. Signature checks do not guarantee decoding. Invalid multipart returns 400 and oversize returns 413. Other errors use JSON. The global 25 MiB limit still applies.

[NapCat download](https://github.com/NapNeko/NapCatQQ/blob/main/packages/napcat-onebot/action/go-cqhttp/DownloadFile.ts) accepts standard Base64. [Favorite addition](https://github.com/NapNeko/NapCatQQ/blob/main/packages/napcat-onebot/action/extends/CustomFace.ts) requires a path on the protocol host. Use `OneBotClient::downloadFile` with URL or `download_file.base64`, then `addCustomFace` with returned `data.file`. Older implementations may lack support. The protocol host manages temporary files. Redact Base64 and favorite file parameters in logs and HTTP debugging.

Preserve drafts after failure. Confirm discards on close or departure. Block duplicate submission and dismissal while pending. Verify with `npm --prefix frontend test`, `npm --prefix frontend run build`, and after building `insoulforge_favorite_emoji_tests`, `ctest --test-dir <build-dir> -R '^favorite_emojis$' --output-on-failure`. Mock tests cover authentication, validation, path forwarding, duplicate names, invalid or misleading uploads, malformed multipart, failed transfers, invalidation, and redaction. These tests do not touch live QQ favorites.
