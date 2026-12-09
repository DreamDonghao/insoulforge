/// @file ModelStatsStore.cpp
/// @brief 模型槽位请求稳定性统计存储 - 实现

#include <chrono>
#include <shared_mutex>
#include <string>

#include <admin/events/WebSocketManager.hpp>
#include <infrastructure/JsonUtil.hpp>
#include <infrastructure/NumericTypes.hpp>
#include <infrastructure/storage/Database.hpp>
#include <infrastructure/storage/Statement.hpp>
#include <workflow/agent/llm/usage/ModelStatsStore.hpp>

namespace insoulforge::ModelStatsStore {
    namespace {
        constexpr i64 kSecondsPerDay = 86400;

        [[nodiscard]] auto currentEpochSeconds() -> i64 {
            return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
              .count();
        }

        [[nodiscard]] auto computeSuccessRate(const i64 requests, const i64 failures) -> f64 {
            if (requests <= 0) {
                return 0.0;
            }
            const i64 succeeded = requests > failures ? requests - failures : 0;
            return static_cast<f64>(succeeded) * 100.0 / static_cast<f64>(requests);
        }
    } // namespace

    void recordAttempt(const std::string_view role, const size_t slotIndex, const bool succeeded) {
        const auto &db = Database::instance();
        {
            std::unique_lock lock(db.mutex());
            if (db.handle() == nullptr) {
                return;
            }
            const Statement stmt(db.handle(),
              "INSERT INTO llm_request_stats (role, slot_index, succeeded, created_at) VALUES (?, ?, ?, ?)");
            stmt.bind(1, std::string(role));
            stmt.bind(2, static_cast<i64>(slotIndex));
            stmt.bind(3, succeeded ? 1 : 0);
            stmt.bind(4, currentEpochSeconds());
            stmt.exec();
        }
        WebSocketManager::instance().broadcastEvent(
          "llm_request_stats_updated", {{"role", std::string(role)}, {"slot", static_cast<i64>(slotIndex)}});
    }

    auto getAllStats() -> json {
        const auto &db = Database::instance();
        std::shared_lock lock(db.mutex());
        json stats = json::object();
        if (db.handle() == nullptr) {
            return stats;
        }

        const i64 windowStart = currentEpochSeconds() - kSecondsPerDay;
        const Statement stmt(db.handle(),
          "SELECT role, slot_index, COUNT(*), "
          "COALESCE(SUM(CASE WHEN succeeded = 0 THEN 1 ELSE 0 END), 0), "
          "COALESCE(SUM(CASE WHEN created_at >= ? THEN 1 ELSE 0 END), 0), "
          "COALESCE(SUM(CASE WHEN created_at >= ? AND succeeded = 0 THEN 1 ELSE 0 END), 0) "
          "FROM llm_request_stats GROUP BY role, slot_index ORDER BY role, slot_index");
        stmt.bind(1, windowStart);
        stmt.bind(2, windowStart);
        while (stmt.step()) {
            const auto role = stmt.getText(0);
            const auto slotIndex = stmt.getInt(1);
            const auto totalRequests = stmt.getInt64(2);
            const auto totalFailures = stmt.getInt64(3);
            const auto dayRequests = stmt.getInt64(4);
            const auto dayFailures = stmt.getInt64(5);

            stats[role][std::to_string(slotIndex)] = {
              {"totalRequests", totalRequests},
              {"totalFailures", totalFailures},
              {"totalSuccessRate", computeSuccessRate(totalRequests, totalFailures)},
              {"last24hRequests", dayRequests},
              {"last24hFailures", dayFailures},
              {"last24hSuccessRate", computeSuccessRate(dayRequests, dayFailures)},
            };
        }
        return stats;
    }

    void clearStats(const std::optional<std::string_view> role, const std::optional<i32> slotIndex) {
        const auto &db = Database::instance();
        {
            std::unique_lock lock(db.mutex());
            if (db.handle() == nullptr) {
                return;
            }
            if (role && slotIndex) {
                const Statement stmt(db.handle(), "DELETE FROM llm_request_stats WHERE role = ? AND slot_index = ?");
                stmt.bind(1, std::string(*role));
                stmt.bind(2, *slotIndex);
                stmt.exec();
            } else if (role) {
                const Statement stmt(db.handle(), "DELETE FROM llm_request_stats WHERE role = ?");
                stmt.bind(1, std::string(*role));
                stmt.exec();
            } else {
                const Statement stmt(db.handle(), "DELETE FROM llm_request_stats");
                stmt.exec();
            }
        }
        json payload = json::object();
        if (role) {
            payload["role"] = std::string(*role);
        }
        if (slotIndex) {
            payload["slot"] = *slotIndex;
        }
        WebSocketManager::instance().broadcastEvent("llm_request_stats_updated", payload);
    }
} // namespace insoulforge::ModelStatsStore
