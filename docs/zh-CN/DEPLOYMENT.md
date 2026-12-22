# InSoulForge 部署教程（Docker Compose）

本文使用 Docker Compose 部署、备份和更新 InSoulForge。部署文件只包含 InSoulForge，收发消息需要连接已有的合法合规的 OneBot 服务。源码构建与调试见[开发文档](DEVELOPMENT.md)。

## 1. 准备环境

准备：

- 一台能够运行 Docker 的 Linux 服务器。
- Docker Engine 和 Docker Compose 插件。
- 已有 OneBot 服务的连接信息、Access Token 和机器人用户 ID。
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

创建数据目录和 Compose 文件。后续所有 `docker compose` 命令均在 `/opt/insoulforge` 目录执行。

```bash
sudo mkdir -p /opt/insoulforge/data
cd /opt/insoulforge
sudo nano compose.yaml
```

将以下内容保存到 `compose.yaml`。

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

宿主机目录 `/opt/insoulforge/data` 挂载到容器内的 `/app/data`，保存配置、数据库及相关数据。不要挂载整个 `/app`，否则会遮住镜像自带的程序和前端文件。

已有部署迁移时，先核对原数据目录，再调整挂载路径。换成空目录不会迁移旧数据，而是创建一份新配置。

### 修改部署参数

- 镜像：`dreamdonghao/insoulforge:latest`。
- 容器名：`insoulforge`。
- 时区：`Asia/Shanghai`。
- 重启策略为 `restart: unless-stopped`。
- InSoulForge 停止时最多等待 60 秒，供程序保存消息并关闭数据库。
- Docker 标准输出日志按每个文件 10 MiB、最多 3 个文件轮转。

InSoulForge 镜像支持 amd64 / arm64。使用预发布版或固定版本时，将 `insoulforge.image` 改为对应的版本标签。也可以使用官方 GHCR 镜像的同名标签：

```text
ghcr.io/dreamdonghao/insoulforge:latest
```

启动和更新都以 Compose 中的 `image` 为准。

### 端口

默认映射 `0.0.0.0:7778:7778`，绑定宿主机所有 IPv4 接口。端口 `7778` 用于管理后台、OneBot HTTP 事件上报和反向 WebSocket 接入。浏览器访问时使用服务器实际 IP。

若只通过本机反向代理或 SSH 转发访问，可改为 `127.0.0.1:7778:7778`。使用 HTTP 上报或反向 WebSocket 时，确保 OneBot 服务能访问对应入口。

### 从已有容器迁移

如果此前使用单容器命令或其他 Compose 项目部署，先完成以下操作，再启动本教程的 Compose：

1. 记录旧容器的数据挂载、镜像版本、端口、环境变量和网络设置，将新 Compose 调整为相同的数据路径及所需参数。
2. 停止旧的 InSoulForge 容器，备份原数据目录和部署配置。备份命令见[备份](#8-备份)，迁移时请按原路径调整并保持旧容器停止。
3. 确认备份成功后，移除由新 Compose 接管的旧 InSoulForge 容器，保留宿主机数据和所需数据卷。
4. 启动新容器，检查后台中的原配置和会话是否保留，并确认新容器能连接已有 OneBot 服务。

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

Compose 中固定了容器名。如果提示名称已被占用，先确认是否已有旧部署，核对并备份数据后再迁移，不要重复启动两份服务读取同一个数据库。

## 4. 登录 InSoulForge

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

## 5. 连接已有 OneBot 服务

进入「OneBot 配置」，选择与现有服务匹配的实现类型，填写 Bot 用户 ID、Bot 名称和 Access Token。根据连接方向选择以下一种传输方式，保存后在首页检查连接状态。

### 正向 WebSocket

由 InSoulForge 主动连接已有服务。在「WebSocket 服务地址」填写容器可达的地址，例如 `ws://192.168.1.20:3001`。

- 服务位于 Docker 宿主机时，使用容器可达的宿主机地址。容器内的 `127.0.0.1` 指向容器自身。
- 服务位于其他 Compose 项目时，可使用已发布的端口。若两个服务已加入同一个 Docker 网络，也可通过该网络中的服务名和端口连接。

连接失败后，InSoulForge 每 3 秒重试，首次离线立即警告，持续失败每 5 分钟汇总一次，恢复后重置统计。

### HTTP

在「HTTP 服务地址」填写容器可达的 OneBot HTTP API 地址。InSoulForge 在 `http://服务器IP:7778/` 接收事件 POST 上报，请核对已有服务的上报地址和实际映射端口。

### 反向 WebSocket

由已有 OneBot 服务主动连接 InSoulForge。选择「反向 WebSocket」并填写非空 Access Token，保存后可在后台复制接入地址。此模式无需填写远端服务地址。

- 接入地址为 `wss://你的域名/onebot/ws`，本地测试可用 `ws://服务器IP:7778/onebot/ws`。
- InSoulForge 校验请求头 `Authorization: Bearer <Access Token>`、`X-Self-ID` 和 `X-Client-Role: Universal`。机器人用户 ID 必须与后台配置一致，事件和 API 共用连接。

断线后由 OneBot 服务发起重连。InSoulForge 每 30 秒发送 Ping，连续 90 秒未收到帧则关闭失活连接。新连接替换旧连接，断线和切换配置会使等待中的 API 请求失败，不自动重发，避免重复发送消息。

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

容器端口需绑定到代理可访问的地址。若代理有路径前缀或公网域名与后台访问地址不同，请按实际入口调整接入地址。

## 6. 配置模型与会话

### 模型

在「模型配置」中为需要使用的角色填写 API Key、Base URL、Path 和 Model，分别保存。每个角色均支持配置有序模型列表（主模型及多个备用模型）：当前节点重试耗尽或响应解析失败后，会自动按列表顺序尝试下一节点。

| 角色 | 用途 |
| --- | --- |
| 回复决策（Router LLM） | 判断是否回复普通群聊消息。私聊和群内 @ 机器人直接触发回复生成 |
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

如果使用群聊管理命令，先在「访问管理」中填写管理员的用户 ID，并确认对应群聊开启命令解析。

私聊不解析管理命令，通过后台管理启用状态。「执行配置 → 私聊」中的「新私聊默认启用」决定首次收到消息的新私聊是否自动启用，不会批量改变已有会话。

先选择一个会话验证模型回复、工具和记忆功能，再扩大使用范围。后续操作见[使用指南](USAGE.md)和[配置参考](CONFIGURATION.md)。

全局配置位于 `/opt/insoulforge/data/config.json`。优先通过后台修改；如需直接编辑文件，先停止服务，编辑完成后再启动。

## 7. 日常操作

以下命令均在 `/opt/insoulforge` 执行。

查看状态：

```bash
sudo docker compose ps
```

持续查看日志，按 Ctrl+C 退出查看：

```bash
sudo docker compose logs -f --tail=100
```

重启 InSoulForge：

```bash
sudo docker compose restart insoulforge
```

停止 InSoulForge，保留容器和数据：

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

## 8. 备份

先停止 InSoulForge，再备份完整数据目录和 Compose 文件，避免只复制仍在写入的数据库文件。

创建备份目录：

```bash
sudo mkdir -p /opt/insoulforge-backups
sudo chmod 700 /opt/insoulforge-backups
```

备份后重新启动服务。

```bash
sudo docker compose stop insoulforge

backup_time=$(date +%Y%m%d-%H%M%S)
sudo tar -czf "/opt/insoulforge-backups/insoulforge-${backup_time}.tar.gz" \
  -C /opt/insoulforge data compose.yaml

sudo docker compose start insoulforge
```

确认备份命令成功后再继续操作。备份包含模型密钥、OneBot 访问令牌和聊天记录，请妥善保存。

## 9. 更新

### 数据库升级兼容范围

当前代码最低支持从 **InSoulForge v1.7.0 正式版对应的数据库版本 24** 直接升级。
v1.8.1-beta.5 全新安装直接创建数据库 v27。v24 依次迁移至 v25、v26 和 v27。v26 为人物档案新增预估 Token 字段，旧档案初始为 0，随内容更新重新计算。v27 新增模型请求稳定性统计表，并将历史用量记录中的 Router、Jev 和备用回复模型归入新的模型角色。数据库过旧或高于程序支持的版本时，程序会停止启动并说明原因，不修改原有数据。

如果仍在使用 v1.6.x 或数据库版本低于 24 的早期测试版，请先备份数据，把 Compose 的
`insoulforge.image` 暂时改为 `dreamdonghao/insoulforge:1.7.2`，按下方的更新命令启动，
确认日志显示数据库初始化完成且管理后台正常，再改为目标版本或 `latest` 并再次更新。
中转版本必须实际启动完成迁移，仅拉取镜像不会升级数据库；两次启动使用同一数据目录，不能同时运行两个实例。

升级到数据库版本 25 时，会一次性转换历史消息、图片资产和会话记忆格式，并删除已停用的数据库配置表；
人物记忆、好感度、外号、聊天摘要以及尚未整理的内容保留。旧配置文件在加载时转换并保存。
如果某条数据无法转换，该次迁移步骤会整体回滚，日志会给出对应的记录或会话 ID，修复后可重试。
数据库从已发布版本使用的 v24 一次性升级至 v25：用户身份列转换为文本，会话键改为 `group:目标` 或 `private:目标`，同时迁移聊天记录、记忆、启用状态和定时任务。历史系统发送者转换为 `system`，有可靠身份依据的机器人引用转换为 `self`，无法确认的引用保留原值。升级整体在同一事务中执行，失败时恢复升级前的结构、数据和版本号。旧最高位编码和旧系统发送者仅在升级时读取。升级前请备份数据；升级后不能直接用旧程序打开新版数据库，回退版本需恢复升级前备份。

### 更新镜像

先[备份数据](#8-备份)。固定版本标签需要先修改 Compose 中的 `insoulforge.image`，使用 `latest` 则不需要改标签。

```bash
sudo docker compose pull insoulforge
```

拉取成功后执行：

```bash
sudo docker compose up -d insoulforge
sudo docker compose ps
sudo docker compose logs --tail=100 insoulforge
```

更新时不需要手动删除旧容器或重新创建网络。Compose 会根据镜像和配置重建需要更新的服务，固定挂载目录中的数据保留。

镜像拉取失败时，先解决下载问题，不要删除正在运行的容器。

InSoulForge 重启后，请从启动日志中获取新的后台令牌。

### 数据与日志

Compose 仅为 InSoulForge 绑定 `/app/data`，文件日志不作为长期数据保留。Docker 收集的标准输出日志已配置轮转。

仓库 Dockerfile 仅声明 `/app/data` 数据卷；这项变更需要发布新镜像后生效。旧镜像可能仍自动创建 `/app/logs`、`/app/uploads` 匿名卷，主配置和数据库仍位于绑定的 `data` 目录。

更新前备份数据。若新版修改了数据库结构，回退镜像时还需要考虑恢复与旧版本匹配的数据备份。

## 10. 常见问题

| 现象 | 检查方式 |
| --- | --- |
| `docker compose` 不存在 | 确认已安装 Docker Compose 插件 |
| 镜像拉取失败 | 检查服务器到镜像仓库的网络；InSoulForge 可切换到官方 GHCR 地址 |
| 容器名被占用 | 检查是否存在同名旧容器，核对原数据后再迁移 |
| 后台无法访问 | 检查服务器 IP、端口映射、容器状态和网络访问规则 |
| InSoulForge 登录失效 | 从当前启动日志获取新令牌 |
| OneBot 一直重连 | 检查 OneBot 服务状态、WebSocket 是否启用、监听地址、端口和两端 Token |
| 更新后像全新安装 | 检查 `/opt/insoulforge/data:/app/data` 挂载是否变化 |
| 修改 Compose 后没有生效 | 使用 `docker compose up -d`，不能只执行 `restart` |
| 私聊 `/enable` 没有启用会话 | 私聊不解析管理命令，通过后台管理 |
| OneBot 已连接但不回复 | 检查会话启用状态、群聊自动回复设置、模型配置及运行日志 |

## 参考

- [Docker Engine 安装说明](https://docs.docker.com/engine/install/ubuntu/)
- [Docker Compose 更新部署说明](https://docs.docker.com/compose/how-tos/production/)
