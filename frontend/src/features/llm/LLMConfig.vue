<script lang="ts" setup>
/**
 * @file LLMConfig.vue
 * @brief LLM 配置管理组件（含 Router LLM / Router Jev 双通道、优先级模型队列与稳定性统计）
 */
import {computed, inject, onMounted, reactive, ref, type Ref} from 'vue'
import type {ApiResponse, LLMConfig, LLMConfigsPayload, LLMRoleName, ModelSlotStats} from '../../vite-env'

import {confirmDiscard} from '../../composables/useUnsavedChanges'
import {useAdminWebSocket} from '../../composables/useAdminWebSocket'
import {useCoalescedRefresh} from '../../composables/useCoalescedRefresh'
import RequestError from '../../components/RequestError.vue'
import {requestJson, requestError} from '../../utils/api'
import LLMModelForm from './LLMModelForm.vue'
import SlidingTabs from '../../components/SlidingTabs.vue'

const showToast = inject<(msg: string, isError?: boolean) => void>('showToast')

const llmCategories = ['router', 'executor', 'executorThinking', 'image', 'asr', 'imageGeneration', 'memory', 'embedding'] as const
const llmLabels: Record<string, string> = {
  router: '回复决策',
  executor: '回复生成',
  executorThinking: '深度思考',
  image: '图片识别',
  asr: '语音识别',
  imageGeneration: '图片生成',
  memory: '记忆维护',
  embedding: '向量化'
}
const modelTabs = llmCategories.map(key => ({key, label: llmLabels[key] || key}))

const routerChannels: {key: 'routerLlm' | 'routerJev', label: string}[] = [
  {key: 'routerLlm', label: 'Router LLM'},
  {key: 'routerJev', label: 'Router Jev'}
]

const roleUsages: Record<LLMRoleName, string> = {
  routerLlm: 'Router 的通用大模型决策通道。私聊直接使用；群聊在未启用 Router Jev、Jev 未采纳或 Jev 全部请求失败时使用。',
  routerJev: 'Router 的群聊快速决策通道（可选）。启用后群聊优先请求 Router Jev；返回不明确、置信度不足或全部请求失败时交由 Router LLM 判断。',
  executor: '用途：对话回复生成与工具调用循环。单轮请求失败时按列表顺序尝试下一模型，下一轮仍从首项开始。',
  executorThinking: '用途：深度思考工具（deep_think）的推理求解阶段，最终回复仍由 Executor 组织。',
  image: '用途：入站图片/动图识别描述及原图问答。',
  asr: '用途：自动转写已启用会话的语音。填写 API 密钥后启用，按顺序使用首项可用服务识别。',
  imageGeneration: '用途：异步文生图与参考图编辑，生成完成后直接发送到会话。',
  memory: '用途：人物记忆提取、会话记忆整理与每日人物档案整理/压缩。',
  embedding: '用途：长期记忆向量化（记忆写入与相似度检索时计算文本向量）。'
}

const selectedCategory: Ref<string> = ref('router')
const selectedRouterChannel: Ref<'routerLlm' | 'routerJev'> = ref('routerLlm')
const activeRole = computed<LLMRoleName>(() =>
  selectedCategory.value === 'router' ? selectedRouterChannel.value : (selectedCategory.value as LLMRoleName)
)

const modelForm = ref<InstanceType<typeof LLMModelForm> | null>(null)
const canSwitchModel = (): boolean => {
  if (modelForm.value?.saving) {
    showToast?.('正在保存，请等待完成后再切换', true)
    return false
  }
  return confirmDiscard(modelForm.value?.dirty ?? false)
}

const selectCategory = (name: string): void => {
  if (name === selectedCategory.value || !canSwitchModel()) return
  selectedCategory.value = name
}

const selectRouterChannel = (channel: 'routerLlm' | 'routerJev'): void => {
  if (channel !== selectedRouterChannel.value && canSwitchModel()) {
    selectedRouterChannel.value = channel
  }
}

const changeRouterChannel = (event: Event): void => {
  const input = event.currentTarget as HTMLInputElement
  const target = input.value === 'routerJev' ? 'routerJev' : 'routerLlm'
  selectRouterChannel(target)
  input.checked = selectedRouterChannel.value === target
}

const llmConfigs = reactive<Partial<Record<LLMRoleName, LLMConfig[]>>>({})
const routerJevEnabled = ref(false)
const requestStats = ref<Record<string, Record<string, ModelSlotStats>>>({})
const clearingStats = ref(false)

const loading = ref(false)
const loadError = ref('')

const {refresh: refreshStats} = useCoalescedRefresh(async signal => {
  try {
    const resp = await fetch('/admin/api/llm-request-stats', {signal})
    if (signal.aborted || !resp.ok) return
    const data = await resp.json()
    if (!signal.aborted && data && typeof data.stats === 'object' && data.stats !== null) {
      requestStats.value = data.stats
    }
  } catch {
    // 统计刷新失败不打断模型表单编辑
  }
})

const loadConfigs = async (): Promise<void> => {
  if (loading.value) return
  loading.value = true
  try {
    const data = await requestJson<LLMConfigsPayload>('/admin/api/llm-configs')
    if (!data || Array.isArray(data) || typeof data !== 'object' || !Array.isArray(data.routerLlm)) {
      throw new Error('模型配置数据无效')
    }
    routerJevEnabled.value = Boolean(data.routerJevEnabled)
    const roles: LLMRoleName[] = ['routerLlm', 'routerJev', 'executor', 'executorThinking', 'image', 'asr', 'imageGeneration', 'memory', 'embedding']
    for (const role of roles) {
      if (Array.isArray(data[role])) {
        llmConfigs[role] = data[role]
      }
    }
    loadError.value = ''
    void refreshStats()
  } catch (cause) {
    loadError.value = requestError(cause, '模型配置加载失败')
  } finally {
    loading.value = false
  }
}

onMounted(loadConfigs)

useAdminWebSocket(event => {
  try {
    const msg = JSON.parse(event.data)
    if (msg.type === 'llm_request_stats_updated') {
      void refreshStats()
    }
  } catch {
    // ignore malformed events
  }
})

const updateConfig = (name: string, models: LLMConfig[], enabled?: boolean): void => {
  llmConfigs[name as LLMRoleName] = models
  if (name === 'routerJev' && typeof enabled === 'boolean') {
    routerJevEnabled.value = enabled
  }
}

const clearRoleStats = async (slotIndex: number | null): Promise<void> => {
  if (clearingStats.value) return
  const role = activeRole.value
  const params = new URLSearchParams({role})
  if (slotIndex !== null) {
    params.set('slot', String(slotIndex))
  }
  clearingStats.value = true
  try {
    const resp = await fetch(`/admin/api/llm-request-stats?${params.toString()}`, {method: 'DELETE'})
    const data: ApiResponse = await resp.json()
    if (resp.ok && data.success) {
      showToast?.(slotIndex === null ? '已清空当前角色全部请求统计' : `已清空槽位 #${slotIndex + 1} 请求统计`)
      await refreshStats()
    } else {
      showToast?.(data.error || '清空请求统计失败', true)
    }
  } catch {
    showToast?.('清空请求统计失败，请检查网络连接', true)
  } finally {
    clearingStats.value = false
  }
}
</script>

<template>
  <div>
    <div class="page-header">
      <h1 class="page-title">模型配置</h1>
      <p class="page-subtitle">配置各功能使用的优先级模型队列、请求参数及查看稳定性统计</p>
    </div>

    <RequestError :message="loadError" :busy="loading" @retry="loadConfigs"/>
    <p v-if="loading" role="status">加载中…</p>
    <SlidingTabs v-if="!loadError && !loading" :model-value="selectedCategory" @update:model-value="selectCategory" :items="modelTabs" label="模型功能" id-prefix="model-config">
      <template #panel>
        <div :key="selectedCategory" class="model-panel" :class="{'has-router-selector': selectedCategory === 'router'}">
          <header v-if="selectedCategory === 'router'" class="model-panel-header">
            <div>
              <h2>回复决策（Router）</h2>
              <p class="form-hint">{{ roleUsages[activeRole] }}</p>
            </div>
            <fieldset class="router-channel-group" :disabled="modelForm?.saving">
              <legend class="sr-only">Router 决策通道</legend>
              <label v-for="channel in routerChannels" :key="channel.key"
                     class="channel-option" :class="{checked: selectedRouterChannel === channel.key}">
                <input type="radio" name="router-channel" :value="channel.key"
                       :checked="selectedRouterChannel === channel.key"
                       @change="changeRouterChannel">
                <span>{{ channel.label }}</span>
              </label>
            </fieldset>
          </header>
          <p v-else class="form-hint role-hint">{{ roleUsages[activeRole] }}</p>
          <LLMModelForm v-if="llmConfigs[activeRole]" :key="activeRole" ref="modelForm"
                        :name="activeRole" :initial-models="llmConfigs[activeRole]"
                        :initial-enabled="routerJevEnabled"
                        :role-stats="requestStats[activeRole]"
                        :clearing-stats="clearingStats"
                        @saved="updateConfig"
                        @clear-stats="clearRoleStats"/>
        </div>
      </template>
    </SlidingTabs>
  </div>
</template>

<style scoped>
.model-panel {
  animation: model-panel-enter 160ms ease-out;
}

.role-hint {
  margin: 0 0 12px;
}

.model-panel-header {
  display: flex;
  align-items: start;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 12px 24px;
  max-width: 1120px;
  padding: 20px 24px;
  background: var(--card-bg);
  border-radius: var(--radius-md) var(--radius-md) 0 0;
  border-bottom: 1px solid var(--border);
}

.model-panel-header > div {
  flex: 1 1 280px;
}

.model-panel-header h2 {
  margin: 0 0 4px;
  font-size: 16px;
}

.model-panel-header .form-hint {
  margin: 0;
}

.router-channel-group {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  margin: 0;
  padding: 4px;
  border: 1px solid var(--control-border);
  border-radius: var(--radius-sm);
  background: color-mix(in srgb, var(--input-bg) 75%, var(--card-bg));
}

.sr-only {
  position: absolute;
  width: 1px;
  height: 1px;
  padding: 0;
  margin: -1px;
  overflow: hidden;
  clip: rect(0, 0, 0, 0);
  white-space: nowrap;
  border: 0;
}

.channel-option {
  position: relative;
  display: inline-flex;
  align-items: center;
  min-height: 32px;
  padding: 4px 12px;
  border-radius: calc(var(--radius-sm) - 2px);
  font-size: 13px;
  color: var(--text-secondary);
  cursor: pointer;
  user-select: none;
}

.channel-option input {
  position: absolute;
  opacity: 0;
  pointer-events: none;
}

.channel-option.checked {
  background: var(--primary-softer);
  color: var(--primary);
  font-weight: 600;
}

.channel-option:focus-within {
  outline: 2px solid var(--focus-ring);
  outline-offset: 1px;
}

.has-router-selector :deep(.config-section:first-child) {
  border-start-start-radius: 0;
  border-start-end-radius: 0;
}

@media (max-width: 760px) {
  .channel-option {
    min-height: 40px;
    font-size: 15px;
  }
}

@keyframes model-panel-enter {
  from {
    opacity: 0;
    transform: translateY(6px);
  }
  to {
    opacity: 1;
    transform: translateY(0);
  }
}

@media (prefers-reduced-motion: reduce) {
  .model-panel {
    animation: none;
  }
}
</style>
