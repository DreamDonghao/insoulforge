# InSoulForge

[English](README.md) | **简体中文**

**InSoulForge 是一个基于 OneBot 协议的开源智能聊天机器人后端。**

项目采用 Agent 架构，通过 OneBot 服务收发群聊和私聊消息。
你可以在 Web 管理后台设定角色、选择模型，为不同群聊配置回复方式，还可以接入自己的工具和服务。

[快速开始](#快速开始) · [使用指南](docs/zh-CN/USAGE.md) · [配置参考](docs/zh-CN/CONFIGURATION.md) · [文档导航](#文档导航)

![终端演示：Alex 和 Alice 聊起周末出游，Bot 查询杭州天气，记起 Alice 想拍西湖的倒影。](docs/assets/demo.zh-CN.webp)

*对话和天气数据均为模拟，工具示例见[天气查询工具](agentTools/get_weather.json)。*

QQ 交流群：1097487360

## 核心特性

- **群聊互动**　机器人可以根据上下文决定是否接话，连续发送多条消息、引用原文或发送表情包。也可以让它只在被 @ 时回应群聊消息。
- **角色定制**　用提示词设定性格和表达方式，为每个群补充单独的设定。上传角色形象后，生成图片时可以用它作参考。
- **记忆与关系**　从对话中整理群友的外号、偏好和近期互动。配置向量化模型后，还能根据当前话题找回相关的长期记忆。
- **图片与语音**　识别图片和 GIF、转写语音，也能根据文字描述生成图片，或参考聊天中的多张图片进行编辑。
- **模型协作**　为回复决策、回复生成、记忆维护等任务分别选择模型，按需添加备用模型。
- **工具与扩展**　通过 Lua 脚本、MCP 服务扩展工具。也可以接入自行运行的独立服务（Activity），让它主动上报状态并向会话发送通知。

## 快速开始

准备 Docker Compose、可用的 OneBot 服务和模型服务凭据。按[部署教程](docs/zh-CN/DEPLOYMENT.md)启动 InSoulForge 后，完成以下设置。

1. 从容器日志获取登录链接，进入 Web 管理后台。
2. 在「OneBot 配置」中[连接已有服务](docs/zh-CN/DEPLOYMENT.md#5-连接已有-onebot-服务)，在「模型配置」中配置「回复生成」模型。
3. 在「会话管理」启用一个测试群，进群 @ 机器人，问一句「你叫什么名字？」

收到回复后，可以继续[设置自动回复和角色](docs/zh-CN/USAGE.md#群聊回复方式)，或[配置记忆与上下文](docs/zh-CN/CONFIGURATION.md#记忆与上下文)。

## 文档导航

### 部署与使用

| 文档 | 内容 |
| --- | --- |
| [部署教程](docs/zh-CN/DEPLOYMENT.md) | Docker Compose、OneBot 连接、升级、备份与故障排查 |
| [使用指南](docs/zh-CN/USAGE.md) | 群聊与私聊、角色设定、管理员权限、[群聊命令](docs/zh-CN/USAGE.md#群聊命令) |
| [配置参考](docs/zh-CN/CONFIGURATION.md) | 模型预设、回复决策、执行参数、多模态与记忆设置 |
| [工具参考](docs/zh-CN/TOOLS.md) | 内置工具的用途、调用参数与限制 |

### 功能扩展

| 文档 | 内容 |
| --- | --- |
| [Lua 自定义工具](docs/zh-CN/TOOLS.md#lua-自定义工具) | [导入现成工具](docs/zh-CN/TOOLS.md#导入现成工具)，或编写 Lua 脚本调用外部服务 |
| [MCP 客户端](docs/zh-CN/MCP.md) | 接入 HTTP MCP 服务，按需发现和启用远程工具 |
| [Activity 开发指南](docs/zh-CN/ACTIVITIES.md) | 接收模型请求、同步服务状态、主动发送会话通知 |

### 项目开发

后端使用 C++，Web 管理后台使用 Vue 3。欢迎提交 Issue 和 Pull Request。

| 文档 | 内容 |
| --- | --- |
| [开发文档](docs/zh-CN/DEVELOPMENT.md) | 本地构建、系统架构、消息处理流程与调试 |
| [贡献指南](CONTRIBUTING.zh-CN.md) | 分支命名、提交规范与提交前检查 |
| [编码规范](docs/zh-CN/CODING_STYLE.md) | C++ 类型、命名、协程与接口设计 |
| [UI／UX 规范](docs/zh-CN/UI_UX_GUIDELINES.md) | 管理后台的界面与交互设计 |
| [提示词与工具协作指南](docs/zh-CN/PROMPT_AND_TOOL_GUIDELINES.md) | 提示词、上下文结构与工具调用约定 |
| [术语与命名约定](docs/zh-CN/TERMINOLOGY.md) | 产品术语与功能名称 |

## 贡献者

项目由 [DreamDonghao](https://github.com/DreamDonghao) 发起，感谢所有参与开发和改进的贡献者。

[![Contributors](https://contrib.rocks/image?repo=DreamDonghao/insoulforge)](https://github.com/DreamDonghao/insoulforge/graphs/contributors)

## 免责声明

本项目采用 OneBot 协议标准，不包含任何聊天平台协议的具体实现，也不提供任何连接聊天平台的方法。使用本项目时，您仅可使用合法合规的 OneBot 实现。使用本项目即表示您已阅读、理解并同意：由此产生的一切后果及风险均由您自行承担，本项目不承担任何责任。

## 许可证

本项目采用 [GNU Affero General Public License v3.0](https://www.gnu.org/licenses/agpl-3.0.html)（`AGPL-3.0-only`）开源，详见 [LICENSE](LICENSE)。
