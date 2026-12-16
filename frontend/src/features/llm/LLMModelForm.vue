<script lang="ts" setup>
import NavIcon from '../../components/NavIcon.vue'
import {computed, inject, nextTick, ref, type Ref, watch} from 'vue'
import FieldError from '../../components/FieldError.vue'
import FieldHelp from '../../components/FieldHelp.vue'
import {I32_MAX, numberError} from '../../utils/validation'
import {useUnsavedChanges} from '../../composables/useUnsavedChanges'
import type {ApiResponse, LLMConfig, LLMPreset, ModelSlotStats, RouterJevActionCriteria} from '../../vite-env'

const MAX_MODELS_PER_ROLE = 10

const props = defineProps<{
  name: string
  presets?: LLMPreset[]
  initialModels?: LLMConfig[]
  initialConfig?: LLMConfig
  initialEnabled?: boolean
  initialActionCriteria?: RouterJevActionCriteria
  roleStats?: Record<string, ModelSlotStats>
  clearingStats?: boolean
}>()

const emit = defineEmits<{
  saved: [name: string, models: LLMConfig[], enabled?: boolean, actionCriteria?: RouterJevActionCriteria]
  clearStats: [slotIndex: number | null]
  managePresets: []
  createPresetFromSlot: [slot: LLMConfig]
}>()

const showToast = inject<(msg: string, isError?: boolean) => void>('showToast')

const hasParameters = computed(() => !['embedding', 'imageGeneration', 'asr'].includes(props.name))
const hasGenerationParameters = computed(() => hasParameters.value && props.name !== 'routerJev')
const isReplyModel = computed(() => props.name === 'executor')

const createDefaultFallbackSlot = (role: string): LLMConfig => {
  const base: LLMConfig = {
    apiKey: '',
    baseUrl: role === 'routerJev' ? 'https://openrouter.ai/api/alpha' : '',
    path: role === 'routerJev'
      ? '/decisions'
      : role === 'embedding'
        ? '/embeddings'
        : role === 'imageGeneration'
          ? '/images/generations'
          : role === 'asr'
            ? '/v1/tools/asr'
            : '/chat/completions',
    model: role === 'routerJev' ? '~typesafe/jev-latest' : '',
    maxTokens: role === 'routerLlm' ? 100 : role === 'executor' ? 150 : role === 'executorThinking' ? 512 : role === 'memory' ? 4000 : 1024,
    temperature: role === 'routerLlm' ? 0.3 : role === 'memory' ? 0.4 : 0.7,
    topP: 0.9,
    reasoningEffort: '',
    timeoutSeconds: role === 'embedding' ? 30 : role === 'routerJev' ? 10 : role === 'memory' || role === 'imageGeneration' ? 180 : 90,
    maxRetries: 0,
    proxyEnabled: false,
    proxyUrl: '',
  }
  if (role === 'executor') {
    base.promptCacheKeyEnabled = false
    base.sessionMarkerEnabled = false
  }
  if (role === 'routerJev') {
    base.minConfidence = 0.6
  }
  if (role === 'imageGeneration') {
    base.apiType = 'openai'
    base.editPath = '/images/edits'
  }
  return base
}

const normalizeModelsInput = (): LLMConfig[] => {
  if (Array.isArray(props.initialModels) && props.initialModels.length > 0) {
    return props.initialModels.map(item => ({...item}))
  }
  if (props.initialConfig) {
    return [{...props.initialConfig}]
  }
  return [createDefaultFallbackSlot(props.name)]
}

const models = ref<LLMConfig[]>(normalizeModelsInput())
const routerJevEnabled = ref<boolean>(Boolean(props.initialEnabled))
const initialCriteria = (): RouterJevActionCriteria =>
  ({skip: '', reply: '', unclear: '', ...props.initialActionCriteria})
const actionCriteria = ref(initialCriteria())
const criteriaFields = [
  {key: 'skip', label: '跳过回复'},
  {key: 'reply', label: '需要回复'},
  {key: 'unclear', label: '无法确定'}
] as const
const criteriaFieldId = (key: keyof RouterJevActionCriteria): string => `model-router-jev-criteria-${key}`
const activeSlot = ref<number>(0)

const activeConfig = computed<LLMConfig>(() => models.value[activeSlot.value] ?? models.value[0])

const presetFor = (cfg: LLMConfig): LLMPreset | undefined => props.presets?.find(preset => preset.id === cfg.presetId)
const activePreset = computed(() => presetFor(activeConfig.value))
const hasPendingManualCleanup = computed(() =>
  Boolean(activePreset.value && (activeConfig.value.apiKey?.trim() || activeConfig.value.baseUrl?.trim()))
)
const choosePreset = (event: Event): void => {
  showApiKey.value = false
  const id = (event.target as HTMLSelectElement).value
  if (id) activeConfig.value.presetId = id
  else delete activeConfig.value.presetId
}
const detachPresetToManual = (): void => {
  const preset = activePreset.value
  if (!preset) return
  showApiKey.value = false
  activeConfig.value.apiKey = preset.apiKey ?? ''
  activeConfig.value.baseUrl = preset.baseUrl ?? ''
  if (preset.path?.trim()) activeConfig.value.path = preset.path.trim()
  if (props.name !== 'asr' && preset.model?.trim()) activeConfig.value.model = preset.model.trim()
  activeConfig.value.proxyEnabled = Boolean(preset.proxyEnabled)
  activeConfig.value.proxyUrl = preset.proxyUrl ?? ''
  delete activeConfig.value.presetId
}

watch(() => activeConfig.value?.apiType, type => {
  if (props.name !== 'imageGeneration' || !activeConfig.value) return
  if (type === 'openai' && activeConfig.value.path === '/images') activeConfig.value.path = '/images/generations'
  if (type === 'openrouter' && activeConfig.value.path === '/images/generations') activeConfig.value.path = '/images'
})

const serializeState = (items: LLMConfig[], enabled: boolean, criteria: RouterJevActionCriteria): string =>
  JSON.stringify(props.name === 'routerJev' ? {enabled, actionCriteria: criteria, models: items} : {models: items})

const saving: Ref<boolean> = ref(false)
const savedState = ref<string>(serializeState(models.value, routerJevEnabled.value, actionCriteria.value))
const dirty = computed(() => serializeState(models.value, routerJevEnabled.value, actionCriteria.value) !== savedState.value)
useUnsavedChanges(() => dirty.value, () => saving.value)

const showApiKey: Ref<boolean> = ref(false)
const rangeHintsDismissed = ref(false)
const submitted = ref(false)
const touched = ref<Record<string, boolean>>({})

watch([() => props.initialModels, () => props.initialConfig, () => props.initialEnabled, () => props.initialActionCriteria], () => {
  const preserveDraft = dirty.value || saving.value
  const incoming = normalizeModelsInput()
  const incomingEnabled = Boolean(props.initialEnabled)
  const incomingCriteria = initialCriteria()
  savedState.value = serializeState(incoming, incomingEnabled, incomingCriteria)
  if (!preserveDraft) {
    models.value = incoming
    routerJevEnabled.value = incomingEnabled
    actionCriteria.value = incomingCriteria
    if (activeSlot.value >= models.value.length) {
      activeSlot.value = Math.max(0, models.value.length - 1)
    }
  }
})

type NumericModelKey = 'timeoutSeconds' | 'maxRetries' | 'maxTokens' | 'temperature' | 'topP' | 'minConfidence'
interface NumericModelField {
  key: NumericModelKey
  label: string
  hint: string
  help: string
  minimum: number
  maximum: number
  step: number | 'any'
}

const requestFields: NumericModelField[] = [
  {key: 'timeoutSeconds', label: '请求超时（秒）', hint: '1～3600 秒，整数。', help: '每次尝试独立计时，保存后对后续请求生效。', minimum: 1, maximum: 3600, step: 1},
  {key: 'maxRetries', label: '失败重试次数', hint: '0～10 次，整数。', help: '不包含首次请求；0 表示不重试，重试耗尽或业务解析失败后切换下一模型。', minimum: 0, maximum: 10, step: 1},
]
const generationFields: NumericModelField[] = [
  {key: 'maxTokens', label: '最大输出 Token', hint: '1～2147483647 Token，整数。', help: '实际输出上限受模型支持范围限制。', minimum: 1, maximum: I32_MAX, step: 1},
  {key: 'temperature', label: '温度（Temperature）', hint: '0～2，允许小数。', help: '具体支持范围以模型为准。', minimum: 0, maximum: 2, step: 'any'},
  {key: 'topP', label: '采样范围（Top P）', hint: '0～1，允许小数。', help: '', minimum: 0, maximum: 1, step: 'any'},
]
const decisionFields: NumericModelField[] = [
  {key: 'minConfidence', label: '最低置信度', hint: '0～1，允许小数。', help: '低于此值时不采纳该节点结果，直接交由 Router LLM 判断，默认 0.60。', minimum: 0, maximum: 1, step: 'any'},
]
const parameterFields = computed(() => hasGenerationParameters.value ? generationFields : props.name === 'routerJev' ? decisionFields : [])

const slotFieldId = (slotIndex: number, key: string): string => `model-${props.name}-${slotIndex}-${key}`
const fieldId = (key: string): string => slotFieldId(activeSlot.value, key)

const validateSlot = (cfg: LLMConfig, slotIndex: number): Record<string, string> => {
  const id = (key: string): string => slotFieldId(slotIndex, key)
  const result: Record<string, string> = {
    [id('timeoutSeconds')]: numberError(cfg.timeoutSeconds, 1, 3600)
  }
  if (props.name !== 'asr') {
    result[id('maxRetries')] = numberError(cfg.maxRetries, 0, 10)
  } else if (!cfg.presetId && cfg.apiKey?.trim()) {
    if (!cfg.baseUrl?.trim()) result[id('baseUrl')] = '请输入接口地址'
    if (!cfg.path?.trim()) result[id('path')] = '请输入请求路径'
  }
  if (hasGenerationParameters.value) {
    result[id('maxTokens')] = numberError(cfg.maxTokens, 1, I32_MAX)
    result[id('temperature')] = numberError(cfg.temperature, 0, 2, false)
    result[id('topP')] = numberError(cfg.topP, 0, 1, false)
  }
  if (props.name === 'routerJev') result[id('minConfidence')] = numberError(cfg.minConfidence, 0, 1, false)
  if (props.name === 'imageGeneration' && cfg.apiType === 'openai' && !cfg.editPath?.trim()) {
    result[id('editPath')] = '请输入编辑路径'
  }
  if (cfg.presetId) {
    if (props.presets && !presetFor(cfg)) {
      result[id('presetId')] = '关联的模型预设不存在，请重新选择或改为单独填写'
    }
    return result
  }
  if (cfg.baseUrl?.trim()) {
    try {
      const url = new URL(cfg.baseUrl)
      if (!['http:', 'https:'].includes(url.protocol) || !url.hostname) throw new Error()
    } catch {
      result[id('baseUrl')] = '请输入有效的 HTTP 或 HTTPS 接口地址'
    }
  }
  if (cfg.proxyEnabled) {
    const address = cfg.proxyUrl?.trim()
    if (!address) {
      result[id('proxyUrl')] = '请输入代理地址'
    } else {
      try {
        const url = new URL(address)
        if (!/^http:\/\/(?:[\w.-]+|\[[0-9a-f:.]+\])(?::\d+)?\/?$/i.test(address) || url.port === '0') {
          throw new Error()
        }
      } catch {
        result[id('proxyUrl')] = '请输入有效的 HTTP 代理地址，如 http://proxy.example.com:8080'
      }
    }
  }
  return result
}

const criteriaErrors = computed<Record<string, string>>(() => {
  const result: Record<string, string> = {}
  if (props.name === 'routerJev') {
    for (const {key} of criteriaFields) {
      if (!actionCriteria.value[key].trim()) result[criteriaFieldId(key)] = '请输入判定文案'
    }
  }
  return result
})

const allErrors = computed<Record<string, string>>(() => {
  const combined = {...criteriaErrors.value}
  models.value.forEach((cfg, idx) => {
    for (const [key, msg] of Object.entries(validateSlot(cfg, idx))) {
      if (msg) combined[key] = msg
    }
  })
  return combined
})

const errors = computed<Record<string, string>>(() =>
  Object.fromEntries(
    Object.entries(allErrors.value).filter(([id, msg]) => Boolean(msg && (submitted.value || touched.value[id])))
  )
)

const touchField = (id: string): void => {
  touched.value[id] = true
}

const fieldAttrs = (id: string, hintId?: string) => {
  const invalid = Boolean(errors.value[id])
  const describedBy = [hintId, invalid ? `${id}-error` : ''].filter(Boolean).join(' ')
  return {
    id,
    'aria-invalid': invalid ? true : undefined,
    'aria-describedby': describedBy || undefined,
    onBlur: () => touchField(id)
  }
}

const validateForm = async (): Promise<boolean> => {
  submitted.value = true
  const firstCriteriaError = Object.keys(criteriaErrors.value)[0]
  if (firstCriteriaError) {
    if (typeof document !== 'undefined') {
      document.getElementById(firstCriteriaError)?.focus()
    }
    return false
  }
  for (let idx = 0; idx < models.value.length; idx++) {
    const slotErrors = Object.entries(validateSlot(models.value[idx], idx)).filter(([, msg]) => Boolean(msg))
    if (slotErrors.length > 0) {
      if (activeSlot.value !== idx) {
        activeSlot.value = idx
        await nextTick()
      }
      if (typeof document !== 'undefined') {
        document.getElementById(slotErrors[0][0])?.focus?.()
      }
      return false
    }
  }
  return true
}

const selectSlot = (index: number): void => {
  if (index >= 0 && index < models.value.length) {
    activeSlot.value = index
    showApiKey.value = false
  }
}

const addModelSlot = (): void => {
  if (saving.value || models.value.length >= MAX_MODELS_PER_ROLE) return
  models.value.push(createDefaultFallbackSlot(props.name))
  activeSlot.value = models.value.length - 1
  showApiKey.value = false
}

const removeModelSlot = (index: number = activeSlot.value): void => {
  if (saving.value || models.value.length <= 1 || index < 0 || index >= models.value.length) return
  models.value.splice(index, 1)
  if (activeSlot.value >= models.value.length) {
    activeSlot.value = models.value.length - 1
  }
  showApiKey.value = false
}

const moveModelSlot = (offset: -1 | 1): void => {
  const current = activeSlot.value
  const target = current + offset
  if (saving.value || target < 0 || target >= models.value.length) return
  const next = [...models.value]
  ;[next[current], next[target]] = [next[target], next[current]]
  models.value = next
  activeSlot.value = target
}

const slotTitle = (index: number): string => `模型${index + 1}`

const slotBadgeText = (cfg: LLMConfig): string => {
  if (props.name === 'asr') {
    if (cfg.presetId) return presetFor(cfg)?.name ?? '预设不存在'
    if (!cfg.apiKey?.trim()) return '未配置'
    try {
      return cfg.baseUrl?.trim() ? new URL(cfg.baseUrl.trim()).host : '已填密钥'
    } catch {
      return cfg.baseUrl?.trim() || '已填密钥'
    }
  }
  return presetFor(cfg)?.model?.trim() || cfg.model?.trim() || '未配置'
}

const currentSlotStats = computed<ModelSlotStats>(() => {
  const raw = props.roleStats?.[String(activeSlot.value)]
  return raw ?? {
    totalRequests: 0,
    totalFailures: 0,
    totalSuccessRate: 0,
    last24hRequests: 0,
    last24hFailures: 0,
    last24hSuccessRate: 0,
  }
})

const hasAnyRoleStats = computed<boolean>(() =>
  Boolean(props.roleStats && Object.values(props.roleStats).some(item => item.totalRequests > 0))
)

const fmtCount = (n: number): string => n.toLocaleString()
const fmtRate = (requests: number, rate: number): string => requests > 0 ? `${rate.toFixed(1)}%` : '—'

const sanitizeSlotForSubmit = (item: LLMConfig): Partial<LLMConfig> => {
  const copy: Partial<LLMConfig> = {...item}
  if (copy.presetId) {
    delete copy.apiKey
    delete copy.baseUrl
    delete copy.proxyEnabled
    delete copy.proxyUrl
  }
  delete copy.name
  delete copy.enabled
  if (props.name === 'asr') {
    delete copy.model
    delete copy.maxRetries
  }
  if (!isReplyModel.value) {
    delete copy.promptCacheKeyEnabled
    delete copy.sessionMarkerEnabled
  }
  if (!hasGenerationParameters.value) {
    delete copy.maxTokens
    delete copy.temperature
    delete copy.topP
    delete copy.reasoningEffort
  }
  if (props.name !== 'routerJev') {
    delete copy.minConfidence
  }
  if (props.name !== 'imageGeneration') {
    delete copy.apiType
    delete copy.editPath
  }
  return copy
}

const saveLLMConfig = async (): Promise<void> => {
  if (saving.value || !(await validateForm())) return
  const snapshotModels = models.value.map(item => ({...item}))
  const snapshotEnabled = routerJevEnabled.value
  const snapshotCriteria = {...actionCriteria.value}
  const name = props.name
  saving.value = true
  try {
    const payload: Record<string, unknown> = {
      name,
      models: snapshotModels.map(sanitizeSlotForSubmit),
    }
    if (name === 'routerJev') {
      payload.enabled = snapshotEnabled
      payload.actionCriteria = snapshotCriteria
    }
    const resp = await fetch('/admin/api/llm-config', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify(payload)
    })
    const data: ApiResponse = await resp.json()
    if (resp.ok && data.success) {
      showToast?.('模型配置已保存')
      const unchanged = serializeState(models.value, routerJevEnabled.value, actionCriteria.value) ===
        serializeState(snapshotModels, snapshotEnabled, snapshotCriteria)
      for (const item of snapshotModels) {
        if (item.presetId) Object.assign(item, {apiKey: '', baseUrl: '', proxyEnabled: false, proxyUrl: ''})
      }
      if (unchanged) models.value = snapshotModels.map(item => ({...item}))
      savedState.value = serializeState(snapshotModels, snapshotEnabled, snapshotCriteria)
      if (name === 'routerJev') {
        emit('saved', name, snapshotModels, snapshotEnabled, snapshotCriteria)
      } else {
        emit('saved', name, snapshotModels)
      }
    } else {
      showToast?.(data.error || '保存失败', true)
    }
  } catch {
    showToast?.('保存失败，请检查网络连接', true)
  } finally {
    saving.value = false
  }
}

defineExpose({dirty, saving, models, activeSlot, activeConfig, activePreset, routerJevEnabled, choosePreset, detachPresetToManual, addModelSlot, removeModelSlot, moveModelSlot, selectSlot, saveLLMConfig})
</script>

<template>
  <form class="model-config" :class="{'range-hints-dismissed': rangeHintsDismissed}" novalidate
        @focusin="rangeHintsDismissed = false" @keydown.esc="rangeHintsDismissed = true" @submit.prevent="saveLLMConfig">
    <section v-if="name === 'routerJev'" class="config-section">
      <div class="form-group checkbox-field">
        <div class="checkbox-description">
          <label :for="`model-${name}-enabled`" class="form-label">启用 Router Jev</label>
          <p :id="`model-${name}-enabled-hint`" class="setting-summary">开启后群聊先按下方顺序请求 Router Jev；关闭后直接由 Router LLM 判断，已填写的配置会保留。</p>
        </div>
        <input :id="`model-${name}-enabled`" v-model="routerJevEnabled" type="checkbox" :disabled="saving" :aria-describedby="`model-${name}-enabled-hint`">
      </div>
    </section>

    <section v-if="name === 'routerJev'" class="config-section" aria-labelledby="model-router-jev-criteria-title">
      <div class="section-header">
        <h2 id="model-router-jev-criteria-title" class="section-title">回复判定文案</h2>
        <FieldHelp id="model-router-jev-criteria-help" label="回复判定文案">
          所有 Router Jev 候选模型共用。保存后从下一次判定起生效。在文案中使用 <code v-pre>{botName}</code> 可引用当前机器人名称。
          判定为无法确定时，会交由 Router LLM 判断。
        </FieldHelp>
      </div>
      <div v-for="field in criteriaFields" :key="field.key" class="form-group">
        <label :for="criteriaFieldId(field.key)" class="form-label">{{ field.label }}</label>
        <textarea v-bind="fieldAttrs(criteriaFieldId(field.key))" v-model="actionCriteria[field.key]"
                  class="form-input criteria-input" rows="3" :disabled="saving" required></textarea>
        <FieldError :field="criteriaFieldId(field.key)" :message="errors[criteriaFieldId(field.key)]"/>
      </div>
    </section>

    <section class="config-section slot-chain-section" aria-label="模型优先级列表">
      <div class="slot-bar">
        <div class="slot-bar-label">
          <h2 class="section-title slot-bar-title">优先级队列</h2>
          <FieldHelp :id="`model-${name}-queue-help`" label="优先级队列">
            前序模型重试耗尽或业务内容解析失败后，自动依次切换到下一项；未填写完整接口信息的项会自动跳过。
          </FieldHelp>
        </div>
        <div class="slot-pills" role="tablist" aria-label="候选模型切换">
          <button v-for="(item, idx) in models" :key="idx" type="button" role="tab"
                  class="slot-pill" :class="{active: idx === activeSlot}"
                  :aria-selected="idx === activeSlot"
                  @click="selectSlot(idx)">
            <span class="slot-pill-order">{{ slotTitle(idx) }}</span>
            <span v-if="presetFor(item) && name !== 'asr'" class="slot-pill-preset">{{ presetFor(item)?.name }}</span>
            <code class="slot-pill-model">{{ slotBadgeText(item) }}</code>
          </button>
          <button type="button" class="slot-add-btn"
                  :disabled="saving || models.length >= MAX_MODELS_PER_ROLE" @click="addModelSlot">
            + 添加模型
          </button>
        </div>
        <div v-if="models.length > 1" class="slot-action-buttons">
          <button type="button" class="btn btn-secondary btn-sm" :disabled="saving || activeSlot === 0" @click="moveModelSlot(-1)">上移</button>
          <button type="button" class="btn btn-secondary btn-sm" :disabled="saving || activeSlot >= models.length - 1" @click="moveModelSlot(1)">下移</button>
          <button type="button" class="btn btn-danger btn-sm" :disabled="saving || models.length <= 1" @click="removeModelSlot(activeSlot)">删除</button>
        </div>
      </div>
    </section>

    <section class="config-section">
      <div class="section-header">
        <h2 class="section-title">接口与模型</h2>
        <span v-if="models.length > 1" class="slot-context-tag">{{ slotTitle(activeSlot) }}</span>
      </div>
      <div v-if="name === 'imageGeneration'" class="form-group">
        <label :for="fieldId('apiType')" class="form-label">接口类型</label>
        <select v-bind="fieldAttrs(fieldId('apiType'))" :disabled="saving" v-model="activeConfig.apiType" class="form-input">
          <option value="openai">OpenAI / CLIProxyAPI</option>
          <option value="openrouter">OpenRouter</option>
        </select>
        <FieldError :field="fieldId('apiType')" :message="errors[fieldId('apiType')]"/>
      </div>
      <div v-if="name === 'imageGeneration' && activeConfig.apiType === 'openai'" class="form-group">
        <label :for="fieldId('editPath')" class="form-label">编辑路径（Edit Path）</label>
        <input v-bind="fieldAttrs(fieldId('editPath'))" :disabled="saving" v-model="activeConfig.editPath" class="form-input" placeholder="/images/edits" type="text">
        <FieldError :field="fieldId('editPath')" :message="errors[fieldId('editPath')]"/>
      </div>
      <div class="form-group">
        <div class="field-label">
          <label :for="fieldId('presetId')" class="form-label">模型预设</label>
          <FieldHelp :id="fieldId('presetId-help')" label="模型预设">
            选用预设后，API 密钥、接口地址和出站代理由预设统一提供；若预设中填写了模型名称或请求路径，也会优先使用预设值。
          </FieldHelp>
        </div>
        <select v-bind="fieldAttrs(fieldId('presetId'))" :value="activeConfig.presetId || ''" class="form-input" :disabled="saving" @change="choosePreset">
          <option value="">不使用预设（单独填写）</option>
          <option v-if="activeConfig.presetId && !activePreset" :value="activeConfig.presetId">预设不存在</option>
          <option v-for="preset in presets" :key="preset.id" :value="preset.id">
            {{ preset.name }}{{ preset.model?.trim() && name !== 'asr' ? ' · ' + preset.model.trim() : '' }}
          </option>
        </select>
        <div class="preset-inline-actions">
          <button v-if="!activeConfig.presetId && activeConfig.baseUrl?.trim() && activeConfig.apiKey?.trim()"
                  type="button" class="btn btn-secondary btn-sm" :disabled="saving"
                  @click="emit('createPresetFromSlot', activeConfig)">
            保存为预设
          </button>
          <button type="button" class="btn btn-secondary btn-sm" :disabled="saving" @click="emit('managePresets')">
            {{ presets?.length ? '管理预设' : '新建预设' }}
          </button>
        </div>
        <FieldError :field="fieldId('presetId')" :message="errors[fieldId('presetId')]"/>
      </div>
      <div v-if="activePreset" class="preset-summary" role="region" aria-label="当前预设生效信息">
        <div class="preset-summary-main">
          <div class="preset-summary-items">
            <span class="preset-summary-item">
              <span class="preset-summary-label">接口</span>
              <code>{{ activePreset.baseUrl }}{{ activePreset.path?.trim() || '' }}</code>
            </span>
            <span v-if="name !== 'asr' && activePreset.model?.trim()" class="preset-summary-item">
              <span class="preset-summary-label">模型</span>
              <code>{{ activePreset.model.trim() }}</code>
            </span>
            <span class="preset-summary-item">
              <span class="preset-summary-label">连接</span>
              <span>{{ activePreset.proxyEnabled ? '使用代理' : '直连' }} · 密钥由预设提供</span>
            </span>
          </div>
          <p v-if="hasPendingManualCleanup" class="preset-cleanup-hint">
            保存后将改由预设统一管理连接设置，当前模型原有的独立密钥、接口地址与代理设置将被清除。
          </p>
        </div>
        <button type="button" class="btn btn-secondary btn-sm preset-detach-btn" :disabled="saving" @click="detachPresetToManual">
          转为单独填写
        </button>
      </div>
      <div v-if="!activePreset && !activeConfig.presetId" class="form-group">
        <label :for="fieldId('apiKey')" class="form-label">API 密钥</label>
        <div class="secret-input">
          <input v-bind="fieldAttrs(fieldId('apiKey'))" :disabled="saving" v-model="activeConfig.apiKey" :type="showApiKey ? 'text' : 'password'" class="form-input" placeholder="sk-...">
          <button class="secret-toggle" type="button" :aria-controls="fieldId('apiKey')" :aria-pressed="showApiKey"
                  :aria-label="showApiKey ? '隐藏 API 密钥' : '显示 API 密钥'" :title="showApiKey ? '隐藏 API 密钥' : '显示 API 密钥'"
                  @click="showApiKey = !showApiKey"><NavIcon :name="showApiKey ? 'eye-off' : 'eye'"/></button>
        </div>
        <FieldError :field="fieldId('apiKey')" :message="errors[fieldId('apiKey')]"/>
      </div>
      <div v-if="!activePreset && !activeConfig.presetId" class="form-group">
        <label :for="fieldId('baseUrl')" class="form-label">接口地址（Base URL）</label>
        <input v-bind="fieldAttrs(fieldId('baseUrl'))" :disabled="saving" v-model="activeConfig.baseUrl" class="form-input" :placeholder="name === 'asr' ? 'https://api.deepseek.com' : 'https://api.example.com'" type="text">
        <FieldError :field="fieldId('baseUrl')" :message="errors[fieldId('baseUrl')]"/>
      </div>
      <div v-if="!activePreset?.path?.trim()" class="form-group">
        <label :for="fieldId('path')" class="form-label">{{ name === 'imageGeneration' ? '生成路径（Path）' : '请求路径（Path）' }}</label>
        <input v-bind="fieldAttrs(fieldId('path'))" :disabled="saving" v-model="activeConfig.path" class="form-input" :placeholder="name === 'asr' ? '/v1/tools/asr' : '/v1/chat/completions'" type="text">
        <FieldError :field="fieldId('path')" :message="errors[fieldId('path')]"/>
      </div>
      <div v-if="name !== 'asr' && !activePreset?.model?.trim()" class="form-group">
        <label :for="fieldId('model')" class="form-label">模型名称</label>
        <input v-bind="fieldAttrs(fieldId('model'))" :disabled="saving" v-model="activeConfig.model" class="form-input" placeholder="gpt-4" type="text">
        <FieldError :field="fieldId('model')" :message="errors[fieldId('model')]"/>
      </div>
      <div v-if="!activePreset && !activeConfig.presetId" class="form-group checkbox-field">
        <div class="checkbox-description">
          <label :for="fieldId('proxyEnabled')" class="form-label">启用出站代理</label>
          <p :id="fieldId('proxyEnabled') + '-hint'" class="setting-summary">关闭时直连，已填写的地址会保留。</p>
        </div>
        <input :id="fieldId('proxyEnabled')" v-model="activeConfig.proxyEnabled" type="checkbox" :disabled="saving" :aria-describedby="fieldId('proxyEnabled') + '-hint'">
      </div>
      <div v-if="!activePreset && !activeConfig.presetId && activeConfig.proxyEnabled" class="form-group">
        <label :for="fieldId('proxyUrl')" class="form-label">代理地址</label>
        <input v-bind="fieldAttrs(fieldId('proxyUrl'), fieldId('proxyUrl') + '-hint')" v-model="activeConfig.proxyUrl" :disabled="saving" class="form-input" placeholder="http://proxy.example.com:8080" type="text" required>
        <p :id="fieldId('proxyUrl') + '-hint'" class="form-hint">使用无需认证的 HTTP 代理。访问 HTTPS 接口时，代理须支持 CONNECT。</p>
        <FieldError :field="fieldId('proxyUrl')" :message="errors[fieldId('proxyUrl')]"/>
      </div>
      <div v-for="field in (name === 'asr' ? requestFields.slice(0, 1) : requestFields)" :key="field.key" class="form-group numeric-field">
        <div v-if="field.help" class="field-label">
          <label :for="fieldId(field.key)" class="form-label">{{ field.label }}</label>
          <FieldHelp :id="fieldId(field.key + '-details')" :label="field.label">{{ field.help }}</FieldHelp>
        </div>
        <label v-else :for="fieldId(field.key)" class="form-label">{{ field.label }}</label>
        <input v-bind="fieldAttrs(fieldId(field.key), fieldId(field.key) + '-hint')" :disabled="saving" v-model.number="activeConfig[field.key]" class="form-input" type="number" :min="field.minimum" :max="field.maximum" :step="field.step">
        <p :id="fieldId(field.key) + '-hint'" class="form-hint range-hint">{{ field.hint }}</p>
        <FieldError :field="fieldId(field.key)" :message="errors[fieldId(field.key)]"/>
      </div>
      <p v-if="name === 'imageGeneration'" class="important-note">生图超时不代表服务端未完成，开启重试或自动切换到备用模型可能重复生成并计费，默认不重试。</p>
      <p v-if="name === 'embedding'" class="important-note">配置多个向量化节点时，请确保主备节点使用相同向量模型（一致的向量空间与维度），否则新旧长期记忆无法互相检索。</p>
    </section>

    <section v-if="hasParameters" class="config-section">
      <h2 class="section-title">{{ name === 'routerJev' ? '决策参数' : '生成参数' }}</h2>
      <div v-for="field in parameterFields" :key="field.key" class="form-group numeric-field">
        <div v-if="field.help" class="field-label">
          <label :for="fieldId(field.key)" class="form-label">{{ field.label }}</label>
          <FieldHelp :id="fieldId(field.key + '-details')" :label="field.label">{{ field.help }}</FieldHelp>
        </div>
        <label v-else :for="fieldId(field.key)" class="form-label">{{ field.label }}</label>
        <input v-bind="fieldAttrs(fieldId(field.key), fieldId(field.key) + '-hint')" :disabled="saving" v-model.number="activeConfig[field.key]" class="form-input" type="number" :min="field.minimum" :max="field.maximum" :step="field.step">
        <p :id="fieldId(field.key) + '-hint'" class="form-hint range-hint">{{ field.hint }}</p>
        <FieldError :field="fieldId(field.key)" :message="errors[fieldId(field.key)]"/>
      </div>
      <div v-if="isReplyModel" class="form-group checkbox-field">
        <div class="checkbox-description">
          <div class="field-label">
            <label :for="fieldId('promptCacheKeyEnabled')" class="form-label">发送提示词缓存键</label>
            <FieldHelp :id="fieldId('promptCacheKeyEnabled-details')" label="发送提示词缓存键">默认关闭。开启后发送按会话生成的 prompt_cache_key，例如 insoulforge:executor:group:123456。</FieldHelp>
          </div>
          <p :id="fieldId('promptCacheKeyEnabled') + '-hint'" class="setting-summary">需接口支持，是否命中缓存由服务端决定。</p>
        </div>
        <input :id="fieldId('promptCacheKeyEnabled')" v-model="activeConfig.promptCacheKeyEnabled" type="checkbox" :disabled="saving" :aria-describedby="fieldId('promptCacheKeyEnabled') + '-hint'">
      </div>
      <div v-if="isReplyModel" class="form-group checkbox-field">
        <div class="checkbox-description">
          <div class="field-label">
            <label :for="fieldId('sessionMarkerEnabled')" class="form-label">首条用户消息发送会话标识</label>
            <FieldHelp :id="fieldId('sessionMarkerEnabled-details')" label="首条用户消息发送会话标识">默认关闭。开启后在系统消息后插入独立的会话标识，例如 insoulforge:executor:group:123456，原对话上下文紧随其后。</FieldHelp>
          </div>
          <p :id="fieldId('sessionMarkerEnabled') + '-hint'" class="setting-summary">适用于按首条用户消息识别会话的接口。</p>
        </div>
        <input :id="fieldId('sessionMarkerEnabled')" v-model="activeConfig.sessionMarkerEnabled" type="checkbox" :disabled="saving" :aria-describedby="fieldId('sessionMarkerEnabled') + '-hint'">
      </div>
      <div v-if="hasGenerationParameters" class="form-group">
        <div class="field-label">
          <label :for="fieldId('reasoningEffort')" class="form-label">思考强度（Reasoning Effort）</label>
          <FieldHelp :id="fieldId('reasoningEffort') + '-hint'" label="思考强度">各模型支持的选项不同，部分模型不支持关闭思考；不发送则使用服务端默认值。</FieldHelp>
        </div>
        <select v-bind="fieldAttrs(fieldId('reasoningEffort'), fieldId('reasoningEffort') + '-hint')" :disabled="saving" v-model="activeConfig.reasoningEffort" class="form-input">
          <option value="">不发送（默认）</option>
          <option value="none">关闭思考 (none)</option>
          <option value="minimal">极低强度 (minimal)</option>
          <option value="low">低强度 (low)</option>
          <option value="medium">中等思考 (medium)</option>
          <option value="high">深度思考 (high)</option>
          <option value="xhigh">极高强度 (xhigh)</option>
          <option value="max">最大强度 (max)</option>
        </select>
        <FieldError :field="fieldId('reasoningEffort')" :message="errors[fieldId('reasoningEffort')]"/>
      </div>
    </section>

    <div class="save-actions">
      <button :disabled="saving" class="btn btn-primary" type="submit">{{ saving ? '保存中...' : '保存配置' }}</button>
      <p class="save-hint" :class="{'has-changes': dirty}" role="status">{{ dirty ? '有未保存的修改' : '修改后需保存' }}</p>
    </div>

    <section class="config-section stats-section" aria-label="请求稳定性统计" :data-slot="`${name}:${activeSlot}`">
      <div class="stats-row">
        <div class="stats-heading">
          <h2 class="section-title stats-title">请求稳定性</h2>
          <span v-if="models.length > 1" class="slot-context-tag">{{ slotTitle(activeSlot) }}</span>
          <FieldHelp :id="`model-${name}-${activeSlot}-stats-help`" label="请求稳定性">
            按队列顺位统计每次实际发起的请求（含重试）；修改模型名称不会清空记录，删除末尾模型后历史记录仍保留。
          </FieldHelp>
        </div>
        <div class="stats-inline">
          <div class="stat-group">
            <span class="stat-group-label">近 24 小时</span>
            <span class="stat-item">请求 <strong>{{ fmtCount(currentSlotStats.last24hRequests) }}</strong></span>
            <span class="stat-item">失败 <strong :class="{'has-failures': currentSlotStats.last24hFailures > 0}">{{ fmtCount(currentSlotStats.last24hFailures) }}</strong></span>
            <span class="stat-item">成功率 <strong>{{ fmtRate(currentSlotStats.last24hRequests, currentSlotStats.last24hSuccessRate) }}</strong></span>
          </div>
          <div class="stat-group">
            <span class="stat-group-label">累计</span>
            <span class="stat-item">请求 <strong>{{ fmtCount(currentSlotStats.totalRequests) }}</strong></span>
            <span class="stat-item">失败 <strong :class="{'has-failures': currentSlotStats.totalFailures > 0}">{{ fmtCount(currentSlotStats.totalFailures) }}</strong></span>
            <span class="stat-item">成功率 <strong>{{ fmtRate(currentSlotStats.totalRequests, currentSlotStats.totalSuccessRate) }}</strong></span>
          </div>
        </div>
        <div class="stats-actions">
          <button type="button" class="btn btn-secondary btn-sm"
                  :disabled="clearingStats || currentSlotStats.totalRequests === 0"
                  @click="emit('clearStats', activeSlot)">
            {{ models.length > 1 ? '清空当前统计' : '清空统计' }}
          </button>
          <button v-if="hasAnyRoleStats && models.length > 1" type="button" class="btn btn-secondary btn-sm"
                  :disabled="clearingStats"
                  @click="emit('clearStats', null)">
            清空全部统计
          </button>
        </div>
      </div>
    </section>
  </form>
</template>

<style scoped>
.model-config { display: grid; gap: 16px; max-width: 1120px; margin-bottom: 24px; }
.config-section { min-width: 0; padding: 20px 24px; background: var(--card-bg); border-radius: var(--radius-md); }
.section-title { margin: 0 0 12px; font-size: 16px; font-weight: 600; color: var(--text-secondary); }
.section-header { display: flex; align-items: center; gap: 8px; margin-bottom: 12px; }
.section-header .section-title { margin: 0; }
.slot-context-tag {
  display: inline-flex;
  align-items: center;
  padding: 2px 8px;
  border-radius: var(--radius-xs);
  background: var(--primary-softer);
  color: var(--primary);
  font-size: 12px;
  font-weight: 500;
  white-space: nowrap;
}

.slot-chain-section,
.stats-section {
  padding: 14px 24px;
}

.slot-bar {
  position: relative;
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 10px 16px;
}

.slot-bar-label {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  flex-shrink: 0;
}

.slot-bar-title {
  margin: 0;
  font-size: 14px;
}

.slot-pills {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  flex: 1 1 auto;
  min-width: 0;
}

.slot-pill {
  display: inline-flex;
  align-items: center;
  gap: 8px;
  min-height: 36px;
  max-width: 100%;
  padding: 6px 12px;
  border: 1px solid var(--control-border);
  border-radius: var(--radius-sm);
  background: color-mix(in srgb, var(--input-bg) 75%, var(--card-bg));
  color: var(--text-primary);
  cursor: pointer;
  font-size: 13px;
}

.slot-pill.active {
  border-color: var(--primary);
  background: var(--primary-softer);
  color: var(--primary);
  font-weight: 600;
}

.slot-pill:focus-visible,
.slot-add-btn:focus-visible {
  outline: 2px solid var(--focus-ring);
  outline-offset: 2px;
}

.slot-pill-order {
  white-space: nowrap;
}

.slot-pill-preset {
  max-width: 120px;
  padding: 1px 6px;
  border-radius: var(--radius-xs);
  background: var(--bg-secondary);
  color: var(--text-secondary);
  font-size: 11px;
  font-weight: 500;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.slot-pill.active .slot-pill-preset {
  background: var(--primary-soft);
  color: var(--primary);
}

.preset-inline-actions {
  display: flex;
  align-items: center;
  gap: 8px;
}

.preset-summary {
  display: flex;
  align-items: flex-start;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 10px 16px;
  max-width: 676px;
  margin: 4px 0 12px;
  padding: 12px 14px;
  border-radius: var(--radius-sm);
  background: var(--bg-secondary);
}

.preset-summary-main {
  flex: 1 1 320px;
  min-width: 0;
}

.preset-summary-items {
  display: flex;
  flex-wrap: wrap;
  gap: 6px 16px;
  font-size: 13px;
  color: var(--text-secondary);
}

.preset-summary-item {
  display: inline-flex;
  align-items: baseline;
  gap: 6px;
  min-width: 0;
  overflow-wrap: anywhere;
}

.preset-summary-label {
  font-size: 12px;
  font-weight: 600;
  color: var(--text-secondary);
  white-space: nowrap;
}

.preset-summary-item code {
  padding: 1px 6px;
  font-size: 12px;
  overflow-wrap: anywhere;
}

.preset-cleanup-hint {
  margin: 8px 0 0;
  font-size: 12px;
  color: var(--text-secondary);
}

.preset-detach-btn {
  flex-shrink: 0;
}

.slot-pill-model {
  max-width: 200px;
  padding: 0;
  background: transparent;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  font-size: 12px;
  color: var(--text-secondary);
}

.slot-pill.active .slot-pill-model {
  color: inherit;
}

.slot-add-btn {
  display: inline-flex;
  align-items: center;
  min-height: 36px;
  padding: 6px 12px;
  border: 1px dashed var(--control-border);
  border-radius: var(--radius-sm);
  background: transparent;
  color: var(--text-secondary);
  font-size: 13px;
  cursor: pointer;
  white-space: nowrap;
}

.slot-add-btn:hover:not(:disabled) {
  border-color: var(--primary);
  color: var(--primary);
  background: var(--primary-softer);
}

.slot-add-btn:disabled {
  opacity: 0.5;
  cursor: not-allowed;
}

.slot-action-buttons,
.stats-actions {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  flex-shrink: 0;
}

.stats-row {
  position: relative;
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 12px 20px;
}

.stats-row :deep(.help-details) {
  top: auto;
  bottom: calc(100% + 6px);
}

.stats-heading {
  display: inline-flex;
  align-items: center;
  gap: 8px;
  flex-shrink: 0;
}

.stats-title {
  margin: 0;
  font-size: 14px;
}

.stats-inline {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px 24px;
  flex: 1 1 auto;
  min-width: 0;
}

.stat-group {
  display: inline-flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px 14px;
  font-size: 13px;
  color: var(--text-secondary);
  font-variant-numeric: tabular-nums;
}

.stat-group-label {
  font-size: 12px;
  font-weight: 600;
  color: var(--text-secondary);
}

.stat-item strong {
  color: var(--text-primary);
  font-weight: 600;
}

.stat-item strong.has-failures {
  color: var(--danger);
}

.config-section .form-group {
  position: relative;
  display: grid;
  grid-template-columns: minmax(0, 220px) minmax(0, 440px) minmax(0, 1fr);
  align-items: center;
  gap: 8px 16px;
  min-width: 0;
  margin: 0;
  padding: 12px 0;
}
.config-section .form-group:first-of-type { padding-top: 0; }
.config-section .form-group:last-child { padding-bottom: 0; }
.config-section .form-group + .form-group::before {
  content: '';
  position: absolute;
  top: 0;
  inset-inline-start: 0;
  width: min(676px, 100%);
  border-top: 1px solid color-mix(in srgb, var(--border) 35%, transparent);
  pointer-events: none;
}
.config-section .numeric-field { grid-template-columns: minmax(0, 220px) minmax(0, 160px) minmax(0, 1fr); }
.config-section .numeric-field::before { width: min(396px, 100%); }
.field-label { display: flex; align-items: center; gap: 8px; min-width: 0; }
.form-label { margin: 0; }
.form-input {
  height: 36px;
  min-height: 36px;
  padding: 6px 10px;
  line-height: 22px;
  background-color: color-mix(in srgb, var(--input-bg) 75%, var(--card-bg));
}
.criteria-input {
  height: auto;
  min-height: 84px;
  font-family: inherit;
  font-size: inherit;
}
.range-hint { margin: 0; color: var(--text-secondary); visibility: hidden; }
.model-config:not(.range-hints-dismissed) .numeric-field > .form-input:focus ~ .range-hint { visibility: visible; }
.form-group :deep(.form-error) { grid-column: 2 / -1; margin: 0; }
.config-section .checkbox-field { display: flex; align-items: center; justify-content: space-between; gap: 16px; }
.checkbox-description { min-width: 0; }
.checkbox-field .form-label { cursor: pointer; }
.checkbox-field > input { flex-shrink: 0; }
.setting-summary, .save-hint, .important-note { margin: 0; font-size: 12px; color: var(--text-secondary); }
.setting-summary { margin-top: 4px; }
.important-note { margin-top: 8px; color: var(--warning); }
.save-actions { display: flex; align-items: center; flex-wrap: wrap; gap: 8px 12px; }
.save-hint.has-changes { color: var(--warning); font-weight: 500; }
@media (max-width: 600px) {
  .config-section .form-group { grid-template-columns: minmax(0, 1fr); }
  .config-section .numeric-field { grid-template-columns: minmax(0, 1fr) minmax(0, 120px); }
  .range-hint { display: none; }
  .model-config:not(.range-hints-dismissed) .numeric-field > .form-input:focus ~ .range-hint { display: block; grid-column: 1 / -1; }
  .form-group :deep(.form-error) { grid-column: 1 / -1; }
  .slot-pill, .slot-add-btn { min-height: 44px; }
}
</style>
