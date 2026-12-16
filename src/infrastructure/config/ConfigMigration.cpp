/// @file ConfigMigration.cpp
/// @brief 配置文件升级；业务读写只使用当前字段。

#include <array>
#include <string_view>
#include <utility>

#include <infrastructure/CommonUtil.hpp>
#include <infrastructure/config/ConfigMigration.hpp>

namespace insoulforge::ConfigStore {
    namespace {
        [[nodiscard]] auto hasConfiguredModelFields(const json &modelConfig) -> bool {
            if (!modelConfig.is_object()) {
                return false;
            }
            return !trim(getStr(modelConfig, "apiKey")).empty() || !trim(getStr(modelConfig, "baseUrl")).empty() ||
                   !trim(getStr(modelConfig, "model")).empty();
        }
    } // namespace

    /// @brief 将早期配置文件字段迁移为当前命名与数组结构。
    auto migrateConfigFile(json &config, const json &defaults) -> bool {
        bool changed = config.erase("version") > 0;
        if (const auto memory = config.find("memory"); memory != config.end() && memory->is_object()) {
            changed = memory->erase("shortTermMemoryMax") > 0 || changed;
            changed = memory->erase("routerWindowTriggerCount") > 0 || changed;
            changed = memory->erase("routerWindowKeepCount") > 0 || changed;
            if (memory->contains("jevWindowSize")) {
                if (!memory->contains("routerWindowSize")) {
                    (*memory)["routerWindowSize"] = (*memory)["jevWindowSize"];
                }
                memory->erase("jevWindowSize");
                changed = true;
            }
        }
        const auto llm = config.find("llm");
        if (llm == config.end() || !llm->is_object()) {
            return changed;
        }

        if (auto legacy = llm->find("sources"); legacy != llm->end() && legacy->is_array()) {
            auto sources = std::move(*legacy);
            llm->erase("sources");
            if (!llm->contains("presets")) {
                (*llm)["presets"] = std::move(sources);
            } else if (auto &presets = llm->at("presets"); presets.is_array()) {
                for (auto &source: sources) {
                    presets.push_back(std::move(source));
                }
            }
            changed = true;
        }

        if (!llm->contains("memory")) {
            json memoryConfig = defaults["llm"]["memory"][0];
            if (const auto executorIt = llm->find("executor"); executorIt != llm->end()) {
                if (executorIt->is_object()) {
                    memoryConfig = *executorIt;
                } else if (executorIt->is_array() && !executorIt->empty() && (*executorIt)[0].is_object()) {
                    memoryConfig = (*executorIt)[0];
                }
            }
            const json &legacyMemory = atOrNull(config, "memory");
            const i32 maxTokens = getInt(legacyMemory, "memoryExtractMaxTokens", 4000);
            memoryConfig["maxTokens"] = maxTokens > 0 ? maxTokens : 4000;
            memoryConfig["temperature"] = 0.4;
            memoryConfig["topP"] = 0.9;
            memoryConfig["timeoutSeconds"] = 180;
            memoryConfig["maxRetries"] = 0;
            (*llm)["memory"] = json::array({std::move(memoryConfig)});
            changed = true;
        }
        if (const auto memory = config.find("memory"); memory != config.end() && memory->is_object()) {
            changed = memory->erase("memoryExtractMaxTokens") > 0 || changed;
        }

        // 旧 router -> routerLlm（先按值取出，避免向 ordered_json 插入新键导致引用失效）
        if (llm->contains("router")) {
            json legacyRouter = std::move((*llm)["router"]);
            llm->erase("router");
            if (!llm->contains("routerLlm")) {
                (*llm)["routerLlm"] =
                  legacyRouter.is_array() ? std::move(legacyRouter) : json::array({std::move(legacyRouter)});
            }
            changed = true;
        }

        // 旧 jev -> routerJev + routerJevEnabled
        if (llm->contains("jev")) {
            json legacyJev = std::move((*llm)["jev"]);
            llm->erase("jev");
            if (legacyJev.is_object()) {
                const bool enabled = legacyJev.contains("enabled") ? getBool(legacyJev, "enabled", false)
                                                                   : !trim(getStr(legacyJev, "apiKey")).empty();
                if (!llm->contains("routerJevEnabled")) {
                    (*llm)["routerJevEnabled"] = enabled;
                }
                legacyJev.erase("enabled");
                if (!llm->contains("routerJev")) {
                    (*llm)["routerJev"] = json::array({std::move(legacyJev)});
                }
            } else if (legacyJev.is_array() && !llm->contains("routerJev")) {
                (*llm)["routerJev"] = std::move(legacyJev);
            }
            changed = true;
        }

        // 旧单对象角色统一包装为数组
        constexpr std::array roles{"routerLlm", "routerJev", "executor", "executorThinking", "image", "asr",
          "imageGeneration", "memory", "embedding"};
        for (const auto *role: roles) {
            if (const auto it = llm->find(role); it != llm->end() && it->is_object()) {
                *it = json::array({std::move(*it)});
                changed = true;
            }
        }

        // 旧 executorFallback 若已填写配置，追加为 executor 数组的第 2 项
        if (llm->contains("executorFallback")) {
            json legacyFallback = std::move((*llm)["executorFallback"]);
            llm->erase("executorFallback");
            if (hasConfiguredModelFields(legacyFallback)) {
                if (!llm->contains("executor") || !(*llm)["executor"].is_array()) {
                    (*llm)["executor"] = defaults["llm"]["executor"];
                }
                (*llm)["executor"].push_back(std::move(legacyFallback));
            }
            changed = true;
        }

        for (const auto *role: roles) {
            const auto roleIt = llm->find(role);
            if (roleIt == llm->end() || !roleIt->is_array()) {
                continue;
            }
            const std::string_view roleName(role);
            for (auto &modelConfig: *roleIt) {
                if (!modelConfig.is_object()) {
                    continue;
                }
                if (modelConfig.contains("sourceId")) {
                    auto sourceId = std::move(modelConfig["sourceId"]);
                    modelConfig.erase("sourceId");
                    if (!modelConfig.contains("presetId")) {
                        modelConfig["presetId"] = std::move(sourceId);
                    }
                    changed = true;
                }
                if (roleName == "imageGeneration" && !modelConfig.contains("apiType")) {
                    modelConfig["apiType"] = "openrouter";
                    changed = true;
                }
                if (roleName == "routerJev" && modelConfig.contains("enabled")) {
                    if (!llm->contains("routerJevEnabled") && modelConfig["enabled"].is_boolean()) {
                        (*llm)["routerJevEnabled"] = modelConfig["enabled"];
                    }
                    modelConfig.erase("enabled");
                    changed = true;
                }
                if (modelConfig.contains("top_P")) {
                    if (!modelConfig.contains("topP")) {
                        modelConfig["topP"] = modelConfig["top_P"];
                    }
                    modelConfig.erase("top_P");
                    changed = true;
                }
                if (roleName == "embedding" || roleName == "routerJev" || roleName == "imageGeneration" ||
                    roleName == "asr") {
                    changed = modelConfig.erase("maxTokens") > 0 || changed;
                    changed = modelConfig.erase("temperature") > 0 || changed;
                    changed = modelConfig.erase("topP") > 0 || changed;
                    changed = modelConfig.erase("reasoningEffort") > 0 || changed;
                }
            }
        }
        return changed;
    }

} // namespace insoulforge::ConfigStore
