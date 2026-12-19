<script lang="ts" setup>
import NavIcon from '../../components/NavIcon.vue'
import {computed, inject, nextTick, onBeforeUnmount, ref, type Ref, watch} from 'vue'
import FieldError from '../../components/FieldError.vue'
import FieldHelp from '../../components/FieldHelp.vue'
import SelectField, {type SelectOption} from '../../components/SelectField.vue'
import ModelNameField from './ModelNameField.vue'
import ModelTestDetailModal, {type ModelTestTrace} from './ModelTestDetailModal.vue'
import {I32_MAX, numberError} from '../../utils/validation'
import {useUnsavedChanges} from '../../composables/useUnsavedChanges'
import type {ApiResponse, LLMConfig, LLMPreset, RouterJevActionCriteria} from '../../vite-env'

const MAX_MODELS_PER_ROLE = 10

const props = defineProps<{
  name: string
  presets?: LLMPreset[]
  initialModels?: LLMConfig[]
  initialConfig?: LLMConfig
  initialEnabled?: boolean
  initialActionCriteria?: RouterJevActionCriteria
}>()

const emit = defineEmits<{
  saved: [name: string, models: LLMConfig[], enabled?: boolean, actionCriteria?: RouterJevActionCriteria]
  managePresets: []
  createPresetFromSlot: [slot: LLMConfig]
}>()

const showToast = inject<((msg: string, isError?: boolean) => void) | undefined>('showToast', undefined)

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
const activeConnection = computed(() => {
  if (activePreset.value) {
    return {
      baseUrl: activePreset.value.baseUrl ?? '',
      apiKey: activePreset.value.apiKey ?? '',
      path: activePreset.value.path?.trim() || activeConfig.value.path || '',
      proxyEnabled: Boolean(activePreset.value.proxyEnabled),
      proxyUrl: activePreset.value.proxyUrl ?? ''
    }
  }
  if (activeConfig.value.presetId) {
    return {baseUrl: '', apiKey: '', path: '', proxyEnabled: false, proxyUrl: ''}
  }
  return {
    baseUrl: activeConfig.value.baseUrl ?? '',
    apiKey: activeConfig.value.apiKey ?? '',
    path: activeConfig.value.path ?? '',
    proxyEnabled: Boolean(activeConfig.value.proxyEnabled),
    proxyUrl: activeConfig.value.proxyUrl ?? ''
  }
})
const hasPendingManualCleanup = computed(() =>
  Boolean(activePreset.value && (activeConfig.value.apiKey?.trim() || activeConfig.value.baseUrl?.trim()))
)
const imageApiTypeOptions = [
  {value: 'openai', label: 'OpenAI / CLIProxyAPI'},
  {value: 'openrouter', label: 'OpenRouter'}
] as const

const reasoningEffortOptions: readonly SelectOption[] = [
  {value: '', label: '不发送（默认）'},
  {value: 'none', label: '关闭思考 (none)'},
  {value: 'minimal', label: '极低强度 (minimal)'},
  {value: 'low', label: '低强度 (low)'},
  {value: 'medium', label: '中等思考 (medium)'},
  {value: 'high', label: '深度思考 (high)'},
  {value: 'xhigh', label: '极高强度 (xhigh)'},
  {value: 'max', label: '最大强度 (max)'}
]

const presetOptions = computed<SelectOption[]>(() => {
  const list: SelectOption[] = [{value: '', label: '不使用预设（单独填写）'}]
  if (activeConfig.value.presetId && !activePreset.value) {
    list.push({value: activeConfig.value.presetId, label: '预设不存在'})
  }
  for (const preset of props.presets ?? []) {
    const model = preset.model?.trim()
    list.push({
      value: preset.id,
      label: `${preset.name}${model && props.name !== 'asr' ? ` · ${model}` : ''}`
    })
  }
  return list
})

const clearTestResult = (): void => {
  testResult.value = null
  testDetailOpen.value = false
}

const choosePreset = (id: string): void => {
  showApiKey.value = false
  clearTestResult()
  if (id) activeConfig.value.presetId = id
  else delete activeConfig.value.presetId
}
const detachPresetToManual = (): void => {
  const preset = activePreset.value
  if (!preset) return
  showApiKey.value = false
  clearTestResult()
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

interface ModelTestResultState {
  ok: boolean
  message: string
  trace?: ModelTestTrace
}

const saving: Ref<boolean> = ref(false)
const testing: Ref<boolean> = ref(false)
const testResult = ref<ModelTestResultState | null>(null)
const testDetailOpen = ref(false)
let testAbortController: AbortController | null = null
const busy = computed(() => saving.value || testing.value)
const savedState = ref<string>(serializeState(models.value, routerJevEnabled.value, actionCriteria.value))
const dirty = computed(() => serializeState(models.value, routerJevEnabled.value, actionCriteria.value) !== savedState.value)
useUnsavedChanges(() => dirty.value, () => busy.value)

const showApiKey: Ref<boolean> = ref(false)
const rangeHintsDismissed = ref(false)
const submitted = ref(false)
const touched = ref<Record<string, boolean>>({})

watch([() => props.initialModels, () => props.initialConfig, () => props.initialEnabled, () => props.initialActionCriteria], () => {
  const preserveDraft = dirty.value || busy.value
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
  if (busy.value) return
  if (index >= 0 && index < models.value.length) {
    activeSlot.value = index
    showApiKey.value = false
    clearTestResult()
  }
}

const addModelSlot = (): void => {
  if (busy.value || models.value.length >= MAX_MODELS_PER_ROLE) return
  models.value.push(createDefaultFallbackSlot(props.name))
  activeSlot.value = models.value.length - 1
  showApiKey.value = false
  clearTestResult()
}

const removeModelSlot = (index: number = activeSlot.value): void => {
  if (busy.value || models.value.length <= 1 || index < 0 || index >= models.value.length) return
  models.value.splice(index, 1)
  if (activeSlot.value >= models.value.length) {
    activeSlot.value = models.value.length - 1
  }
  showApiKey.value = false
  clearTestResult()
}

const moveModelSlot = (offset: -1 | 1): void => {
  const current = activeSlot.value
  const target = current + offset
  if (busy.value || target < 0 || target >= models.value.length) return
  const next = [...models.value]
  ;[next[current], next[target]] = [next[target], next[current]]
  models.value = next
  activeSlot.value = target
  clearTestResult()
}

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
const activeSlotBadge = computed<string>(() => slotBadgeText(activeConfig.value))

const slotSummary = computed(() => ({index: activeSlot.value, count: models.value.length}))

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

const formatDuration = (ms: unknown): string => {
  if (typeof ms !== 'number' || !Number.isFinite(ms) || ms < 0) return ''
  return ms < 1000 ? `${Math.round(ms)} ms` : `${(ms / 1000).toFixed(2)} s`
}

const buildEffectiveTestConfig = (): Partial<LLMConfig> => {
  const effective = sanitizeSlotForSubmit(activeConfig.value)
  effective.apiKey = activeConnection.value.apiKey.trim()
  effective.baseUrl = activeConnection.value.baseUrl.trim()
  effective.path = activeConnection.value.path.trim()
  effective.proxyEnabled = activeConnection.value.proxyEnabled
  effective.proxyUrl = activeConnection.value.proxyEnabled ? activeConnection.value.proxyUrl.trim() : ''
  if (props.name !== 'asr') {
    effective.model = (activePreset.value?.model?.trim() || activeConfig.value.model?.trim() || '')
  }
  delete effective.presetId
  return effective
}

const testPayload = computed(() => ({
  role: props.name,
  model: buildEffectiveTestConfig(),
  ...(props.name === 'routerJev' ? {actionCriteria: actionCriteria.value} : {})
}))

watch(() => JSON.stringify(testPayload.value), () => {
  testAbortController?.abort()
  clearTestResult()
}, {flush: 'sync'})

const validateActiveSlotForTest = (effective: Partial<LLMConfig>): string => {
  const slotErrors = Object.values(validateSlot(activeConfig.value, activeSlot.value)).filter(Boolean)
  if (slotErrors.length > 0) return slotErrors[0]
  if (props.name === 'routerJev') {
    const criteriaErr = Object.values(criteriaErrors.value).filter(Boolean)
    if (criteriaErr.length > 0) return criteriaErr[0]
  }
  if (!effective.baseUrl) return '请先填写接口地址（Base URL）'
  try {
    const url = new URL(effective.baseUrl)
    if (!['http:', 'https:'].includes(url.protocol) || !url.hostname) throw new Error()
  } catch {
    return '请输入有效的 HTTP 或 HTTPS 接口地址'
  }
  if (!effective.path) return '请先填写请求路径（Path）'
  if (props.name !== 'asr' && !effective.model) return '请先填写模型名称'
  if (['asr', 'routerJev', 'imageGeneration'].includes(props.name) && !effective.apiKey) {
    return '请先填写 API 密钥'
  }
  return ''
}

const testLLMConfig = async (): Promise<void> => {
  if (busy.value) return
  const payload = testPayload.value
  const validationError = validateActiveSlotForTest(payload.model)
  if (validationError) {
    testResult.value = {ok: false, message: `测试未发起：${validationError}`}
    return
  }

  testing.value = true
  clearTestResult()
  const controller = new AbortController()
  testAbortController = controller
  try {
    const resp = await fetch('/admin/api/llm-test', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      signal: controller.signal,
      body: JSON.stringify(payload)
    })
    const data = await resp.json().catch(() => null) as (ApiResponse & {durationMs?: number, trace?: ModelTestTrace}) | null
    if (controller.signal.aborted) return
    const duration = formatDuration(data?.durationMs)
    const durationSuffix = duration ? `（${duration}）` : ''
    const trace = data?.trace && typeof data.trace === 'object' ? data.trace : undefined
    if (resp.ok && data?.success) {
      testResult.value = {
        ok: true,
        message: `测试成功${durationSuffix}`,
        trace
      }
      showToast?.(`模型测试成功${durationSuffix}`)
    } else {
      const reason = typeof data?.error === 'string' && data.error.trim()
        ? data.error.trim()
        : `请求失败（HTTP ${resp.status}）`
      testResult.value = {
        ok: false,
        message: `测试失败${durationSuffix}：${reason}`,
        trace
      }
      showToast?.(testResult.value.message, true)
    }
  } catch (cause) {
    if (controller.signal.aborted || (cause instanceof Error && cause.name === 'AbortError')) return
    testResult.value = {
      ok: false,
      message: '测试失败：无法连接管理后台服务，请检查网络连接',
    }
    showToast?.(testResult.value.message, true)
  } finally {
    if (testAbortController === controller) {
      testAbortController = null
    }
    testing.value = false
  }
}

onBeforeUnmount(() => {
  testAbortController?.abort()
  testAbortController = null
})

const saveLLMConfig = async (): Promise<void> => {
  if (busy.value || !(await validateForm())) return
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

defineExpose({dirty, saving, testing, testResult, testDetailOpen, slotSummary, testLLMConfig})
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
        <input :id="`model-${name}-enabled`" v-model="routerJevEnabled" type="checkbox" :disabled="busy" :aria-describedby="`model-${name}-enabled-hint`">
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
                  class="form-input criteria-input" rows="3" :disabled="busy" required></textarea>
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
                  class="slot-pill" :disabled="busy" :class="{active: idx === activeSlot}"
                  :aria-selected="idx === activeSlot"
                  @click="selectSlot(idx)">
            <span class="sr-only">模型 {{ idx + 1 }}，</span>
            <span class="slot-order-label" aria-hidden="true">#{{ idx + 1 }}</span>
            <span v-if="presetFor(item) && name !== 'asr'" class="slot-pill-preset">{{ presetFor(item)?.name }}</span>
            <code class="slot-pill-model">{{ slotBadgeText(item) }}</code>
          </button>
          <button type="button" class="slot-add-btn"
                  :disabled="busy || models.length >= MAX_MODELS_PER_ROLE" @click="addModelSlot">
            + 添加模型
          </button>
        </div>
        <div v-if="models.length > 1" class="slot-action-buttons">
          <button type="button" class="btn btn-secondary btn-sm" :disabled="busy || activeSlot === 0" @click="moveModelSlot(-1)">上移</button>
          <button type="button" class="btn btn-secondary btn-sm" :disabled="busy || activeSlot >= models.length - 1" @click="moveModelSlot(1)">下移</button>
          <button type="button" class="btn btn-danger btn-sm" :disabled="busy || models.length <= 1" @click="removeModelSlot(activeSlot)">删除</button>
        </div>
      </div>
    </section>

    <section class="config-section">
      <div class="section-header section-header-split">
        <div class="section-heading-group">
          <h2 class="section-title">接口与模型</h2>
          <span v-if="models.length > 1" class="slot-context-tag" :title="activeSlotBadge">
            <span class="slot-order-label is-active" aria-hidden="true">#{{ activeSlot + 1 }}</span>
            <code class="slot-context-model">{{ activeSlotBadge }}</code>
          </span>
        </div>
        <div class="preset-inline-actions">
          <button v-if="!activeConfig.presetId && activeConfig.baseUrl?.trim() && activeConfig.apiKey?.trim()"
                  type="button" class="btn btn-secondary btn-sm" :disabled="busy"
                  @click="emit('createPresetFromSlot', activeConfig)">
            保存为预设
          </button>
          <button type="button" class="btn btn-secondary btn-sm" :disabled="busy" @click="emit('managePresets')">
            {{ presets?.length ? '管理预设' : '新建预设' }}
          </button>
        </div>
      </div>
      <div v-if="name === 'imageGeneration'" class="form-group">
        <span :id="fieldId('apiType') + '-label'" class="form-label">接口类型</span>
        <fieldset class="segmented-control api-type-switch" :disabled="busy" :aria-labelledby="fieldId('apiType') + '-label'">
          <legend class="sr-only">接口类型</legend>
          <label v-for="option in imageApiTypeOptions" :key="option.value" :class="{active: activeConfig.apiType === option.value}">
            <input class="sr-only" v-model="activeConfig.apiType" type="radio" :name="fieldId('apiType')" :value="option.value">
            <span class="choice-mark" aria-hidden="true">{{ activeConfig.apiType === option.value ? '✓' : '' }}</span>
            {{ option.label }}
          </label>
        </fieldset>
        <FieldError :field="fieldId('apiType')" :message="errors[fieldId('apiType')]"/>
      </div>
      <div v-if="name === 'imageGeneration' && activeConfig.apiType === 'openai'" class="form-group">
        <label :for="fieldId('editPath')" class="form-label">编辑路径（Edit Path）</label>
        <input v-bind="fieldAttrs(fieldId('editPath'))" :disabled="busy" v-model="activeConfig.editPath" class="form-input" placeholder="/images/edits" type="text">
        <FieldError :field="fieldId('editPath')" :message="errors[fieldId('editPath')]"/>
      </div>
      <div class="form-group">
        <div class="field-label">
          <label :id="fieldId('presetId') + '-label'" :for="fieldId('presetId')" class="form-label">模型预设</label>
          <FieldHelp :id="fieldId('presetId-help')" label="模型预设">
            选用预设后，API 密钥、接口地址和出站代理由预设统一提供；若预设中填写了模型名称或请求路径，也会优先使用预设值。
          </FieldHelp>
        </div>
        <SelectField
          :aria-labelledby="fieldId('presetId') + '-label'"
          v-bind="fieldAttrs(fieldId('presetId'))"
          :model-value="activeConfig.presetId || ''"
          :options="presetOptions"
          :disabled="busy"
          @update:model-value="choosePreset"
        />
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
        <button type="button" class="btn btn-secondary btn-sm preset-detach-btn" :disabled="busy" @click="detachPresetToManual">
          转为单独填写
        </button>
      </div>
      <div v-if="!activePreset && !activeConfig.presetId" class="form-group">
        <label :for="fieldId('apiKey')" class="form-label">API 密钥</label>
        <div class="secret-input">
          <input v-bind="fieldAttrs(fieldId('apiKey'))" :disabled="busy" v-model="activeConfig.apiKey" :type="showApiKey ? 'text' : 'password'" class="form-input" placeholder="sk-...">
          <button class="secret-toggle" type="button" :aria-controls="fieldId('apiKey')" :aria-pressed="showApiKey"
                  :aria-label="showApiKey ? '隐藏 API 密钥' : '显示 API 密钥'" :title="showApiKey ? '隐藏 API 密钥' : '显示 API 密钥'"
                  @click="showApiKey = !showApiKey"><NavIcon :name="showApiKey ? 'eye-off' : 'eye'"/></button>
        </div>
        <FieldError :field="fieldId('apiKey')" :message="errors[fieldId('apiKey')]"/>
      </div>
      <div v-if="!activePreset && !activeConfig.presetId" class="form-group">
        <label :for="fieldId('baseUrl')" class="form-label">接口地址（Base URL）</label>
        <input v-bind="fieldAttrs(fieldId('baseUrl'))" :disabled="busy" v-model="activeConfig.baseUrl" class="form-input" :placeholder="name === 'asr' ? 'https://api.deepseek.com' : 'https://api.example.com'" type="text">
        <FieldError :field="fieldId('baseUrl')" :message="errors[fieldId('baseUrl')]"/>
      </div>
      <div v-if="!activePreset?.path?.trim()" class="form-group">
        <label :for="fieldId('path')" class="form-label">{{ name === 'imageGeneration' ? '生成路径（Path）' : '请求路径（Path）' }}</label>
        <input v-bind="fieldAttrs(fieldId('path'))" :disabled="busy" v-model="activeConfig.path" class="form-input" :placeholder="name === 'asr' ? '/v1/tools/asr' : '/v1/chat/completions'" type="text">
        <FieldError :field="fieldId('path')" :message="errors[fieldId('path')]"/>
      </div>
      <div v-if="name !== 'asr' && !activePreset?.model?.trim()" class="form-group model-name-group">
        <label :for="fieldId('model')" class="form-label">模型名称</label>
        <ModelNameField
          :id="fieldId('model')"
          v-model="activeConfig.model"
          :disabled="busy"
          placeholder="gpt-4"
          :aria-invalid="errors[fieldId('model')] ? true : undefined"
          :aria-describedby="errors[fieldId('model')] ? `${fieldId('model')}-error` : undefined"
          :base-url="activeConnection.baseUrl"
          :api-key="activeConnection.apiKey"
          :path="activeConnection.path"
          :proxy-enabled="activeConnection.proxyEnabled"
          :proxy-url="activeConnection.proxyUrl"
          :context-key="`${name}:${activeSlot}:${activeConfig.presetId || ''}`"
          @blur="touchField(fieldId('model'))"
        />
        <FieldError :field="fieldId('model')" :message="errors[fieldId('model')]"/>
      </div>
      <div v-if="!activePreset && !activeConfig.presetId" class="form-group checkbox-field">
        <div class="field-label">
          <label :for="fieldId('proxyEnabled')" class="form-label">启用出站代理</label>
          <FieldHelp :id="fieldId('proxyEnabled-details')" label="启用出站代理">关闭时直连，已填写的地址会保留。</FieldHelp>
        </div>
        <input :id="fieldId('proxyEnabled')" v-model="activeConfig.proxyEnabled" type="checkbox" :disabled="busy" :aria-describedby="fieldId('proxyEnabled-details')">
      </div>
      <div v-if="!activePreset && !activeConfig.presetId && activeConfig.proxyEnabled" class="form-group">
        <label :for="fieldId('proxyUrl')" class="form-label">代理地址</label>
        <input v-bind="fieldAttrs(fieldId('proxyUrl'), fieldId('proxyUrl') + '-hint')" v-model="activeConfig.proxyUrl" :disabled="busy" class="form-input" placeholder="http://proxy.example.com:8080" type="text" required>
        <p :id="fieldId('proxyUrl') + '-hint'" class="form-hint">使用无需认证的 HTTP 代理。访问 HTTPS 接口时，代理须支持 CONNECT。</p>
        <FieldError :field="fieldId('proxyUrl')" :message="errors[fieldId('proxyUrl')]"/>
      </div>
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
        <input v-bind="fieldAttrs(fieldId(field.key), fieldId(field.key) + '-hint')" :disabled="busy" v-model.number="activeConfig[field.key]" class="form-input" type="number" :min="field.minimum" :max="field.maximum" :step="field.step">
        <p :id="fieldId(field.key) + '-hint'" class="form-hint range-hint">{{ field.hint }}</p>
        <FieldError :field="fieldId(field.key)" :message="errors[fieldId(field.key)]"/>
      </div>
      <div v-if="isReplyModel" class="form-group checkbox-field">
        <div class="field-label">
          <label :for="fieldId('promptCacheKeyEnabled')" class="form-label">发送提示词缓存键</label>
          <FieldHelp :id="fieldId('promptCacheKeyEnabled-details')" label="发送提示词缓存键">默认关闭。开启后发送按会话生成的 prompt_cache_key（如 insoulforge:executor:group:123456）。需接口支持，是否命中缓存由服务端决定。</FieldHelp>
        </div>
        <input :id="fieldId('promptCacheKeyEnabled')" v-model="activeConfig.promptCacheKeyEnabled" type="checkbox" :disabled="busy" :aria-describedby="fieldId('promptCacheKeyEnabled-details')">
      </div>
      <div v-if="isReplyModel" class="form-group checkbox-field">
        <div class="field-label">
          <label :for="fieldId('sessionMarkerEnabled')" class="form-label">首条用户消息发送会话标识</label>
          <FieldHelp :id="fieldId('sessionMarkerEnabled-details')" label="首条用户消息发送会话标识">默认关闭。适用于按首条用户消息识别会话的接口；开启后在系统消息后插入独立的会话标识（如 insoulforge:executor:group:123456），原对话上下文紧随其后。</FieldHelp>
        </div>
        <input :id="fieldId('sessionMarkerEnabled')" v-model="activeConfig.sessionMarkerEnabled" type="checkbox" :disabled="busy" :aria-describedby="fieldId('sessionMarkerEnabled-details')">
      </div>
      <div v-if="hasGenerationParameters" class="form-group">
        <div class="field-label">
          <label :id="fieldId('reasoningEffort') + '-label'" :for="fieldId('reasoningEffort')" class="form-label">思考强度（Reasoning Effort）</label>
          <FieldHelp :id="fieldId('reasoningEffort') + '-hint'" label="思考强度">各模型支持的选项不同，部分模型不支持关闭思考；不发送则使用服务端默认值。</FieldHelp>
        </div>
        <SelectField
          :aria-labelledby="fieldId('reasoningEffort') + '-label'"
          v-bind="fieldAttrs(fieldId('reasoningEffort'), fieldId('reasoningEffort') + '-hint')"
          v-model="activeConfig.reasoningEffort"
          :options="reasoningEffortOptions"
          :disabled="busy"
        />
        <FieldError :field="fieldId('reasoningEffort')" :message="errors[fieldId('reasoningEffort')]"/>
      </div>
    </section>

    <section class="config-section">
      <h2 class="section-title">请求参数</h2>
      <div v-for="field in (name === 'asr' ? requestFields.slice(0, 1) : requestFields)" :key="field.key" class="form-group numeric-field">
        <div v-if="field.help" class="field-label">
          <label :for="fieldId(field.key)" class="form-label">{{ field.label }}</label>
          <FieldHelp :id="fieldId(field.key + '-details')" :label="field.label">{{ field.help }}</FieldHelp>
        </div>
        <label v-else :for="fieldId(field.key)" class="form-label">{{ field.label }}</label>
        <input v-bind="fieldAttrs(fieldId(field.key), fieldId(field.key) + '-hint')" :disabled="busy" v-model.number="activeConfig[field.key]" class="form-input" type="number" :min="field.minimum" :max="field.maximum" :step="field.step">
        <p :id="fieldId(field.key) + '-hint'" class="form-hint range-hint">{{ field.hint }}</p>
        <FieldError :field="fieldId(field.key)" :message="errors[fieldId(field.key)]"/>
      </div>
      <p v-if="name === 'imageGeneration'" class="important-note">生图超时不代表服务端未完成，开启重试或自动切换到备用模型可能重复生成并计费，默认不重试。</p>
    </section>

    <p v-if="name === 'imageGeneration'" class="important-note">测试请求会实际生成一张图片，可能产生费用。</p>
    <div class="save-actions">
      <button :disabled="busy" class="btn btn-primary" type="submit">{{ saving ? '保存中...' : '保存配置' }}</button>
      <button :disabled="busy" class="btn btn-secondary" type="button" @click="testLLMConfig">
        {{ testing ? '测试中…' : '测试请求' }}
      </button>
      <p class="save-hint" :class="{'has-changes': dirty}" role="status">{{ dirty ? '有未保存的修改' : '修改后需保存' }}</p>
    </div>

    <div v-if="testResult" class="test-result" :class="testResult.ok ? 'is-success' : 'is-error'"
         :role="testResult.ok ? 'status' : 'alert'">
      <div class="test-result-main">
        <span class="test-result-icon" aria-hidden="true">{{ testResult.ok ? '✓' : '!' }}</span>
        <div class="test-result-body">
          <p class="test-result-message">{{ testResult.message }}</p>
          <p v-if="testResult.trace" class="test-result-hint">可在此直接查看请求与响应详情（已同步记录到请求调试），无需离开当前页面。</p>
        </div>
      </div>
      <div v-if="testResult.trace" class="test-result-actions">
        <button type="button" class="btn btn-secondary btn-sm test-debug-btn"
                :disabled="busy" @click="testDetailOpen = true">
          查看请求详情
        </button>
      </div>
    </div>
  </form>
  <ModelTestDetailModal
    v-if="testDetailOpen && testResult?.trace"
    :trace="testResult.trace"
    :ok="testResult.ok"
    :summary="testResult.message"
    @close="testDetailOpen = false"
  />
</template>

<style scoped>
.model-config { display: grid; gap: 16px; max-width: 960px; margin-bottom: 24px; }
.config-section { min-width: 0; padding: 20px 24px; background: var(--card-bg); border-radius: var(--radius-md); }
.section-title { margin: 0 0 12px; font-size: 16px; font-weight: 600; color: var(--text-secondary); }
.section-header { display: flex; align-items: center; gap: 8px; margin-bottom: 12px; }
.section-header-split { justify-content: space-between; flex-wrap: wrap; gap: 8px 16px; }
.section-heading-group { display: inline-flex; align-items: center; gap: 8px; min-width: 0; }
.section-header .section-title { margin: 0; }
.slot-context-tag {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  min-width: 0;
  max-width: 240px;
  padding: 2px 8px;
  border-radius: var(--radius-xs);
  background: var(--primary-softer);
  font-size: 12px;
}

.slot-context-model {
  min-width: 0;
  padding: 0;
  background: transparent;
  color: var(--text-primary);
  font-size: 12px;
  font-weight: 400;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.slot-chain-section {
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

.slot-order-label {
  font-family: inherit;
  font-size: 12px;
  font-weight: 600;
  color: var(--text-light);
  letter-spacing: 0.02em;
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
  flex-shrink: 0;
}

.slot-pill.active .slot-order-label,
.slot-order-label.is-active {
  color: var(--primary);
  font-weight: 700;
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
  flex-wrap: wrap;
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

.preset-summary:last-child {
  margin-bottom: 0;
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
  font-weight: 400;
  color: var(--text-primary);
}

.slot-pill.active .slot-pill-model {
  color: var(--text-primary);
  font-weight: 500;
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

.slot-action-buttons {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  flex-shrink: 0;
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
.config-section .model-name-group { align-items: start; }
.config-section .model-name-group > .form-label { display: flex; align-items: center; min-height: 36px; }
.field-label { display: flex; align-items: center; gap: 8px; min-width: 0; }
.form-label { margin: 0; }
.form-input {
  height: 36px;
  min-height: 36px;
  padding: 6px 10px;
  line-height: 22px;
  background-color: color-mix(in srgb, var(--input-bg) 75%, var(--card-bg));
}
.model-config {
  --select-height: 36px;
  --select-min-height: 36px;
  --select-padding: 6px 10px;
  --select-bg: color-mix(in srgb, var(--input-bg) 75%, var(--card-bg));
}
.api-type-switch {
  width: 100%;
  border-color: var(--border);
  background: color-mix(in srgb, var(--input-bg) 75%, var(--card-bg));
}
.api-type-switch label {
  min-height: 34px;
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
.test-result {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 10px 16px;
  padding: 12px 16px;
  border-radius: var(--radius-md);
  font-size: 13px;
  line-height: 1.5;
}
.test-result.is-success {
  background: var(--success-soft);
  color: var(--success);
}
.test-result.is-error {
  background: var(--danger-soft);
  color: var(--danger);
}
.test-result-main {
  display: flex;
  align-items: flex-start;
  gap: 10px;
  flex: 1 1 260px;
  min-width: 0;
}
.test-result-icon {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
  width: 20px;
  height: 20px;
  margin-top: 1px;
  border-radius: 50%;
  border: 1.5px solid currentColor;
  font-size: 12px;
  font-weight: 700;
  line-height: 1;
}
.test-result-body {
  min-width: 0;
}
.test-result-message {
  margin: 0;
  font-weight: 600;
  overflow-wrap: anywhere;
}
.test-result-hint {
  margin: 2px 0 0;
  font-size: 12px;
  color: var(--text-primary);
}
.test-result-actions {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-shrink: 0;
}
.test-debug-btn {
  flex-shrink: 0;
}
@media (max-width: 600px) {
  .config-section .form-group { grid-template-columns: minmax(0, 1fr); }
  .config-section .model-name-group > .form-label { min-height: 0; }
  .config-section .numeric-field { grid-template-columns: minmax(0, 1fr) minmax(0, 120px); }
  .range-hint { display: none; }
  .model-config:not(.range-hints-dismissed) .numeric-field > .form-input:focus ~ .range-hint { display: block; grid-column: 1 / -1; }
  .form-group :deep(.form-error) { grid-column: 1 / -1; }
  .slot-pill, .slot-add-btn, .api-type-switch label { min-height: 44px; }
}
</style>
