# Contributing to InSoulForge

Thank you for helping improve InSoulForge. This guide covers issues, code changes, and pull requests. See the [development guide](docs/en/DEVELOPMENT.md) for setup, builds, and architecture.

## Before you start

1. Search existing issues and pull requests for related work.
2. For substantial features or changes to message processing or configuration formats, open an issue to discuss goals, design, and compatibility. Agree on the approach before implementation.
3. Keep API keys, access tokens, account numbers, chat history, databases, logs, and local settings out of commits. The generated `data/config.json` belongs only in the local or deployed environment.

## Filing issues

- For bugs, include version, environment, reproduction steps, expected and actual results, and relevant logs with credentials and personal information removed.
- For features, describe the problem, expected use, and likely affected modules.
- Contact the maintainers privately about security issues. Keep exploitable details out of public issues.

## Local development

1. Fork this repository and clone your fork.
2. Create a topic branch from the latest default branch, such as `feat/message-recall` or `fix/websocket-reconnect`.
3. Follow the [requirements](docs/en/DEVELOPMENT.md#requirements) to install dependencies and build.
4. Keep each change focused. Separate unrelated refactoring, formatting, and generated files from fixes and features.

At minimum, format changed C++ files and build the application.

```bash
clang-format -i <changed-C++-files>
cmake --build cmake-build-debug --target insoulforge -j8
```

The `insoulforge` target runs the frontend build automatically. If you change backend message contracts, also run the following checks.

```bash
cmake --build cmake-build-debug --target insoulforge_message_contract_tests -j8
ctest --test-dir cmake-build-debug --output-on-failure
```

For changes to TypeScript types or interfaces, you can also run the frontend type checker.

```bash
cd frontend
npm run type-check
```

Describe manual verification and remaining risks in the pull request for behavior the tests do not cover.

## Branch names

Start each independent change from the latest `main`. Use `<type>/<short-description>` with lowercase English words separated by hyphens. Describe the change itself. Avoid personal names or copying an issue title.

| Type | Purpose | Example |
| --- | --- | --- |
| `feat` | New or extended feature | `feat/message-recall` |
| `fix` | Bug fix | `fix/websocket-reconnect` |
| `refactor` | Internal restructuring without behavior changes | `refactor/workflow-state` |
| `docs` | Documentation only | `docs/contribution-guide` |
| `test` | Tests only | `test/message-contract` |
| `build` | Build, dependencies, or CI | `build/docker-dependencies` |
| `chore` | Other maintenance | `chore/cleanup-assets` |

Match the branch type to the primary change. Use the appropriate commit type for supporting tests and documentation. If a branch includes a feature and a related fix, name it for the main goal. Split unrelated work into separate branches.

## Code requirements

- Follow the [coding style](docs/en/CODING_STYLE.md), especially naming, `clang-format`, Almost Always Auto, Doxygen, and `drogon::Task` parameters.
- Keep module responsibilities clear. Extend existing modules where possible and add abstractions only when they offer a clear benefit.
- Follow the [documentation maintenance guidelines](docs/en/DEVELOPMENT.md#documentation-maintenance).
- Update documentation and tests alongside changes to behavior, configuration, schemas, message flow, or tool semantics.
- Plan compatibility, migration, and recovery for persisted data. Include defaults and validation for new settings.
- Keep credentials, tokens, cookies, full authorization headers, and unnecessary personal data out of logs.

## Commit messages

Use Conventional Commits.

```text
<type>(<scope>): <short summary>

<optional bullet points covering rationale, approach, and compatibility>

<optional issue reference or breaking change footer>
```

- Use the branch types above. Use `ci` for CI-only changes and `perf` for performance-only improvements.
- Use a lowercase module name such as `media`, `workflow`, or `onebot`. Omit scope if no module dominates.
- Write a specific, concise summary in Chinese without a trailing period. Avoid vague summaries such as “更新代码”.
- Separate the optional body with a blank line. Start each point with `- ` and avoid repeating the title.
- Mark breaking changes with `!` after type or scope and give migration instructions in a `BREAKING CHANGE: ` footer.

```text
feat(media): 支持图片描述缓存过期清理

- 清理超过十天未使用的缓存记录
- 缓存命中时更新最后使用时间
```

```text
fix(scheduler): 修复定时任务异常延迟触发
```

Keep each commit buildable and focused on one purpose. Commit unrelated formatting separately.

## Pull requests

- Base the branch on the latest default branch and remove unrelated commits and merge commits.
- Verify the build, relevant tests, and frontend checks.
- Follow the commit format for the title.
- Explain purpose, implementation, test commands, and results.
- Include before and after screenshots for dashboard changes. Describe compatibility and configuration impacts for behavior changes.

Maintainers review correctness, concurrency and lifetime safety, compatibility with existing settings and data, test coverage, and architectural consistency. Address feedback with follow-up commits or an updated topic branch. Never force-push the default branch.

## Conduct and license

Stay focused on the issue and code, and respect other contributors. By submitting a pull request, you confirm your right to contribute the content and agree to release it under [AGPL-3.0-only](LICENSE).
