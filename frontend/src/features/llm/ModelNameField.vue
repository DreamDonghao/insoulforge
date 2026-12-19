<script setup lang="ts">
import {dropdownPosition} from '../../utils/dropdownPosition'
import {computed, inject, nextTick, onBeforeUnmount, ref, watch} from 'vue'
import {requestError, requestJson} from '../../utils/api'

interface FetchModelsResponse {
  success: boolean
  models?: unknown
  error?: string
}

const props = withDefaults(defineProps<{
  modelValue?: string
  id?: string
  disabled?: boolean
  placeholder?: string
  ariaInvalid?: boolean | 'true' | 'false'
  ariaDescribedby?: string
  baseUrl?: string
  apiKey?: string
  path?: string
  proxyEnabled?: boolean
  proxyUrl?: string
  contextKey?: string | number
}>(), {
  modelValue: '',
  disabled: false,
  placeholder: '',
  baseUrl: '',
  apiKey: '',
  path: '',
  proxyEnabled: false,
  proxyUrl: '',
  contextKey: ''
})

const emit = defineEmits<{
  'update:modelValue': [value: string]
  blur: [event: FocusEvent]
}>()

const showToast = inject<((msg: string, isError?: boolean) => void) | undefined>('showToast', undefined)

const instanceId = `mnf-${Math.random().toString(36).slice(2, 9)}`
const baseId = computed(() => props.id || instanceId)
const listboxId = computed(() => `${baseId.value}-models-listbox`)
const errorId = computed(() => `${baseId.value}-fetch-error`)
const statusId = computed(() => `${baseId.value}-fetch-status`)
const optionId = (index: number): string => `${listboxId.value}-opt-${index}`

const inputRow = ref<HTMLElement | null>(null)
const inputRef = ref<HTMLInputElement | null>(null)
const searchInput = ref<HTMLInputElement | null>(null)
const popup = ref<HTMLElement | null>(null)
const listRef = ref<HTMLElement | null>(null)

const fetching = ref(false)
const fetchError = ref('')
const hasFetched = ref(false)
const fetchedModels = ref<string[]>([])
const open = ref(false)
const searchQuery = ref('')
const activeIndex = ref(-1)
const copied = ref(false)
const copyError = ref('')
const placement = ref<'bottom' | 'top'>('bottom')
const popupStyle = ref<Record<string, string>>({})
const teleportTarget = ref<string | HTMLElement>('body')
const canTeleport = typeof document !== 'undefined'

let abortController: AbortController | null = null
let requestSeq = 0
let copiedTimer: ReturnType<typeof setTimeout> | null = null
let copyingFallback = false

const connectionSignature = computed(() => JSON.stringify([
  props.contextKey,
  props.baseUrl.trim(),
  props.apiKey.trim(),
  props.path.trim(),
  Boolean(props.proxyEnabled),
  props.proxyEnabled ? props.proxyUrl.trim() : ''
]))

const filteredModels = computed<string[]>(() => {
  const query = searchQuery.value.trim().toLowerCase()
  if (!query) return fetchedModels.value
  const tokens = query.split(/\s+/).filter(Boolean)
  return fetchedModels.value.filter(model => {
    const lower = model.toLowerCase()
    return tokens.every(token => lower.includes(token))
  })
})

const activeOptionId = computed(() =>
  open.value && activeIndex.value >= 0 && activeIndex.value < filteredModels.value.length
    ? optionId(activeIndex.value)
    : undefined
)

const statusMessage = computed(() => {
  if (fetchError.value || fetching.value || !hasFetched.value) return ''
  if (fetchedModels.value.length === 0) return '接口已响应，但未返回可用模型，请手动输入模型名称'
  return ''
})

const describedBy = computed(() => {
  const ids = [
    props.ariaDescribedby,
    fetchError.value ? errorId.value : '',
    statusMessage.value ? statusId.value : ''
  ].filter(Boolean)
  return ids.length > 0 ? ids.join(' ') : undefined
})

const cancelPendingRequest = (): void => {
  requestSeq += 1
  if (abortController) {
    abortController.abort()
    abortController = null
  }
  fetching.value = false
}

const scrollActiveIntoView = (): void => {
  if (activeIndex.value < 0 || !listRef.value) return
  const item = listRef.value.querySelector<HTMLElement>(`[id="${optionId(activeIndex.value)}"]`)
  item?.scrollIntoView?.({block: 'nearest'})
}

const updatePosition = (): void => {
  if (!open.value || !inputRow.value || typeof window === 'undefined') return
  const position = dropdownPosition(inputRow.value.getBoundingClientRect(), popup.value, {
    maxListHeight: 350, estimate: filteredModels.value.length * 36 + 108, threshold: 200, widthLimit: 480
  })
  if (!position) return closeMenu(false)
  placement.value = position.placeTop ? 'top' : 'bottom'
  popupStyle.value = position.style
}

const handleOutsidePointerDown = (event: Event): void => {
  const target = event.target as Node | null
  if (!target) return
  if (inputRow.value?.contains(target) || popup.value?.contains(target)) return
  closeMenu(false)
}

const handleViewportChange = (event: Event): void => {
  if (event.type === 'scroll' && popup.value && event.target instanceof Node && popup.value.contains(event.target)) {
    return
  }
  updatePosition()
}

const bindGlobalListeners = (): void => {
  if (typeof document === 'undefined' || typeof window === 'undefined') return
  document.addEventListener('pointerdown', handleOutsidePointerDown, true)
  window.addEventListener('resize', handleViewportChange)
  window.addEventListener('scroll', handleViewportChange, true)
  window.visualViewport?.addEventListener('resize', updatePosition)
  window.visualViewport?.addEventListener('scroll', updatePosition)
}

const unbindGlobalListeners = (): void => {
  if (typeof document === 'undefined' || typeof window === 'undefined') return
  document.removeEventListener('pointerdown', handleOutsidePointerDown, true)
  window.removeEventListener('resize', handleViewportChange)
  window.removeEventListener('scroll', handleViewportChange, true)
  window.visualViewport?.removeEventListener('resize', updatePosition)
  window.visualViewport?.removeEventListener('scroll', updatePosition)
}

const resolveInitialActiveIndex = (): number => {
  if (filteredModels.value.length === 0) return -1
  const current = props.modelValue.trim()
  const matched = current ? filteredModels.value.indexOf(current) : -1
  return matched >= 0 ? matched : 0
}

const openMenu = async (): Promise<void> => {
  if (props.disabled || fetchedModels.value.length === 0) return
  if (canTeleport) {
    teleportTarget.value = inputRow.value?.closest('dialog') ?? 'body'
  }
  searchQuery.value = ''
  activeIndex.value = resolveInitialActiveIndex()
  if (!open.value) {
    open.value = true
    bindGlobalListeners()
  }
  updatePosition()
  await nextTick()
  updatePosition()
  searchInput.value?.focus()
  scrollActiveIntoView()
}

const clearCopiedState = (): void => {
  copied.value = false
  copyError.value = ''
  if (copiedTimer) {
    clearTimeout(copiedTimer)
    copiedTimer = null
  }
}

const closeMenu = (restoreFocus = false): void => {
  if (!open.value) return
  open.value = false
  clearCopiedState()
  unbindGlobalListeners()
  if (restoreFocus) inputRef.value?.focus()
}

const toggleMenu = (): void => {
  if (open.value) closeMenu(false)
  else void openMenu()
}

const selectModel = (model: string): void => {
  emit('update:modelValue', model)
  closeMenu(true)
}

const clearSearch = (): void => {
  searchQuery.value = ''
  searchInput.value?.focus()
}

const buildModelsJson = (): string => JSON.stringify({models: fetchedModels.value}, null, 2)

const copyAllModelsJson = async (): Promise<void> => {
  if (fetchedModels.value.length === 0) return
  const payload = buildModelsJson()
  copyError.value = ''

  const markCopied = (): void => {
    copied.value = true
    if (copiedTimer) clearTimeout(copiedTimer)
    copiedTimer = setTimeout(() => {
      copied.value = false
      copiedTimer = null
    }, 2000)
    showToast?.(`已复制全部 ${fetchedModels.value.length} 个模型（JSON）`)
  }

  try {
    if (typeof navigator !== 'undefined' && navigator.clipboard?.writeText) {
      try {
        await navigator.clipboard.writeText(payload)
        markCopied()
        return
      } catch {
        // HTTP 页面或剪贴板权限受限时尝试传统复制方式。
      }
    }
    if (typeof document === 'undefined') {
      throw new Error('clipboard unavailable')
    }
    const container = popup.value ?? document.body
    const textarea = document.createElement('textarea')
    textarea.value = payload
    textarea.setAttribute('readonly', '')
    textarea.style.position = 'fixed'
    textarea.style.opacity = '0'
    copyingFallback = true
    container.appendChild(textarea)
    try {
      textarea.focus()
      textarea.select()
      if (!document.execCommand('copy')) throw new Error('copy failed')
    } finally {
      textarea.remove()
      searchInput.value?.focus()
      copyingFallback = false
    }
    markCopied()
  } catch {
    copied.value = false
    copyError.value = '复制失败，请检查浏览器剪贴板权限'
    showToast?.(copyError.value, true)
  }
}

const validateConnection = (): string => {
  const rawBaseUrl = props.baseUrl.trim()
  if (!rawBaseUrl) return '请先填写接口地址（Base URL）'
  try {
    const url = new URL(rawBaseUrl)
    if (!['http:', 'https:'].includes(url.protocol) || !url.hostname) throw new Error()
  } catch {
    return '请先填写有效的 HTTP 或 HTTPS 接口地址'
  }
  if (props.proxyEnabled) {
    const rawProxy = props.proxyUrl.trim()
    if (!rawProxy) return '请先填写代理地址'
    try {
      const url = new URL(rawProxy)
      if (!/^http:\/\/(?:[\w.-]+|\[[0-9a-f:.]+\])(?::\d+)?\/?$/i.test(rawProxy) || url.port === '0') {
        throw new Error()
      }
    } catch {
      return '请先填写有效的 HTTP 代理地址，如 http://proxy.example.com:8080'
    }
  }
  return ''
}

const fetchModels = async (): Promise<void> => {
  if (props.disabled || fetching.value) return
  const validationError = validateConnection()
  if (validationError) {
    fetchError.value = validationError
    return
  }

  cancelPendingRequest()
  const seq = requestSeq
  const sig = connectionSignature.value
  const controller = new AbortController()
  abortController = controller
  fetching.value = true
  fetchError.value = ''
  let timedOut = false
  const timer = setTimeout(() => {
    timedOut = true
    controller.abort()
  }, 35000)

  try {
    const data = await requestJson<FetchModelsResponse>('/admin/api/llm-models', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      signal: controller.signal,
      body: JSON.stringify({
        baseUrl: props.baseUrl.trim(),
        apiKey: props.apiKey.trim(),
        path: props.path.trim(),
        proxyEnabled: Boolean(props.proxyEnabled),
        proxyUrl: props.proxyEnabled ? props.proxyUrl.trim() : ''
      })
    })
    if (seq !== requestSeq || connectionSignature.value !== sig) return
    if (!Array.isArray(data.models)) {
      throw new Error('服务端返回的模型列表格式无效')
    }
    const models = data.models
      .filter((item): item is string => typeof item === 'string')
      .map(item => item.trim())
      .filter(Boolean)
    fetchedModels.value = models
    hasFetched.value = true
    if (models.length > 0) {
      await openMenu()
    } else {
      closeMenu(false)
    }
  } catch (cause) {
    if (seq !== requestSeq || connectionSignature.value !== sig) return
    if (timedOut) {
      fetchError.value = '获取模型列表超时，请检查接口地址、代理或网络连接'
    } else if (cause instanceof Error && cause.name === 'AbortError') {
      return
    } else {
      fetchError.value = requestError(cause, '获取模型列表失败')
    }
  } finally {
    clearTimeout(timer)
    if (seq === requestSeq) {
      fetching.value = false
      abortController = null
    }
  }
}

const handleInput = (event: Event): void => {
  const target = event.target as HTMLInputElement
  emit('update:modelValue', target.value)
}

const handleInputKeydown = (event: KeyboardEvent): void => {
  if (event.key === 'ArrowDown' && fetchedModels.value.length > 0 && !open.value) {
    event.preventDefault()
    void openMenu()
  }
}

const handleSearchKeydown = (event: KeyboardEvent): void => {
  const count = filteredModels.value.length
  switch (event.key) {
    case 'ArrowDown':
      event.preventDefault()
      if (count > 0) {
        activeIndex.value = activeIndex.value < 0 ? 0 : Math.min(count - 1, activeIndex.value + 1)
        void nextTick(scrollActiveIntoView)
      }
      return
    case 'ArrowUp':
      event.preventDefault()
      if (count > 0) {
        activeIndex.value = activeIndex.value < 0 ? count - 1 : Math.max(0, activeIndex.value - 1)
        void nextTick(scrollActiveIntoView)
      }
      return
    case 'PageDown':
      event.preventDefault()
      if (count > 0) {
        activeIndex.value = activeIndex.value < 0 ? 0 : Math.min(count - 1, activeIndex.value + 6)
        void nextTick(scrollActiveIntoView)
      }
      return
    case 'PageUp':
      event.preventDefault()
      if (count > 0) {
        activeIndex.value = activeIndex.value < 0 ? count - 1 : Math.max(0, activeIndex.value - 6)
        void nextTick(scrollActiveIntoView)
      }
      return
    case 'Enter':
      event.preventDefault()
      if (activeIndex.value >= 0 && activeIndex.value < count) {
        selectModel(filteredModels.value[activeIndex.value])
      }
      return
    case 'Escape':
      event.preventDefault()
      event.stopPropagation()
      closeMenu(true)
      return
    case 'Tab':
      if (event.shiftKey) {
        closeMenu(false)
      }
      return
  }
}

const handlePopupFocusOut = (event: FocusEvent): void => {
  if (copyingFallback) return
  const next = event.relatedTarget as Node | null
  if (next && (popup.value?.contains(next) || inputRow.value?.contains(next))) return
  closeMenu(false)
}

watch(connectionSignature, () => {
  cancelPendingRequest()
  closeMenu(false)
  fetchedModels.value = []
  hasFetched.value = false
  fetchError.value = ''
})

watch(() => props.disabled, isDisabled => {
  if (isDisabled) {
    cancelPendingRequest()
    closeMenu(false)
  }
})

watch(searchQuery, () => {
  if (!open.value) return
  activeIndex.value = filteredModels.value.length > 0 ? 0 : -1
  void nextTick(updatePosition)
})

onBeforeUnmount(() => {
  cancelPendingRequest()
  clearCopiedState()
  unbindGlobalListeners()
})

const focus = (): void => {
  inputRef.value?.focus()
}

const select = (): void => {
  inputRef.value?.select()
}

defineExpose({
  focus,
  select,
  inputRow,
  inputRef,
  searchInput,
  popup,
  listRef,
  fetching,
  fetchError,
  hasFetched,
  fetchedModels,
  filteredModels,
  open,
  searchQuery,
  activeIndex,
  copied,
  copyError,
  placement,
  popupStyle,
  fetchModels,
  openMenu,
  closeMenu,
  toggleMenu,
  selectModel,
  clearSearch,
  buildModelsJson,
  copyAllModelsJson,
  handleInputKeydown,
  handleSearchKeydown,
  handlePopupFocusOut,
  handleOutsidePointerDown,
  updatePosition
})
</script>

<template>
  <div class="model-name-field">
    <div ref="inputRow" class="model-input-row">
      <div class="model-input-wrap" :class="{'has-picker': fetchedModels.length > 0}">
        <input
          :id="id"
          ref="inputRef"
          :value="modelValue"
          :disabled="disabled"
          :placeholder="placeholder"
          :aria-invalid="ariaInvalid"
          :aria-describedby="describedBy"
          class="form-input"
          type="text"
          @input="handleInput"
          @keydown="handleInputKeydown"
          @blur="emit('blur', $event)"
        >
        <button
          v-if="fetchedModels.length > 0"
          type="button"
          class="model-picker-toggle"
          :class="{'is-open': open}"
          :disabled="disabled"
          aria-haspopup="listbox"
          :aria-expanded="open"
          :aria-controls="open ? listboxId : undefined"
          :aria-label="`从已获取的 ${fetchedModels.length} 个模型中选择`"
          :title="`从已获取的 ${fetchedModels.length} 个模型中选择`"
          @click="toggleMenu"
        >
          <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
            <path d="m6 9 6 6 6-6"/>
          </svg>
        </button>
      </div>
      <button
        type="button"
        class="btn btn-secondary model-fetch-btn"
        :disabled="disabled || fetching"
        @click="fetchModels"
      >
        {{ fetching ? '获取中…' : '获取模型' }}
      </button>
    </div>

    <p v-if="fetchError" :id="errorId" class="model-fetch-error" role="alert">{{ fetchError }}</p>
    <p v-else-if="statusMessage" :id="statusId" class="model-fetch-status" role="status">{{ statusMessage }}</p>

    <Teleport :to="teleportTarget" :disabled="!canTeleport">
      <div
        v-if="open"
        ref="popup"
        class="model-picker-popup"
        :class="placement === 'top' ? 'is-top' : 'is-bottom'"
        :style="popupStyle"
        @keydown.esc.prevent.stop="closeMenu(true)"
        @focusout="handlePopupFocusOut"
      >
        <div class="model-picker-header">
          <div class="model-picker-search-wrap">
            <input
              ref="searchInput"
              v-model="searchQuery"
              type="text"
              class="model-picker-search"
              role="combobox"
              aria-autocomplete="list"
              :aria-expanded="true"
              :aria-controls="listboxId"
              :aria-activedescendant="activeOptionId"
              aria-label="搜索可用模型"
              placeholder="搜索模型名称…"
              @keydown="handleSearchKeydown"
            >
            <button
              v-if="searchQuery"
              type="button"
              class="model-picker-clear"
              aria-label="清空搜索"
              title="清空搜索"
              @mousedown.prevent
              @click="clearSearch"
            >
              ×
            </button>
          </div>
          <span class="model-picker-count" aria-live="polite">
            {{ searchQuery.trim() ? `${filteredModels.length} / ${fetchedModels.length}` : `${fetchedModels.length} 个` }}
          </span>
        </div>

        <div
          v-if="filteredModels.length > 0"
          :id="listboxId"
          ref="listRef"
          class="model-picker-list"
          role="listbox"
          aria-label="可用模型列表"
        >
          <div
            v-for="(model, index) in filteredModels"
            :id="optionId(index)"
            :key="model"
            role="option"
            class="model-picker-option"
            :class="{
              'is-selected': model === modelValue.trim(),
              'is-active': index === activeIndex
            }"
            :aria-selected="model === modelValue.trim()"
            @mousedown.prevent
            @click="selectModel(model)"
            @pointermove="activeIndex = index"
          >
            <span class="model-picker-option-label">{{ model }}</span>
            <span class="model-picker-option-check" aria-hidden="true">
              <svg v-if="model === modelValue.trim()" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">
                <path d="M20 6 9 17l-5-5"/>
              </svg>
            </span>
          </div>
        </div>

        <div v-else class="model-picker-empty" role="status">
          <span>没有匹配的模型</span>
          <button type="button" class="btn btn-secondary btn-sm" @mousedown.prevent @click="clearSearch">
            清除搜索
          </button>
        </div>

        <div v-if="fetchedModels.length > 0" class="model-picker-footer">
          <span v-if="copyError" class="model-picker-copy-error" role="alert">{{ copyError }}</span>
          <span v-else-if="copied" class="model-picker-copy-status" role="status">已复制全部 {{ fetchedModels.length }} 个模型</span>
          <button
            type="button"
            class="btn btn-secondary btn-sm model-picker-copy-btn"
            :title="`以 JSON 格式复制全部 ${fetchedModels.length} 个模型名称`"
            @mousedown.prevent
            @click="copyAllModelsJson"
          >
            {{ copied ? '已复制 JSON' : '复制全部模型 (JSON)' }}
          </button>
        </div>
      </div>
    </Teleport>
  </div>
</template>

<style scoped>
.model-name-field {
  display: grid;
  gap: 6px;
  min-width: 0;
  width: 100%;
}

.model-input-row {
  display: flex;
  align-items: stretch;
  gap: 8px;
  min-width: 0;
}

.model-input-wrap {
  position: relative;
  display: flex;
  flex: 1 1 auto;
  min-width: 0;
}

.model-input-wrap > input.form-input {
  width: 100%;
  height: 36px;
  min-height: 36px;
  padding: 6px 10px;
  line-height: 22px;
  background-color: color-mix(in srgb, var(--input-bg) 75%, var(--card-bg));
}

.model-input-wrap.has-picker > input.form-input {
  padding-right: 36px;
}

.model-picker-toggle {
  position: absolute;
  top: 50%;
  right: 4px;
  transform: translateY(-50%);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 28px;
  height: 28px;
  padding: 0;
  border: 0;
  border-radius: var(--radius-xs);
  background: transparent;
  color: var(--text-secondary);
  cursor: pointer;
  transition: background-color 0.15s ease, color 0.15s ease;
}

.model-picker-toggle:hover:not(:disabled) {
  background: var(--primary-softer);
  color: var(--primary);
}

.model-picker-toggle:focus-visible {
  outline: 2px solid var(--focus-ring);
  outline-offset: 1px;
}

.model-picker-toggle:disabled {
  opacity: 0.5;
  cursor: not-allowed;
}

.model-picker-toggle svg {
  width: 16px;
  height: 16px;
  transition: transform 0.18s ease;
}

.model-picker-toggle.is-open svg {
  transform: rotate(180deg);
  color: var(--primary);
}

.model-fetch-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
  height: 36px;
  min-height: 36px;
  padding: 0 12px;
  font-size: 13px;
  white-space: nowrap;
}

.model-fetch-error {
  margin: 0;
  font-size: 12px;
  line-height: 1.45;
  color: var(--danger);
  overflow-wrap: anywhere;
}

.model-fetch-status {
  margin: 0;
  font-size: 12px;
  line-height: 1.45;
  color: var(--text-secondary);
  overflow-wrap: anywhere;
}

@media (max-width: 600px) {
  .model-input-wrap > input.form-input,
  .model-fetch-btn {
    min-height: 44px;
    height: auto;
  }

  .model-input-wrap.has-picker > input.form-input {
    padding-right: 44px;
  }

  .model-picker-toggle {
    width: 36px;
    height: 36px;
  }
}

@media (prefers-reduced-motion: reduce) {
  .model-picker-toggle,
  .model-picker-toggle svg {
    transition: none;
  }
}
</style>

<style>
.model-picker-popup {
  z-index: 1200;
  display: flex;
  flex-direction: column;
  box-sizing: border-box;
  border: 1px solid var(--popover-border, var(--border-strong));
  border-radius: var(--radius-md);
  background: var(--popover-bg, var(--card-bg));
  color: var(--text-primary);
  box-shadow: var(--popover-shadow, 0 14px 36px rgba(15, 23, 42, 0.18), 0 4px 12px rgba(15, 23, 42, 0.10));
  overflow: hidden;
  transform-origin: top center;
  animation: model-picker-enter 140ms cubic-bezier(0.16, 1, 0.3, 1);
}

.model-picker-popup.is-top {
  transform-origin: bottom center;
  animation-name: model-picker-enter-top;
}

.model-picker-header {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 8px;
  border-bottom: 1px solid color-mix(in srgb, var(--border) 65%, transparent);
}

.model-picker-search-wrap {
  position: relative;
  display: flex;
  flex: 1 1 auto;
  min-width: 0;
}

.model-picker-search {
  width: 100%;
  height: 32px;
  padding: 4px 28px 4px 10px;
  border: 1px solid var(--control-border);
  border-radius: var(--radius-sm);
  background: var(--input-bg);
  color: var(--text-primary);
  font-family: inherit;
  font-size: 13px;
  line-height: 1.4;
}

.model-picker-search:focus {
  outline: 2px solid var(--focus-ring);
  outline-offset: -1px;
  border-color: var(--primary);
}

.model-picker-clear {
  position: absolute;
  top: 50%;
  right: 4px;
  transform: translateY(-50%);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 24px;
  height: 24px;
  padding: 0;
  border: 0;
  border-radius: var(--radius-xs);
  background: transparent;
  color: var(--text-secondary);
  font-size: 16px;
  line-height: 1;
  cursor: pointer;
}

.model-picker-clear:hover {
  background: var(--popover-hover, var(--bg-secondary));
  color: var(--text-primary);
}

.model-picker-clear:focus-visible {
  outline: 2px solid var(--focus-ring);
  outline-offset: 1px;
}

.model-picker-count {
  flex-shrink: 0;
  font-size: 12px;
  color: var(--text-secondary);
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
}

.model-picker-list {
  flex: 1 1 auto;
  min-height: 0;
  overflow-y: auto;
  overscroll-behavior: contain;
  padding: 5px;
}

.model-picker-option {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
  min-height: 34px;
  padding: 6px 10px;
  border-radius: var(--radius-sm);
  font-family: 'SF Mono', 'Menlo', 'Consolas', monospace;
  font-size: 13px;
  line-height: 1.4;
  color: var(--text-primary);
  cursor: pointer;
  user-select: none;
  transition: background-color 0.12s ease, color 0.12s ease;
}

.model-picker-option.is-active {
  outline: 2px solid var(--focus-ring);
  outline-offset: -2px;
  background: var(--popover-hover, var(--bg-secondary));
}

.model-picker-option.is-selected {
  background: var(--primary-soft);
  color: var(--primary);
  font-weight: 600;
}

.model-picker-option-label {
  flex: 1;
  min-width: 0;
  overflow-wrap: anywhere;
}

.model-picker-option-check {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
  width: 16px;
  height: 16px;
  color: var(--primary);
}

.model-picker-option-check svg {
  width: 15px;
  height: 15px;
}

.model-picker-empty {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
  padding: 14px 12px;
  font-size: 13px;
  color: var(--text-secondary);
}

.model-picker-footer {
  display: flex;
  align-items: center;
  justify-content: flex-end;
  gap: 8px;
  padding: 6px 8px;
  border-top: 1px solid color-mix(in srgb, var(--border) 65%, transparent);
  background: color-mix(in srgb, var(--bg-secondary) 45%, var(--popover-bg, var(--card-bg)));
}

.model-picker-copy-status,
.model-picker-copy-error {
  margin-right: auto;
  font-size: 12px;
  line-height: 1.4;
}

.model-picker-copy-status {
  color: var(--success);
}

.model-picker-copy-error {
  color: var(--danger);
}

.model-picker-copy-btn {
  flex-shrink: 0;
  min-height: 30px;
  padding: 4px 10px;
  font-size: 12px;
  white-space: nowrap;
}

@keyframes model-picker-enter {
  from {
    opacity: 0;
    transform: translateY(-4px) scale(0.985);
  }
  to {
    opacity: 1;
    transform: translateY(0) scale(1);
  }
}

@keyframes model-picker-enter-top {
  from {
    opacity: 0;
    transform: translateY(4px) scale(0.985);
  }
  to {
    opacity: 1;
    transform: translateY(0) scale(1);
  }
}

@media (pointer: coarse) {
  .model-picker-search {
    height: 40px;
    font-size: 16px;
  }

  .model-picker-option {
    min-height: 44px;
    padding: 10px 12px;
    font-size: 14px;
  }

  .model-picker-copy-btn {
    min-height: 36px;
    padding: 6px 12px;
    font-size: 13px;
  }
}

@media (prefers-reduced-motion: reduce) {
  .model-picker-popup,
  .model-picker-option {
    animation: none;
    transition: none;
  }
}

@media (forced-colors: active) {
  .model-picker-popup {
    border: 1px solid CanvasText;
    box-shadow: none;
  }

  .model-picker-option.is-active {
    outline-color: Highlight;
  }
}
</style>
