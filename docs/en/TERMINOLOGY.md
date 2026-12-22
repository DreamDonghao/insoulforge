# Terminology and naming

Use these terms consistently across the dashboard, prompts, documentation, and code comments. Update this document and affected occurrences when naming changes. Feature guides own protocol and implementation details.

## Project identity

InSoulForge is an open-source AI chatbot backend built on the OneBot protocol. Use “OneBot service” and “user ID” in general instructions. Name individual platforms and required implementation support when documenting platform-specific extensions.

## Activity

An Activity is an independently run service that maintains its own business state, handles model requests, and reports updates. Each registered name identifies one service. The service defines its internal organization. See [Activity development](ACTIVITIES.md).

| Item | Convention |
| --- | --- |
| Name | **Activity**, capitalized |
| Previous name | 实时活动 |
| Scope | Page entries, titles, buttons, prompts, developer documentation, and comments |
| Usage | Explain the concept at first mention, then use Activity, Activity service, or Activity status |
| Code and protocol | Preserve naming conventions such as `Activity`, `activity`, `activities`, `ActivityManager`, `request_activity`, and `/activities/ws` |

This matches the code concept and avoids confusion with feeds or system Live Activities. The convention applies only to the feature name. Adopted 2026-11-07.

## Model preset

A model preset stores a reusable connection and request template. It contains a name, API key, and endpoint, with optional model name, request path, and outbound proxy. Reply decisions, response generation, memory maintenance, and other roles can share presets and switch between them.

| Item | Convention |
| --- | --- |
| Name | **Model preset** (模型预设), or “preset” in context |
| Previous name | Model source (模型来源) |
| Scope | Model settings tabs, form fields, buttons, status, errors, documentation, and comments |
| Code and protocol | Keep `LLMPreset`, `presets`, `presetId`, `llm.presets`, and `LLMPresetForm.vue` |

A provider may have several presets with distinct model names and paths. “Source” suggests just a vendor or channel and misses these reusable parameters. Adopted 2026-12-16.
