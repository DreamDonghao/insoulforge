<script lang="ts" setup>
/**
 * @file LLMConfig.vue
 * @brief LLM 配置管理组件（含 Router LLM / Router Jev 双通道、优先级模型队列与稳定性统计）
 */
import {computed, inject, nextTick, onBeforeUnmount, onMounted, reactive, ref, type Ref} from 'vue'
import type {ApiResponse, LLMConfig, LLMConfigsPayload, LLMPreset, LLMRoleName, ModelSlotStats, RouterJevActionCriteria} from '../../vite-env'

import {confirmDiscard} from '../../composables/useUnsavedChanges'
import {useAdminWebSocket} from '../../composables/useAdminWebSocket'
import {useCoalescedRefresh} from '../../composables/useCoalescedRefresh'
import LLMRequestStats from './LLMRequestStats.vue'
import ModalDialog from '../../components/ModalDialog.vue'
import RequestError from '../../components/RequestError.vue'
import {requestJson, requestError} from '../../utils/api'
import LLMPresetForm from './LLMPresetForm.vue'
import LLMModelForm from './LLMModelForm.vue'
import SlidingTabs from '../../components/SlidingTabs.vue'

const showToast = inject<(msg: string, isError?: boolean) => void>('showToast')

const llmCategories = ['presets', 'router', 'executor', 'executorThinking', 'image', 'asr', 'imageGeneration', 'memory', 'embedding'] as const
const llmLabels: Record<string, string> = {
  presets: '模型预设',
  router: '回复决策',
  executor: '回复生成',
  executorThinking: '深度思考',
  image: '图片识别',
  asr: '语音识别',
  imageGeneration: '图片生成',
  memory: '记忆维护',
  embedding: '向量化'
}
const modelTabs = llmCategories.map(key => ({
  key,
  label: llmLabels[key] || key,
  dividerAfter: key === 'presets'
}))

const useVerticalTabs = ref(false)
let verticalTabsMedia: MediaQueryList | undefined
const updateVerticalTabs = (): void => {
  useVerticalTabs.value = verticalTabsMedia?.matches ?? false
}

const routerChannels: {key: 'routerLlm' | 'routerJev', label: string}[] = [
  {key: 'routerLlm', label: 'Router LLM'},
  {key: 'routerJev', label: 'Router Jev'}
]

const presetIntro = '将常用的接口连接与模型名称保存为预设，即可在各功能中一键选用和快速切换。修改预设并保存后，所有关联该预设的模型将同步更新。'

const roleUsages: Record<LLMRoleName, string> = {
  routerLlm: 'Router 的通用大模型决策通道。私聊直接使用；群聊在未启用 Router Jev、Jev 未采纳或请求失败时使用。',
  routerJev: 'Router 的群聊快速决策通道（可选）。启用后群聊优先请求 Router Jev；结果不明确、置信度不足或请求失败时交由 Router LLM 判断。',
  executor: '对话回复生成与工具调用循环。单轮请求失败时按列表顺序尝试下一模型，下一轮仍从首项开始。',
  executorThinking: '深度思考工具（deep_think）的推理求解阶段，最终回复仍由 Executor 组织。',
  image: '入站图片/动图识别描述及原图问答。',
  asr: '自动转写已启用会话的语音。填写 API 密钥后启用，按顺序使用首项可用服务识别。',
  imageGeneration: '异步文生图与参考图编辑，生成完成后直接发送到会话。',
  memory: '人物记忆提取、会话记忆整理与每日人物档案整理/压缩。',
  embedding: '长期记忆向量化（记忆写入与相似度检索时计算文本向量）。'
}

const selectedCategory: Ref<string> = ref('presets')
const selectedRouterChannel: Ref<'routerLlm' | 'routerJev'> = ref('routerLlm')
const activeRole = computed<LLMRoleName>(() =>
  selectedCategory.value === 'router' ? selectedRouterChannel.value : (selectedCategory.value as LLMRoleName)
)
const pageSubtitle = computed<string>(() =>
  selectedCategory.value === 'presets' ? presetIntro : roleUsages[activeRole.value]
)

const presets = ref<LLMPreset[]>([])
const presetSlot = ref<LLMConfig | null>(null)
const presetDialog = ref<{dirty: boolean, saving: boolean} | null>(null)
const modelForm = ref<{dirty: boolean, saving: boolean, testing?: boolean, slotSummary?: {index: number, count: number}} | null>(null)
const presetUsage = computed(() => {
  const usage = new Map<string, string[]>()
  for (const [role, models] of Object.entries(llmConfigs)) {
    if (!models) continue
    const roleLabel = llmLabels[role] ?? (role === 'routerJev' ? 'Router Jev' : 'Router LLM')
    models.forEach((model, index) => {
      if (!model.presetId) return
      const labels = usage.get(model.presetId) ?? []
      labels.push(models.length > 1 ? `${roleLabel} · #${index + 1}` : roleLabel)
      usage.set(model.presetId, labels)
    })
  }
  return usage
})
const canSwitchModel = (): boolean => {
  if (modelForm.value?.saving) {
    showToast?.('正在保存，请等待完成后再切换', true)
    return false
  }
  if (modelForm.value?.testing) {
    showToast?.('正在测试请求，请等待完成后再切换', true)
    return false
  }
  return confirmDiscard(modelForm.value?.dirty ?? false)
}

const selectCategory = (name: string): void => {
  if (name === selectedCategory.value || !canSwitchModel()) return
  selectedCategory.value = name
  if (useVerticalTabs.value) {
    void nextTick(() => window.scrollTo({top: 0, behavior: 'instant'}))
  }
}

const closePresetDialog = (): void => {
  if (presetDialog.value?.saving) {
    showToast?.('正在保存预设，请等待完成后再关闭', true)
    return
  }
  if (confirmDiscard(presetDialog.value?.dirty ?? false)) presetSlot.value = null
}

const presetCreated = (items: LLMPreset[], selectedId?: string): void => {
  presets.value = items
  if (selectedId && presetSlot.value) presetSlot.value.presetId = selectedId
  presetSlot.value = null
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
const routerJevActionCriteria = ref<RouterJevActionCriteria>()
const requestStats = ref<Record<string, Record<string, ModelSlotStats>>>({})
const clearingStats = ref(false)

const statsProps = computed(() => {
  const slot = modelForm.value?.slotSummary
  if (selectedCategory.value === 'presets' || !slot) return
  return {role: activeRole.value, slot, stats: requestStats.value[activeRole.value], clearing: clearingStats.value}
})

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
    presets.value = data.presets ?? []
    routerJevEnabled.value = Boolean(data.routerJevEnabled)
    routerJevActionCriteria.value = data.routerJevActionCriteria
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

onMounted(() => {
  if (typeof window !== 'undefined' && typeof window.matchMedia === 'function') {
    verticalTabsMedia = window.matchMedia('(min-width: 1280px)')
    updateVerticalTabs()
    verticalTabsMedia.addEventListener('change', updateVerticalTabs)
  }
  void loadConfigs()
})

onBeforeUnmount(() => verticalTabsMedia?.removeEventListener('change', updateVerticalTabs))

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

const updateConfig = (name: string, models: LLMConfig[], enabled?: boolean, actionCriteria?: RouterJevActionCriteria): void => {
  llmConfigs[name as LLMRoleName] = models
  if (name === 'routerJev') {
    if (typeof enabled === 'boolean') routerJevEnabled.value = enabled
    if (actionCriteria) routerJevActionCriteria.value = actionCriteria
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
      showToast?.(slotIndex === null ? '已清空该功能的全部请求统计' : `已清空 #${slotIndex + 1} 的请求统计`)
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
      <p class="page-subtitle">{{ pageSubtitle }}</p>
    </div>

    <RequestError :message="loadError" :busy="loading" @retry="loadConfigs"/>
    <p v-if="loading" role="status">加载中…</p>
    <SlidingTabs v-if="!loadError && !loading" :model-value="selectedCategory" @update:model-value="selectCategory" :items="modelTabs" label="模型功能" id-prefix="model-config" :orientation="useVerticalTabs ? 'vertical' : 'horizontal'">
      <template #aside>
        <LLMRequestStats v-if="useVerticalTabs && statsProps" v-bind="statsProps" aside @clear="clearRoleStats"/>
      </template>
      <template #panel>
        <div v-if="selectedCategory === 'presets'" class="model-panel">
          <LLMPresetForm ref="modelForm" :presets="presets" :usage="presetUsage"
                         @saved="presets = $event"/>
        </div>
        <div v-else :key="selectedCategory" class="model-panel">
          <div v-if="selectedCategory === 'router'" class="role-toolbar">
            <fieldset class="router-channel-group" :disabled="modelForm?.saving || modelForm?.testing">
              <legend class="sr-only">Router 决策通道</legend>
              <label v-for="channel in routerChannels" :key="channel.key"
                     class="channel-option" :class="{checked: selectedRouterChannel === channel.key}">
                <input type="radio" name="router-channel" :value="channel.key"
                       :checked="selectedRouterChannel === channel.key"
                       @change="changeRouterChannel">
                <span>{{ channel.label }}</span>
              </label>
            </fieldset>
          </div>
          <LLMModelForm v-if="llmConfigs[activeRole]" :key="activeRole" ref="modelForm"
                        :name="activeRole" :presets="presets" :initial-models="llmConfigs[activeRole]"
                        :initial-enabled="routerJevEnabled"
                        :initial-action-criteria="routerJevActionCriteria"
                        @saved="updateConfig"
                        @manage-presets="selectCategory('presets')"
                        @create-preset-from-slot="presetSlot = $event"/>
          <LLMRequestStats v-if="!useVerticalTabs && statsProps" v-bind="statsProps" @clear="clearRoleStats"/>
        </div>
      </template>
    </SlidingTabs>
    <ModalDialog v-if="presetSlot" class="preset-overlay" labelledby="preset-dialog-title" @close="closePresetDialog">
      <div class="preset-dialog">
        <h2 id="preset-dialog-title">保存为模型预设</h2>
        <LLMPresetForm ref="presetDialog" :presets="presets" :usage="presetUsage"
                       :initial-seed="{...presetSlot, name: activeRole === 'asr' ? '' : presetSlot.model,
                                       model: activeRole === 'asr' ? '' : presetSlot.model}"
                       @cancel="closePresetDialog" @saved="presetCreated"/>
      </div>
    </ModalDialog>
  </div>
</template>

<style scoped>
.preset-overlay {
  display: grid;
  place-items: center;
  background: rgb(0 0 0 / 45%);
}
.preset-dialog {
  display: flex;
  flex-direction: column;
  width: min(680px, 94vw);
  max-height: 92dvh;
  background: var(--card-bg);
  border-radius: var(--radius-lg);
  overflow: hidden;
}
.preset-dialog h2 { margin: 0; padding: 20px 24px 0; font-size: 18px; }

.model-panel {
  animation: model-panel-enter 160ms ease-out;
}

.role-toolbar {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px 16px;
  max-width: 960px;
  margin-bottom: 12px;
}

.router-channel-group {
  display: inline-flex;
  align-items: center;
  flex-shrink: 0;
  gap: 4px;
  margin: 0;
  padding: 3px;
  border: 1px solid var(--control-border);
  border-radius: var(--radius-sm);
  background: var(--card-bg);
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
