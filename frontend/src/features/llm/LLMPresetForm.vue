<script setup lang="ts">
import {computed, inject, nextTick, ref, watch} from 'vue'
import type {ApiResponse, LLMPreset} from '../../vite-env'
import FieldError from '../../components/FieldError.vue'
import FieldHelp from '../../components/FieldHelp.vue'
import NavIcon from '../../components/NavIcon.vue'
import ModelNameField from './ModelNameField.vue'
import {useUnsavedChanges} from '../../composables/useUnsavedChanges'
import {requestError, requestJson} from '../../utils/api'

const props = defineProps<{
  presets: LLMPreset[]
  usage: Map<string, string[]>
  initialSeed?: Partial<LLMPreset> | null
}>()
const emit = defineEmits<{
  saved: [presets: LLMPreset[], selectedId?: string]
  cancel: []
}>()

const showToast = inject<(message: string, isError?: boolean) => void>('showToast')

const clonePresets = (items: LLMPreset[]): LLMPreset[] => items.map(item => ({...item}))

const fromSlot = Boolean(props.initialSeed)
const usePreset = ref(true)
const draft = ref<LLMPreset[]>(fromSlot ? [] : clonePresets(props.presets))
const savedSnapshot = ref<string>(JSON.stringify(draft.value))
const activeIndex = ref<number>(0)
const saving = ref(false)
const error = ref('')
const showApiKey = ref(false)
const submitted = ref(false)
const touched = ref<Record<string, boolean>>({})
const modelInput = ref<{focus: () => void, select: () => void} | null>(null)
const nameInput = ref<HTMLInputElement | null>(null)

const dirty = computed(() => JSON.stringify(draft.value) !== savedSnapshot.value)
useUnsavedChanges(() => dirty.value, () => saving.value)

watch(() => props.presets, incoming => {
  if (fromSlot) return
  const preserveDraft = dirty.value || saving.value
  const next = clonePresets(incoming)
  const snapshot = JSON.stringify(next)
  savedSnapshot.value = snapshot
  if (!preserveDraft) {
    draft.value = next
    if (activeIndex.value >= draft.value.length) {
      activeIndex.value = Math.max(0, draft.value.length - 1)
    }
  }
}, {deep: true})

const activePreset = computed<LLMPreset | undefined>(() => draft.value[activeIndex.value] ?? draft.value[0])
const activeUsage = computed<string[]>(() => (activePreset.value ? props.usage.get(activePreset.value.id) ?? [] : []))

function newPresetId(): string {
  return Array.from(crypto.getRandomValues(new Uint32Array(4))).join('-')
}

const presetFieldId = (index: number, key: string): string => `preset-${index}-${key}`
const fieldId = (key: string): string => presetFieldId(activeIndex.value, key)

const presetTitle = (preset: LLMPreset, index: number): string => preset.name?.trim() || `新预设 ${index + 1}`

const presetBadgeText = (preset: LLMPreset): string => {
  if (preset.model?.trim()) return preset.model.trim()
  const rawUrl = preset.baseUrl?.trim()
  if (!rawUrl) return '待填写'
  try {
    return new URL(rawUrl).host || rawUrl
  } catch {
    return rawUrl
  }
}

const validatePreset = (preset: LLMPreset, index: number, seenNames: Map<string, number>): Record<string, string> => {
  const id = (key: string): string => presetFieldId(index, key)
  const result: Record<string, string> = {}
  const trimmedName = preset.name?.trim() ?? ''
  if (!trimmedName) {
    result[id('name')] = '请输入预设名称'
  } else {
    const previous = seenNames.get(trimmedName)
    if (previous !== undefined && previous !== index) {
      result[id('name')] = '预设名称不能与其他预设重复'
    } else {
      seenNames.set(trimmedName, index)
    }
  }

  if (!preset.apiKey?.trim()) {
    result[id('apiKey')] = '请输入 API 密钥'
  }

  const rawUrl = preset.baseUrl?.trim() ?? ''
  if (!rawUrl) {
    result[id('baseUrl')] = '请输入接口地址'
  } else {
    try {
      const url = new URL(rawUrl)
      if (!['http:', 'https:'].includes(url.protocol) || !url.hostname) throw new Error()
    } catch {
      result[id('baseUrl')] = '请输入有效的 HTTP 或 HTTPS 接口地址'
    }
  }

  if (preset.proxyEnabled) {
    const address = preset.proxyUrl?.trim() ?? ''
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

const existingNames = (): Map<string, number> =>
  new Map(fromSlot ? props.presets.map(item => [item.name.trim(), -1] as const) : [])

const allErrors = computed<Record<string, string>>(() => {
  const combined: Record<string, string> = {}
  const seenNames = existingNames()
  draft.value.forEach((preset, idx) => {
    for (const [key, msg] of Object.entries(validatePreset(preset, idx, seenNames))) {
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

const presetHasVisibleError = (index: number): boolean => {
  const prefix = `preset-${index}-`
  return Object.keys(errors.value).some(key => key.startsWith(prefix))
}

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

function selectPreset(index: number): void {
  if (index >= 0 && index < draft.value.length) {
    activeIndex.value = index
    showApiKey.value = false
  }
}

async function addPreset(seed?: Partial<LLMPreset>): Promise<void> {
  if (saving.value) return
  const baseName = seed?.name?.trim() ?? ''
  let uniqueName = baseName
  if (baseName) {
    const names = new Set((fromSlot ? props.presets : draft.value).map(item => item.name.trim()))
    for (let n = 2; names.has(uniqueName); n++) {
      uniqueName = `${baseName} ${n}`
    }
  }
  draft.value.push({
    id: newPresetId(),
    name: uniqueName,
    model: seed?.model?.trim() ?? '',
    baseUrl: seed?.baseUrl?.trim() ?? '',
    apiKey: seed?.apiKey?.trim() ?? '',
    path: seed?.path?.trim() ?? '',
    proxyEnabled: Boolean(seed?.proxyEnabled),
    proxyUrl: seed?.proxyUrl?.trim() ?? ''
  })
  activeIndex.value = draft.value.length - 1
  showApiKey.value = false
  await nextTick()
  nameInput.value?.focus()
  if (uniqueName) nameInput.value?.select()
}

if (props.initialSeed) {
  void addPreset(props.initialSeed)
  savedSnapshot.value = JSON.stringify(draft.value)
}

async function copyPreset(index: number = activeIndex.value): Promise<void> {
  const preset = draft.value[index]
  if (!preset || saving.value) return
  const base = `${preset.name.trim() || '新预设'} 副本`
  const names = new Set(draft.value.map(item => item.name.trim()))
  let name = base
  for (let n = 2; names.has(name); n++) {
    name = `${base} ${n}`
  }
  const targetIndex = index + 1
  draft.value.splice(targetIndex, 0, {...preset, id: newPresetId(), name})
  activeIndex.value = targetIndex
  showApiKey.value = false
  await nextTick()
  modelInput.value?.focus()
  modelInput.value?.select()
}

function removePreset(index: number = activeIndex.value): void {
  const preset = draft.value[index]
  if (!preset || saving.value || (props.usage.get(preset.id)?.length ?? 0) > 0) return
  draft.value.splice(index, 1)
  if (activeIndex.value >= draft.value.length) {
    activeIndex.value = Math.max(0, draft.value.length - 1)
  }
  showApiKey.value = false
}

async function validateForm(): Promise<boolean> {
  submitted.value = true
  const seenNames = existingNames()
  for (let idx = 0; idx < draft.value.length; idx++) {
    const presetErrors = Object.entries(validatePreset(draft.value[idx], idx, seenNames)).filter(([, msg]) => Boolean(msg))
    if (presetErrors.length > 0) {
      if (activeIndex.value !== idx) {
        activeIndex.value = idx
        showApiKey.value = false
        await nextTick()
      }
      if (typeof document !== 'undefined') {
        document.getElementById?.(presetErrors[0][0])?.focus?.()
      }
      return false
    }
  }
  return true
}

function sanitizePreset(item: LLMPreset): LLMPreset {
  const next: LLMPreset = {
    ...item,
    name: item.name.trim(),
    apiKey: item.apiKey.trim(),
    baseUrl: item.baseUrl.trim()
  }
  if (typeof next.model === 'string') next.model = next.model.trim()
  if (typeof next.path === 'string') next.path = next.path.trim()
  if (typeof next.proxyUrl === 'string') next.proxyUrl = next.proxyUrl.trim()
  return next
}

async function save(): Promise<void> {
  if (saving.value || !(await validateForm())) return
  saving.value = true
  error.value = ''
  try {
    const edited = draft.value.map(sanitizePreset)
    const presets = fromSlot ? [...props.presets, ...edited] : edited
    await requestJson<ApiResponse>('/admin/api/llm-config', {
      method: 'POST', signal: AbortSignal.timeout(30000),
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({name: 'presets', presets})
    })
    draft.value = clonePresets(edited)
    savedSnapshot.value = JSON.stringify(draft.value)
    submitted.value = false
    touched.value = {}
    const selectedId = fromSlot && usePreset.value ? edited[0].id : undefined
    emit('saved', presets, selectedId)
    showToast?.(selectedId ? '预设已保存，当前模型需保存配置后生效' : '模型预设已保存')
  } catch (cause) {
    error.value = requestError(cause, '模型预设保存失败')
    showToast?.(error.value, true)
  } finally {
    saving.value = false
  }
}

defineExpose({
  dirty,
  saving,
  draft,
  activeIndex,
  activePreset,
  error,
  errors,
  fieldId,
  fieldAttrs,
  addPreset,
  copyPreset,
  removePreset,
  selectPreset,
  save
})
</script>

<template>
  <form class="preset-config" :class="{'from-slot': fromSlot}" novalidate @submit.prevent="save">
    <section v-if="draft.length === 0" class="config-section empty-presets">
      <div class="empty-presets-body">
        <h2 class="section-title empty-presets-title">尚未创建模型预设</h2>
        <p class="setting-summary">
          你可以为不同模型（如主力对话模型、轻量决策模型、向量模型）或通用服务商分别创建预设，免去在多个功能页重复填写接口地址和 API 密钥。
        </p>
        <div class="empty-presets-actions">
          <button type="button" class="btn btn-primary" :disabled="saving" @click="addPreset()">+ 新建预设</button>
        </div>
      </div>
    </section>

    <template v-else>
      <section v-if="!fromSlot" class="config-section preset-bar-section" aria-label="模型预设列表">
        <div class="preset-bar">
          <div class="preset-bar-label">
            <h2 class="section-title preset-bar-title">预设列表</h2>
            <FieldHelp id="model-presets-list-help" label="预设列表">
              点击预设切换编辑；通过「复制预设」可在同一接口地址与密钥基础上快速创建其他模型预设。
            </FieldHelp>
          </div>
          <div class="preset-pills" role="tablist" aria-label="模型预设切换">
            <button v-for="(preset, idx) in draft" :key="preset.id" type="button" role="tab"
                    class="preset-pill"
                    :class="{active: idx === activeIndex, invalid: presetHasVisibleError(idx)}"
                    :aria-selected="idx === activeIndex"
                    @click="selectPreset(idx)">
              <span class="preset-pill-name">{{ presetTitle(preset, idx) }}</span>
              <code class="preset-pill-meta">{{ presetBadgeText(preset) }}</code>
            </button>
            <button type="button" class="preset-add-btn" :disabled="saving" @click="addPreset()">
              + 新建预设
            </button>
          </div>
          <div v-if="activePreset" class="preset-action-buttons">
            <button type="button" class="btn btn-secondary btn-sm" :disabled="saving" @click="copyPreset(activeIndex)">
              复制预设
            </button>
            <button type="button" class="btn btn-danger btn-sm"
                    :disabled="saving || activeUsage.length > 0"
                    :title="activeUsage.length > 0 ? '请先在关联功能中解除引用并保存后再删除' : undefined"
                    @click="removePreset(activeIndex)">
              删除预设
            </button>
          </div>
        </div>
      </section>

      <section v-if="activePreset" class="config-section">
        <div v-if="!fromSlot" class="section-header">
          <h2 class="section-title">{{ presetTitle(activePreset, activeIndex) }}</h2>
          <span class="usage-tag" :class="{linked: activeUsage.length > 0}">
            {{ activeUsage.length > 0 ? `已关联 ${activeUsage.length} 处` : '暂未关联' }}
          </span>
        </div>
        <p v-if="activeUsage.length > 0" class="usage-notice">
          当前用于：<strong>{{ activeUsage.join('、') }}</strong>。如需删除此预设，请先在对应功能中切换其他预设或改为单独填写并保存。
        </p>

        <div class="form-group">
          <label :for="fieldId('name')" class="form-label">预设名称</label>
          <input ref="nameInput" v-bind="fieldAttrs(fieldId('name'))" v-model="activePreset.name"
                 :disabled="saving" class="form-input" type="text" placeholder="如 Claude Sonnet 4.5 或 OpenRouter">
          <FieldError :field="fieldId('name')" :message="errors[fieldId('name')]"/>
        </div>

        <div class="form-group model-name-group">
          <div class="field-label">
            <label :for="fieldId('model')" class="form-label">模型名称（选填）</label>
            <FieldHelp :id="fieldId('model-help')" label="预设模型名称">
              填写后，关联此预设的模型（语音识别除外）统一使用该模型名称，方便一键切换具体模型；留空则仅共享连接与密钥，由各功能单独填写模型名称。
            </FieldHelp>
          </div>
          <ModelNameField
            ref="modelInput"
            :id="fieldId('model')"
            v-model="activePreset.model"
            :disabled="saving"
            placeholder="如 anthropic/claude-sonnet-4.5，留空则各功能单独填写"
            :aria-invalid="errors[fieldId('model')] ? true : undefined"
            :aria-describedby="errors[fieldId('model')] ? `${fieldId('model')}-error` : undefined"
            :base-url="activePreset.baseUrl"
            :api-key="activePreset.apiKey"
            :path="activePreset.path"
            :proxy-enabled="activePreset.proxyEnabled"
            :proxy-url="activePreset.proxyUrl"
            :context-key="activePreset.id"
            @blur="touchField(fieldId('model'))"
          />
          <FieldError :field="fieldId('model')" :message="errors[fieldId('model')]"/>
        </div>

        <div class="form-group">
          <label :for="fieldId('apiKey')" class="form-label">API 密钥</label>
          <div class="secret-input">
            <input v-bind="fieldAttrs(fieldId('apiKey'))" v-model="activePreset.apiKey"
                   :disabled="saving" :type="showApiKey ? 'text' : 'password'"
                   class="form-input" autocomplete="new-password" placeholder="sk-...">
            <button class="secret-toggle" type="button"
                    :aria-controls="fieldId('apiKey')" :aria-pressed="showApiKey"
                    :aria-label="showApiKey ? '隐藏 API 密钥' : '显示 API 密钥'"
                    :title="showApiKey ? '隐藏 API 密钥' : '显示 API 密钥'"
                    @click="showApiKey = !showApiKey">
              <NavIcon :name="showApiKey ? 'eye-off' : 'eye'"/>
            </button>
          </div>
          <FieldError :field="fieldId('apiKey')" :message="errors[fieldId('apiKey')]"/>
        </div>

        <div class="form-group">
          <label :for="fieldId('baseUrl')" class="form-label">接口地址（Base URL）</label>
          <input v-bind="fieldAttrs(fieldId('baseUrl'))" v-model="activePreset.baseUrl"
                 :disabled="saving" class="form-input" type="text" placeholder="https://api.example.com/v1">
          <FieldError :field="fieldId('baseUrl')" :message="errors[fieldId('baseUrl')]"/>
        </div>

        <div class="form-group">
          <div class="field-label">
            <label :for="fieldId('path')" class="form-label">请求路径（选填）</label>
            <FieldHelp :id="fieldId('path-help')" label="预设请求路径">
              留空时各功能使用自身的请求路径（如对话 /chat/completions、向量化 /embeddings），适合同一接口服务商多用途共用；填写后会覆盖关联模型的请求路径（图片编辑路径除外）。
            </FieldHelp>
          </div>
          <input v-bind="fieldAttrs(fieldId('path'))" v-model="activePreset.path"
                 :disabled="saving" class="form-input" type="text" placeholder="留空则使用各功能的请求路径">
          <FieldError :field="fieldId('path')" :message="errors[fieldId('path')]"/>
        </div>

        <div class="form-group checkbox-field">
          <div class="field-label">
            <label :for="fieldId('proxyEnabled')" class="form-label">启用出站代理</label>
            <FieldHelp :id="fieldId('proxyEnabled-details')" label="启用出站代理">关闭时直连，已填写的地址会保留。</FieldHelp>
          </div>
          <input :id="fieldId('proxyEnabled')" v-model="activePreset.proxyEnabled" type="checkbox"
                 :disabled="saving" :aria-describedby="fieldId('proxyEnabled-details')">
        </div>

        <div v-if="activePreset.proxyEnabled" class="form-group">
          <label :for="fieldId('proxyUrl')" class="form-label">代理地址</label>
          <input v-bind="fieldAttrs(fieldId('proxyUrl'), fieldId('proxyUrl') + '-hint')" v-model="activePreset.proxyUrl"
                 :disabled="saving" class="form-input" type="text" placeholder="http://proxy.example.com:8080">
          <p :id="fieldId('proxyUrl') + '-hint'" class="form-hint">使用无需认证的 HTTP 代理。访问 HTTPS 接口时，代理须支持 CONNECT。</p>
          <FieldError :field="fieldId('proxyUrl')" :message="errors[fieldId('proxyUrl')]"/>
        </div>
      </section>
    </template>

    <div v-if="draft.length > 0 || dirty" class="save-actions">
      <template v-if="fromSlot">
        <label class="use-preset"><input v-model="usePreset" type="checkbox" :disabled="saving"> 保存后在当前模型中使用</label>
        <button type="button" class="btn btn-secondary" :disabled="saving" @click="emit('cancel')">取消</button>
      </template>
      <button :disabled="saving" class="btn btn-primary" type="submit">{{ saving ? '保存中…' : '保存预设' }}</button>
      <p v-if="!fromSlot" class="save-hint" :class="{'has-changes': dirty}" role="status">{{ dirty ? '有未保存的修改' : '修改后需保存' }}</p>
    </div>
    <p v-if="error" class="submit-error" role="alert">{{ error }}</p>
  </form>
</template>

<style scoped>
.preset-config { display: grid; gap: 16px; max-width: 960px; margin-bottom: 24px; }
.preset-config.from-slot { min-height: 0; margin: 0; grid-template-rows: minmax(0, 1fr) auto; gap: 0; }
.from-slot .config-section { overflow-y: auto; }
.from-slot .save-actions { padding: 14px 20px; border-top: 1px solid var(--control-border); justify-content: flex-end; }
.from-slot .use-preset { margin-right: auto; font-size: 14px; }
.from-slot .submit-error { margin: 0 20px 14px; }
.config-section { min-width: 0; padding: 20px 24px; background: var(--card-bg); border-radius: var(--radius-md); }
.preset-bar-section { padding: 14px 24px; }
.section-header { display: flex; align-items: center; flex-wrap: wrap; gap: 8px; margin-bottom: 12px; }
.section-title { margin: 0; font-size: 16px; font-weight: 600; color: var(--text-secondary); }

.empty-presets-body { display: grid; gap: 10px; max-width: 640px; }
.empty-presets-title { color: var(--text-primary); }
.empty-presets-actions { margin-top: 4px; }

.preset-bar {
  position: relative;
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 10px 16px;
}

.preset-bar-label {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  flex-shrink: 0;
}

.preset-bar-title { font-size: 14px; }

.preset-pills {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  flex: 1 1 auto;
  min-width: 0;
}

.preset-pill {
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

.preset-pill.active {
  border-color: var(--primary);
  background: var(--primary-softer);
  color: var(--primary);
  font-weight: 600;
}

.preset-pill.invalid {
  border-color: var(--danger);
}

.preset-pill:focus-visible,
.preset-add-btn:focus-visible {
  outline: 2px solid var(--focus-ring);
  outline-offset: 2px;
}

.preset-pill-name {
  max-width: 180px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.preset-pill-meta {
  max-width: 200px;
  padding: 0;
  background: transparent;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  font-size: 12px;
  color: var(--text-secondary);
}

.preset-pill.active .preset-pill-meta {
  color: inherit;
}

.preset-add-btn {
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

.preset-add-btn:hover:not(:disabled) {
  border-color: var(--primary);
  color: var(--primary);
  background: var(--primary-softer);
}

.preset-add-btn:disabled {
  opacity: 0.5;
  cursor: not-allowed;
}

.preset-action-buttons {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  flex-shrink: 0;
}

.usage-tag {
  display: inline-flex;
  align-items: center;
  padding: 2px 8px;
  border-radius: var(--radius-xs);
  background: var(--bg-secondary);
  color: var(--text-secondary);
  font-size: 12px;
  font-weight: 500;
  white-space: nowrap;
}

.usage-tag.linked {
  background: var(--primary-soft);
  color: var(--primary);
}

.usage-notice {
  margin: 0 0 12px;
  padding: 10px 12px;
  border-radius: var(--radius-sm);
  background: var(--bg-secondary);
  color: var(--text-secondary);
  font-size: 13px;
  overflow-wrap: anywhere;
}

.usage-notice strong {
  color: var(--text-primary);
  font-weight: 600;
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

.field-label { display: flex; align-items: center; gap: 8px; min-width: 0; }
.config-section .model-name-group { align-items: start; }
.config-section .model-name-group > .field-label { min-height: 36px; }
.form-label { margin: 0; }
.form-input {
  height: 36px;
  min-height: 36px;
  padding: 6px 10px;
  line-height: 22px;
  background-color: color-mix(in srgb, var(--input-bg) 75%, var(--card-bg));
}
.form-group :deep(.form-error) { grid-column: 2 / -1; margin: 0; }
.config-section .checkbox-field { display: flex; align-items: center; justify-content: space-between; gap: 16px; }
.checkbox-field .form-label { cursor: pointer; }
.checkbox-field > input { flex-shrink: 0; }
.setting-summary, .save-hint { margin: 0; font-size: 12px; color: var(--text-secondary); }
.setting-summary { margin-top: 4px; }
.save-actions { display: flex; align-items: center; flex-wrap: wrap; gap: 8px 12px; }
.save-hint.has-changes { color: var(--warning); font-weight: 500; }
.submit-error { margin: 0; color: var(--danger); font-size: 13px; }

@media (max-width: 600px) {
  .config-section .form-group { grid-template-columns: minmax(0, 1fr); }
  .config-section .model-name-group > .field-label { min-height: 0; }
  .form-group :deep(.form-error) { grid-column: 1 / -1; }
  .preset-pill, .preset-add-btn { min-height: 44px; }
}
</style>
