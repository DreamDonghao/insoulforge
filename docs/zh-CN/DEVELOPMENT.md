# insoulforge 开发文档

面向开发者的本地构建、调试、架构与贡献指南。服务器部署统一使用 Docker Compose，见[部署教程](DEPLOYMENT.md)；使用说明见[使用指南](USAGE.md)，编码规范见 [CODING_STYLE.md](./CODING_STYLE.md)。

## 环境要求

以 [Dockerfile](../../Dockerfile) 的 `builder` 阶段为准：它是发布镜像实际使用的、可复现的构建环境。CMake
配置阶段会查找下列依赖；缺失任一必需项会直接失败。

| 依赖                          | 要求                                           | CMake / 构建用途                                       |
|-------------------------------|------------------------------------------------|--------------------------------------------------------|
| CMake                         | 4.3 或更高                                     | 项目构建系统                                           |
| C++ 编译器                    | 支持 C++23，推荐 GCC 13+ 或同等 Clang + 标准库 | 后端代码使用 C++23 与 `<format>`                       |
| npm                           | Node.js 18+                                    | CMake 配置阶段查找 npm，`insoulforge` 目标自动构建前端 |
| Git                           | 可访问 GitHub 的 Git 客户端                     | 下载固定版本的 Drogon 和 Trantor                       |
| c-ares、zlib                   | 开发包                                         | Trantor 的异步 DNS、Drogon 的压缩支持                  |
| SQLite3、OpenSSL              | 开发包                                         | 存储、加密                                             |
| libpng、libjpeg、giflib                | 开发包                                         | 图片与 GIF 解码                                        |

`ninja` 不是必需依赖，但与 Dockerfile 一致，推荐作为 CMake 生成器使用。

llama.cpp 通过 CMake `FetchContent` 下载固定 commit 的源码压缩包、校验 SHA-256 并静态链接，首次配置需要访问 GitHub（不克隆 Git 历史）；源码缓存于构建目录的 `_deps`，不提交到本仓库。当前仅构建 CPU 库，关闭附带工具、服务、测试和 GPU 后端，不需要 Rust、Python 或 GPU SDK。离线构建可通过 `-DFETCHCONTENT_SOURCE_DIR_LLAMA_CPP=/path/to/llama.cpp` 指定对应 commit 的本地源码。更新版本时修改 [cmake/Dependencies.cmake](../../cmake/Dependencies.cmake) 的下载 URL 和 `URL_HASH`，并重新验证构建。

spdlog 同样通过 `FetchContent` 下载固定 commit 的源码压缩包并校验 SHA-256，使用 `SPDLOG_USE_STD_FORMAT` 开启标准库格式化。离线构建可通过 `-DFETCHCONTENT_SOURCE_DIR_SPDLOG=/path/to/spdlog` 指定对应 commit 的本地源码。

nlohmann/json 通过 `FetchContent` 下载 GitHub 上的 3.12.0 发布包，校验 SHA-256 并使用多头文件版。项目关闭 JSON 隐式转换。离线构建可通过 `-DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=/path/to/json` 指定解压后的源码目录。

JsonCpp 1.9.8 通过 `FetchContent` 从 GitHub 下载固定提交的源码并校验 SHA-256。CMake 将 Drogon 的 JsonCpp 查找重定向到该源码构建的静态库。离线构建可通过 `-DFETCHCONTENT_SOURCE_DIR_JSONCPP=/path/to/jsoncpp` 指定对应源码。

Drogon 由项目的 `FetchContent` 按固定 Git commit 获取，当前提交包含 HttpClient 的出站 HTTP 代理支持。Trantor 使用该提交记录的子模块版本。本地和 Docker 使用同一套构建选项。CMake 配置时会检查 Trantor 是否选用了 c-ares 异步 DNS。离线构建可通过 `-DFETCHCONTENT_SOURCE_DIR_DROGON=/path/to/drogon` 指定已初始化 Trantor 子模块的对应源码。

Lua 5.4.9 通过 `FetchContent` 下载 [Lua 官网](https://www.lua.org/ftp/)的正式源码包，校验官方 SHA-256，并静态链接供自定义工具在进程内执行。离线构建可通过 `-DFETCHCONTENT_SOURCE_DIR_LUA=/path/to/lua-5.4.9` 指定解压后的源码目录。

[ChineseLunarCalendar](https://github.com/DreamDonghao/ChineseLunarCalendar) 是回复上下文的构建依赖。CMake 通过 `FetchContent` 下载固定提交的源码压缩包，校验 SHA-256 并静态链接。离线构建可通过 `-DFETCHCONTENT_SOURCE_DIR_CHINESE_LUNAR_CALENDAR=/path/to/ChineseLunarCalendar` 指定对应源码。构建产物的 `resources/licenses/ChineseLunarCalendar/` 包含库的 MIT 许可证和香港天文台历表公告。使用和分发历表须遵守该公告，商业使用需要香港天文台事先书面授权。

### Ubuntu 26.04

先安装与 Dockerfile `builder` 阶段相同的系统依赖。Docker 构建通过 `-DOPENSSL_USE_STATIC_LIBS=OFF` 链接发行版的共享 OpenSSL：

```bash
sudo apt update && sudo apt install -y \
    build-essential ninja-build git curl ca-certificates libarchive-tools \
    libsqlite3-dev \
    zlib1g-dev libssl-dev libc-ares-dev uuid-dev libgif-dev libpng-dev libjpeg-dev \
    nodejs npm
```

Ubuntu 26.04 的 apt 提供 CMake 4.2。Docker 构建阶段从 Kitware 下载并校验 CMake 4.3.6。源码构建可下载同版本的 Linux 二进制发行包，校验后将解压目录中的 `bin` 加入 `PATH`。[Kitware CMake 4.3.6](https://github.com/Kitware/CMake/releases/tag/v4.3.6)

Ubuntu 22.04 默认编译器不满足本项目的 C++23 / `<format>` 要求。请升级到 GCC 13+ 后，在首次 CMake 配置时指定
`-DCMAKE_CXX_COMPILER=g++-13`。

### macOS（Homebrew）

```bash
brew install cmake c-ares sqlite3 openssl libpng jpeg-turbo giflib node
```

若 CMake 找不到 Homebrew 安装的 OpenSSL，可通过 `OPENSSL_ROOT_DIR` 指定 `brew --prefix openssl` 的输出路径。其他 Homebrew 依赖的搜索路径可通过 `CMAKE_PREFIX_PATH` 指定。

用 CLion 打开项目后，选择或创建 `cmake-build-debug/` 构建目录即可；CMake 配置和 `insoulforge` 构建会自动安装前端依赖并生成管理后台静态文件。

## 构建

### 一次性构建（发布）

```bash
cmake -S . -B cmake-build-release -DCMAKE_BUILD_TYPE=Release
cmake --build cmake-build-release -j    # Linux 可用 -j$(nproc)
```

构建产物：

- 可执行文件 → `build/insoulforge/exe/insoulforge`
- 前端静态文件 → `build/insoulforge/public/`（CMake 会在前端源码变化时自动执行 `npm run build`）

根 CMakeLists.txt 定义后端对象库和主程序。主程序和后端集成测试链接 `insoulforge_backend`，共享对象文件和依赖。新增后端 `.cpp` 由 `src/` 的自动发现规则纳入构建。第三方依赖定义见 [cmake/Dependencies.cmake](../../cmake/Dependencies.cmake)，前端和词表产物规则见 [cmake/DeploymentAssets.cmake](../../cmake/DeploymentAssets.cmake)。

### 日常开发

推荐使用 CLion（`cmake-build-debug/` 目录）或 IDE 内建 CMake 支持。VSCode 可安装 CMake Tools 与 clangd 插件。

**前端开发**建议单独启动 Vite dev server（带热更新），API 请求会代理到后端：

```bash
cd frontend && npm run dev
```

代理规则见 `frontend/vite.config.ts`：`/admin/api` → `http://localhost:7778`，`/admin/ws` → `ws://localhost:7778`。

### 仅检查前端类型

```bash
cd frontend && npm run type-check
```

### 管理后台配色

侧栏底部进入独立的“主题配色”页面，提供预设色、自定义颜色和恢复默认，修改立即应用于所有页面，包含登录页；它是当前浏览器的显示偏好，不写入服务端配置。深浅模式仍由原有模式按钮切换。

字段详细说明统一复用 `src/components/FieldHelp.vue`；其基础浮层样式位于 `src/components/fieldHelp.css`，也供需要保留独立交互逻辑的执行配置复用。模型数值字段通过类型化元数据生成，保留原有字段标识、范围及校验规则。

默认颜色、中性色、状态色和分类图表色集中在 `frontend/src/style.css`；自定义强调色由 `frontend/src/utils/theme.ts` 根据实际背景生成可读的强调文字、实底按钮、悬停、选中和焦点颜色。浏览器通过 `insoulforge.accent` 保存原始 HEX 色值，深浅模式变化时重新生成派生色；损坏的值回退默认，无法访问存储时仍允许本次使用，并在保存失败时提示。

调整派生规则时运行 `npm --prefix frontend test`。`customTheme.test.mjs` 覆盖预设色、极端颜色、跨模式、存储与恢复默认；`themeContrast.test.mjs` 覆盖默认主题。两者不能替代实际页面的深浅色与窄屏检查。

## 运行

```bash
./build/insoulforge/exe/insoulforge
```

- HTTP 服务监听 **7778** 端口，管理后台：`http://localhost:7778/index.html`
- 数据目录 `data/` 与日志 `logs/bot.log` 在工作目录下生成；首次启动会自动创建全局配置文件 `data/config.json`
- 控制台输入 `exit` 优雅退出
- 控制台输入 `login-token` 再次输出当前后台登录令牌和链接，仅输出到服务终端，不写入应用日志

注意：CMake 缓存位于 `cmake-build-*`，部署产物固定输出到仓库根目录的 `build/insoulforge/`。配置文件、数据库、日志和上传目录相对进程工作目录创建：
从仓库根目录运行时使用根目录的 `data/`、`logs/`、`uploads/`；在 `build/insoulforge/` 中运行时则使用该目录下的同名目录。

契约测试默认不参与常规构建。执行测试时先显式构建测试目标，再运行 CTest：

```bash
cmake --build cmake-build-debug --target insoulforge_message_contract_tests insoulforge_mcp_tests insoulforge_memory_tests -j8
ctest --test-dir cmake-build-debug --output-on-failure
```

记忆维护测试使用本机临时 HTTP 接口模拟模型，不访问外部服务；测试结束后自动关闭。

## 项目结构

```
insoulforge/
├── CMakeLists.txt            # C++23 构建脚本（含前端自动构建）
├── include/                  # 头文件（按模块分目录）
│   ├── workflow/             # 消息处理主干，组织预处理、路由和 Agent 执行
│   │   ├── access/           # 机器人管理员权限与全局用户黑名单
│   │   ├── agent/            # 工作流中的决策与执行环节
│   │   │   ├── ability/      # Agent 工具启动的后台耗时任务
│   │   │   ├── llm/          # 模型客户端、提示词和用量统计
│   │   │   ├── memory/       # 记忆召回、维护、好感度及存储
│   │   │   ├── runtime/      # AgentSystem / ExecutorAgent / AgentTypes
│   │   │   └── tools/        # 工具运行时、插件、自定义工具与 MCP 适配
│   │   │       └── image/    # 图片生成与角色参考图存储
│   │   ├── command/          # 命令识别与执行
│   │   ├── history/          # 聊天记录及其存储
│   │   ├── message/          # 统一消息模型、图片与记忆补全
│   │   │   └── image/        # 图片/GIF 识别与描述缓存，供预处理和工具复用
│   │   ├── scheduling/       # 定时任务的存储、恢复与工作流事件投递
│   │   └── session/          # 会话配置、存储、名称刷新与昵称目录
│   ├── admin/                # 管理后台接口与实时推送
│   │   ├── access/           # 后台访问令牌与会话 Cookie
│   │   ├── events/           # 管理后台状态推送
│   │   ├── http/             # 管理 API 控制器与响应工具
│   │   └── logging/          # 实时日志推送
│   ├── infrastructure/       # NumericTypes.hpp、配置、数据库、日志、HTTP 与共享工具
│   └── onebot/               # OneBot 接入
│       ├── incoming/        # OneBot 上报到内部消息记录的转换
│       ├── messaging/       # OneBot 发送文本的 CQ 码转换
│       └── transport/       # HTTP 事件入口与 WebSocket/API 客户端
├── src/                      # 源文件（按相同模块镜像组织，入口为 main.cpp）
├── frontend/                 # Vue 3 + Vite + TypeScript 管理后台
│   └── src/
│       ├── components/      # 跨页面复用的 UI 组件
│       └── features/        # 按访问、执行、会话、LLM、OneBot、工具、诊断与概览归类的页面
├── agentTools/               # 自定义工具 JSON（时间、天气、随机数及 PageWeave 网页读取/搜索）
└── docs/                     # en/、zh-CN/、assets/ 和 demo/
```

`src/main.cpp` 组织一级模块的启动；`workflow/` 组织消息处理及其子模块。
`include/` 与 `src/` 保持相同层级，分别存放声明与实现。目录表示职责归属，
不要求包含关系严格成树；跨模块仍直接包含实际使用的接口。

`workflow/message/MessageService` 组织发送流程并将发送成功或失败记录写入上下文，
通过 `onebot/messaging/MessageFormatter` 转换文本，再调用 `OneBotClient` 发送。
工作流、工具与后台任务统一调用 `MessageService::sendToSession`，直接传入 `SessionId`；
群聊和私聊的接口选择集中在发送层，调用方无需拆解会话或重新构造用户身份。
会话名称查询与保存由 `workflow/session/SessionConfigManager` 负责。

## 架构

### 消息处理工作流

`EventWorkflow::instance()` 只取得对象，不恢复会话或启动维护任务。
启动入口显式调用 `initialize(database, config, agent)`，检查返回的 `std::expected<void, std::string>`，
成功后才启动 OneBot 接收与定时任务。数据库、配置和 Agent 必须已初始化，并覆盖工作流的生命周期。
恢复查询及消息列表使用传入的数据库与配置；同一组依赖重复初始化不会重复恢复消息或调度任务。
初始化仅限启动阶段调用，不与消息处理并发执行。

WebSocket 模式：OneBotWebSocketTransport 共用正向和反向连接的事件分发、echo 请求匹配与超时清理。`oneBotTransport` 可选 `http`、`websocket`、`reverse_websocket`；反向入口 `/onebot/ws` 仅接纳通过 Access Token、机器人账号和 Universal 角色校验的连接。三种模式互斥，保存连接配置后生效。

```text
HTTP 模式：OneBot HTTP POST /
正向 WebSocket：主程序主动连接 OneBot
反向 WebSocket：OneBot 主动连接 /onebot/ws
    │
    ▼
各入口均投递已解析的 OneBot JSON（HTTP 入口会立即确认请求）
    │
    ▼
EventWorkflow::enqueueOneBotEvent
    │ 归一化 OneBot 消息、通知和机器人回显；Agent 不可用时立即结束
    ▼
消息预处理队列（每会话 FIFO，不同会话可并行）
    │ 1. 确保会话配置存在
    │ 2. 过滤全局黑名单用户；命中后直接结束
    │ 3. 识别并执行命令；命令写入消息列表后结束
    │ 4. 跳过未启用会话
    │ 5. 图片/GIF 识别、语音转写与长期记忆召回
    │ 6. 写入 MessageList，推送管理后台并生成不可变快照
    │ 7. 原子登记新增处理需求；空闲时启动唯一处理消费者
    ▼
处理队列（每会话最多一个执行任务）
    │ 忙碌时合并新增需求，不阻塞预处理；执行整轮结束后再判断
    ▼
MessageRouter
    │ 只读冻结上下文；Router 根据未处理入站消息应用私聊、@机器人及普通系统任务的硬规则
    │ 群聊可选先走 Router Jev 通道；低置信度、不明确或请求失败时交由独立的 Router LLM 通道
    │ Activity judge 仍按上下文判断，silent 由 Router 直接跳过，force 直接执行
    │ 输出 RouterDecision：SKIP / REPLY + 策略（语气、长度）
    ▼
ExecutorAgent
    │ 重新冻结最新消息并标记已纳入本轮输入；带工具调用循环生成回复
    │ deep_think 工具按需把复杂问题交给深度思考模型求解，答案作为工具结果回传后再组织回复
    ▼
MessageService → OneBot API
    │ 成功的助手消息重新写入 MessageList
    ▼
会话统计与异步记忆维护
```

关键数据结构见 `include/workflow/agent/runtime/AgentTypes.hpp`（`RouterDecision`）；Executor 的执行结果类型仅在实现内部使用。

消息处理的几个约束：

- 黑名单检查先于命令与启用检查，命中用户的消息不会进入任何后续处理。
- 命令先于启用检查处理，因此管理员可以在禁用会话中继续使用 `/enable`、`/status` 等管理命令。
- `OneBotEventNormalizer` 生成统一 JSON。`segments` 是内容和顺序的唯一来源；图片来源仅保存在
  `assets.images[].source`，经 `MessageRecord::projectForAgent` 投影后不会发送给 LLM。
- 图片识别服务先下载原始媒体字节，按 SHA-256、视觉模型与提示词版本查询缓存，再以 Base64 Data URL 请求视觉模型。静态图片直接提交；GIF
  解码后最多提交 16 帧，超出时按播放时长均匀抽样并保留首尾帧。成功描述长期缓存，失败结果只缓存 10
  分钟；缓存和记录仅保存哈希、媒体类型、抽帧数与描述，不保存 Base64 内容。
- 语音段在富化时通过 OnebotQQ `get_record(file, out_format="wav")` 获取内存中的 WAV，校验 PCM、大小和时长后以 multipart 上传 ASR。
  `llm.asr` 的密钥留空时跳过，两次网络请求均不自动重试。持久化语音段仅保存识别状态与转写，音频字节、Base64 和 OneBot 文件标识不入库。
  历史 `unsupported/record` 不补转写。反向 WebSocket 消息上限为 12 MiB，以容纳 8 MiB WAV 的 Base64 和 JSON 元数据。
- 同一会话的消息预处理阶段严格 FIFO：图片识别、语音转写与向量召回完成后才写入消息列表和创建快照，Router 与 Executor 分别冻结各自输入，后到消息不能改变已经冻结的副本。
- 消息处理阶段与消息预处理阶段解耦。Router 不再阻塞预处理消费者；Executor 期间不运行 Router，
  已富化的新消息持续入库。整轮执行及发送结束后，有新增需求才继续路由，Router 对未处理的私聊、@机器人和普通系统任务直接判定回复。
  Activity force 直接执行，judge 根据上下文判断，silent 记录后由 Router 跳过，不请求模型。群自动回复关闭时普通消息不请求模型。
- Router 快照只读；判定回复后读取 `execution.replyDelaySeconds`，默认 0 秒，直接进入执行阶段。正值触发异步等待，期间消息加工继续运行，新增消息不重置等待时间。
  随后 Executor 重新取最新窗口，包含判断和等待期间已完成加工的消息，同时原子更新窗口内
  `executor_processed` 标记。该标记表示已纳入 Executor，不表示已回复；新记录为 false，旧记录缺省为 true。
  标记随原记录 JSON 恢复和保存，无数据库表结构变更，启动不自动补发。
- 会话状态在同一把锁内登记消息及新增需求、取得快照和交接唯一处理消费者；不跨 co_await 持锁。
  Router skip 后只有判断期间又登记新需求才重判；Executor 取得快照时消费此前需求。
  用受锁保护的待处理批次表示是否有快照后新增事件，不另维护消息 ID 或版本计数；所有入站消息（包括 silent）统一唤醒消费者，Router 在仅有 silent 或无可判断的未处理消息时直接跳过；机器人输出不唤醒消费者。
  Executor 失败不自动重放输入或工具动作；后续新事件仍可唤醒消费者。
- 投影将窗口最后一段机器人记录中确认送达的消息放入 `sent_messages`，并将未处理入站消息放入 `new_messages`，
  其他记录进入历史字段；Router 使用 `chat_records`，Executor 保留 `earlier_messages`／`recent_messages`。
  每条只投影一次，保留引用关系；分组之间可能交错，数组顺序不表示完整会话顺序。
  失败发送、纯工具执行记录和更早的助手消息进入历史字段；内部记录不会截断发送段。静默统计使用分组前窗口。
  Executor 最近 12 条及文本截断规则按原快照位置确定，新增消息也参与人物档案加载和 UID 缩写。
  保留 contextWindowLimit，窗口外记录不标记，也不因仍未处理而反复调度；旧开关 routeWhileReplying 已移除。
- `MessageList` 是 Router、Executor 和工具的唯一运行时消息源。它保存完整消息，但快照始终最多暴露
  `contextWindowLimit` 条近期消息。预处理结束后，若消息数达到或超过 `memorySummaryTriggerCount` 且没有执行中的维护任务，
  则选取最旧的 `memorySummaryBatchSize` 条启动内存维护任务；全部结果提交成功后才按条数删除队首消息。启动时从数据库恢复消息，正常退出时调用
  `flushToStorage()` 覆盖持久化恢复副本。消息追加不按 `message_id` 去重，外部事件的重复投递由 OneBot 侧避免；
  `append()` 和 `recordIncoming()` 直接返回追加后的消息窗口，不使用空值表示重复消息。
- `SharedConversationContext` 为 Executor 构建 `shared_conversations`。会话共享开关保存在 `group_config.cross_session_sharing`，
  默认关闭，群聊、私聊双向互通；仅已启用且参与共享的会话可提供和接收。每来源默认读取 10 条（`memory.sharedConversationMessageCount`），
  限三天内且尚未被总结移除的消息，所有内容段共用 200 字符额度，超出标记 `truncated`。只读有限条数快照，不复制整份会话历史，
  不包含消息 ID、引用目标、媒体索引、工具执行历史或召回记忆；共享背景不能作为当前会话指令。回复期间保持快照不变，不额外限制全局预算。
- 拍一拍、入群、退群均归一化为类型化消息段：`poke`、`member_event`。拍一拍不再按参与者区分，所有拍一拍通知均与普通消息一样交由
  Router 决策。
- Router（回复决策）包含 `Router Jev` 与 `Router LLM` 两个独立的决策模型通道，只判断当前上下文是否仍需回复，不绑定触发消息。空快照及群自动回复开关先于模型判断；硬规则只扫描未处理入站消息，由 Router 统一执行。
  `Router Jev` 和 `Router LLM` 共用同一份上下文 JSON，从冻结快照取最近 `memory.routerWindowSize` 条消息（旧配置 `jevWindowSize` 启动时自动迁移）。默认 10 条，支持热更新，实际范围受
  `contextWindowLimit` 限制。消息段压平为 `text`，保留 `message_id`、`reply_to` 和系统 Activity 的 `activity.mode`。
  路由消息省略时间、发送者角色和群名片，发送者显示名保留在 `sender`。
  旧的 Router 批量滑动参数在加载配置时移除，`routerWindowSize` 设置用于两条路由通道。
  Router LLM 与 Router Jev 共用字段说明。Router LLM 将字段说明与路由提示合并为一条 system 消息，另用一条 user 消息传入上下文 JSON。
  静默计数取最近一条机器人记录之后的消息数，当前范围内没有机器人记录时取消息总数。
  路由按已发出的消息是否覆盖当前问题或话题判断是否还值得回复，
  不以单条消息类型、机器人刚发言或是否出现提问单独决定。skip 不会安排延时自动回复。
- Router Jev 一次请求给出 `action`、`tone` 和 `maxLength`。仅当 `answers.action.choice` 为 `reply` / `skip` 且
  `answers.action.confidence` 有效并达到当前节点 `minConfidence` 时采纳；网络/HTTP/协议异常时按 `routerJev` 数组继续尝试下一节点，`unclear`、低置信度或全部 `routerJev` 节点失败时交由独立的
  `Router LLM` 通道。`probabilities.reply` 不是当前阈值的比较对象。Router Jev 默认超时 10 秒、不重试，可在各候选节点中独立调整；Router LLM 所有候选节点均失败或输出决策无效时仍保留原有
  fail-open 行为。
- 预处理、路由、执行或发送的异常均限制在当前消息或当前处理任务内，不能使同会话队列停滞。工作流不使用轮询或忙等待。

新增主处理步骤时，先确定其属于消息预处理阶段还是消息处理阶段，再在 `EventWorkflow` 的对应队列处理函数中调用一个职责单一的组件。
不得跨阶段持有锁或修改已交给处理队列的消息快照；需要扩展的后处理应在工作流中定义明确的调用边界。

### 工具系统

- `ToolRegistry` 以进程内插件管理工具，LLM 调用时按类别分组注入 prompt：
    - `REPLY`：回复工具（`send_message_and_finish` / `finish_turn`），直接结束或发送成功后结束本轮处理
    - `INFORMATION`：信息工具（`recall_memory` / `deep_think` / `list_scheduled_tasks`），获取数据。`send_face` 和 `at_user` 仅生成 CQ 码，也归入此类
    - `ACTION`：动作工具（`send_image` / `send_sticker` / `save_sticker` / `rename_sticker` /
      `send_message` / `delete_sticker` / `ban_user` / `add_to_blacklist` / `send_poke` /
      `recall_message` / `create_scheduled_task` / `cancel_scheduled_task` / `demo_async_task`），执行操作
- 内置工具分为 `builtin.reply`、`builtin.info`、`builtin.action` 三个 `ToolPlugin` 实现，注册代码按类别拆分在
  `src/workflow/agent/tools/plugins/ReplyToolsPlugin.cpp` / `InfoToolsPlugin.cpp` / `ActionToolsPlugin.cpp`。`ToolPluginCatalog`
  显式组合并加载
  插件，`ToolRuntime` 不感知具体插件；自定义工具归属 `custom` 插件。重载某个插件只影响该插件的工具，工具名在
  全局唯一，冲突时拒绝注册，避免自定义工具覆盖内置工具后出现定义与执行不一致。
- 工具定义按“类别 → `promptOrder` → 工具名”稳定排序，避免重启或自定义工具刷新后改变 provider 的 prompt cache
  和模型偏好。私聊请求会在注入前排除 `GROUP_ONLY` 工具（当前为 `at_user`、`ban_user`、`send_poke`）。
- 自定义工具仅支持 Lua，存储于数据库同级的 `tools/` 文件夹，启动及后台刷新时加载。每次调用创建独立 Lua 状态，宿主网络和消息操作由协程桥接，详见 [TOOLS.md](./TOOLS.md)
- MCP 远程工具由 `agent/tools/mcp/McpTools` 适配，协议和 HTTP 客户端位于 `infrastructure/mcp`。
  在 config.json 的 mcp.servers 或后台“MCP 服务”页面配置名称和用途描述，异步发现并缓存，按服务插件注册。
  Executor 仅注入目录及查询/启用工具，具体工具在本次回复选中后的下一轮才开放；选择不跨会话或回复共享，
  执行时校验本轮授权和缓存版本。调用使用独立会话，最后一轮禁止 MCP 查询、启用和执行。
  数量限制在“执行配置”页设置。配置方式和当前 SSE 限制见 [MCP.md](./MCP.md)。
- Activity 由 `workflow/activity/ActivityManager` 接入，独立服务使用统一 Token 主动连接 `/activities/ws`，上报名称、描述、请求说明和初始工作状态后直接 ready。
  主程序只缓存主动上报的 `active` 与 `status`，每轮模型请求读取缓存，不查询远端状态、不管理业务生命周期或持久化业务状态。
  模型统一使用 `request_activity(name, parameters)`，按服务说明构造自定义参数；同连接请求串行，无请求 ID，超时断开且不自动重发。
  响应和通知支持可选图片；通知明确指定目标会话及 silent/judge/force 模式，不提供确认与去重。
  后台区分启用、连接和工作状态；协议、接口及验收要求见 [Activity 开发规范](./ACTIVITIES.md)。
- 拍一拍、撤回、引用回复、表情包收发、定时任务均由上述工具实现，由 Executor 根据上下文自动决策调用；天气、搜索、随机数、时间等能力来自
  `agentTools/` 目录的可导入自定义工具

工具执行的几个约束：

- 工具循环上限由 `execution.maxToolRounds` 配置，默认 8、范围 1～100。一次回复在开始时读取并固定该值；
  同一轮可处理多个工具，最终模型回复也占一轮。达到上限仍无回复决策时返回空结果，不额外发起模型请求。
- 每轮复制当前请求上下文，在末尾追加一条 system 执行状态，说明当前轮次和后续剩余轮数；状态不进入持久上下文，
  不影响已有 assistant/tool 配对，也不会累积到下一轮或传给 `deep_think`。最后一轮仅提供 REPLY 类工具，
  `ToolCallContext.replyOnly` 同时在注册中心拒绝非回复处理器执行；上限为 1 时首轮即应用此规则。
- `send_message_and_finish` / `finish_turn` 是回复工具，直接结束或发送成功后结束本轮处理；它们在 `ExecutorAgent::processToolCalls`
  中被拦截，不走普通工具返回值路径。
- `ReplyDecision.toolHistory` 跨迭代累计工具名、脱敏参数和处理状态，成功发送时经 MessageService 附在助手记录上。
  发送失败同样保存尝试发送的正文和工具历史，额外添加字符串字段 `send_error`，保留 OneBot 错误码及说明；
  不生成平台消息 ID，成功记录不添加该字段。模型投影保留错误字段，避免把失败正文当作已送达内容。
  网络超时仅表示结果未知，不能据此推断被禁言；记录失败本身不触发新一轮回复或自动重发。
  MessageService 使用 `std::expected<i64, std::string>` 返回发送结果，保留 OneBot 消息 ID 的正负号。工具直接把具体错误反馈给模型；
  工作流不再重复追加发送失败记录。助手消息构造函数接受可选消息 ID，缺失时直接省略该字段。
  不累计 `send_message`、`send_message_and_finish` 的调用参数，避免重复保存正文和引用目标；`finish_turn` 与其他工具继续记录。
  `finish_turn` 及有工具历史的流程失败通过 `appendAssistantExecutionRecord` 直接写入 MessageList，不进入入站队列。
  内部记录标记 `record_type=tool_execution` 和执行状态，没有 QQ 消息 ID；仅 Executor 使用包含历史的投影，
  Router、记忆和好感度仍使用默认投影。正常退出持久化和启动恢复沿用现有消息列表机制，不增加数据库表。
- `send_sticker` / `send_poke` / `send_message` 是中途动作，执行后本轮不结束，最终仍需用回复工具收尾；一次对话需要连续多条消息时，用
  `send_message` 发送前置消息，再用 `send_message_and_finish` 或 `finish_turn` 收尾。
- `send_sticker` 与 `send_message` 通过 `MessageService` 直接发送，成功后自动写入聊天记录并推送
  WebSocket；主流程只负责发送最终文字回复。
- `deep_think` 是信息工具，不是全局思考模式。Executor 只在复杂问题需要额外推理时调用，工具结果再回到 Executor 组织成聊天回复。
- `add_to_blacklist` 复用全局黑名单存储；仅接受当前会话快照中的发送者 用户 ID，并拒绝管理员与机器人自身。
  工具描述要求先提醒、无效后拉黑并告知用户，但提醒状态未单独持久化，后端不强制校验提醒是否发生。
- 普通工具处理器抛出的异常由 `ToolRegistry` 转为带具体原因的工具结果，再交还 Executor；回复工具的参数错误由
  `ExecutorAgent` 处理。外部请求只回传限长的错误摘要，不将完整响应体或图片数据注入模型。
- `AsyncTaskManager` 按会话限制同时运行的后台耗时任务。工具立即返回任务状态；启动状态写入
  `MessageList`，不触发 Router。后台结果经 `MessageService` 发送；完成或失败会产生新的系统消息并触发回复，失败消息附带限长的错误原因。`demo_async_task` 仅用于显式测试，任务不持久化恢复。

添加生图等耗时能力时，在动作工具中先校验参数，再以统一会话 ID 调用 `AsyncTaskManager::start`，传入任务描述和返回
`drogon::Task<AsyncTaskManager::Result>` 的处理器。结果的 `content` 是最终可发送的文本或 CQ 码，可附带图片描述；抛异常、返回空内容或发送失败均视为失败。将
`StartResult` 的启动、忙碌或退出状态转换为工具结果交还 Executor，不在工具处理器中等待后台完成。处理器只按值捕获任务所需数据，
不得跨挂起点引用工具调用栈上的对象。后台结果由管理器发送，完成或失败的系统消息也由管理器加入入站工作流；工具自身不要重复注入事件。

`HttpUtil::send` 返回 `std::expected<HttpResponsePtr, std::string>`：网络、地址或超时失败在 `error()` 中，收到的 HTTP 4xx/5xx 仍是有效响应，由调用方检查状态码。调试记录保持原有脱敏规则；对模型只回传必要、限长的错误详情。

模型 JSON 请求使用 `LlmClient::sendModelRequest`，从 `LLMApiConfig` 快照读取 `timeoutSeconds`（1～3600 秒）和
`maxRetries`（0～10 次，不含首次请求）。仅网络失败和 HTTP 429/500/503 重试，间隔 1 秒；业务响应校验、用量记录仍由调用方负责。
旧配置补齐各角色原有默认值，保存时严格校验并热更新；旧客户端未传这两个字段时保留已保存的值。
每次逻辑请求固定地址、身份、超时、重试次数及请求体，重试期间不切换配置。维护请求取消后不再重试，并丢弃迟到响应。
图片生成和编辑共用其角色设置及响应脱敏规则；图片下载、MCP 与 OneBot 请求不使用这些参数。

每个模型用 `proxyEnabled` 和 `proxyUrl` 配置出站 HTTP 代理，语音识别的 WAV 上传也支持。旧配置补齐为关闭，
更新时省略字段会保留已保存的值。启用后校验代理地址，通过 Drogon 创建代理客户端。HTTPS 上游使用 CONNECT，
保留 TLS 证书校验。请求及其重试使用同一份配置，代理连接失败按该模型的请求失败处理。

此管理器与 `TaskScheduler`（到点触发）及 `MemoryMaintenanceCoordinator`（聊天记忆与好感度维护）用途不同。每个会话仅有一个
运行中的耗时任务，不同会话可以并行；正常退出时 `main` 在 `MessageList` 落库前调用 `stop()` 记录中断，但不会等待处理器
完成。需要重启恢复、取消或进度查询的实际能力应另外设计持久化状态，不能假设该接口已有这些保证。

### 记忆维护

记忆模块包括聊天记忆和好感度：前者保存对话中值得记住的信息，后者保存机器人对用户的互动印象。
统一入口在一次调用中提取人物记忆、全局好感度和会话聊天摘要，再整理本会话外号与长期记忆，全部成功后一起保存。

- **会话外号**：复用 `short_term_memory` 原文本列，按统一会话 ID 保存 `aliases` JSON 对象。
  Executor 只注入结构化外号，`normalizeSessionMemory` 合并重复用户 ID 和称呼，不限制条数。
  当前存储格式仅包含 `aliases`、可选的 `conversation_summaries` 和 `pending_entries` 字符串数组，编辑接口只接受当前格式。
  数据库 v25 将旧 `recent_events`、`legacy_entries`、纯文本和字符串数组一次性转成 `pending_entries`；
  运行时不再解析旧格式。待整理条目不直接注入上下文，后续参与长期记忆整理；未配置向量服务或整理失败时保留。
- **会话聊天摘要**：`short_term_memory` JSON 中的 `conversation_summaries` 按批保存消息起止时间和摘要。
  `memory.conversationSummaryMaxChars` 默认 100，`conversationSummaryMaxCount` 默认 10；摘要按时间从旧到新排列，超过条数删除最旧内容。
  Executor 在 `session_memory` 之后、`earlier_messages` 之前注入独立的 `conversation_summaries` 字段，摘要不会作为原始消息或待迁移内容重新提取。
  没有人物新条目时仍保存摘要；任一步骤失败不提交摘要，也不删除批次消息。旧配置自动补默认值，已有外号和历史内容保持兼容。
- **总结篇幅**：`conversationSummaryMaxChars`、`personMemoryEntryMaxChars`、`longTermMemoryEntryMaxChars` 控制摘要、人物提取和长期记忆单条目标上限。
  `personProfileEntryMaxChars`/`personProfileMaxChars`、`personRelationshipEntryMaxChars`/`personRelationshipMaxChars`、
  `personInteractionEntryMaxChars`/`personInteractionMaxChars` 分别控制人物档案、机器人关系、近期互动的单条/合计目标字数。
  都是正整数，保存后热更新；只约束模型提示词，不硬截断输出，实际长度可能受模型遵守程度影响。
- **长期记忆**：`LongTermMemory` 封装 `long_term_memory` 表的读取与向量检索；embedding 以 `f32` 数组存入 BLOB。
- **维护批次**：工作流在每条消息预处理结束后检查消息列表；达到或超过 `memorySummaryTriggerCount` 且没有待处理总结任务时，
  选取最旧的 `memorySummaryBatchSize` 条消息作为待总结内容，并复制随后最多
  `memorySummaryContextCount` 条只读上下文。待总结消息在任务成功前继续保留在列表中。
  追加机器人回复或内部记录不会单独触发总结；任务成功收尾只清理已总结消息，下一批由后续消息预处理触发。
  启动时不恢复维护任务，也不为历史消息主动创建新批次。
- **内存任务**：`MemoryMaintenanceCoordinator` 调用 `MemoryMaintenanceService` 联合提取人物条目和好感度，再整理会话外号与长期记忆；全部成功后，
  由 `MemoryMaintenanceStore` 在同一 SQLite 事务中保存结果。任务本身不写入数据库，不保存完成状态或重试次数。
- **聊天记忆整理**：第一次请求提取人物待整理条目、好感度与会话聊天摘要；新条目及历史待迁移内容按 `longTermRecallThreshold`
  逐条召回本会话旧记忆，按 ID 去重并限制实际交给模型的条数。第二次请求只接收本批条目、历史内容、召回旧记忆和已有外号，不再接收原始聊天。
  模型输出 `aliases` 完整列表及 `longTerm` 字符串数组，不再返回 `sources`。程序独立记录实际参与整理的旧 ID，
  全部结果向量化成功后，在同一事务中写入新记忆、删除这些旧 ID 并更新外号、人物条目和好感度；未参与整理的记忆不受影响。
  没有新条目且没有可迁移历史内容时跳过第二次调用。未配置向量模型时只更新外号并保留历史内容；已配置但向量化失败时本批次不提交。
- **人物记忆**：`person_memories` 按 QQ 保存 `profile`、`relationship` 和 `recent_interactions` 字符串数组；
  `person_memory_entries` 保存追加的待整理条目、来源会话和 UTC 写入时间。群聊与私聊共用，不受原始消息共享开关影响。
  `PersonMemoryConsolidator` 每分钟按本地日历检查凌晨 03:00 的每日任务，使用 Memory 模型逐人处理有待整理条目的人，不重叠执行。
  `person_memory_daily_state` 记录完成日期和进行中日期，启动合并补跑错过的日期；首次启用在 03:00 前不补昨天。
  历史分类迁入待整理条目的升级由中转版本完成，当前程序保留这些已有条目及其来源信息。
  迁移条目 `source_session=0` 表示原始来源未知，`created_at` 为入队时间，不能视为新发生的互动；前端显示「历史记忆迁移」。
  人物档案合并事实、偏好和有依据的印象，关系保留与机器人的相处方式及重要经历，近期互动仅保留值得跟进的事项，不记录话题流水账；三类去重、持续更新。
  每日任务不为没有新条目的人额外调用模型；`POST /admin/api/people/{user_id}/consolidate` 可立即整理当前人物，允许仅有旧档案，无材料时不调用模型。
  手动整理与每日任务共享互斥，繁忙时返回 409，不建立队列、不改变每日完成标记；编辑冲突返回 409、模型失败返回 502，均保留原记忆。
  请求期间不持数据库锁，校验成功后事务更新档案并按快照最大 ID 删除旧条目，不消费期间新增的内容；单人失败不影响其他人。
  一轮结束记录当天完成，失败条目下一日重试；中断不标完成，重启仅消费剩余条目。停止与读写互斥，迟到响应不能在数据库关闭后提交。
  每日整理向 `LlmClient::requestMaintenance` 传递共享取消状态；取消与模型用量入库使用同一互斥保护，停止后丢弃迟到响应及其用量，不等待网络超时。
  人物昵称由 `PersonNameResolver` 后台查询，最多四路并发、同 QQ 去重，超时 5 秒、失败冷却 60 秒；接口立即返回缓存及 `name_pending`。
  前端有待查询昵称时每 2 秒刷新概要，不重新获取记忆正文，离开页面取消轮询和请求；进程退出时昵称队列停止接单并丢弃迟到结果。
  `PersonMemoryStore` 只批量读取 `recent_messages` 中去重后的真实发送者档案，不加载仅被提及、其他会话出现或没有档案的人。
  上下文顺序为 `current_session → current_date → session_memory → conversation_summaries → earlier_messages → person_memories → shared_conversations → recent_messages → response_requirements → activities（仅有启用、在线且 active 的服务时提供）`（`response_requirements` 仅在有 Router 策略时提供）；
  群聊和私聊的顶层字段 `current_date` 均包含公历日期 `date`（`YYYY-MM-DD`）和中文星期 `weekday`。每次回复生成采样一次，使用与消息时间一致的服务端本地时区，Docker 默认为北京时间。
  日期在 1901-02-19 至 2100-02-08（含首尾）内时，`lunar` 提供农历年月日、闰月标记、生肖、年／月／日干支及近似月相。当天有节气或库收录的传统节日时，分别提供 `solar_term` 和 `festival`。
  Executor 消息投影将原记录的 `memories` 输出为 `recalled_memories`，人物待整理条目的写入时间输出为 `created_at`；原始记录、数据库及前端 API 的字段不变。
  新条目也直接提供给模型，一次回复期间固定快照。旧自由文本记忆不猜测归属、不自动迁入人物档案。
- **好感度评估**：联合提取返回独立的 `memories` 和 `affinity_changes` 数组，允许两者为空或涉及不同用户。
  `memory.affinityEnabled` 默认 true，支持热更新。关闭时提取提示词仅要求 `memories`，忽略额外评分，事务提交时再次检查开关；
  回复上下文不注入分数及对应说明。人物 API 不返回分数，编辑只修改记忆，旧好感度查询接口返回 403；前端隐藏评分与排序入口。
  历史分数保持不变，重开后继续累计，不补算停用期间的互动；明确删除人物的全部数据仍清除历史分数。
  QQ 必须属于待提取消息的真实发送者，补充上下文不可作为新增记忆或评分来源；重复人物条目去重，重复评分或无效归属使批次失败。
  每批变化限制为 [-5, 5]，`person_affinity` 按用户 ID 原子累计并限制在 [-100, 100]；后台沿用原查询路径，列表、弹窗和群聊/私聊上下文均使用全局分数。
- **任务收尾**：同一会话最多执行一个维护任务。全部成功并提交后，按批次条数删除消息列表队首；失败保留消息并释放执行状态，
  等下一条消息重新触发，不自动循环重试。重启后不恢复任务，后续消息会根据恢复的消息列表重新触发。
- **清空消息**：不会取消执行中的维护任务；旧任务成功后仍按原批次数量删除队首，可能删除清空后收到的新消息。
  前端清空确认框会提示此行为，不影响群内实际发送的消息。
- 人物记忆与好感度联合提取、旧记忆整理使用独立 memory 模型（`LlmClient::requestMaintenance`，采用 memory 输出上限，不再单独发起 256 token 的评分请求）；向量化使用独立 embedding 配置（
  `LlmClient::requestEmbedding`）。`recall_memory` 工具按余弦相似度（阈值 0.3）检索长期记忆。
- **被动召回**：消息预处理阶段从文本段和成功图片描述构建查询，命中结果直接写入当前完整消息的 `memories` 字段；该字段随快照进入
  Executor
  上下文，不依赖独立缓存或聊天记录读取时的二次注入。

### 配置系统

群消息的 `sender.card` 保存 OneBot 上报的群名片，与 `sender.name`（QQ 昵称）独立；空群名片和私聊不保存该字段。

群消息的 `sender.role` 保留 OneBot 上报的群身份：`owner` 为群主，`admin` 为群管理员，`member` 为普通成员。
该字段随消息发送到 Executor 上下文，不受群名片开关影响；缺失、无效身份和私聊不添加该字段，旧消息不补造身份。
群身份不等同于机器人管理员权限，不能作为工具操作的授权依据。
每个群的 `group_config.send_group_card` 默认关闭，在后台“会话管理”或群内管理员命令 `/groupcard on|off` 中设置。
消息记录始终保留已有群名片；构建 Executor 上下文时读取本群设置，并传入 `MessageRecord::projectForAgent`，
按开关保留或移除 `card`，不修改原始消息。旧记录没有该字段时不补造，私聊不发送群名片。
数据库 v14 → v15 自动补充字段，保留消息统计；禁用及重新启用群聊不清除该设置。

`group_config.auto_reply` 控制每个群的普通消息自动回复，默认开启。数据库 v15 → v16 自动新增字段，保持旧群行为。
Router 在系统消息和明确 @ 机器人规则之后、Jev/Router 模型请求之前检查开关；关闭时直接返回 SKIP，
不影响入站消息保存、上下文和记忆维护。私聊不使用此开关，已开始的回复也不取消。
后台通过 `POST /admin/api/group/{groupId}/auto-reply` 保存布尔值 `autoReply`，群内管理员通过 `/autoreply on|off` 修改。
开关单独更新，不改变群名片设置、消息统计和会话启用状态。

`group_config.command_enabled` 控制每个群是否解析管理命令，默认开启，数据库 v18 → v19 自动补充。
后台“会话管理”的“命令解析”开关通过 `POST /admin/api/group/{groupId}/command-enabled`
保存布尔值 `commandEnabled`。关闭后，包含 @ 机器人及 `/` 前缀的消息也按普通消息处理，
仍受会话启用状态和原有回复规则约束；不执行管理操作，不改变私聊命令行为。
该设置仅在后台修改；关闭后需要从后台重新开启，群内 `/enable` 等管理命令也不再生效。

`group_config.additional_prompt` 保存每群独立的附加回复提示词，默认空字符串，UTF-8 内容最多 16000 字节。
数据库 v16 → v17 自动新增字段并保留已有统计和开关。Executor 在构建本次回复的第一条 system 消息时，
将该内容附加到全局人设和执行约束之后；默认模型和兜底模型共用这份消息，下一次回复读取最新设置。
它不替换全局提示词，不传给 Router/Jev 或记忆维护，也不应用于私聊。
`GET/POST /admin/api/group/{groupId}/prompt` 读取或保存字符串 `additionalPrompt`，空字符串清空设置；
群列表仅返回 `hasAdditionalPrompt`，避免批量传输全文。此设置仅通过管理后台编辑，不提供群命令。

`ConfigStore` 将 9 类模型角色配置（`routerLlm` / `routerJev` / `executor` / `executorThinking` / `image` / `asr` / `imageGeneration` / `memory` / `embedding`，每类均为 1～10 项的有序优先级数组，另含布尔开关 `routerJevEnabled`）、OneBot 配置、记忆和执行参数统一写入
`data/config.json`。聊天模型可设置 `maxTokens`（测试和保存时须为正整数）、`temperature`、`topP` 和 `reasoningEffort`；向量化、Router Jev、语音识别与图片生成不使用这些采样参数。旧版单对象角色配置（含 `router`、`jev` 及已填写的 `executorFallback`）在启动加载时由 `ConfigMigration` 自动迁移为当前角色名与数组结构。
后台上传的角色参考图单独保存在 `data/character-image`，不写入配置或公开静态目录；部署时沿用现有 `data/` 持久化挂载。
`main` 只调用 `Config::initialize("data/config.json")`，统一完成文件读取、迁移、类型转换和运行时加载。
`ConfigStore` 是配置系统内部的持久化实现，业务代码和管理接口通过 `Config` 读写配置，不分别初始化两层。
初始化和保存接口返回 `std::expected<void, ConfigError>`，调用方必须检查结果；参数错误与文件操作错误分别标识。
读取接口要求初始化已成功，不会自行创建或选择配置文件；调试构建通过断言检查这个前置条件。
初始化或保存失败不替换已有内存状态，管理接口保存失败不应用新配置或重连 OneBot。
配置先转换到临时对象，转换和校验通过后才提交文件与运行时值。整数字段含小数或溢出、负 用户 ID、
非有限数值和越界采样参数返回配置错误；启动时原有缺失字段与旧字段修复规则保持不变。
后台保存通过 `Config` 串行完成校验、持久化和运行时更新，控制器不再逐项修改配置成员。
保存只更新对应配置域的运行时字段；执行参数保存仍仅写入原子值，不重写模型或 OneBot 配置。
启动期的日志、管理令牌、数据库和 Agent 初始化接口返回 `std::expected<void, std::string>`，
`main` 检查每一步的结果，失败时输出原因并退出，不启动后续服务。日志尚未就绪时使用标准错误输出；
旧配置文件字段统一由 `ConfigMigration` 在启动加载时转换，校验后原子保存；正常读取和保存只使用当前字段，
不再在模型读取时兼容 `top_P`，也不在每次保存时重复运行历史转换。
文件日志不可用仍允许降级为控制台日志。数据库迁移错误在初始化边界转换为返回值并关闭新连接；
Agent 初始化通过返回值报告工具和提示词加载结果，失败时由 `main` 报错并退出；运行期间通过运行开关控制消息处理。工具重载失败也通过返回值报告。
启动初始化必须显式传递实际依赖：`AgentSystem::initialize(database, config.botName)` 将已初始化的数据库
传给自定义工具查询和提示词初始化，将机器人名称传给内置工具注册。定时任务工具说明使用传入名称，
不在注册阶段读取全局配置。运行时提示词接口仍沿用进程级数据库，初始化流程使用显式数据库重载。
Router Jev 默认指向 OpenRouter Decisions API，`llm.routerJevEnabled` 默认为 `false`。旧文件缺少开关时，根据去除首尾空白后的 API Key 是否非空补写开关；
保存模型数组省略该字段时保留当前开关值。路由先检查开关，再按 `llm.routerJev` 数组顺序检查 API Key、服务地址、路径和模型名，关闭或全部未采纳/失败时由 `Router LLM` 判断。
每个 `routerJev` 候选节点的 `minConfidence` 默认 0.6，限制在 0～1，
可在管理后台修改并即时更新运行时配置。启动时若文件不存在则创建默认配置；若
JSON 损坏则备份为 `config.json.broken.<时间戳>` 后重建；缺失或类型不匹配的字段会补默认值并回写。管理后台保存时先写入临时文件，再原子替换原文件。

模型预设保存在 `llm.presets`。启动时将旧版 `llm.sources` 合并到预设列表，将槽位 `sourceId` 迁移为 `presetId`，已有 `presetId` 优先。无预设时默认补空数组。加载与保存时统一去掉预设 ID 和引用 ID 的首尾空白，校验通过后才写入文件。`GET /admin/api/llm-configs` 返回预设列表和各用途的原始配置。通过 `POST /admin/api/llm-config` 提交 `{"name":"presets","presets":[...]}` 整体保存预设列表。每项包含唯一的 `id` 与非空且不重复的 `name`、`apiKey`、`baseUrl`，以及选填的 `model`、`path`、`proxyEnabled`、`proxyUrl`。复制预设或从已有模型槽位提取预设时，前端生成独立的标识和不重复名称。提取弹窗保留当前请求路径，保存时只提交预设列表。选择使用新预设会更新当前槽位草稿，保存模型配置后关联生效。模型通过 `presetId` 关联预设，省略该字段时使用独立配置。加载时解析引用：除语音识别外，预设的非空 `model` 优先于各用途保存的模型名称；非空预设 `path` 优先于模型路径，图片编辑路径仍由模型指定。保存预设时校验所有引用，拒绝删除仍在使用的预设，写入成功后更新所有用途的运行时配置。

`POST /admin/api/llm-models` 按请求体中的 `baseUrl` 及可选的 `apiKey`、`path`、`proxyEnabled`、`proxyUrl` 向上游 OpenAI 兼容接口发起 `GET /models`（忽略 `path` 的查询串和片段后按路径前缀推导，无路径前缀且返回 401/404/405 时自动尝试 `/v1/models`），返回去重并排序后的模型 ID 列表，供前端模型预设及各功能配置页的“获取模型”功能搜索和选用。

`POST /admin/api/llm-test` 接收 `role`、前端展开预设后的 `model` 配置及 Router Jev 的 `actionCriteria`。草稿与保存操作共用字段、代理和判定文案校验。测试只请求当前候选一次，不重试、不切换候选、不统计稳定性及 Token 用量。图片生成只测试生成路径，可能产生上游费用。

测试按用途检查输出。对话类要求非空 `choices[0].message.content` 文本，图片理解使用 64×64 PNG。Jev 要求合法的 `answers.action.choice` 和 `confidence`，不应用采纳阈值。图片生成、向量化复用业务解析函数。语音识别上传 0.2 秒静音，允许返回空字符串。可运行 `ctest --test-dir cmake-build-debug -R '^model_contracts$' --output-on-failure` 离线验证这些约定。

测试返回的 `trace` 与「请求调试」中的 `ModelTest:<role>` 记录使用同一份报文快照。请求路径缺少前导斜杠时自动补齐。调试 URL 省略用户信息、查询串和片段，地址和报文均隐藏已知的认证密钥和代理凭据，图片输入和生图响应省略图片数据。语音请求体只保留音频说明。更改当前测试参数时，前端清除旧结果并忽略迟到的响应。

Router Jev 的候选节点共用 `llm.routerJevActionCriteria`。旧配置缺少该对象时补入原有的默认文案。后台读取 `GET /admin/api/llm-configs`，通过 `POST /admin/api/llm-config` 保存 Router Jev 时可提交 `actionCriteria`，包含 `skip`、`reply` 和 `unclear` 三条非空字符串。省略对象会保留已保存的文案。成功保存后，后续 Jev 请求将文案用于 `questions.action.criteria`，并将其中的 `{botName}` 替换为当前机器人名称。

所有模型角色均按各自的候选数组索引顺序（`0, 1, 2...`）依次尝试：首项模型在耗尽自身 `maxRetries` 或上层业务内容解析失败后自动切换到第二项，再失败切换到第三项，未配置完整的槽位自动跳过；新增备用槽位默认 `maxRetries = 0` 以避免串行重试延迟叠加。对 `executor` 而言，单轮降级不额外消耗工具迭代轮数、不重复执行已完成工具，下一轮仍从首项模型开始；对 `memory` 维护任务，收到取消信号后立即中止，不会继续切换到后续备用模型；对 `image` 描述缓存，任意已配置候选模型的成功缓存均可直接复用。

`executor` 数组的每个候选节点可分别开启“首条用户消息发送会话标识”（`sessionMarkerEnabled`，默认关闭）。开启后，请求在 `system` 消息后插入一条独立的 `user` 消息，内容为稳定的会话标识，例如 `insoulforge:executor:group:123456`，之后接原有上下文和工具交互消息。适用于支持连续两条 `user` 消息且按首条用户消息识别会话的接口。此开关与“发送提示词缓存键”（`promptCacheKeyEnabled`）独立。

`Config` 单例提供业务使用的运行时配置。提示词由 `PromptService` 管理（`executor_system` /
`router_system`），支持 `{botName}` 占位符，修改后写回数据库。

执行参数位于独立的 `execution` 节点，管理接口为 `GET/POST /admin/api/execution-config`，前端页面为“执行配置”。
首项 `maxToolRounds` 只接受 1～100 的整数；启动时缺失或非法值修复为 8，接口保存非法值返回 HTTP 400。
`replyDelaySeconds` 接受 0～3600 秒的数值（支持小数），启动时缺失或非法值修复为 0，接口保存非法值返回 HTTP 400。旧请求省略该字段时保留现值。
文件写入成功后才更新原子运行时值，写入失败返回 HTTP 500 并保留原配置；保存时保留其他执行字段。
每次回复固定读取一次上限，后台修改不打断正在运行的循环。新增同类执行参数时，在这个节点、接口和页面中扩展，
不用添加到 LLM 采样参数或自定义工具脚本设置里。

**用量与请求稳定性统计**：聊天模型、向量模型与 Router Jev 调用通过 `LlmClient::logUsage` 记录模型与 token 用量（Router Jev 记为 `routerJev`，Router LLM 记为 `routerLlm`，数据库 v27 自动归一化历史角色名），后台「用量统计」页读取 `/admin/api/usage` 展示。同时，`ModelStatsStore` 在 SQLite `llm_request_stats` 表中按 `(role, slot_index)` 记录每次实际发起的底层请求（含每次重试尝试及业务解析结果）成功或失败状态；后台「模型配置」页通过 `GET/DELETE /admin/api/llm-request-stats` 展示各槽位累计与近 24 小时的请求数、失败数及成功率，支持按单槽位或角色手动清空，修改模型参数不清空统计，删除末尾槽位仅在界面隐藏而不删除数据库记录。

### 数据库

SQLite 文件位于 `data/insoulforge.db`（`Database`
单例，以读写锁保护）。存储包括完整消息恢复副本、短期/长期记忆、好感度、提示词、会话配置、管理员、全局 QQ
黑名单和表情。全局运行配置与自定义工具不属于数据库，分别位于同目录的
`config.json` 和 `tools/`。

调试时可用任意 SQLite 客户端查看：

```bash
sqlite3 data/insoulforge.db ".tables"
```

## 开发指南

### 添加 C++ 内置工具

新增后端代码中的数值类型使用 `infrastructure/NumericTypes.hpp` 定义的 `i*`、`u*`、`f32`、`f64`；容器大小和索引使用 `size_t`
。完整规则见 [编码规范](./CODING_STYLE.md#数值类型)。

小型工具可直接按类别编辑 `src/workflow/agent/tools/plugins/ReplyToolsPlugin.cpp` / `InfoToolsPlugin.cpp` /
`ActionToolsPlugin.cpp` 注册（共享的参数 Schema 辅助函数在 `include/workflow/agent/tools/ToolArgument.hpp`）。内置文件由对应的
`builtin.*` 插件加载，因此工具会自动归属到该插件：

```cpp
registry.registerTool(
    {
        .name = "my_tool",
        .description = "工具描述，LLM 据此判断何时调用",
        .parameters = paramsJson,   // JSON Schema 格式
        .handler = [](const json args, ToolCallContext ctx) -> drogon::Task<std::string> {
            co_return "结果";
        },
    }, ToolCategory::ACTION);
```

新增独立能力域时，实现 `ToolPlugin` 并在 `src/workflow/agent/tools/ToolPluginCatalog.cpp` 的实例列表中增加该类；不需要修改
`ToolRuntime`、`AgentSystem` 或 `ExecutorAgent`。插件 ID 应使用稳定、全小写的命名空间形式。插件重载只会先卸载
自己此前的工具，跨插件同名工具会被拒绝：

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
// 将 &weatherTools 加入 plugins 指针列表
```

不要把“工具排在前面”当作调用策略。顺序对部分模型有弱影响，因此系统保证顺序稳定；更有效的做法是按会话能力筛选、合并重叠工具，并在名称、描述和参数
Schema 中写清楚触发条件与边界。需要调整同类别展示位置时才设置 `Tool::promptOrder`，数值越小越靠前。

### 添加自定义工具（Lua）

管理后台填写名称、描述、JSON Schema 和 Lua 脚本，定义 `run(args, ctx)` 返回工具结果字符串。脚本可调用
`bot.send_message(text)`、`bot.start_task(description, payload)`、异步 `http.request(options)`，以及 JSON 编解码和 URL 编码接口；后台任务另定义 `background(payload, ctx)`。
详情和返回结构见 [TOOLS.md](./TOOLS.md)。测试接口模拟宿主操作，保存前校验脚本；新脚本无需重新编译或重启程序。

### 添加管理 API

1. 在 `include/admin/http/AdminController.hpp` 中声明路由与 handler
2. 在 `src/admin/http/AdminController.cpp` 中实现（协程写法 `Task<HttpResponsePtr>` + `co_return`）
3. 数据访问统一通过 `Database` 单例

现有路由以 `/admin/api/` 为前缀（聊天记录、LLM 配置、提示词、表情、群、管理员、黑名单、自定义工具、记忆、QQ 配置、用量统计），新路由建议沿用该前缀。

### 管理后台认证

程序启动时由 `AdminAccessToken` 使用安全随机数生成当前进程有效的访问令牌，并为当前进程网络命名空间中全部启用的 IPv4
地址输出自动登录链接。令牌放在 URL 片段 `#token=...`
中，浏览器不会把它发送到服务端；前端验证后会立即清除片段。令牌不写入配置文件、数据库或浏览器存储；重启后旧令牌和登录会话都会失效。Docker
默认桥接网络无法枚举宿主机 LAN IP，需将链接中的容器地址替换为宿主机局域网地址。

- `POST /admin/api/auth/login`：提交 `{"token":"..."}`，验证成功后写入 `HttpOnly`、`SameSite=Strict` 会话 Cookie。
- `POST /admin/api/auth/logout`：清除当前会话 Cookie。
- `GET /admin/api/auth/status`：返回当前请求是否已认证。
- 仅登录和认证状态接口公开；其他 `/admin/api/*` 请求（包括退出登录）、`/admin/ws` 和 `/admin/logs/ws` 均由服务端鉴权，未经认证返回 `401`。

启动入口注册 `AdminAccessToken::checkRequestAccess` 为 Drogon 路由前回调；路径判断、公开接口放行和未授权响应统一由访问控制模块处理。

新增后台接口时无需在 Controller 中重复校验 Cookie，但必须使用受保护的 `/admin/api/` 路径。若确实需要公开接口，应在
`AdminAccessToken::checkRequestAccess` 的认证白名单中显式声明，并审查其是否会泄露配置或运行数据。

### 管理表单与标识符

前端表单交互遵循 [UI／UX 规范](UI_UX_GUIDELINES.md)。立即保存的启用状态使用开关；随表单提交的布尔选项使用复选框，并说明保存后生效。表单通过字段级校验展示错误、关联说明并聚焦首个错误字段；数值范围与联动约束应在发起请求前检查。

共享 `SlidingTabs` 通过 `idPrefix` 和 `panel` 插槽建立标签与内容面板的可访问性关联。方向键、Home、End 只移动焦点，Enter／空格确认切换；涉及未保存内容的页面继续在 `update:modelValue` 处理函数中确认后更新选中值。会话类型选择采用原生 radio 分段控件。

工具配置中的新增／编辑使用页面视图，返回时保留列表筛选并恢复入口焦点。保存失败保留草稿；保存或测试执行中阻止离开与重复请求，成功后返回自定义工具列表并刷新数据。

用户身份在业务代码中使用 `UserId` 强类型，内部保存字符串，不做数字规范化。通过 `toString()` 获取原值，通过 `toU64()` 显式尝试数字转换（返回 `std::expected`）；字符串与整数构造均为显式，空字符串、内嵌空字符和负整数构造会被拒绝。缺失身份使用 `std::optional<UserId>`，不要用 `0` 替代。管理员、黑名单、人物记忆、好感度和外号均按字符串身份读写，`00123` 与 `123` 不同；前端不得用 `Number` 或 `BigInt` 解析用户身份。URL 路径中的身份使用 `encodeURIComponent` 编码。

会话身份使用公共基础模块中的 `SessionId`，由明确的群聊/私聊类型和字符串目标组成。通过 `SessionId::group("42")`、`SessionId::privateChat(UserId{"some-user"})` 构造，`toString()` 分别得到 `group:42`、`private:some-user`；`parse()` 返回 `std::expected`。目标保留原值与前导零，特殊字节使用规范的大写百分号编码（例如目标 `a:b/%` 编码为 `group:a%3Ab%2F%25`），不接受整数构造或旧最高位编码。

会话列表返回 `sessionId`、`sessionType`、字符串 `targetId`、`sessionName` 和设置/统计字段，删除 `groupIdStr`；现有 HTTP 路径保持不变，路径参数传完整编码键，并用 `encodeURIComponent` 再编码路径段。新增会话仍以 `sessionType` 和原始字符串 `groupId`/`userId` 指定目标。WebSocket 的消息、计数和订阅均使用 `sessionId`。日志和请求调试同样使用字符串 `sessionId`，全局记录为 `null`；日志文件中全局会话写为 `-`，仅历史日志读取器识别旧数字格式。模型上下文的 `group_id`、`user_id` 保持原始目标字符串，不带会话前缀。

OneBot 11 的数字要求仅保留在协议适配层，目标无法转换时不发起请求。既有连接配置 `selfQQNumber` 仍为数字配置（HTTP 接口以字符串传输，`0` 表示未配置），消息 ID 本次保持原有表示。内部存储、共享和定时任务支持非数字会话目标；这不代表已经实现 OneBot 12 或其它平台的收发适配。

### 添加前端页面

1. 在 `frontend/src/features/<功能模块>/` 新建页面；仅通用 UI 组件放在 `frontend/src/components/`
2. 在对应的桌面或手机页面入口注册导航
3. API 请求路径以 `/admin/api` 开头（dev 模式自动代理到后端）

### 修改数据库表结构

数据库初始化由 `Database::initialize()` 调用 `SchemaMigrator` 完成。修改表结构时，除了更新建表语句，还必须在
`SchemaMigrator` 中加入带版本号的增量迁移；迁移应能安全处理已存在的表、列和数据，不能只依赖新数据库的建表结果。

最低可升级数据库版本为 `kMinimumSupportedVersion=24`，对应 v1.7.0 正式版。仅保留 `24 → 25` 及后续迁移；
更旧数据库必须先用已发布的 v1.7.2 等中转版本完成升级。空库直接使用 `currentTables`、`indexes` 创建当前结构，
不调用历史迁移。v25 的一次性数据转换集中于 `storage/migrations/V25.cpp`：统一用户身份、消息段和图片资产、会话待整理条目，
删除已无业务读写的 `llm_config` 和 `settings` 表；五张用户相关表的 `user_id` 从 `INTEGER` 转为 `TEXT`；通用会话表的 `group_id` 改为带类型文本 `session_id`，人物条目的 `source_session` 同步改为文本，定时任务合并类型与目标为 `session_id`。原始记录的结构化会话字段、`system` 和可确认的 `self` 身份同步转换，正文、自定义工具参数、时间、索引、触发器和自增水位保留。所有已开发但未发布的转换统一为 `v24 → v25`，中间版本不作为兼容边界。建库和整次升级均在事务中完成；版本过旧或过新时在写入前拒绝启动。
数据格式无法转换时报告记录或会话 ID 并回滚，修复原数据后可重新启动重试。
同为 v24 的数据库可能因安装历史而保留外键：重建会话表时必须同步替换本表及引用目标的列名。
若存在旧 `memory_items` 表，也保留其数据、索引及外键并转换会话键；不为新安装创建该旧表。
迁移测试须覆盖带外键和不带外键的历史结构，不能仅从当前建表语句反推旧库。
迁移数组从最低支持版本开始编号，并通过静态断言检查是否覆盖到 `kLatestVersion`。

业务写入及数据库迁移统一使用 `storage/Transaction.hpp` 管理事务：构造时执行 `BEGIN IMMEDIATE`，
成功时显式 `commit()`，未结束的事务在析构时尝试回滚；需要报告回滚错误的提前返回使用 `rollback()`。
事务类不管理连接和互斥锁，也不支持嵌套，调用方必须先加锁，并确保连接及锁覆盖事务生命周期。
记忆维护批量写入在每批内复用预编译语句，每次执行后 `reset()` 清除绑定；没有对应数据时不准备语句，
好感度开关仍在逐条执行时检查。

## 调试

后台“请求调试”在 HTTP 请求发出时登记记录，按发送顺序倒序排列。列表和下载接口的 `pending: true` 表示进行中，此时可查看请求体和已用时间。页面以服务端返回的 `elapsedMs` 为起点，在连接正常且开启自动刷新时每 100 毫秒更新本地显示，无需额外请求。结束后以 `durationMs` 为准。请求结束后按原 ID 更新，`pending: false` 且 `status: 0` 表示未收到响应。清空或淘汰的记录不会因响应迟到而恢复。后台 WebSocket 广播 `http_traces_changed` 通知，不携带报文。开启自动刷新时，页面收到通知后重新获取列表。通知触发的刷新间隔至少为 300 毫秒，加载期间收到的通知合并为一次后续刷新。列表加载失败后暂停本地计时，保留上次的记录，按 1、2、4、8、10 秒的间隔重试，后续间隔保持 10 秒。成功后停止重试，重新连接时立即同步。

后台“请求调试”按单次 HTTP 请求记录耗时，覆盖 `HttpUtil::send` 和 MCP。普通 HTTP 和 MCP 请求准备完成后，在调用 `sendRequestCoro` 前登记记录，进行中和最终耗时共用登记时的单调时钟起点，到收到完整响应或发生异常为止，包含超时等待，不含重试间隔。语音模型测试从调用 `uploadWav` 前登记记录开始计时，包含上传客户端和表单的准备时间。列表自动切换毫秒和秒，详情和下载记录保留整数毫秒。已结束记录的 `durationMs` 为 `null` 时表示未计时（如 Activity WebSocket 记录或创建客户端失败），界面不显示耗时。

- **存储占用**：首页通过 `/admin/api/system-info` 每分钟统计数据库主文件及 `-wal`、`-shm` 的合计大小，以及 `logs` 目录（含子目录和历史日志）的文件总大小。统计不跟随符号链接；缺失文件计为零，读取失败返回 `null` 并显示无法获取。单位为字节，界面统一按 MiB（1,048,576 字节）展示。
- **进程内存**：首页显示 RSS、启动以来峰值和线程数，以及最近 24 小时的 RSS 曲线。
  `ProcessMetrics` 使用 Drogon 定时器每 60 秒采样，启动时立即采样，不依赖是否打开后台；
  Linux 读取 `/proc/self/status`，macOS 使用 Mach 与 `getrusage`，不启动外部命令或新增采样线程。
  采样保存在最多 1440 点的固定容量环形缓冲区，重启清空，不写数据库。
  管理接口 `GET /admin/api/process-metrics` 返回 `sampleIntervalSeconds`、`latest` 和 `history`；
  每个点包含 Unix 毫秒 `timestamp`、字节数 `rssBytes`、`peakRssBytes` 以及 `threads`。
  顶部当前值通过 `GET /admin/api/process-metrics/current` 每 5 秒实时读取，只返回一个采样对象，
  不写入历史缓冲区；历史接口每分钟刷新。离开首页后停止前端轮询，后端分钟采样继续。
  无法采集的字段为 `null`，曲线不将缺失值画为零。RSS 包含共享映射，不代表独占内存或泄漏；
  分钟采样可能遗漏短暂峰值，峰值字段是进程启动以来的峰值，不是滚动 24 小时峰值。
  曲线横轴按已有历史自适应，最长显示 24 小时；只有一个采样时居中显示，不补造历史点。
- **日志**：业务代码只能调用 `Logger`，每条记录显式传入 `sessionId`、来源字符串和内容：
  `Logger::info(sessionId, "Executor", content)`。全局日志的 `sessionId` 为 `null`，文件中写为 `-`。日志系统统一生成
  `[level][session_id][source][content]`，并同时输出到控制台、`logs/bot.log`、`LogBuffer` 和后台日志 WebSocket。
  `LogBuffer` 启动时从滚动文件恢复最近 5000 条；旧格式日志以 `Legacy` 来源保留可查看性。排查消息流水线问题时优先按会话和
  `Router`、`Executor` 来源筛选。
- **协程**：所有异步 I/O 使用 `drogon::Task<T>` / `co_await`，注意 `co_await` 后对象生命周期（捕获 `shared_ptr` 而非裸指针）
- **会话并发**：`EventWorkflow` 为每个会话分别维护消息预处理队列、处理队列和 `MessageList`。不要在外部直接并发修改
  `MessageList`，也不要跨 `co_await` 持有其内部或工作流内部锁。
- **前端**：`npm run dev` + 浏览器 DevTools；后端日志会打印收到的 OneBot 原始 JSON

## 代码规范

完整规范见 [CODING_STYLE.md](./CODING_STYLE.md)，要点：

- 头文件 `.hpp`、源文件 `.cpp`、类 PascalCase、方法 camelCase、成员 `m_` 前缀、静态 `s_` 前缀
- 包含顺序：标准库 → 第三方 → 项目头文件
- 格式化使用 `.clang-format`（LLVM 风格，4 空格缩进，120 列），提交前建议运行 clang-format 与 clang-tidy
- 单例统一 `static ClassName& instance()` + 私有构造

用户身份统一使用 `user_id`，模型上下文与工具参数保持一致，不另作字段名缩写：聊天记录的 `sender`、提及/拍一拍的 `target`、成员事件的 `operator`、人物记忆、会话外号、管理员及黑名单接口和内置工具均遵循这一命名。真实用户使用原始字符串；机器人自身在发送者、提及/拍一拍目标和成员事件操作者位置均使用 `"self"`。实时事件优先按上报的 `self_id` 转换，缺失时使用配置中的机器人账号，两者均不可用时保留原值。Router、命令解析和回复期间的排队判断直接识别 `self`。数据库 v25 自动重命名身份列，并转换历史聊天记录与会话外号，保留原始正文和自定义工具参数。此次迁移同时将用户身份列改为文本，业务层不再要求数字身份。OneBot 原始 CQ 码的 `qq` 参数与既有连接配置键（如 `selfQQNumber`）保持兼容。

定时任务和异步任务通过 `enqueueSystemMessage` 直接构造内部消息，不伪造 OneBot 事件；系统发送者使用 `"system"`，不再占用数字用户 ID。数据库 v25 转换历史系统发送者，并仅按记录自身的 `self_id` 或助手真实发送者身份转换历史 `self` 引用；缺少依据时保留原值，不用当前账号猜测历史身份，不改正文、工具参数或会话目标。工作流和工具中存在真实会话时必须使用 `SessionId`；只有全局日志、网络请求归属和后台工具测试等允许缺省的边界使用 `std::optional<SessionId>`。

`at_user(user_id="self")` 返回内部 CQ 提及，发送时由 OneBot 适配层还原配置中的真实账号；账号未配置时返回发送失败并保留失败记录，不发送无效请求。返回的助手记录仍使用 `self`。禁言、拉黑、私聊目标等工具继续拒绝 `self`；配置、原始协议数据和会话目标保持真实 ID，正文与工具原始参数不做全局替换。

### 图片缓存类

`infrastructure/image/Image.hpp` 统一负责格式检测、SHA-256、Base64 和图片缓存，已接入接收图片、视觉问答、参考图与生图发送流程。
`fromUrl` 异步下载 HTTP/HTTPS 图片，`fromBase64` 接收标准 Base64、`base64://` 或图片 Data URL，
`fromBytes` 接收原始字节；成功时返回 `std::expected<Image, std::string>`。
支持 PNG、JPEG、WebP、GIF，原始数据最多 24 MiB；下载响应接收完成后校验大小，下载超时为 30 秒，不跟随重定向。

图片保存在工作目录的 `cache/images/`，不放入 `data`、不挂载持久卷。
`id()` 返回短 ID（`img_` 加 8 位十六进制），`contentHash()` 返回完整 SHA-256；相同图片复用同一个文件与 ID。
短 ID 冲突时选择其他候选值，映射通过原子替换保存在 `cache/images/ids`，重启后仍有效，缓存淘汰时删除对应映射。
文件仍以完整哈希命名；`find(id)` 与 `load(id)` 同时兼容短 ID 和旧完整哈希 ID。图片描述数据库继续使用完整 SHA-256。
`path()` 返回绝对文件位置，`bytes()`、`base64()`、`dataUrl()` 按需读取及编码。
读取会刷新使用时间；对象析构不删除图片。默认保留三天，容量上限 1 GiB，启动时、每小时及写入时清理；容量超限按最久未用优先淘汰。
活动句柄（含后台任务参考图和待交付生图）受保护，保护中的文件可能暂时使容量超限，下次清理继续回收。
容器重建或缓存清理后，读取旧 ID 返回错误；该类不保存来源地址，也不会自动重新下载。
角色形象图的持久存储保持独立，不由缓存清理。后台读取接口在文件不存在时返回 HTTP 404，文件不可读或内容无效时返回 HTTP 500 和错误说明。

接收图片即保存 `assets.images[].image_id`，不依赖识别成功；模型投影包含 ID。生成图片记录保留 ID 与描述，不保存传输 Base64。
`ask_images.images` 与 `generate_image.reference_images` 支持 ID 字符串或 `{image_id}`；ID 必须属于本次冻结的可见会话快照，不能凭全局缓存或其他会话访问。
旧 `{message_id, image_index}` 引用继续按当前会话读取，优先使用缓存 ID，缓存缺失时回退原图 URL。显式过期 ID 返回错误并要求重发。
角色形象图仍独立存放在 `data/character-image`，不进入图片缓存；收藏表情和 QQ 空间 URL 发送方式保持原有逻辑。

本地 Token 估算：包含 `infrastructure/tokenizer/TokenCounter.hpp`，调用
`insoulforge::countTokens(text)`，返回 `std::expected<u32, std::string>`。
仅使用 Qwen2 词表，空文本返回 0；不含聊天模板、图片和工具协议开销，不保证与其他模型一致。
启动时调用 `initializeTokenCounter("resources/tokenizers")` 加载 `resources/tokenizers/ggml-vocab-qwen2.gguf`；
加载结果（包括错误）缓存至进程退出，后续计数支持并发、复用同一词表；未初始化时计数返回错误，不隐式加载。
资源在构建时从固定 llama.cpp 版本复制，运行时离线，无需模型权重；再分发时保留 Qwen 资源适用许可。

Executor System 由 `ExecutorSystemPrompt` 单例按六部分构建并缓存，工具定义由 `ToolRegistry` 独立统计。
提示词写入应通过 `PromptService::setPrompt`，以同步失效缓存；`PromptStore` 仅负责数据库操作。
公共统计使用 `buildPublicSnapshot`，不需要虚拟会话；实际会话使用 `buildSnapshot`。
`/admin/api/system-tokens` 返回分项估算及默认工具定义占用，不返回提示词原文。
分项 Token 为Qwen2 词表计数，合计为分项相加，不等同于服务端实际用量。

### 人物记忆 Token 估算

`person_memories.estimated_tokens` 保存实际加入 Executor 上下文的人物 JSON 的Qwen2 词表 Token 数，包含 `person_memory_entries` 中的待整理内容、来源和时间。统计字段本身不发送给模型。v26 迁移为已有档案初始化为 0，不补算；自动追加、编辑和整理导致上下文内容变化时在写入事务内更新。0 也可能表示尚未计算或计算失败。

### 人物记忆超限压缩

每日人物整理完成后，按 `person_memories.estimated_tokens` 筛选超限人物（包括当天无新条目的人），使用 Memory 模型和独立压缩提示词逐人压缩。记忆配置 `personCompressionTriggerTokens` 默认为 0（关闭），`personCompressionTargetTokens` 默认为 1500；启用时目标必须大于 0 且小于触发值。只在统计值严格超过触发值时请求，不补算历史的 0。

压缩前若有待整理条目，先正常整理并重新检查 Token；当天整理失败的人跳过。目标与当前 Token 的比值作为保留篇幅百分比发送给模型。压缩只替换三个已整理分类，保留请求期间新增的待整理条目；分类被修改时丢弃结果。复用原统计更新逻辑，Token 未减少或计算失败则回滚，有减少但未达到目标仍保存。无效或全空输出、请求失败均保留原内容，每人每轮最多尝试一次，次日再判断。两个阶段结束后标记当天完成；手动立即整理不触发压缩。

人物详情的“直接压缩”调用 `POST /admin/api/people/{user_id}/compress`，与每日任务共用维护互斥和压缩流程。有待整理条目先整理，失败跳过；忽略触发阈值（关闭自动压缩时也可使用），沿用配置目标，比值最多为 100%，统计为 0 时也按 100%。目标必须大于 0。结果未减少时返回成功提示但不保存，不改变每日完成标记。

`send_message_and_finish` 成功后通过 `ReplyDecision.messageSent` 标记已送达，工具历史随已发送助手消息保存；Executor 自行收尾，成功发送后不追加静默结束记录；未发送的结束决策和可记录的失败由 Executor 写入执行记录，工作流仅等待执行完成。发送失败不设置该标记，仍由模型决定后续处理；`finish_turn` 保持未回复语义。

### OneBot 实现切换与收藏操作快照

`qq.oneBotImplementation` 为 `napcat`（默认）或 `snowluma`，与 HTTP、正向及反向 WebSocket 传输方式独立。
旧文件补 NapCat；旧客户端省略字段保留当前实现，非法值拒绝保存。后台选择不改变连接地址、Token 或账号。
配置仅在持久化成功后应用。实现或账号变化触发 WebSocket 重连；名称与私聊默认开关变化不重连。
实现、传输、任一地址、Token 或账号改变时收藏缓存失效。

`Config::oneBotSnapshot()` 在配置锁内复制操作需要的配置及 revision，快照含凭据，不得输出日志。
收藏查询、下载、添加、保存后命名及按名称查找后的删除／改名／发送沿调用链按值持有同一快照。
后续请求发现配置已切换时拒绝继续；HTTP 请求使用快照地址与 Token，WebSocket 在发送锁内核对实际连接绑定的配置，
避免旧标识发送到新服务。已发出的请求可能仍在旧服务生效，失败后应刷新核对，不自动重试。
缓存同时按配置快照、失效代次和查询序号校验，迟到的旧服务响应不得覆盖当前列表或系统表情名称。

接口映射及核对版本见[工具参考](TOOLS.md#表情包)。不新增数据库结构、模型工具或独立后台接口；
商城字段完整时保留原生发送，只有 URL 时按图片发送，不维护消息采集或商城字段匹配库。

新私聊默认启用由「执行配置」页面管理；执行配置 GET／POST 包含 `defaultPrivateEnabled`，仍兼容存储于 `qq.defaultPrivateEnabled`。保存时与执行参数原子写入，失败不应用运行时值；旧执行配置请求省略该字段时保留现值。

## 独立手机 UI（分批迁移中）

`src/mobile/` 维护手机框架、登录和独立展示组件，760px 为入口切换边界。底部导航为首页、会话、人物、设置；手机路由使用 `#mobile/`，不与一次性 `#token` 登录入口混用。存在未保存修改或提交时延迟跨断点切换。

第一批已拆分日志与人物：业务逻辑分别由 `useLogs`、`usePeople` 共享，视图互斥挂载；手机切换页面销毁连接与轮询，列表偏好通过手机框架提供的内存缓存恢复，不存储凭据。其余功能目前通过手机目录过渡接入原组件，尚未完成独立手机视图，不应视为全部迁移完成。

验收第一批后继续迁移日常管理、配置编辑、统计与调试页面。每批运行构建、相关测试及手机视口交互检查；iOS Safari、Android Chrome 真机与软键盘需另行验证。

手机迁移进度补充：会话主列表、设置详情和聊天记录已新增独立展示组件，继续共用 GroupManager 的操作与请求。会话外号、摘要、长期记忆、任务及附加提示词当前仍共用原对话框，尚待迁移为手机子页面；首页、其他配置与统计页面也尚未完成独立展示，不能将目录接入计为手机设计完成。

手机首页现已使用独立 MobileDashboard 视图，复用原 Dashboard 的状态与加载逻辑；关键状态和指标优先展示，原监控、模型、资源及用量明细折叠保留。

### 手机、桌面与共享层边界

- `src/desktop/` 管理桌面外壳、登录及页面装配；现有 `src/features/` 的页面继续作为桌面功能视图。
- `src/mobile/` 管理手机外壳、登录、页面装配和独立展示；首页、会话、人物、日志的页面入口位于 `mobile/pages/`，不再通过桌面组件的 `mobile` 参数切换。
- `src/shared/useAdminApp.ts` 管理共用认证、主题、连接和离开保护；`src/shared/features/` 管理两端共用的业务控制器，不导入 Vue 页面；共用的会话对话框单独放在 `src/shared/components/`。
- `src/App.vue` 仅装配界面入口和公共通知、退出确认，不再维护两端页面清单。每个入口只初始化当前页面的一份业务控制器。
- 尚未重写的页面集中记录在 `src/mobile/transitionalPages.ts`，明确作为兼容入口保留，不计为独立手机视图；后续逐项替换，不在已拆分桌面视图中重新添加手机分支。旧 `usePeople`、`useLogs` 路径仅保留重导出以兼容现有引用。

运行 `frontend/tests/uiBoundaries.test.mjs` 检查依赖边界，避免手机 UI 再被导入桌面页面或业务控制器。

## 文档维护规范

### 目录与职责

默认英文首页为 `README.md`，简体中文首页为 `README.zh-CN.md`。两份首页介绍项目、核心特性和快速开始步骤，并提供文档导航。核心特性或文档目录变化时，同步更新两份首页。

| 改动内容 | 维护位置 |
| --- | --- |
| 日常操作、角色、会话管理和群聊命令 | [使用指南](USAGE.md) |
| 配置项、默认值及生效范围 | [配置参考](CONFIGURATION.md) |
| 部署、更新、迁移和备份 | [部署教程](DEPLOYMENT.md) |
| 工具、MCP 或 Activity 契约 | [工具参考](TOOLS.md)、[MCP 客户端](MCP.md)、[Activity 开发指南](ACTIVITIES.md) |
| 架构、工作流程和实现细节 | 本文 |
| 贡献流程 | [贡献指南](../../CONTRIBUTING.zh-CN.md) |

详细说明只在对应文档中维护，其他位置用链接引用。

### 双语同步

- 以简体中文为维护源。英文文档放在 `docs/en/`，简体中文文档放在 `docs/zh-CN/`，两边的相对目录结构和文件名保持一致。根目录的贡献指南分别为 `CONTRIBUTING.md` 和 `CONTRIBUTING.zh-CN.md`。
- 新增、修改、重命名或删除文档时，在同一次改动中同步两种语言。表达可按语言习惯调整，技术含义、配置字段、API、命令、枚举值和代码标识符保持一致。必要时在英文说明中标注后台的中文界面名称。
- 仅两份 README 提供语言切换。子文档使用相对链接，始终跳转到当前语言的文档和首页。修改标题、文件名或目录结构后，检查两个版本的链接、章节锚点和资源路径。
- 演示动画共用 [HTML 模板](../demo/index.html) 和[渲染脚本](../demo/render.cjs)。准备好 Node.js、可由脚本加载的 `playwright-core`、Chrome、支持中文的字体和 libwebp 的 `img2webp` 后，在仓库根目录执行 `node docs/demo/render.cjs`，生成 `docs/assets/demo.webp` 和 `docs/assets/demo.zh-CN.webp`。检查两版的换行、时序和循环播放。
