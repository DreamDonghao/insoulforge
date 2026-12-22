# User guide

[Home](../../README.md) · [Deployment](DEPLOYMENT.md) · [Configuration](CONFIGURATION.md) · [Group commands](#group-commands)

First connect OneBot and configure response generation (回复生成) as described in the deployment guide. Enable the target conversation in 会话管理.

## Group replies

Mention the bot and ask a simple question to verify replies. Then choose how it should participate.

| Goal | Setting |
| --- | --- |
| Respond to mentions only | Leave the group enabled and turn off automatic replies (自动回复) |
| Join conversations based on context | Configure [reply decisions](CONFIGURATION.md#reply-decisions) and turn on automatic replies |
| Stop chatting in the group | Disable the group in 会话管理 |

Command parsing (命令解析) has a separate switch. Where enabled, an administrator can mention the bot with `/autoreply off` and check the change with `/status`.

## Personality and appearance

- Edit prompts under 提示词. Router decides when to join in. Executor composes replies and uses tools. The placeholder `{botName}` expands to the Bot name in OneBot 配置.
- Under 会话管理, add a group-specific prompt (附加提示词). For a book club, try “Ask which chapter everyone has reached before discussing plot twists.”
- Upload a character image under 提示词 → 角色形象 for [image generation](CONFIGURATION.md#image-generation).

## Private chats and sharing

Private chats treat commands as ordinary conversation. 执行配置 → 私聊 → 新私聊默认启用 sets the default for new private sessions only. Adjust existing ones in 会话管理.

Cross-conversation sharing (跨会话共享) defaults to off. Consider these boundaries before enabling it.

- Participating conversations exchange recent messages, including those from participating private chats.
- A person’s profile and affinity are shared across groups and private chats independently of this switch.
- The model can use `get_group_messages` to query enabled groups and `send_message` or `send_sticker` to contact other enabled conversations independently of sharing. Disable those tools in 工具配置 if needed.

See [sharing scope](CONFIGURATION.md#cross-conversation-sharing) and the [tool reference](TOOLS.md).

## Review and organize memories

Use 人物信息 to find people by nickname or user ID and edit profiles, relationships, recent interactions, pending entries, and global affinity. Select 立即整理 to reorganize an existing profile even without pending entries. This operation excludes concurrent daily maintenance and leaves its schedule unchanged. Failure or conflicting edits preserve the original data.

Turn off affinity under 记忆与上下文 to keep person memory without scores. [Configure embeddings](CONFIGURATION.md#embeddings-and-long-term-memory) for topic-based recall.

## Group commands

Add administrators in 访问管理. Enable command parsing for the group in 会话管理. Mention the bot followed by a command such as `/help`.

| Command | Action | Access |
| --- | --- | --- |
| `/help` | Show help | Everyone |
| `/status` | Show current session status | Everyone |
| `/admins` | List administrators | Everyone |
| `/about` | Show project information | Everyone |
| `/enable [group ID]` | Enable a group, defaulting to the current one | Admin |
| `/groupcard on\|off` | Include or omit group member display names for Executor | Admin |
| `/autoreply on\|off` | Control ordinary group replies while allowing mentions | Admin |
| `/disable [group ID]` | Disable a group, defaulting to the current one | Admin |
| `/groups` | List enabled conversations | Admin |
| `/addadmin <user ID>` | Add an administrator | Admin |
| `/deladmin <user ID>` | Remove an administrator | Admin |
| `/blacklist` | Show the global blocklist | Admin |
| `/addblacklist <user ID>` | Block a user globally | Admin |
| `/delblacklist <user ID>` | Unblock a user | Admin |
| `/listemoji` | List favorite QQ stickers | Admin |
| `/delemoji <name>` | Remove a favorite QQ sticker | Admin |
| `/clearimagecache` | Clear image and GIF descriptions | Admin |

Chinese aliases include `/帮助`, `/状态`, and `/启用`. Favorite sticker commands require the corresponding QQ extensions in your OneBot implementation.

## Global blocklist

Executor can call `add_to_blacklist`. The tool prompt instructs the model to warn a user first, block them only if the same malicious behavior continues, and report the result. The model judges the warning sequence from chat history. The backend verifies that the target appears in the current conversation and rejects administrators and the bot itself. Blocks apply to all conversations.

## Extensions

- In 工具配置, [import existing tools](TOOLS.md#import-existing-tools) or select 添加工具 and enter a name, description, parameters, and [Lua script](TOOLS.md#custom-lua-tools). Save and enable.
- Add external services and purpose descriptions under MCP 服务. Set discovery page size and enablement limits under 执行配置. See [MCP client](MCP.md).
- For independent services that report status and send notifications, see [Activity development](ACTIVITIES.md).
