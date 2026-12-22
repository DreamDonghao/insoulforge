# Deploy InSoulForge with Docker Compose

This guide covers deployment, backups, and upgrades. The Compose file runs only InSoulForge. Messaging requires an existing OneBot service that complies with applicable laws and regulations. For source builds and debugging, see [development](DEVELOPMENT.md).

## 1. Prepare the environment

Have a Linux server with Docker Engine and the Compose plugin, your OneBot connection details, access token and bot user ID, and the API key, endpoint and model name from your model provider.

If necessary, follow [Docker’s Ubuntu instructions](https://docs.docker.com/engine/install/ubuntu/) or the corresponding guide for your distribution. Verify that the first command reports both client and server and the second prints a Compose version. Run all commands on the server. Root users can omit `sudo`.

```bash
sudo docker version
sudo docker compose version
```

## 2. Prepare Compose and the data directory

Create the directory and file. Run all subsequent `docker compose` commands from `/opt/insoulforge`.

```bash
sudo mkdir -p /opt/insoulforge/data
cd /opt/insoulforge
sudo nano compose.yaml
```

Save this as `compose.yaml`.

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

### Data directory

The host directory `/opt/insoulforge/data` maps to `/app/data` for settings, the database, and related data. Mounting all of `/app` hides the application and bundled frontend. For migration, match the existing data directory. An empty directory creates a new installation.

### Deployment settings

The example runs `dreamdonghao/insoulforge:latest` as `insoulforge` with time zone `Asia/Shanghai` and `restart: unless-stopped`. A 60-second grace period allows message persistence and database shutdown. Docker rotates stdout logs at 10 MiB each and keeps up to three files.

Images support amd64 and arm64. Set `insoulforge.image` to pin a release or prerelease. The official GHCR mirror offers matching tags. Startup and upgrades both use the configured image.

```text
ghcr.io/dreamdonghao/insoulforge:latest
```

### Ports

`0.0.0.0:7778:7778` binds every IPv4 interface. Use the server’s actual IP in your browser. Port 7778 serves the dashboard, OneBot HTTP event reports, and reverse WebSocket connections.

If access goes exclusively through a local reverse proxy or SSH tunnel, consider `127.0.0.1:7778:7778`. Keep the required endpoints reachable from OneBot for HTTP reports or reverse WebSocket.

### Migrate an existing container

1. Record the old mounts, image version, ports, environment, and network. Match required settings and data paths in Compose.
2. Stop the old InSoulForge container and [back up](#8-backups) its data and configuration. Adjust paths and leave the old container stopped.
3. Verify the backup before removing the old InSoulForge container. Keep its host files and required volumes.
4. Start the new container, verify existing settings and conversations, and check the OneBot connection.

Never run two instances against the same database. Use the new Compose directory for future operations.

## 3. Start the service

Validate the configuration.

```bash
sudo docker compose config --quiet
```

If validation succeeds, pull the image and start the service.

```bash
sudo docker compose pull
sudo docker compose up -d
```

Check status.

```bash
sudo docker compose ps
```

Compose uses a fixed container name. If it is taken, locate the existing deployment and verify and back up its data before migrating.

## 4. Sign in

The first launch creates these files.

```text
/opt/insoulforge/data/config.json
/opt/insoulforge/data/insoulforge.db
```

Retrieve the dashboard token from the startup logs.

```bash
sudo docker compose logs --tail=100 insoulforge
```

Open the following URL with your server’s address and enter the token.

```text
http://SERVER_IP:7778/index.html
```

Alternatively use the automatic login link from the logs. Replace the hostname while preserving port, path, and fragment.

```text
http://SERVER_IP:7778/index.html#token=<TOKEN_FROM_LOGS>
```

After verification, the page clears the token fragment from the address bar. The running process keeps the token in memory only. Each restart invalidates prior sessions and generates a new token. Read the latest startup logs to sign in again.

## 5. Connect your OneBot service

In OneBot settings (OneBot 配置), choose the implementation, enter the bot user ID, name, and Access Token, and select one transport. Save and check connection status on the dashboard home page.

### Forward WebSocket

InSoulForge initiates the connection. Enter a WebSocket URL reachable from the container, such as `ws://192.168.1.20:3001`.

- For services on the Docker host, use its reachable address. Inside the container, `127.0.0.1` refers to the container itself.
- For a separate Compose project, use a published port or a service name and port on a shared Docker network.

InSoulForge retries every three seconds, warns immediately on disconnect, summarizes persistent failures every five minutes, and resets its counters on recovery.

### HTTP

Enter the OneBot HTTP API address reachable from the container. InSoulForge receives event POSTs at `http://SERVER_IP:7778/`. Check the reporting address and actual mapped port.

### Reverse WebSocket

OneBot initiates the connection. Select reverse WebSocket (反向 WebSocket), enter a nonempty token, and save. Copy the endpoint from the dashboard. No remote service address is needed.

- Use `wss://your-domain/onebot/ws` or `ws://SERVER_IP:7778/onebot/ws` for local testing.
- InSoulForge checks `Authorization: Bearer <Access Token>`, `X-Self-ID`, and `X-Client-Role: Universal`. The bot ID must match. Events and API requests share one connection.

OneBot handles reconnection. InSoulForge sends Ping every 30 seconds and closes after 90 seconds without incoming frames. A new connection replaces the old one. Disconnects and configuration changes fail pending API requests without retrying them, preventing duplicate sends.

Use HTTPS/WSS for public access. The following location fits an existing Nginx HTTPS virtual host with certificates.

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

Bind the container port to an address the proxy can reach. Adjust the public URL if the proxy uses a prefix or a different hostname.

## 6. Configure models and conversations

### Models

In Model settings (模型配置), enter API Key, Base URL, Path, and Model for each role and save separately. Start with Response generation (回复生成) for private messages and direct mentions. Add Router LLM for ordinary group messages. Ordered backups take over when retries run out or parsing fails.

```text
Full URL: https://api.example.com/v1/chat/completions

Base URL: https://api.example.com/v1
Path: /chat/completions
Model: actual model name from your provider
```

Replace the example domain. Chat, embedding, and image generation have separate settings. See the [model reference](CONFIGURATION.md#model-settings) for media, memory, reasoning, and optional Router Jev. Enable Jev under 模型配置 → 回复决策 → Router Jev. Router LLM handles disabled, incomplete, ambiguous, low-confidence, or failed Jev decisions.

Each candidate has independent timeout and retry controls. Its dashboard shows requests, failures and success rates for the last 24 hours and all time. You can clear the counters.

### Conversations

Connecting does not enable every session. Enable a registered test session in Conversations (会话管理). Configure automatic replies, command parsing, member display names, and sharing per group. Add administrators by user ID in 访问管理 and enable command parsing for management commands.

Private chats do not parse commands. 执行配置 → 私聊 → 新私聊默认启用 controls only new private conversations. Manage existing ones individually.

Verify replies, tools, and memory before expanding access. See the [user guide](USAGE.md) and [configuration reference](CONFIGURATION.md). Prefer dashboard edits. Stop the service before editing `/opt/insoulforge/data/config.json` directly, then restart it.

## 7. Routine operations

Run these in `/opt/insoulforge`. Check status.

```bash
sudo docker compose ps
```

Follow logs. Press Ctrl+C to stop watching.

```bash
sudo docker compose logs -f --tail=100
```

Restart InSoulForge.

```bash
sudo docker compose restart insoulforge
```

Stop while retaining the container and data.

```bash
sudo docker compose stop
```

Start the existing container.

```bash
sudo docker compose start
```

After changing ports or environment variables, validate and apply Compose changes. A restart alone does not apply them.

```bash
sudo docker compose config --quiet
sudo docker compose up -d
```

## 8. Backups

Create a restricted backup directory.

```bash
sudo mkdir -p /opt/insoulforge-backups
sudo chmod 700 /opt/insoulforge-backups
```

Stop InSoulForge to avoid copying an active database. Archive the whole data directory and Compose file, then restart.

```bash
sudo docker compose stop insoulforge

backup_time=$(date +%Y%m%d-%H%M%S)
sudo tar -czf "/opt/insoulforge-backups/insoulforge-${backup_time}.tar.gz" \
  -C /opt/insoulforge data compose.yaml

sudo docker compose start insoulforge
```

Confirm the archive succeeded before continuing. Protect it because it contains model credentials, the OneBot token, and chat history.

## 9. Updates

### Database compatibility

Direct upgrades require database version 24 or later, starting with the official InSoulForge v1.7.0 release. A fresh v1.8.1-beta.5 installation creates v27. Upgrades proceed through v25, v26, and v27. Unsupported older or newer databases stop startup without modification.

For v1.6.x or test databases below v24, back up and temporarily set `insoulforge.image` to `dreamdonghao/insoulforge:1.7.2`. Run the update below. Wait for successful database initialization and check the dashboard before repeating with your target tag or `latest`. The intermediate release must run against the same data. Never run both instances simultaneously.

- v25 converts messages, image assets, session memory, and user IDs. It replaces encoded session keys with `group:<target>` or `private:<target>`, migrates enabled state and scheduled tasks, converts historical system senders to `system` and confirmed bot references to `self`, and preserves uncertain references. Retired settings tables are removed. Profiles, affinity, aliases, summaries, and pending entries survive. Old configuration files are converted on load.
- v26 adds an estimated token count for profiles. Existing profiles start at zero and recalculate on update.
- v27 adds model request reliability statistics and maps historical Router, Jev, and backup response usage to the new roles.

Migration is transactional. If conversion fails, check the logged record or session ID, correct the problem, and retry. To downgrade after a schema change, restore the matching pre-upgrade backup.

### Update the image

[Back up first](#8-backups). Change the image tag if pinned. With `latest` no tag edit is necessary.

```bash
sudo docker compose pull insoulforge
```

Only after a successful pull, run the following commands.

```bash
sudo docker compose up -d insoulforge
sudo docker compose ps
sudo docker compose logs --tail=100 insoulforge
```

Compose recreates the container as needed and keeps the mounted data. There is no need to delete the old container or recreate networks. If the pull fails, leave the running container intact and fix the download. Retrieve the new dashboard token after restart.

### Data and logs

Compose persists `/app/data` and rotates Docker stdout. Application file logs are ephemeral. The repository Dockerfile declares only the data volume. Older images may create anonymous `/app/logs` and `/app/uploads` volumes. The main configuration and database remain under the data mount.

## 10. Troubleshooting

| Symptom | Check |
| --- | --- |
| Missing `docker compose` | Install the Compose plugin |
| Pull fails | Check registry access or switch to GHCR |
| Container name taken | Find the old deployment and verify data before migrating |
| Dashboard unreachable | Check server IP, port mappings, container state, and network rules |
| Login expired | Read the current startup token |
| OneBot reconnects repeatedly | Check service health, WebSocket mode, listener, port, and both tokens |
| Upgrade appears to reset everything | Verify the original data mount |
| Compose edits have no effect | Run `docker compose up -d` |
| Private `/enable` has no effect | Manage private conversations from the dashboard |
| Connected but silent | Check session enablement, automatic replies, model settings, and runtime logs |

## References

- [Install Docker Engine](https://docs.docker.com/engine/install/ubuntu/)
- [Deploy with Docker Compose](https://docs.docker.com/compose/how-tos/production/)
