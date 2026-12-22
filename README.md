# InSoulForge

**English** | [简体中文](README.zh-CN.md)

**InSoulForge is an open-source AI chatbot backend built on the OneBot protocol.**

InSoulForge uses an agent to handle group and private conversations through a OneBot service.
From the web dashboard, you can shape the bot’s personality, choose models, control when it replies in each group, and connect your own tools and services.

[Quick start](#quick-start) · [User guide](docs/en/USAGE.md) · [Configuration](docs/en/CONFIGURATION.md) · [Documentation](#documentation)

![Terminal demo showing Alex and Alice planning a weekend outing. Bot checks the weather in Hangzhou and remembers that Alice wants to photograph reflections on West Lake.](docs/assets/demo.webp)

*The conversation and weather data are simulated. See the [weather tool](agentTools/get_weather.json) used in this example.*

QQ community group: 1097487360

## Features

- **Group conversations** — Let the bot decide when to join in, or limit replies to direct mentions. It can send several messages, quote earlier messages, and use stickers.
- **Custom personalities** — Set the bot’s tone and behavior with prompts, add instructions for individual groups, and upload a character image for use in generated artwork.
- **Memory and relationships** — Keep track of nicknames, preferences, and recent interactions. Add an embedding model to recall long-term memories relevant to the current topic.
- **Images and voice** — Interpret images and GIFs, transcribe voice messages, generate images from text, or edit them using several images from the conversation.
- **Model selection** — Choose separate models for reply decisions, response generation, and memory maintenance. Add fallback models where needed.
- **Tools and integrations** — Extend the bot with Lua scripts and MCP services. An Activity is a service you run independently that can report its status and send notifications to conversations.

## Quick start

You’ll need Docker Compose, an existing OneBot service, and credentials for a model provider. Follow the [deployment guide](docs/en/DEPLOYMENT.md) to start InSoulForge.

1. Open the sign-in link from the container logs to access the dashboard.
2. [Connect your OneBot service](docs/en/DEPLOYMENT.md#5-connect-your-onebot-service) under OneBot settings (OneBot 配置). In Model settings (模型配置), configure a response generation model (回复生成).
3. Enable a test group under Conversations (会话管理). Mention the bot in that group and ask “What’s your name?”

Once it replies, [customize its replies and personality](docs/en/USAGE.md#group-replies) or [configure memory and context](docs/en/CONFIGURATION.md#memory-and-context).

## Documentation

### Deployment and everyday use

| Guide | Topics |
| --- | --- |
| [Deployment](docs/en/DEPLOYMENT.md) | Docker Compose, OneBot connections, upgrades, backups, and troubleshooting |
| [User guide](docs/en/USAGE.md) | Groups, private chats, personalities, administrators, and [group commands](docs/en/USAGE.md#group-commands) |
| [Configuration](docs/en/CONFIGURATION.md) | Model presets, reply decisions, execution limits, media, and memory |
| [Tool reference](docs/en/TOOLS.md) | Built-in tools, parameters, and limitations |

### Extensions

| Guide | Topics |
| --- | --- |
| [Custom Lua tools](docs/en/TOOLS.md#custom-lua-tools) | [Import existing tools](docs/en/TOOLS.md#import-existing-tools) or write scripts that call external services |
| [MCP client](docs/en/MCP.md) | Connect HTTP MCP services, discover remote tools, and enable them on demand |
| [Activity development](docs/en/ACTIVITIES.md) | Handle model requests, synchronize service state, and send notifications |

### Development

The backend uses C++ and the dashboard uses Vue 3. Issues and pull requests are welcome.

| Guide | Topics |
| --- | --- |
| [Development](docs/en/DEVELOPMENT.md) | Local builds, architecture, message processing, and debugging |
| [Contributing](CONTRIBUTING.md) | Branch names, commits, and pre-submission checks |
| [Coding style](docs/en/CODING_STYLE.md) | C++ types, naming, coroutines, and interfaces |
| [UI and UX](docs/en/UI_UX_GUIDELINES.md) | Dashboard design and interaction patterns |
| [Prompts and tools](docs/en/PROMPT_AND_TOOL_GUIDELINES.md) | Prompts, context structure, and tool contracts |
| [Terminology](docs/en/TERMINOLOGY.md) | Product terminology and feature names |

## Contributors

[DreamDonghao](https://github.com/DreamDonghao) started InSoulForge. Thank you to everyone who helps improve it.

[![Contributors](https://contrib.rocks/image?repo=DreamDonghao/insoulforge)](https://github.com/DreamDonghao/insoulforge/graphs/contributors)

## Disclaimer

InSoulForge uses the OneBot protocol. It does not implement any messaging platform’s protocol or provide a way to connect directly to a messaging platform. You may only use a OneBot implementation that complies with applicable laws and regulations. By using InSoulForge, you acknowledge that you have read and understood these terms, agree to assume all resulting risks and consequences, and accept that the project bears no liability.

## License

InSoulForge is available under the [GNU Affero General Public License v3.0](https://www.gnu.org/licenses/agpl-3.0.html) (`AGPL-3.0-only`). See [LICENSE](LICENSE).
