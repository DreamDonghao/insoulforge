# Activity development

An Activity is an independently run service that owns its state, handles model requests, and reports updates. Each name identifies one service. The service controls its own instances, concurrency, persistence, and business logic.

InSoulForge registers services, caches status, forwards requests, and delivers notifications. It imposes no business lifecycle, instance identifiers, or ownership model. See [terminology](TERMINOLOGY.md).

## Connection and transport

The Activity opens an outbound WebSocket to InSoulForge. InSoulForge does not need a route back to the service.

```text
ws(s)://<host>/activities/ws
Authorization: Bearer <token>
```

Send the token only in the header. Empty or invalid tokens return HTTP 401. Use WSS on public networks and enable WebSocket upgrades on the proxy. The service manages any URLs for its own pages.

One shared token takes effect on save. Changing or clearing it disconnects existing clients. Clearing it also disables access. Use at least 16 characters without line breaks. Only authenticated administrators can read the token, which stays out of model context.

```json
{"activities":{"token":"<token>","servers":[]}}
```

Registration supplies the name and description. InSoulForge persists the directory and enablement in `data/config.json` and caches working status only in memory.

- Send UTF-8 JSON objects. Requests and responses allow 1 MiB, registration, status, and notifications 128 KiB.
- One request can await a response per connection. There are no request IDs. Different connections can run concurrently. Services control internal concurrency.
- Status and notifications can arrive while a response is pending. The `type` field distinguishes messages.
- A 10-second timeout starts on send and closes the connection. The sent request has an unknown outcome. Queued unsent requests are marked unexecuted. Disconnect, takeover, removal, and shutdown also clear pending work without retries or transfer.
- Invalid messages, unknown types, and unmatched responses close the connection. Report application errors with normal failure responses.
- Send Ping every 20 seconds and disconnect after 20 seconds without Pong. InSoulForge replies automatically and closes after 45 seconds without incoming frames.
- Reconnect after 1, 2, 4, … seconds up to 30. Reset on `ready`.
- The remote workload may continue after disconnect or shutdown.

## Registration

Within 10 seconds, send all fields.

```json
{
  "type": "register",
  "name": "<service name>",
  "description": "<purpose>",
  "instructions": "<parameters, results, and usage>",
  "active": false,
  "status": ""
}
```

| Field | Type | Meaning |
| --- | --- | --- |
| `name` | string | Stable, nonempty, no control characters, up to 80 UTF-8 bytes |
| `description` | string | Purpose for the model, up to 4096 bytes |
| `instructions` | string | Parameters and instructions for the model, up to 65536 bytes |
| `active` | boolean | Whether to keep the service in live status context |
| `status` | string | Full current status, possibly empty, up to 4096 bytes |

Wait for acceptance before normal traffic.

```json
{"type":"ready"}
```

Register on every reconnect with current instructions and full status. A new connection under the same name replaces the old one. A different name registers a new service.

New services default to enabled. Reconnection refreshes descriptions and preserves the administrator’s choice. Disabled services can connect and update status but stay out of model context and cannot deliver notifications.

## Status updates

```json
{"type":"status","active":true,"status":"<current status>"}
```

Each update replaces both cached fields. The service defines what work means. With `active: false`, the service remains callable but leaves ongoing status context. An empty string clears the text. Updates do not invoke a model. Unchanged status remains valid while connected.

Each model round reads the current cache without polling. Disconnected services disappear until registration restores their state. Send status before any response or notification that depends on it.

## Requests and responses

The model calls `request_activity(name, parameters)` for queries, actions, and details. Choose a directory name and supply an object following the service’s `instructions`.

```json
{"type":"request","parameters":{}}
```

InSoulForge forwards custom fields without injecting commands, users, conversations, or business IDs. Document any required inputs. Model-supplied values are not authenticated identity credentials.

```json
{"type":"response","success":true,"result":{}}
```

The model receives the custom result object unchanged. Success describes request handling only. Work can continue, and `active` remains independent.

```json
{"type":"response","success":false,"error":"<reason>"}
```

After a timeout or disconnect, execution is uncertain. InSoulForge will not retry.

## Notifications

```json
{"type":"notify","target_session":"<session>","text":"<message>","mode":"silent"}
```

| Field | Requirements |
| --- | --- |
| `target_session` | Required canonical string, `group:<encoded target ID>` or `private:<encoded user ID>` |
| `text` | Optional string, up to 65536 UTF-8 bytes |
| `mode` | Optional, defaults to `silent` |
| `attachments` | Optional, up to 16 images |

Supply text, attachments, or both. There is no implicit target from earlier requests.

| Mode | Behavior |
| --- | --- |
| `silent` | Record the notification. If all unprocessed input is silent, skip model calls and replies. |
| `judge` | Record it and let Router decide whether to reply. |
| `force` | Record it and enter response generation directly. |

Notifications enter the session queue as internal system messages tagged with service and mode. Bot, service, and target session must be enabled. Even `force` cannot guarantee a message or action.

Notifications carry no status and never change `active` or `status`. There are no IDs, acknowledgments, deduplication, automatic resends, or delivery guarantees. The Activity decides whether to resend. Each resend becomes a new message.

## Optional image attachments

Omit `attachments` when there are no images. Image-only notifications are valid.

```json
{"type":"response","success":true,"result":{},"attachments":[{"file_id":"<file>"}]}
```

```json
{"type":"notify","target_session":"<session>","attachments":[{"file_id":"<file>"}],"mode":"judge"}
```

InSoulForge produces an `image_id` for tools such as `ask_images` and `send_image`. Recognition and sending require separate actions. Response images become available to subsequent tools in this reply. Notification images enter session history. Cached originals may expire.

```text
POST /activities/files
Authorization: Bearer <token>
Content-Type: multipart/form-data
```

Include a `name` field and a `file` part. The service must be connected and registered.

```json
{"success":true,"file_id":"<file>","media_type":"<type>"}
```

Failures return `{"success":false,"error":"<reason>"}`. HTTP 401 indicates failed authentication, 413 an oversized request, and 400 other validation errors.

- References belong to the uploading service across its instances. Only its own unexpired references are valid.
- Only decodable PNG/JPEG images qualify, regardless of name or declared type. Limits are 24 MiB and 16 MiPixels per image and 25 MiB per request.
- Each response or notification accepts up to 16 objects containing only `file_id`.
- References expire after 10 minutes. Re-uploading renews the lease. Global limits are 128 records and 128 MiB of originals.
- Restart clears uploads. Removing a service clears its uploads. Working status does not affect expiry.
- Upload does not update status, notify, or invoke the model. The shared `Image` cache exposes neither paths nor Base64.

## Directory and model context

All online, enabled services expose `name`, `description`, and `instructions` and can receive calls regardless of `active`. Only those with `active: true` also appear in live context.

```json
{"activities":[{"name":"<name>","status":"<status>"}]}
```

This field precedes `execution_state` at the end of business context. Omit it when empty. Exclude offline entries and the `connected` and `active` flags.

| State | Owner | Effect |
| --- | --- | --- |
| Enabled | Administrator | Model access and notification delivery |
| Active | Activity | Ongoing status in context |
| Connected | Transport | Ability to exchange messages |

Only the dashboard shows connection status. Administrators may enable, disable, or remove a service regardless of workload.

## Administration and debugging

These endpoints require an authenticated administrator.

| Endpoint | Request or result |
| --- | --- |
| `GET /admin/api/activities` | Token, directory, connection, activity, status text, and last update |
| `POST /admin/api/activities` | `{"token":"<token>"}`. Empty disables access. |
| `PATCH /admin/api/activities` | `{"name":"<name>","enabled":true}` |
| `DELETE /admin/api/activities` | `{"name":"<name>"}`. Remove registration, disconnect, clear pending work and uploads, leave remote workload alone. |

A removed service registers as enabled if it returns. Manual and five-second dashboard refreshes read only local cache. Request debugging tracks requests, responses, status, and notifications under `WS`. It omits authentication headers and heartbeats. Numeric statuses indicate internal handling outcomes rather than HTTP results.

## Acceptance checks

- Check authentication, registration fields and deadline, reconnect, and same-name takeover. An old connection must not affect its successor.
- Verify immediate ready without polling, context filtering, and status replacement without invoking the model.
- Check transparent parameters and results, serial requests per connection, independent connections, interleaved updates, and timeout cleanup.
- Test all notification modes, explicit targets, image-only payloads, repeated messages, and enablement switches.
- Check image use by later tools, format, ownership, capacity, and expiry.
- Distinguish connection from activity in the dashboard. Check management while busy.
- Keep business files outside the host. Do not retain legacy protocol or tool paths.
