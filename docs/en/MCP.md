# MCP client

InSoulForge discovers and invokes tools on remote MCP services using Streamable HTTP. It requires no local MCP server, Python, or external MCP SDK. Only tool discovery and invocation are supported.

## Configuration

The `mcp` section of `data/config.json` defaults to an empty server list on upgrade. No external connections are enabled by default. Use MCP 服务 to add, edit, enable, disable, remove, or refresh services. Dashboard changes apply immediately. Direct file edits need a restart.

```json
{
  "mcp": {
    "servers": [
      {
        "name": "deepwiki",
        "description": "Ask about documentation, architecture, and code in public GitHub repositories",
        "url": "https://mcp.deepwiki.com/mcp",
        "token": "",
        "enabled": true,
        "timeoutSeconds": 30
      }
    ]
  }
}
```

Merge the section into your configuration. Replacing the entire file would discard other settings. Use trusted services only. They receive model-generated arguments and their tools may read or modify remote data. Keep credentials in tokens or headers outside the URL.

| Field | Rules |
| --- | --- |
| `name` | Unique, 1–20 ASCII letters, digits, underscores, or hyphens. Part of local tool names. |
| `description` | Optional purpose for model selection, up to 1024 UTF-8 bytes. Omitted values load as empty and are filled on save. A description-only edit retains the connection and cache. The next reply sees the new description or just the name if blank. |
| `url` | Full HTTP(S) address. The client treats the path separately from the HTTP origin. |
| `token` | Optional bearer token, empty by default. No whitespace or control characters. |
| `headers` | Optional string-valued object, default `{}`. Values are masked in the editable dashboard. |
| `enabled` | Optional, defaults to true. Disabled services stay disconnected. |
| `timeoutSeconds` | Per HTTP request, 1–120 seconds, default 30. |

For TinyFn, for example, leave `token` blank and set `"headers":{"X-API-Key":"your-key"}`. Names are unique ignoring case. Reserved headers include MCP protocol headers, Host, Content-Type, and Accept. Do not supply Authorization alongside a token. Restrict access to the configuration file because credentials are stored in plaintext.

Configure up to 16 services. Enabled and disabled entries require valid unique names and addresses. URLs exclude embedded credentials, whitespace, and fragments. Ports range from 1 to 65535. Invalid active configuration reports errors at startup or save. Network outages do not block startup.

## Discovery and tool use

Request debugging (请求调试) shows `MCP:<service>` entries. Each HTTP request starts in progress, then updates with elapsed time and outcome. Recorded operations include initialization, its notification, catalog pages, invocation, and session close. Calls carry the originating session ID. Background discovery has no group association.

Records include bodies and HTTP status. Missing responses use status 0 with a network error. Authentication headers and JSON image data are omitted. Oversized responses record only an error. The latest 50 requests across HTTP clients share a transient cache cleared on restart.

On configuration save or first model lookup, the client initializes a session, pages through `tools/list`, and caches definitions. New and newly enabled services trigger discovery. URL, token, or header changes reload the service. Refresh tools (刷新工具) queries all enabled services and preserves old definitions with an error message on failure.

Without a cache, only the selected service loads on demand. A failed discovery waits 60 seconds before retrying. While loading, existing cache remains readable. With no cache the client reports loading explicitly. First discovery can delay the reply. Each service allows up to 256 tools across 20 pages.

Executor’s system prompt includes a short enabled-service directory without URLs, credentials, or full definitions. Alongside built-in and Lua tools, the model initially sees two management tools.

1. `mcp_list_tools(server, query?, cursor?)` searches names and descriptions with case-insensitive English matching. Descriptions are limited to 512 UTF-8 bytes and omit schemas. Cursors bind to the query and cache version. Restart the query after either changes.
2. `mcp_enable_tools(server, names)` selects remote names for this reply and returns local names. Full schemas appear in the next round’s `tools`, outside the enablement result.

For example, query `deepwiki`, enable `read_wiki_structure`, then call `mcp_deepwiki_read_wiki_structure` in the next round. The backend verifies the exposed set and version for each round. Enabling and immediately invoking in one round fails.

Selections belong to one reply. Duplicate selections cost no additional slots. An unknown name or limit violation rejects the full batch. Discovery, selection, and invocation count toward normal iteration limits. The last round admits only reply tools. Without enabled services the catalog and management tools disappear.

Execution settings (执行配置) are captured at reply start. Later edits affect subsequent replies.

| `execution` field | Default | Range |
| --- | ---: | --- |
| `mcpToolPageSize` | 10 | 1–50 |
| `mcpMaxToolsPerEnable` | 4 | 1–20 |
| `mcpMaxToolsPerReply` | 12 | 1–64 |

Use integers. The per-enable limit cannot exceed the per-reply limit. Startup supplies missing defaults and repairs invalid file values. Dashboard validation rejects invalid saves.

Local names allow 64 characters. Remote names must use ASCII letters, digits, underscores, or hyphens. Incompatible services fail explicitly. Per-service registration is atomic and collisions never overwrite other plugins.

Removal, disabling, or connection changes unload old tools immediately. Running calls may finish. Stale discovery cannot re-register removed or edited definitions. Failed saves preserve configuration and runtime tools. Old selections cannot access a replacement service. Changed definitions need fresh selection. Failed or unchanged refreshes preserve the cache version and grants. The dashboard shows loading, cached definition count, and the latest error. Count does not indicate an open connection.

Each invocation initializes its own session and attempts DELETE afterward. This avoids contention across groups at the cost of a handshake and no retained server state. `tools/call` is never retried automatically. Return specific errors to the model and preserve `content`, `structuredContent`, and `isError`. Image and audio content remains JSON/Base64 text without automatic attachment delivery. Close failures produce warnings without invalidating or repeating successful work.

## Limitations

- SSE parsing begins after the entire HTTP response ends. A never-ending stream times out. Incremental notifications, resumption, and persistent streams are unsupported.
- No GET SSE stream. Server requests produce explicit errors. Ordinary notifications are skipped.
- No stdio, legacy HTTP+SSE, OAuth, resources, prompts, sampling, roots, or elicitation.
- Timeout does not cancel remote execution. No active cancellation is available.
- The 1 MiB response limit applies after receipt and does not cap receive-time memory.
- On session expiry, report the error and clear state without replaying the call.
- No per-group service permissions or administrator tool allowlist. All sessions see the directory and select tools per reply.

## Administration API

Endpoints require dashboard authentication.

- `GET /admin/api/mcp-config` returns services and status with caching disabled. Tokens are available only to signed-in administrators for editing.
- `POST /admin/api/mcp-config` accepts `{"servers":[...]}`, persists before applying, and starts asynchronous discovery.
- `POST /admin/api/mcp-config/refresh` refreshes discovery. Check each `status.error` even when the request succeeds.

The dashboard sends `originalServers` from page load. Concurrent edits produce HTTP 409 and preserve current settings and tools. Reload before saving. Programmatic clients omitting this field must prevent concurrent overwrites themselves.

## Code and tests

- `include/infrastructure/mcp` and `src/infrastructure/mcp` contain standalone protocol and HTTP logic under `drogonmcp`.
- `agent/tools/mcp/McpTools` validates configuration, caches discovery, and integrates with ToolRegistry.
- `agent/tools/mcp/McpToolSelection` owns the per-reply catalog, snapshot, and selections. ToolQuery filters definitions and ToolCallContext carries round authorization.
- `tests/manual/McpClientExample.cpp` provides an interactive test outside the automated suite.
- `tests/McpClientTests.cpp` contains local HTTP fixtures and parsing tests.

```sh
cmake -S . -B cmake-build-debug -DBUILD_TESTING=ON
cmake --build cmake-build-debug --target insoulforge_mcp_tests insoulforge_mcp_example -j 4
ctest --test-dir cmake-build-debug -R mcp_client --output-on-failure
./cmake-build-debug/insoulforge_mcp_example
```

The example takes no arguments. Enter an address and token, then use the numeric menu to query, invoke, or exit. Token input is visible. You may set `MCP_TOKEN` beforehand. Waiting on the interactive thread leaves the network event loop free. Tests listen on a random local port and shut down automatically. Official SDK conformance testing remains outstanding.

Serialize base Client operations on the supplied EventLoop and keep the object alive through coroutine completion. Expected application errors use `std::expected`. Tool `isError` is distinct from network failure. The protocol layer has no project configuration, logging, or database dependencies. Incremental SSE, receive-time limits, and cancellation take priority over pooling and broader protocol support.
