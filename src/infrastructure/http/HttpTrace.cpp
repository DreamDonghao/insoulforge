/// @file HttpTrace.cpp
/// @brief HTTP 请求完整内容内存缓存 - 实现

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <ranges>

#include <trantor/net/EventLoop.h>

#include <admin/events/WebSocketManager.hpp>
#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/http/HttpTrace.hpp>

namespace insoulforge {
    namespace {
        constexpr size_t kMaxEntries = 50;
        auto formatNow() -> std::string {
            const auto time = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
            std::tm localTime{};
#ifdef _WIN32
            localtime_s(&localTime, &time);
#else
            localtime_r(&time, &localTime);
#endif
            std::ostringstream stream;
            stream << std::put_time(&localTime, "%Y-%m-%d %H:%M:%S");
            return stream.str();
        }
    } // namespace

    auto HttpTrace::instance() -> HttpTrace & {
        static HttpTrace trace;
        return trace;
    }

    namespace {
        void notifyTraceChange() noexcept {
            try {
                WebSocketManager::instance().broadcastEvent("http_traces_changed", json::object());
            } catch (...) {
                // 调试通知失败不能中断实际请求。
            }
        }
    } // namespace

    void HttpTrace::append(HttpTraceEntry entry) {
        insert(std::move(entry));
        notifyTraceChange();
    }

    auto HttpTrace::begin(HttpTraceEntry entry) -> std::pair<u64, std::chrono::steady_clock::time_point> {
        entry.pending = true;
        const auto start = insert(std::move(entry));
        // 在当前协程交出控制权后再广播，避免发送前同步等待后台连接。
        if (auto *loop = trantor::EventLoop::getEventLoopOfCurrentThread()) {
            loop->queueInLoop(notifyTraceChange);
        } else {
            notifyTraceChange();
        }
        return start;
    }

    auto HttpTrace::insert(HttpTraceEntry entry) -> std::pair<u64, std::chrono::steady_clock::time_point> {
        entry.timestamp = formatNow();
        std::lock_guard lock(m_mutex);
        entry.id = m_nextId++;
        if (m_entries.size() >= kMaxEntries) {
            m_entries.erase(m_entries.begin());
        }
        auto &stored = m_entries.emplace_back(std::move(entry));
        if (stored.pending) {
            stored.startedAt = std::chrono::steady_clock::now();
        }
        return {stored.id, stored.startedAt};
    }

    void HttpTrace::complete(HttpTraceEntry entry) {
        if (entry.id == 0) {
            append(std::move(entry));
            return;
        }
        finish(entry.id, entry.status, std::move(entry.responseBody), entry.duration);
    }

    void HttpTrace::finish(
      u64 id, i32 status, std::string response, std::optional<std::chrono::milliseconds> duration) {
        {
            std::lock_guard lock(m_mutex);
            auto it = std::ranges::find(m_entries, id, &HttpTraceEntry::id);
            if (it == m_entries.end() || !it->pending) {
                return;
            }
            it->status = status;
            it->responseBody = std::move(response);
            it->duration = duration;
            it->pending = false;
        }
        notifyTraceChange();
    }

    auto HttpTrace::query(const u64 afterId, const size_t limit) const -> std::vector<HttpTraceEntry> {
        std::lock_guard lock(m_mutex);
        // id 按插入序递增，倒序遍历到边界即可停止；返回新的在前
        std::vector<HttpTraceEntry> result;
        for (const auto &entry: m_entries | std::views::reverse) {
            if (entry.id <= afterId) {
                break;
            }
            result.push_back(entry);
            if (result.size() >= limit) {
                break;
            }
        }
        return result;
    }

    auto HttpTrace::find(const u64 id) const -> std::optional<HttpTraceEntry> {
        std::lock_guard lock(m_mutex);
        for (const auto &entry: m_entries | std::views::reverse) {
            if (entry.id == id) {
                return entry;
            }
            if (entry.id < id) {
                break;
            }
        }
        return std::nullopt;
    }

    auto HttpTrace::size() const -> size_t {
        std::lock_guard lock(m_mutex);
        return m_entries.size();
    }

    void HttpTrace::clear() {
        {
            std::lock_guard lock(m_mutex);
            m_entries.clear();
        }
        notifyTraceChange();
    }
} // namespace insoulforge
