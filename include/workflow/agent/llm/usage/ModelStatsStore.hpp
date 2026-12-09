/// @file ModelStatsStore.hpp
/// @brief 模型槽位请求稳定性统计存储
/// @details 按 (role, slot_index) 记录每次实际发起的模型 HTTP 请求成功或失败结果，支持查询累计与近 24
/// 小时统计及手动清空。

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include <infrastructure/JsonUtil.hpp>
#include <infrastructure/NumericTypes.hpp>

namespace insoulforge::ModelStatsStore {
    /// @brief 记录单次底层模型请求的成功或失败；数据库未打开时不执行写入。
    /// @param role 规范角色名（如 routerLlm / routerJev / executor 等）
    /// @param slotIndex 该角色模型数组中的 0 基序号
    /// @param succeeded 本次请求（含响应结构及业务解析）是否成功
    void recordAttempt(std::string_view role, size_t slotIndex, bool succeeded);

    /// @brief 查询所有已有记录槽位的累计与近 24 小时请求数、失败数和成功率。
    /// @return 按 role -> 字符串序号映射统计对象的 JSON。
    [[nodiscard]] auto getAllStats() -> json;

    /// @brief 手动清空请求统计记录。
    /// @param role 指定角色名时仅清空该角色；缺省时清空全部角色。
    /// @param slotIndex 同时指定角色名与非负序号时仅清空对应单个槽位。
    void clearStats(std::optional<std::string_view> role = std::nullopt, std::optional<i32> slotIndex = std::nullopt);
} // namespace insoulforge::ModelStatsStore
