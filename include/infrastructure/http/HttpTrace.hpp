/// @file HttpTrace.hpp
/// @brief HTTP 请求完整内容内存缓存（调试用）

#pragma once

#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/SessionId.hpp>

namespace insoulforge {
    struct HttpTraceEntry {
        u64 id = 0;
        std::string timestamp;
        std::string tag;
        std::string method;
        std::string url;
        std::string requestBody;
        i32 status = 0;
        std::string responseBody;
        std::optional<SessionId> sessionId;
        std::optional<std::chrono::milliseconds> duration;
    };

    /// @brief 保存最近 50 条 HttpUtil 和 MCP 请求及响应，供后台调试
    /// @details 仅存内存，重启清空；调用方可省略图片数据。status 为 0 表示未得到响应。
    class HttpTrace {
    public:
        static auto instance() -> HttpTrace &;

        void append(HttpTraceEntry entry);

        /// @brief 按 id 降序取记录（id > afterId，最多 limit 条）
        [[nodiscard]] auto query(u64 afterId, size_t limit) const -> std::vector<HttpTraceEntry>;

        /// @brief 按 ID 获取单条记录；记录被清空或淘汰时返回空。
        [[nodiscard]] auto find(u64 id) const -> std::optional<HttpTraceEntry>;

        [[nodiscard]] auto size() const -> size_t;

        void clear();

    private:
        HttpTrace() = default;

        mutable std::mutex m_mutex;
        std::vector<HttpTraceEntry> m_entries;
        u64 m_nextId = 1;
    };
} // namespace insoulforge
