<script setup lang="ts">
import {computed, nextTick, onBeforeUnmount, ref, useAttrs, watch} from 'vue'

export interface SelectOption {
  value: string
  label: string
  disabled?: boolean
}

defineOptions({inheritAttrs: false})

const props = withDefaults(defineProps<{
  modelValue?: string
  options: readonly SelectOption[]
  id?: string
  disabled?: boolean
  placeholder?: string
}>(), {
  modelValue: '',
  disabled: false,
  placeholder: ''
})

const emit = defineEmits<{
  'update:modelValue': [value: string]
  change: [value: string]
  blur: [event: FocusEvent]
}>()

const attrs = useAttrs()
const instanceId = `sf-${Math.random().toString(36).slice(2, 9)}`
const listboxId = computed(() => `${props.id || instanceId}-listbox`)
const optionId = (index: number): string => `${listboxId.value}-opt-${index}`

const trigger = ref<HTMLButtonElement | null>(null)
const popup = ref<HTMLElement | null>(null)
const open = ref(false)
const activeIndex = ref(-1)
const placement = ref<'bottom' | 'top'>('bottom')
const popupStyle = ref<Record<string, string>>({})
const teleportTarget = ref<string | HTMLElement>('body')
const canTeleport = typeof document !== 'undefined'

let typeaheadBuffer = ''
let typeaheadTimer: ReturnType<typeof setTimeout> | null = null

const selectedIndex = computed(() =>
  props.options.findIndex(option => option.value === props.modelValue)
)
const selectedOption = computed(() =>
  selectedIndex.value >= 0 ? props.options[selectedIndex.value] : undefined
)
const displayLabel = computed(() =>
  selectedOption.value?.label ?? props.placeholder
)
const activeOptionId = computed(() =>
  open.value && activeIndex.value >= 0 && activeIndex.value < props.options.length
    ? optionId(activeIndex.value)
    : undefined
)

const rootClass = computed(() => attrs.class)
const rootStyle = computed(() => attrs.style as Record<string, string> | string | undefined)
const triggerAttrs = computed(() => {
  const {class: _class, style: _style, ...rest} = attrs
  return rest
})

const firstEnabledIndex = (): number =>
  props.options.findIndex(option => !option.disabled)

const lastEnabledIndex = (): number => {
  for (let i = props.options.length - 1; i >= 0; i--) {
    if (!props.options[i].disabled) return i
  }
  return -1
}

const nextEnabledIndex = (from: number, step: 1 | -1): number => {
  let index = from + step
  while (index >= 0 && index < props.options.length) {
    if (!props.options[index].disabled) return index
    index += step
  }
  return from
}

const jumpEnabledIndex = (from: number, delta: number): number => {
  if (!props.options.length) return -1
  const target = Math.max(0, Math.min(props.options.length - 1, from + delta))
  if (!props.options[target].disabled) return target
  const direction: 1 | -1 = delta >= 0 ? 1 : -1
  const forward = nextEnabledIndex(target, direction)
  if (forward !== target && !props.options[forward]?.disabled) return forward
  const backward = nextEnabledIndex(target, direction === 1 ? -1 : 1)
  return !props.options[backward]?.disabled ? backward : from
}

const initialActiveIndex = (preferred: 'selected' | 'first' | 'last' = 'selected'): number => {
  if (preferred === 'first') return firstEnabledIndex()
  if (preferred === 'last') return lastEnabledIndex()
  if (selectedIndex.value >= 0 && !props.options[selectedIndex.value]?.disabled) {
    return selectedIndex.value
  }
  return firstEnabledIndex()
}

const scrollActiveIntoView = (): void => {
  if (activeIndex.value < 0 || !popup.value) return
  const item = popup.value.querySelector<HTMLElement>(`[id="${optionId(activeIndex.value)}"]`)
  item?.scrollIntoView?.({block: 'nearest'})
}

const updatePosition = (): void => {
  if (!open.value || !trigger.value || typeof window === 'undefined') return
  const rect = trigger.value.getBoundingClientRect()
  const vw = window.innerWidth
  const vh = window.innerHeight
  const viewport = window.visualViewport
  const visibleTop = viewport?.offsetTop ?? 0
  const visibleBottom = visibleTop + (viewport?.height ?? vh)
  if (rect.bottom < visibleTop || rect.top > visibleBottom || rect.right < 0 || rect.left > vw) {
    closeMenu(false)
    return
  }
  const gap = 6
  const margin = 8
  const maxListHeight = 280
  const spaceBelow = Math.max(0, visibleBottom - rect.bottom - gap - margin)
  const spaceAbove = Math.max(0, rect.top - visibleTop - gap - margin)
  const measuredHeight = popup.value?.scrollHeight ?? Math.min(props.options.length * 40 + 8, maxListHeight)
  const desiredHeight = Math.min(measuredHeight, maxListHeight)

  const placeTop = spaceBelow < Math.min(desiredHeight, 180) && spaceAbove > spaceBelow
  placement.value = placeTop ? 'top' : 'bottom'
  const availableHeight = Math.min(maxListHeight, Math.floor(placeTop ? spaceAbove : spaceBelow))

  const minWidth = Math.min(rect.width, vw - margin * 2)
  const maxWidth = Math.max(minWidth, Math.min(vw - margin * 2, 420))
  const popupWidth = Math.min(maxWidth, Math.max(minWidth, popup.value?.offsetWidth ?? minWidth))
  const left = Math.max(margin, Math.min(rect.left, vw - margin - popupWidth))

  const style: Record<string, string> = {
    position: 'fixed',
    left: `${Math.round(left)}px`,
    minWidth: `${Math.round(minWidth)}px`,
    maxWidth: `${Math.round(maxWidth)}px`,
    maxHeight: `${availableHeight}px`
  }
  if (placeTop) {
    style.top = 'auto'
    style.bottom = `${Math.round(vh - rect.top + gap)}px`
  } else {
    style.top = `${Math.round(rect.bottom + gap)}px`
    style.bottom = 'auto'
  }
  popupStyle.value = style
}

const handleOutsidePointerDown = (event: Event): void => {
  const target = event.target as Node | null
  if (!target) return
  if (trigger.value?.contains(target) || popup.value?.contains(target)) return
  if (trigger.value && Array.from(trigger.value.labels).some(label => label.contains(target))) {
    // 保持按钮焦点，让标签转发的 click 只切换一次菜单。
    event.preventDefault()
    return
  }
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

const clearTypeahead = (): void => {
  typeaheadBuffer = ''
  if (typeaheadTimer) {
    clearTimeout(typeaheadTimer)
    typeaheadTimer = null
  }
}

const openMenu = async (preferred: 'selected' | 'first' | 'last' = 'selected'): Promise<void> => {
  if (props.disabled || open.value) return
  clearTypeahead()
  if (canTeleport) {
    teleportTarget.value = trigger.value?.closest('dialog') ?? 'body'
  }
  activeIndex.value = initialActiveIndex(preferred)
  open.value = true
  bindGlobalListeners()
  updatePosition()
  await nextTick()
  updatePosition()
  scrollActiveIntoView()
}

const closeMenu = (restoreFocus = false): void => {
  if (!open.value) return
  clearTypeahead()
  open.value = false
  unbindGlobalListeners()
  if (restoreFocus) trigger.value?.focus()
}

const toggleMenu = (): void => {
  if (open.value) closeMenu(false)
  else void openMenu('selected')
}

const selectIndex = (index: number): void => {
  const option = props.options[index]
  if (!option || option.disabled) return
  const changed = option.value !== props.modelValue
  closeMenu(true)
  if (changed) {
    emit('update:modelValue', option.value)
    emit('change', option.value)
  }
}

const setActive = (index: number): void => {
  if (index >= 0 && index < props.options.length && !props.options[index].disabled) {
    activeIndex.value = index
  }
}

const runTypeahead = (char: string): void => {
  if (typeaheadTimer) clearTimeout(typeaheadTimer)
  typeaheadBuffer += char.toLowerCase()
  typeaheadTimer = setTimeout(() => {
    typeaheadBuffer = ''
    typeaheadTimer = null
  }, 500)

  const total = props.options.length
  if (!total) return
  const start = open.value ? activeIndex.value : selectedIndex.value
  const search = (query: string, offset: number): number => {
    for (let i = 0; i < total; i++) {
      const idx = (start + offset + i + total) % total
      const option = props.options[idx]
      if (!option.disabled && option.label.trim().toLowerCase().startsWith(query)) {
        return idx
      }
    }
    return -1
  }

  let match = search(typeaheadBuffer, typeaheadBuffer.length === 1 ? 1 : 0)
  if (match < 0 && typeaheadBuffer.length > 1) {
    const repeated = typeaheadBuffer.split('').every(c => c === typeaheadBuffer[0])
    if (repeated) match = search(typeaheadBuffer[0], 1)
  }
  if (match < 0) return

  if (open.value) {
    activeIndex.value = match
    void nextTick(scrollActiveIntoView)
  } else {
    const option = props.options[match]
    if (option.value !== props.modelValue) {
      emit('update:modelValue', option.value)
      emit('change', option.value)
    }
  }
}

const handleKeydown = (event: KeyboardEvent): void => {
  if (props.disabled) return

  if (!open.value) {
    switch (event.key) {
      case 'Enter':
      case ' ':
      case 'ArrowDown':
        event.preventDefault()
        void openMenu('selected')
        return
      case 'ArrowUp':
        event.preventDefault()
        void openMenu('selected')
        return
      case 'Home':
        event.preventDefault()
        void openMenu('first')
        return
      case 'End':
        event.preventDefault()
        void openMenu('last')
        return
      default:
        if (event.key.length === 1 && !event.ctrlKey && !event.metaKey && !event.altKey) {
          event.preventDefault()
          runTypeahead(event.key)
        }
        return
    }
  }

  switch (event.key) {
    case 'ArrowDown':
      event.preventDefault()
      activeIndex.value = activeIndex.value < 0 ? firstEnabledIndex() : nextEnabledIndex(activeIndex.value, 1)
      void nextTick(scrollActiveIntoView)
      return
    case 'ArrowUp':
      event.preventDefault()
      activeIndex.value = activeIndex.value < 0 ? lastEnabledIndex() : nextEnabledIndex(activeIndex.value, -1)
      void nextTick(scrollActiveIntoView)
      return
    case 'Home':
      event.preventDefault()
      activeIndex.value = firstEnabledIndex()
      void nextTick(scrollActiveIntoView)
      return
    case 'End':
      event.preventDefault()
      activeIndex.value = lastEnabledIndex()
      void nextTick(scrollActiveIntoView)
      return
    case 'PageDown':
      event.preventDefault()
      activeIndex.value = activeIndex.value < 0 ? firstEnabledIndex() : jumpEnabledIndex(activeIndex.value, 5)
      void nextTick(scrollActiveIntoView)
      return
    case 'PageUp':
      event.preventDefault()
      activeIndex.value = activeIndex.value < 0 ? lastEnabledIndex() : jumpEnabledIndex(activeIndex.value, -5)
      void nextTick(scrollActiveIntoView)
      return
    case 'Enter':
    case ' ':
      event.preventDefault()
      if (activeIndex.value >= 0) selectIndex(activeIndex.value)
      else closeMenu(true)
      return
    case 'Escape':
      event.preventDefault()
      event.stopPropagation()
      closeMenu(true)
      return
    case 'Tab':
      closeMenu(false)
      return
    default:
      if (event.key.length === 1 && !event.ctrlKey && !event.metaKey && !event.altKey) {
        event.preventDefault()
        runTypeahead(event.key)
      }
  }
}

const handleBlur = (event: FocusEvent): void => {
  const next = event.relatedTarget as Node | null
  if (next && (trigger.value?.contains(next) || popup.value?.contains(next))) return
  closeMenu(false)
  emit('blur', event)
}

watch(() => props.disabled, isDisabled => {
  if (isDisabled) closeMenu(false)
})

watch(() => props.options, () => {
  if (!open.value) return
  if (activeIndex.value >= props.options.length || props.options[activeIndex.value]?.disabled) {
    activeIndex.value = initialActiveIndex('selected')
  }
  void nextTick(updatePosition)
})

onBeforeUnmount(() => {
  unbindGlobalListeners()
  clearTypeahead()
})
</script>

<template>
  <div class="select-field" :class="rootClass" :style="rootStyle">
    <button
      :id="id"
      ref="trigger"
      type="button"
      class="select-trigger"
      :class="{'is-open': open}"
      role="combobox"
      aria-haspopup="listbox"
      :aria-expanded="open"
      :aria-controls="open ? listboxId : undefined"
      :aria-activedescendant="activeOptionId"
      :disabled="disabled"
      v-bind="triggerAttrs"
      @click="toggleMenu"
      @keydown="handleKeydown"
      @blur="handleBlur"
    >
      <span class="select-value" :class="{'is-placeholder': !selectedOption}">{{ displayLabel }}</span>
      <span class="select-chevron" :class="{'is-open': open}" aria-hidden="true">
        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">
          <path d="m6 9 6 6 6-6"/>
        </svg>
      </span>
    </button>

    <Teleport :to="teleportTarget" :disabled="!canTeleport">
      <div
        v-if="open"
        :id="listboxId"
        ref="popup"
        class="select-popup"
        :class="placement === 'top' ? 'is-top' : 'is-bottom'"
        role="listbox"
        :aria-labelledby="typeof triggerAttrs['aria-labelledby'] === 'string' ? triggerAttrs['aria-labelledby'] : undefined"
        :aria-label="typeof triggerAttrs['aria-label'] === 'string' ? triggerAttrs['aria-label'] : undefined"
        :style="popupStyle"
      >
        <div
          v-for="(option, index) in options"
          :id="optionId(index)"
          :key="option.value"
          role="option"
          class="select-option"
          :class="{
            'is-selected': option.value === modelValue,
            'is-active': index === activeIndex,
            'is-disabled': option.disabled
          }"
          :aria-selected="option.value === modelValue"
          :aria-disabled="option.disabled || undefined"
          @mousedown.prevent
          @click="selectIndex(index)"
          @pointermove="setActive(index)"
        >
          <span class="select-option-label">{{ option.label }}</span>
          <span class="select-option-check" aria-hidden="true">
            <svg v-if="option.value === modelValue" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">
              <path d="M20 6 9 17l-5-5"/>
            </svg>
          </span>
        </div>
      </div>
    </Teleport>
  </div>
</template>

<style scoped>
.select-field {
  position: relative;
  display: block;
  min-width: 0;
  width: 100%;
}

.select-trigger {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  width: 100%;
  min-width: 0;
  min-height: var(--select-min-height, 42px);
  height: var(--select-height, auto);
  padding: var(--select-padding, 8px 12px 8px 14px);
  border: 1px solid var(--control-border);
  border-radius: var(--radius-sm);
  background: var(--select-bg, var(--input-bg));
  color: var(--text-primary);
  font-family: inherit;
  font-size: var(--select-font-size, 14px);
  line-height: 1.5;
  text-align: left;
  cursor: pointer;
  transition: border-color 0.15s ease, background-color 0.15s ease;
}

.select-trigger:hover:not(:disabled) {
  border-color: var(--primary);
}

.select-trigger.is-open {
  border-color: var(--primary);
  box-shadow: 0 0 0 2px var(--primary-soft);
}

.select-trigger:focus-visible {
  outline: 2px solid var(--focus-ring);
  outline-offset: 1px;
  border-color: var(--primary);
}

.select-trigger[aria-invalid='true'] {
  border-color: var(--danger);
}

.select-trigger:disabled {
  opacity: 0.55;
  cursor: not-allowed;
}

.select-value {
  flex: 1;
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.select-value.is-placeholder {
  color: var(--text-light);
}

.select-chevron {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
  width: 16px;
  height: 16px;
  color: var(--text-secondary);
  transition: transform 0.18s ease, color 0.15s ease;
}

.select-chevron svg {
  width: 16px;
  height: 16px;
}

.select-chevron.is-open {
  transform: rotate(180deg);
  color: var(--primary);
}

@media (prefers-reduced-motion: reduce) {
  .select-trigger,
  .select-chevron {
    transition: none;
  }
}
</style>

<style>
.select-popup {
  z-index: 1200;
  box-sizing: border-box;
  overflow-y: auto;
  overscroll-behavior: contain;
  padding: 5px;
  border: 1px solid var(--popover-border, var(--border-strong));
  border-radius: var(--radius-md);
  background: var(--popover-bg, var(--card-bg));
  color: var(--text-primary);
  box-shadow: var(--popover-shadow, 0 14px 36px rgba(15, 23, 42, 0.18), 0 4px 12px rgba(15, 23, 42, 0.10));
  transform-origin: top center;
  animation: select-popup-enter 140ms cubic-bezier(0.16, 1, 0.3, 1);
}

.select-popup.is-top {
  transform-origin: bottom center;
  animation-name: select-popup-enter-top;
}

.select-option {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
  min-height: 36px;
  padding: 7px 10px;
  border-radius: var(--radius-sm);
  font-size: 14px;
  line-height: 1.4;
  color: var(--text-primary);
  cursor: pointer;
  user-select: none;
  transition: background-color 0.12s ease, color 0.12s ease;
}

.select-option.is-active {
  outline: 2px solid var(--focus-ring);
  outline-offset: -2px;
  background: var(--popover-hover, var(--bg-secondary));
}

.select-option.is-selected {
  background: var(--primary-soft);
  color: var(--primary);
  font-weight: 600;
}

.select-option.is-disabled {
  opacity: 0.48;
  cursor: not-allowed;
}

.select-option-label {
  flex: 1;
  min-width: 0;
  overflow-wrap: anywhere;
}

.select-option-check {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
  width: 16px;
  height: 16px;
  color: var(--primary);
}

.select-option-check svg {
  width: 15px;
  height: 15px;
}

@keyframes select-popup-enter {
  from {
    opacity: 0;
    transform: translateY(-4px) scale(0.985);
  }
  to {
    opacity: 1;
    transform: translateY(0) scale(1);
  }
}

@keyframes select-popup-enter-top {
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
  .select-option {
    min-height: 44px;
    padding: 10px 12px;
    font-size: 15px;
  }
}

@media (prefers-reduced-motion: reduce) {
  .select-popup,
  .select-option {
    animation: none;
    transition: none;
  }
}

@media (forced-colors: active) {
  .select-popup {
    border: 1px solid CanvasText;
    box-shadow: none;
  }
  .select-option.is-active {
    outline-color: Highlight;
  }
}
</style>
