# InSoulForge 部署教程（Docker Compose）

本文是项目部署、迁移、备份和更新的统一教程，全部使用 Docker Compose，不需要安装编译器、Node.js，也不使用 `.env` 文件。本地源码构建与调试见[开发文档](DEVELOPMENT.md)。

InSoulForge 负责对话与管理后台，需配合合法合规的 OneBot 实现收发消息。本文以 NapCat 为例，请自行确认所选实现的合法合规性。NapCat 镜像与初始化参数参照 [NapCat-Docker 官方说明](https://github.com/NapNeko/NapCat-Docker)。

## 部署配置选择

| 场景 | 使用的配置 | 后续步骤 |
| --- | --- | --- |
| 首次部署，同时启动 InSoulForge 与 NapCat（本文默认） | 第 2 节的「联合部署配置」 | 按全文操作，两个服务通过 Compose 默认网络互通 |
| 已有 OneBot 服务，只启动 InSoulForge | 第 2 节的「单服务配置」 | 跳过 NapCat 专属步骤，连接现有服务，见第 6 节 |

两份配置选择一份，保存到部署目录并统一命名为 `compose.yaml`。不要同时启动两份 InSoulForge。全文默认联合部署；单服务部署时不要执行针对 `napcat` 服务的命令。

## 1. 准备环境

准备：

- 一台能够运行 Docker 的 Linux 服务器。
- Docker Engine 和 Docker Compose 插件。
- 用于登录 NapCat 的 QQ 账号，或一个已可用的 OneBot 服务。
- 模型服务的 API Key、接口地址和模型名称。

尚未安装 Docker 时，按照 [Docker 官方 Ubuntu 安装说明](https://docs.docker.com/engine/install/ubuntu/)安装 Docker Engine 和 Compose 插件。其他发行版使用对应的官方安装说明。

检查环境：

```bash
sudo docker version
sudo docker compose version
```

第一条应同时显示 Docker Client 和 Server，第二条应输出 Compose 版本。

下文命令在服务器执行。示例使用 `sudo`，已经使用 root 登录时可以省略。

## 2. 准备 Compose 和数据目录

联合部署时创建以下目录；单服务部署只需创建 `/opt/insoulforge/data`：

```bash
sudo mkdir -p \
  /opt/insoulforge/data \
  /opt/napcat/qq \
  /opt/napcat/config \
  /opt/napcat/plugins
```

进入部署目录并创建配置文件：

```bash
cd /opt/insoulforge
sudo nano compose.yaml
```

从下面两段配置中选择一段，完整复制到文件中，保存后退出。不要将两段配置拼接。后续 `docker compose` 命令都在 `/opt/insoulforge` 目录执行。

### 联合部署配置

首次部署使用此配置，同时启动 InSoulForge 和 NapCat。首次启动前，将 `WEBUI_TOKEN` 的占位内容替换为自己的管理后台令牌。

```yaml
services:
  napcat:
    image: mlikiowa/napcat-docker:latest
    container_name: napcat
    restart: unless-stopped
    environment:
      TZ: Asia/Shanghai
      MODE: ws
      WEBUI_TOKEN: "replace-with-your-own-token"
    ports:
      - "0.0.0.0:6099:6099"
    volumes:
      - /opt/napcat/qq:/app/.config/QQ
      - /opt/napcat/config:/app/napcat/config
      - /opt/napcat/plugins:/app/napcat/plugins
    logging:
      driver: json-file
      options:
        max-size: "10m"
        max-file: "3"

  insoulforge:
    image: dreamdonghao/insoulforge:latest
    container_name: insoulforge
    restart: unless-stopped
    stop_grace_period: 60s
    depends_on:
      - napcat
    environment:
      TZ: Asia/Shanghai
    ports:
      - "0.0.0.0:7778:7778"
    volumes:
      - /opt/insoulforge/data:/app/data
    logging:
      driver: json-file
      options:
        max-size: "10m"
        max-file: "3"
```

### 单服务配置

已有可用的 OneBot 服务时使用此配置，只启动 InSoulForge，连接地址按第 6 节设置。

```yaml
services:
  insoulforge:
    image: dreamdonghao/insoulforge:latest
    container_name: insoulforge
    restart: unless-stopped
    stop_grace_period: 60s
    environment:
      TZ: Asia/Shanghai
    ports:
      - "0.0.0.0:7778:7778"
    volumes:
      - /opt/insoulforge/data:/app/data
    logging:
      driver: json-file
      options:
        max-size: "10m"
        max-file: "3"
```

### 数据目录

| 宿主机目录 | 容器内目录 | 用途 |
| --- | --- | --- |
| `/opt/insoulforge/data` | `/app/data` | InSoulForge 配置、数据库及相关数据 |
| `/opt/napcat/qq` | `/app/.config/QQ` | QQ 登录数据 |
| `/opt/napcat/config` | `/app/napcat/config` | NapCat 配置 |
| `/opt/napcat/plugins` | `/app/napcat/plugins` | NapCat 插件 |

这些是绝对路径，不受执行命令的位置影响。不要把整个 `/app` 挂载到宿主机，否则会遮住镜像自带的程序和前端文件。

已有部署迁移时，先核对原数据目录，再调整挂载路径。换成空目录不会迁移旧数据，而是创建一份新配置。

### 修改部署参数

编辑 Compose：

```bash
sudo nano compose.yaml
```

当前配置：

- InSoulForge 镜像：`dreamdonghao/insoulforge:latest`。
- NapCat 镜像：`mlikiowa/napcat-docker:latest`。
- 容器名：`insoulforge`、`napcat`。
- 时区：`Asia/Shanghai`。
- 两个服务均使用 `restart: unless-stopped`。
- InSoulForge 停止时最多等待 60 秒，供程序保存消息并关闭数据库。
- Docker 标准输出日志按每个文件 10 MiB、最多 3 个文件轮转。

联合部署时，请在首次启动前将 `napcat.environment.WEBUI_TOKEN` 改为自己生成的管理后台令牌。它不是 OneBot Access Token。只部署 InSoulForge 时没有此配置项。

InSoulForge 镜像支持 amd64 / arm64。使用预发布版或固定版本时，将 `insoulforge.image` 改为对应的版本标签。也可以使用官方 GHCR 镜像的同名标签：

```text
ghcr.io/dreamdonghao/insoulforge:latest
```

启动和更新都以 Compose 中的 `image` 为准。

### 端口

| 宿主机映射 | 用途 |
| --- | --- |
| `0.0.0.0:7778:7778` | InSoulForge 管理后台 |
| `0.0.0.0:6099:6099` | NapCat 管理后台 |

`0.0.0.0` 表示绑定宿主机所有 IPv4 接口。浏览器访问时使用服务器实际 IP，不使用 `0.0.0.0`。

如果只通过服务器本机反向代理或 SSH 转发访问，可以将绑定地址改为 `127.0.0.1`。

联合部署时，OneBot 的 `3001` 端口只供 Compose 网络内的服务通信，不需要映射到宿主机，也不需要手动创建网络。单服务配置仅映射 `7778`，现有 OneBot 服务需能从 InSoulForge 容器访问。

### 从已有容器迁移

如果此前使用单容器命令或其他 Compose 项目部署，先完成以下操作，再启动本教程的 Compose：

1. 记录旧容器的数据挂载、镜像版本、端口、环境变量和网络设置，将新 Compose 调整为相同的数据路径及所需参数。
2. 停止旧服务后备份完整数据目录；已有 Compose 部署可按第 9 节操作。
3. 移除即将由新 Compose 接管的旧容器，释放 `insoulforge`、`napcat` 容器名及端口；保留宿主机数据和所需数据卷。已有 OneBot 服务若继续独立运行，使用单服务配置，不要移除该服务。
4. 按下一节启动 Compose，检查后台中的原配置和会话是否保留。联合部署后将 OneBot 地址调整为第 6 节的服务名地址。

不要同时运行两份 InSoulForge 读取同一个数据库。迁移后，日常操作和更新统一通过新部署目录中的 Compose 执行。

## 3. 启动服务

先检查配置：

```bash
sudo docker compose config --quiet
```

无错误后拉取镜像并启动：

```bash
sudo docker compose pull
sudo docker compose up -d
```

查看状态：

```bash
sudo docker compose ps
```

查看启动日志：

```bash
sudo docker compose logs --tail=100 napcat
sudo docker compose logs --tail=100 insoulforge
```

Compose 中固定了容器名。如果提示名称已被占用，先确认是否已有旧部署，核对并备份数据后再迁移，不要重复启动两份服务读取同一个数据库。

`depends_on` 只保证启动顺序，不保证 QQ 已登录或 OneBot 已就绪。完成后续配置前，InSoulForge 出现连接失败和自动重连日志是正常现象。

## 4. 登录 NapCat（仅联合部署）

在浏览器中打开：

```text
http://服务器IP:6099/webui
```

使用 Compose 中的 `WEBUI_TOKEN` 登录，再用机器人账号的手机 QQ 扫码并确认。

如果二维码过期，在页面刷新二维码后重新扫码。

`MODE=ws` 和 `WEBUI_TOKEN` 只初始化尚不存在的配置。已有配置不会因为修改环境变量而自动覆盖，应通过 NapCat 后台修改。

## 5. 登录 InSoulForge

首次启动会在数据目录创建：

```text
/opt/insoulforge/data/config.json
/opt/insoulforge/data/insoulforge.db
```

从日志获取管理后台令牌：

```bash
sudo docker compose logs --tail=100 insoulforge
```

在浏览器中打开：

```text
http://服务器IP:7778/index.html
```

输入日志中的后台访问令牌。

也可以使用日志输出的自动登录链接，将其中的主机地址替换成服务器实际 IP，并保留端口、路径和 `#token=...` 部分。

```text
http://服务器IP:7778/index.html#token=<日志中的令牌>
```

自动登录令牌通过 URL 片段传入页面，验证后从地址栏清除。令牌仅保存在运行中的进程内，不写入配置文件或数据库。InSoulForge 每次启动会重新生成后台令牌，并使已有登录会话失效，重启后需要从新的启动日志获取令牌。

## 6. 配置 OneBot 连接

### 联合部署：NapCat 端

进入「网络配置」，确认启用一个正向 WebSocket 服务端：

| 设置 | 值 |
| --- | --- |
| 类型 | WebSocket 服务端 |
| 监听地址 | `0.0.0.0` |
| 端口 | `3001` |
| Token | 自行设置一个非空令牌 |

这里的 Token 与 NapCat WebUI 令牌分开设置。

### 联合部署：InSoulForge 端

进入「OneBot 配置」：

| 设置 | 值 |
| --- | --- |
| 机器人 QQ 号 | NapCat 实际登录的 QQ 号 |
| Bot 名称 | 机器人使用的名称 |
| 连接方式 | WebSocket |
| WebSocket 服务地址 | `ws://napcat:3001` |
| Access Token | 与 NapCat WebSocket 服务端的 Token 相同 |

保存后，在首页检查 OneBot 连接状态。

`napcat` 是 Compose 服务名。不要填写 `127.0.0.1`，因为它在 InSoulForge 容器中指向 InSoulForge 自身。

这里使用正向 WebSocket，不需要配置 HTTP 上报或反向 WebSocket。

WebSocket 连接失败后 InSoulForge 每 3 秒重试，首次离线立即警告，持续失败每 5 分钟汇总一次，恢复后重置统计。NapCat 未启动时也保持此重连频率。

### 公网主程序与本地 NapCat：反向 WebSocket

当 InSoulForge 在公网服务器、NapCat 在本地或另一台机器时，在后台 OneBot 配置选择「反向 WebSocket」，填写机器人用户 ID 和非空 Access Token 后保存。该模式不需要填写 NapCat 服务地址，也不需要向公网开放 NapCat 端口。

在 NapCat 添加 WebSocket 客户端，使用 Universal（事件和 API 共用连接）模式：

- 地址：`wss://你的域名/onebot/ws`；本地测试可用 `ws://主程序IP:7778/onebot/ws`。
- Token：与主程序 Access Token 一致，通过 `Authorization: Bearer ...` 请求头发送。
- 机器人账号必须与主程序配置一致；接入会校验 `X-Self-ID` 和 `X-Client-Role: Universal`。

反向模式由 NapCat 负责断线重连。主程序每 30 秒发送 Ping，连续 90 秒未收到帧则关闭失活连接。新连接替换旧连接，断线和切换配置会使等待中的 API 请求失败，不自动重发，避免重复发送消息。

公网建议使用 HTTPS/WSS。Nginx 的 HTTPS 虚拟主机中可加入以下路径配置（证书使用现有站点配置）：

```nginx
location /onebot/ws {
    proxy_pass http://127.0.0.1:7778;
    proxy_http_version 1.1;
    proxy_set_header Upgrade $http_upgrade;
    proxy_set_header Connection "upgrade";
    proxy_set_header Host $host;
    proxy_set_header Authorization $http_authorization;
    proxy_read_timeout 120s;
}
```

容器端口需绑定到代理可访问的地址。通过反向代理访问后台时，页面提供可复制的接入地址；若代理有路径前缀或访问主机与 NapCat 所用主机不同，请按公网实际入口调整。

### 单服务部署：连接已有 OneBot

上面的单服务 Compose 不包含名为 `napcat` 的服务，不能直接照填 `ws://napcat:3001`。优先使用正向 WebSocket，并在后台填写现有 OneBot 的可达地址、Access Token 和机器人 QQ 号：

- OneBot 在其他机器上：填写该机器的地址与实际端口，如 `ws://192.168.1.20:3001`。
- OneBot 在 Docker 宿主机上：填写容器可达的宿主机地址，并确认 OneBot 监听该网络接口；不要填 `127.0.0.1`。
- OneBot 在另一个 Compose 项目中：为两个项目配置共同的 external 网络，在两个服务中加入该网络，再通过 OneBot 服务在该网络中的名称和端口连接；各项目自己的默认网络不会自动互通。

若已有服务使用 HTTP，在 InSoulForge 中选择 HTTP，填写容器可达的 OneBot HTTP API 地址；同时将 OneBot 的消息上报地址设为可达的 `http://InSoulForge服务器IP:7778/`。端口按实际映射填写。`7778` 同时承载管理后台和 HTTP 消息上报。

## 7. 配置模型与会话

### 模型

在「模型配置」中为需要使用的角色填写 API Key、Base URL、Path 和 Model，分别保存。每个角色均支持配置有序模型列表（主模型及多个备用模型）：当前节点重试耗尽或响应解析失败后，会自动按列表顺序尝试下一节点。

| 角色 | 用途 |
| --- | --- |
| 回复决策（Router LLM） | Router 的通用回复判断通道（私聊及群聊常规判断） |
| 回复决策（Router Jev） | Router 的群聊可选快速决策通道 |
| 回复生成 | 生成回复并调用工具 |
| 深度思考 | 深度思考工具 |
| 图片识别 | 图片描述与多模态提问 |
| 语音识别 | 入站语音自动转写 |
| 图片生成 | 生图与参考图编辑工具 |
| 记忆维护 | 记忆提取与整理 |
| 向量化 | 长期记忆向量存储与召回（多节点须使用同一向量模型） |

以 OpenAI 兼容聊天接口为例：

```text
完整接口：https://api.example.com/v1/chat/completions

Base URL：https://api.example.com/v1
Path：/chat/completions
Model：服务商提供的真实模型名称
```

示例域名不是真实服务。聊天、嵌入和生图接口应分别配置。

使用 Router Jev 时，在「模型配置 → 回复决策 → Router Jev」勾选「启用 Router Jev」并保存。关闭、配置不完整、结果不明确、置信度不足或全部 Router Jev 节点请求失败时，群聊回复决策交由独立的 Router LLM 通道判断。

每个候选模型节点的请求超时时间和失败重试次数可在该节点内独立调整，面板内可查看各槽位近 24 小时与累计的请求次数、失败次数及成功率，并支持手动清空统计。

### 会话

连接 OneBot 不等于启用了所有会话。

在「会话管理」中检查已登记的会话，并按需启用。群聊的自动回复、命令解析、群名片发送及跨会话共享等设置按各会话需要配置。

如果使用群聊管理命令，先在「访问管理」中添加管理员 QQ，并确认对应群聊开启命令解析。

私聊不解析管理命令，通过后台管理启用状态。「OneBot 配置」中的「新私聊默认启用」决定首次收到消息的新私聊是否自动启用，不会批量改变已有会话。

先选择一个会话验证模型回复、工具和记忆功能，再扩大使用范围。

全局配置位于 `/opt/insoulforge/data/config.json`。优先通过后台修改；如需直接编辑文件，先停止服务，编辑完成后再启动。

## 8. 日常操作

以下命令均在 `/opt/insoulforge` 执行。

查看状态：

```bash
sudo docker compose ps
```

持续查看日志，按 Ctrl+C 退出查看：

```bash
sudo docker compose logs -f --tail=100
```

只重启 InSoulForge：

```bash
sudo docker compose restart insoulforge
```

停止全部服务，保留容器和数据：

```bash
sudo docker compose stop
```

重新启动已有容器：

```bash
sudo docker compose start
```

修改 Compose 中的端口、环境变量等部署配置后，使用以下命令应用：

```bash
sudo docker compose config --quiet
sudo docker compose up -d
```

`restart` 不会应用 Compose 文件中的配置变更。

## 9. 备份

先停止相应服务，再备份完整数据目录，避免只复制仍在写入的数据库文件。

创建备份目录：

```bash
sudo mkdir -p /opt/insoulforge-backups
sudo chmod 700 /opt/insoulforge-backups
```

### InSoulForge

```bash
sudo docker compose stop insoulforge

backup_time=$(date +%Y%m%d-%H%M%S)
sudo tar -czf "/opt/insoulforge-backups/insoulforge-${backup_time}.tar.gz" \
  -C /opt/insoulforge data compose.yaml

sudo docker compose start insoulforge
```

### NapCat

```bash
sudo docker compose stop napcat

backup_time=$(date +%Y%m%d-%H%M%S)
sudo tar -czf "/opt/insoulforge-backups/napcat-${backup_time}.tar.gz" \
  -C /opt napcat

sudo docker compose start napcat
```

确认备份命令成功后再继续操作。备份包含配置、令牌、聊天数据或 QQ 登录数据，应妥善保存。

## 10. 更新

### 数据库升级兼容范围

当前代码最低支持从 **InSoulForge v1.7.0 正式版对应的数据库版本 24** 直接升级。
v1.9.0-beta.1 全新安装直接创建数据库 v27。v24 依次迁移至 v25、v26 和 v27。v26 为人物档案新增预估 Token 字段，旧档案初始为 0，随内容更新重新计算。v27 新增模型请求稳定性统计表，并将历史用量记录中的 Router、Jev 和备用回复模型归入新的模型角色。数据库过旧或高于程序支持的版本时，程序会停止启动并说明原因，不修改原有数据。

如果仍在使用 v1.6.x 或数据库版本低于 24 的早期测试版，请先备份数据，把 Compose 的
`insoulforge.image` 暂时改为 `dreamdonghao/insoulforge:1.7.2`，按下面的单服务更新命令启动，
确认日志显示数据库初始化完成且管理后台正常，再改为目标版本或 `latest` 并再次更新。
中转版本必须实际启动完成迁移，仅拉取镜像不会升级数据库；两次启动使用同一数据目录，不能同时运行两个实例。

升级到数据库版本 25 时，会一次性转换历史消息、图片资产和会话记忆格式，并删除已停用的数据库配置表；
人物记忆、好感度、外号、聊天摘要以及尚未整理的内容保留。旧配置文件在加载时转换并保存。
如果某条数据无法转换，该次迁移步骤会整体回滚，日志会给出对应的记录或会话 ID，修复后可重试。
数据库从已发布版本使用的 v24 一次性升级至 v25：用户身份列转换为文本，会话键改为 `group:目标` 或 `private:目标`，同时迁移聊天记录、记忆、启用状态和定时任务。历史系统发送者转换为 `system`，有可靠身份依据的机器人引用转换为 `self`，无法确认的引用保留原值。升级整体在同一事务中执行，失败时恢复升级前的结构、数据和版本号。旧最高位编码和旧系统发送者仅在升级时读取。升级前请备份数据；升级后不能直接用旧程序打开新版数据库，回退版本需恢复升级前备份。

### 只更新 InSoulForge

先按上一节备份数据。固定版本标签需要先修改 Compose 中的 `insoulforge.image`，使用 `latest` 则不需要改标签。

```bash
sudo docker compose pull insoulforge
```

拉取成功后执行：

```bash
sudo docker compose up -d --no-deps insoulforge
sudo docker compose logs --tail=100 insoulforge
```

`--no-deps` 表示这次只更新 InSoulForge，不启动或重建 NapCat。

### 更新全部服务

先备份，再执行：

```bash
sudo docker compose pull
```

拉取成功后执行：

```bash
sudo docker compose up -d
sudo docker compose ps
sudo docker compose logs --tail=100
```

更新时不需要手动删除旧容器或重新创建网络。Compose 会根据镜像和配置重建需要更新的服务，固定挂载目录中的数据保留。

镜像拉取失败时，先解决下载问题，不要删除正在运行的容器。

InSoulForge 重启后需要获取新的后台令牌；NapCat 如果提示登录态失效，在 WebUI 重新扫码。

### 数据与日志

Compose 仅为 InSoulForge 绑定 `/app/data`，文件日志不作为长期数据保留。Docker 收集的标准输出日志已配置轮转。

仓库 Dockerfile 仅声明 `/app/data` 数据卷；这项变更需要发布新镜像后生效。旧镜像可能仍自动创建 `/app/logs`、`/app/uploads` 匿名卷，主配置和数据库仍位于绑定的 `data` 目录。

更新前备份数据。若新版修改了数据库结构，回退镜像时还需要考虑恢复与旧版本匹配的数据备份。

## 11. 常见问题

| 现象 | 检查方式 |
| --- | --- |
| `docker compose` 不存在 | 确认已安装 Docker Compose 插件 |
| 镜像拉取失败 | 检查服务器到镜像仓库的网络；InSoulForge 可切换到官方 GHCR 地址 |
| 容器名被占用 | 检查是否存在同名旧容器，核对原数据后再迁移 |
| 后台无法访问 | 检查服务器 IP、端口映射、容器状态和网络访问规则 |
| InSoulForge 登录失效 | 从当前启动日志获取新令牌 |
| OneBot 一直重连 | 检查 QQ 登录状态、WebSocket 是否启用、监听地址、端口和两端 Token |
| 修改 WebUI 环境变量没有生效 | 已有 NapCat 配置不会被初始化变量覆盖，在 NapCat 后台修改 |
| 更新后像全新安装 | 检查 `/opt/insoulforge/data:/app/data` 挂载是否变化 |
| 修改 Compose 后没有生效 | 使用 `docker compose up -d`，不能只执行 `restart` |
| 私聊 `/enable` 没有启用会话 | 私聊不解析管理命令，通过后台管理 |
| OneBot 已连接但不回复 | 检查会话启用状态、群聊自动回复设置、模型配置及运行日志 |

## 参考

- [Docker Engine 安装说明](https://docs.docker.com/engine/install/ubuntu/)
- [Docker Compose 更新部署说明](https://docs.docker.com/compose/how-tos/production/)
- [NapCat Docker 项目](https://github.com/NapNeko/NapCat-Docker)
