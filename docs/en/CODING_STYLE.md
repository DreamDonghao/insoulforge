# InSoulForge C++ coding style

For new and changed code, prioritize correctness, clarity, consistency with the surrounding module, then brevity. Keep exceptions for framework signatures at integration boundaries.

## Principles

- Use C++23 and the root `.clang-format`. Format changed C++ files before committing.
- Make intent clear in code. Avoid comments that explain obvious syntax.
- Give each function one concrete action. Split complex flows into named private functions instead of nesting conditions.
- Prefer value semantics, RAII, and standard types. Avoid manual resource handling, raw `new` and `delete`, and unnecessary shared ownership.
- Reserve macros for unavoidable cases such as `#pragma once` and third-party integration. Prefer `constexpr`, templates, and concepts.
- Introduce classes or interfaces for real duplication, established extension points, or boundary isolation.

## File organization

See [project structure](DEVELOPMENT.md#project-structure) for the directory tree.

- Mirror `include/` and `src/`. For example, pair `include/workflow/message/MessageService.hpp` with `src/workflow/message/MessageService.cpp`.
- Keep declarations, default arguments, and interface comments in headers. Define ordinary functions in `.cpp`. Keep templates and call-site-evaluated `constexpr` definitions in headers when needed. Avoid using `inline` just to skip an implementation file.
- Let `main.cpp` coordinate top-level startup and shutdown. Module entry points own internal components, initialization, and maintenance. Put private facilities under their owning module.
- Assign components by responsibility and lifetime. Calls and includes may cross directory boundaries.
- Keep sessions, tools, and permissions in their business modules, even when the dashboard manages them. The admin layer owns endpoints, authentication, and presentation updates.
- Place logging, configuration, database connections, and generic network clients under `infrastructure/`. Reuse alone does not make a business component infrastructure.
- Include actual dependencies directly in both headers and implementations. Avoid umbrella headers and accidental transitive dependencies.
- Each directory needs a purpose. Avoid one directory per class or forwarding wrappers created solely for layout.
- When moving or splitting files, update includes, explicit build paths, tests, and documentation. Build and run regressions. Keep structural work behaviorally compatible and separate from unrelated refactoring.

## Naming

Describe responsibility or data meaning. Avoid obscure abbreviations. Boolean names should read as predicates.

| Item | Rule | Example |
| --- | --- | --- |
| Header and source | `PascalCase.hpp`, `PascalCase.cpp` | `EventWorkflow.hpp` |
| Type, enum, alias | `PascalCase` | `MessageList`, `ToolCategory` |
| Enumerator | Consistent within each enum | `Level::Warning`, `ToolCategory::INFORMATION` |
| Function, method, local, parameter | `camelCase` | `processMessage`, `groupId` |
| Member | `m_` + `camelCase` | `m_sessionId` |
| Static data member | `s_` + `camelCase` | `s_instance` |
| Named constant | `k` + `PascalCase` | `kMaxRetries` |
| Namespace | Lowercase words without separators | `insoulforge` |

- Use `is`, `has`, `can`, or `should` for predicates, such as `isEnabled()` and `hasConfig()`.
- Use verbs for actions such as `loadConfig()` and `sendMessage()`. Read-only accessors can use nouns such as `snapshot()` and `sessionId()`.
- Prefer PascalCase for new enumerators. Preserve existing public enum style and avoid compatibility changes for naming alone.
- Avoid mutable globals. Give process-wide objects explicit owners. Put necessary global constants in a namespace as `inline constexpr`.
- Create interfaces or abstract classes for real multiple implementations. Use an `I` prefix such as `IMessageSender`. End exception types with `Exception`.

## Formatting and structure

### Formatting and includes

The root `.clang-format` is authoritative. The LLVM-based style uses four spaces and 120 columns. Avoid manual alignment that fights the formatter.

Use trailing return types for non-void declarations and definitions, such as `auto loadConfig() -> Config` and `auto isEnabled() const -> bool`. Keep ordinary void functions as `void saveConfig()`. The `modernize-use-trailing-return-type` check in `.clang-tidy` suggests safe conversions and skips ordinary void functions. Formatting alone does not move return types. Preserve fixed framework signatures and unsafe-to-convert constructs.

Separate standard, third-party, and project includes with blank lines in that order.

```cpp
#include <string>
#include <vector>

#include <drogon/drogon.h>
#include <nlohmann/json.hpp>

#include <infrastructure/config/Config.hpp>
#include <infrastructure/storage/Database.hpp>
```

Use `#pragma once` in every header. Forward declare where possible and include complete definitions in implementations.

### Control flow

Use braces for every branch and loop, including single statements, chained `else if`, range-based `for`, `while`, and `do-while`. Use `InsertBraces: true` and `readability-braces-around-statements`. Check macros and preprocessor directives manually.

### Initialization and designated initializers

Prefer list initialization to prevent narrowing. End multiline designated initializers with a trailing comma to keep one field per line.

```cpp
registry.registerTool(
    {
        .name = "deep_think",
        .description = "Explain when the model should call this tool",
        .parameters = thinkParams,
        .handler = [](json) -> drogon::Task<std::string> { co_return "ok"; },
    },
    ToolCategory::INFORMATION);
```

## Types and ownership

### Numeric types

Use project aliases from `infrastructure/NumericTypes.hpp`. Signed integers are `i8`, `i16`, `i32`, `i64`. Unsigned integers are `u8`, `u16`, `u32`, `u64`. Use `f32` for float and `f64` for double. These names are exceptions to normal type casing. Choose range and precision deliberately.

```cpp
#include <infrastructure/NumericTypes.hpp>

namespace insoulforge {
    struct NumericExample {
        i32 retryCount = 0;
        u64 sessionId = 0;
        f32 similarity = 0.0F;
        f64 temperature = 0.7;
    };
}
```

Use `size_t` for container sizes, offsets, and indexes. Retain required types for `main`, framework signatures, and library output parameters. Range-check conversions at boundaries. Keep serialized settings requiring double precision as `f64`.

### Almost Always Auto (AAA)

Use `auto`, `const auto`, or `const auto &` for locals whose initializer conveys the type. This reduces repetition and unintended conversions.

```cpp
const auto sessionId = message.at("group_id").get<u64>();
auto response = co_await client.sendRequest(std::move(request));
const auto &config = Config::instance().llm();
auto retryPolicy = RetryPolicy{.maxAttempts = 3, .retryDelay = std::chrono::seconds{1}};
```

To show construction explicitly, use `auto variable = Type{...}`.

```cpp
auto messageIds = std::vector<u64>{firstId, secondId};
```

Braces favor `std::initializer_list`. Use parentheses to select a different constructor, for example three one-second delays.

```cpp
auto retryDelays = std::vector<std::chrono::seconds>(3, std::chrono::seconds{1});
```

Explicit types can clarify ambiguous initializers, units, ranges, boolean meaning, narrowing, conversion, and overload selection. AAA applies to locals only. Be explicit in return types, public members, parameters, and serialized contracts.

Plain `auto` drops references and top-level const. Borrow read-only objects with `const auto &`. Use `auto` or `const auto` for owned values. Avoid accidentally copying large objects or losing references.

### Parameters and results

- For ordinary read-only, expensive-to-copy arguments, use `const T &`.
- Take ownership by value and use `std::move` when transferring to results, members, or asynchronous tasks.
- Return outputs, grouping them in a struct if needed. Avoid non-const output references across call chains.
- Use `std::optional<T>` only when absence is a normal result and presence is the only distinction needed. `std::nullopt` signifies allowed absence.
- Express errors with `std::expected<T, E>`, using `std::expected<void, E>` for success without a return value and `std::expected<std::optional<T>, E>` to distinguish successful absence from failure.
- Mark important query results `[[nodiscard]]`. Declare non-mutating methods `const` and use `noexcept` when the guarantee is stable.

## Doxygen

Document rationale, constraints, and boundaries. Use Doxygen on public headers and types, non-obvious public functions, and concurrency- or lifetime-sensitive interfaces.

```cpp
/// @file MessageList.hpp
/// @brief Maintains the full message history for one session.

/// @brief Gets the recent messages visible to the model.
/// @return A chronological JSON array of messages.
/// @note Thread-safe. Later writes do not affect this snapshot.
[[nodiscard]] json snapshot() const;
```

Use `@param` for unclear meaning, units, ownership, or ranges, `@return` for subtle values and errors, and `@throws` for relevant exceptions. Use `@pre` and `@post` for state constraints and `@note` for concurrency, lifetimes, performance, or side effects. Use trailing `///<` on members only when name and type do not explain their meaning.

## Coroutine parameters

A coroutine can resume after its caller returns. Let the frame own retained value data. References and pointers must remain valid across every suspension.

1. Pass `json`, `std::string`, containers, and business structs by value. Pass `std::move(value)` when finished with the argument, otherwise pass an lvalue to copy.
2. Never move out of singletons, configuration members, or reusable lambda captures.
3. Ordinary functions may borrow large read-only objects by `const T &` or take and move consumed values.
4. Allow coroutine `const T &` only if lifetime covers the entire coroutine and the caller will `co_await` completion. Examples include process-wide singleton members and noncopyable session managers.
5. Restrict `std::string_view` to literals, static strings, or owner-managed strings guaranteed to outlive execution.
6. When framework signatures prevent value parameters, copy retained data before the first suspension.
7. Return individual or aggregate results. Do not pass `T &` as cross-coroutine output.

Keep `JSON_USE_IMPLICIT_CONVERSIONS=0`. Disabling nlohmann/json implicit conversions is required for coroutine stability.
