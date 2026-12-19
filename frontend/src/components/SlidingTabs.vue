<script setup lang="ts">
import {nextTick, ref, watch} from 'vue'

const props = withDefaults(defineProps<{
  modelValue: string
  items: readonly {key: string, label: string, dividerAfter?: boolean}[]
  label: string
  idPrefix: string
  itemMinWidth?: number
  orientation?: 'horizontal' | 'vertical'
}>(), {itemMinWidth: 104, orientation: 'horizontal'})
const emit = defineEmits<{'update:modelValue': [value: string]}>()
const tablist = ref<HTMLElement | null>(null)
const focusedKey = ref(props.modelValue)
const tabId = (key: string): string => `${props.idPrefix}-tab-${encodeURIComponent(key)}`
const panelId = (key: string): string => `${props.idPrefix}-panel-${encodeURIComponent(key)}`
watch(() => props.modelValue, value => { focusedKey.value = value })

const focusTab = (key: string): void => {
  focusedKey.value = key
  const tab = tablist.value?.querySelector<HTMLElement>(`[id="${tabId(key)}"]`)
  tab?.focus()
  tab?.scrollIntoView({block: 'nearest', inline: 'nearest'})
}
const moveFocus = (event: KeyboardEvent, key: string): void => {
  const index = props.items.findIndex(item => item.key === key)
  const nextKey = props.orientation === 'vertical' ? 'ArrowDown' : 'ArrowRight'
  const prevKey = props.orientation === 'vertical' ? 'ArrowUp' : 'ArrowLeft'
  let target: number
  switch (event.key) {
    case nextKey: target = (index + 1) % props.items.length; break
    case prevKey: target = (index - 1 + props.items.length) % props.items.length; break
    case 'Home': target = 0; break
    case 'End': target = props.items.length - 1; break
    default: return
  }
  event.preventDefault()
  const item = props.items[target]
  if (item) focusTab(item.key)
}
// 方向键只移动焦点，Enter／空格通过原生按钮激活，避免触发未保存修改确认。
const activate = async (key: string): Promise<void> => {
  emit('update:modelValue', key)
  await nextTick()
  // 父页面可能拒绝切换，焦点与最终选中的标签保持一致。
  focusTab(props.modelValue)
}
</script>

<template>
  <div class="sliding-tabs-root" :class="{'is-vertical': orientation === 'vertical'}">
    <p :id="`${idPrefix}-instructions`" class="sr-only">
      {{ orientation === 'vertical' ? '使用上下方向键、Home 或 End 移动焦点，按 Enter 或空格切换内容。' : '使用左右方向键、Home 或 End 移动焦点，按 Enter 或空格切换内容。' }}
    </p>
    <div class="sliding-tabs-rail">
      <div class="sliding-tabs-scroll">
        <div ref="tablist" class="tabs sliding-tabs" role="tablist" :aria-label="label" :aria-describedby="`${idPrefix}-instructions`" :aria-orientation="orientation"
             :style="{'--tab-count': items.length, '--tab-index': Math.max(0, items.findIndex(item => item.key === modelValue)), '--tabs-min-width': `${items.length * itemMinWidth}px`}">
          <span class="sliding-tab-indicator" aria-hidden="true"></span>
          <button v-for="item in items" :id="tabId(item.key)" :key="item.key" type="button" class="tab" role="tab"
                  :class="{active: modelValue === item.key, 'divider-after': Boolean(item.dividerAfter)}" :aria-selected="modelValue === item.key"
                  :aria-controls="panelId(item.key)" :tabindex="focusedKey === item.key ? 0 : -1"
                  @focus="focusedKey = item.key" @keydown="moveFocus($event, item.key)"
                  @click="activate(item.key)">{{ item.label }}</button>
        </div>
      </div>
      <slot name="aside"/>
    </div>
    <section v-for="item in items" :id="panelId(item.key)" :key="item.key" class="sliding-tabs-panel" role="tabpanel"
             :aria-labelledby="tabId(item.key)" :hidden="modelValue !== item.key" tabindex="0">
      <slot v-if="modelValue === item.key" name="panel" :item="item"/>
    </section>
  </div>
</template>

<style scoped>
.sliding-tabs-scroll {
  overflow-x: auto;
  margin-bottom: 20px;
}

.sliding-tabs {
  position: relative;
  isolation: isolate;
  display: flex;
  width: 100%;
  min-width: var(--tabs-min-width);
  margin-bottom: 0;
  gap: 0;
}

.sliding-tabs-panel {
  min-width: 0;
}

.sliding-tabs-panel[hidden] {
  display: none;
}

.tab {
  position: relative;
  flex: 1 0 0;
  min-height: 42px;
  padding: 10px 12px;
  white-space: nowrap;
  transition: color 160ms ease, background-color 160ms ease;
}

.tab:focus-visible { outline: 2px solid var(--focus-ring); outline-offset: -3px; }

.tab.active {
  background: transparent;
  border-color: transparent;
}

.sliding-tab-indicator {
  position: absolute;
  inset: 0 auto 0 0;
  width: calc(100% / var(--tab-count));
  z-index: -1;
  pointer-events: none;
  background: var(--primary-soft);
  transform: translateX(calc(var(--tab-index) * 100%));
  transition: transform 220ms cubic-bezier(0.22, 0.61, 0.36, 1);
  border-radius: var(--radius-sm);
}

@media (min-width: 1100px) {
  .sliding-tabs { min-width: 0; }
  .tab { min-width: 0; white-space: normal; overflow-wrap: anywhere; }
}

.sliding-tabs-root.is-vertical {
  display: grid;
  grid-template-columns: 200px minmax(0, 1fr);
  align-items: start;
  gap: 20px;
}

.sliding-tabs-root.is-vertical > .sliding-tabs-rail {
  position: sticky;
  top: calc(var(--app-header-height, 72px) + 24px);
  max-height: calc(100dvh - var(--app-header-height, 72px) - 48px);
  overflow-y: auto;
  display: grid;
  gap: 12px;
}

.sliding-tabs-root.is-vertical > .sliding-tabs-rail > .sliding-tabs-scroll {
  overflow: visible;
  margin-bottom: 0;
  padding: 6px;
  background: var(--card-bg);
  border-radius: var(--radius-md);
}

.sliding-tabs-root.is-vertical > .sliding-tabs-rail > .sliding-tabs-scroll > .sliding-tabs {
  display: grid;
  grid-auto-rows: 1fr;
  min-width: 0;
  background: transparent;
}

.sliding-tabs-root.is-vertical > .sliding-tabs-rail > .sliding-tabs-scroll > .sliding-tabs > .tab {
  display: flex;
  align-items: center;
  width: 100%;
  min-height: 40px;
  padding: 8px 14px;
  text-align: left;
  font-size: 14px;
}

.sliding-tabs-root.is-vertical > .sliding-tabs-rail > .sliding-tabs-scroll > .sliding-tabs > .tab:hover:not(.active) {
  background: var(--primary-softer);
}

.sliding-tabs-root.is-vertical > .sliding-tabs-rail > .sliding-tabs-scroll > .sliding-tabs > .tab.divider-after::after {
  content: '';
  position: absolute;
  left: 12px;
  right: 12px;
  bottom: 0;
  border-bottom: 1px solid color-mix(in srgb, var(--border) 45%, transparent);
  pointer-events: none;
}

.sliding-tabs-root.is-vertical > .sliding-tabs-rail > .sliding-tabs-scroll > .sliding-tabs > .tab.divider-after.active::after {
  opacity: 0;
}

.sliding-tabs-root.is-vertical > .sliding-tabs-rail > .sliding-tabs-scroll > .sliding-tabs > .sliding-tab-indicator {
  inset: 0 0 auto 0;
  width: 100%;
  height: calc(100% / var(--tab-count));
  transform: translateY(calc(var(--tab-index) * 100%));
}

@media (prefers-reduced-motion: reduce) {
  .tab,
  .sliding-tab-indicator {
    transition: none;
  }
}
</style>
