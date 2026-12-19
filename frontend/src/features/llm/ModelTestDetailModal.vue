<script setup lang="ts">
import {computed, inject, ref} from 'vue'
import ModalDialog from '../../components/ModalDialog.vue'
import SlidingTabs from '../../components/SlidingTabs.vue'

export interface ModelTestTrace {
  method: string
  url: string
  proxyUrl?: string
  status: number
  durationMs: number
  requestBody: string
  responseBody: string
}

const props = defineProps<{
  trace: ModelTestTrace
  ok: boolean
  summary: string
}>()

const emit = defineEmits<{
  close: []
}>()

const showToast = inject<((msg: string, isError?: boolean) => void) | undefined>('showToast', undefined)
const container = ref<HTMLElement | null>(null)
const activeTab = ref<'request' | 'response'>('response')

const pretty = (text: string): string => {
  if (!text) return ''
  try {
    return JSON.stringify(JSON.parse(text), null, 2)
  } catch {
    return text
  }
}

const requestText = computed(() => pretty(props.trace.requestBody))
const responseText = computed(() => pretty(props.trace.responseBody))
const bodyTabs = computed(() => [
  {key: 'request', label: `请求体（${props.trace.requestBody.length} 字符）`},
  {key: 'response', label: `响应体（${props.trace.responseBody.length} 字符）`}
] as const)
const activeBodyLabel = computed(() => activeTab.value === 'response' ? '响应体' : '请求体')
const activeBodyText = computed(() => activeTab.value === 'response' ? responseText.value : requestText.value)

const statusClass = computed(() =>
  props.trace.status === 0 ? 'st-none' : props.trace.status < 400 ? 'st-ok' : 'st-err'
)
const statusText = computed(() => props.trace.status === 0 ? '无响应' : String(props.trace.status))
const durationText = computed(() =>
  props.trace.durationMs < 1000 ? `${Math.round(props.trace.durationMs)} ms` : `${(props.trace.durationMs / 1000).toFixed(2)} s`
)

const copyActiveBody = async (): Promise<void> => {
  const text = activeBodyText.value
  if (!text) return
  try {
    if (typeof navigator !== 'undefined' && navigator.clipboard?.writeText) {
      try {
        await navigator.clipboard.writeText(text)
        showToast?.(`${activeBodyLabel.value}已复制`)
        return
      } catch {
        // HTTP 页面或剪贴板权限受限时尝试传统复制方式。
      }
    }
    if (typeof document === 'undefined') throw new Error('clipboard unavailable')
    const host = container.value ?? document.body
    const textarea = document.createElement('textarea')
    textarea.value = text
    textarea.setAttribute('readonly', '')
    textarea.style.position = 'fixed'
    textarea.style.opacity = '0'
    host.appendChild(textarea)
    try {
      textarea.focus()
      textarea.select()
      if (!document.execCommand('copy')) throw new Error('copy failed')
    } finally {
      textarea.remove()
    }
    showToast?.(`${activeBodyLabel.value}已复制`)
  } catch {
    showToast?.('复制失败，请手动选择内容复制', true)
  }
}
</script>

<template>
  <ModalDialog class="test-detail-overlay" labelledby="model-test-detail-title" @close="emit('close')">
    <div ref="container" class="test-detail-dialog">
      <div class="test-detail-header">
        <h2 id="model-test-detail-title" data-modal-initial-focus tabindex="-1">测试请求详情</h2>
        <button type="button" class="test-detail-close" aria-label="关闭" @click="emit('close')">×</button>
      </div>

      <div class="test-detail-content">
        <p class="test-detail-summary" :class="ok ? 'is-success' : 'is-error'">{{ summary }}</p>
        <div class="test-detail-meta">
          <span :class="['chip', statusClass]">{{ statusText }}</span>
          <span class="meta-duration">耗时 {{ durationText }}</span>
          <span class="meta-connection">{{ trace.proxyUrl ? `代理 ${trace.proxyUrl}` : '直连' }}</span>
          <code class="meta-url">{{ trace.method }} {{ trace.url }}</code>
        </div>

        <SlidingTabs
          v-model="activeTab"
          :items="bodyTabs"
          :item-min-width="120"
          label="测试报文内容"
          id-prefix="model-test-body"
          class="detail-tabs"
        >
          <template #aside>
            <button
              type="button"
              class="btn btn-secondary btn-sm copy-body-btn"
              :disabled="!activeBodyText"
              @click="copyActiveBody"
            >
              复制{{ activeBodyLabel }}
            </button>
          </template>
          <template #panel>
            <pre class="detail-body">{{ activeBodyText || '(无)' }}</pre>
          </template>
        </SlidingTabs>
      </div>

      <div class="test-detail-footer">
        <span class="footer-note">此记录已同步保存到「请求调试」，关闭窗口不会丢失当前未保存的配置。</span>
        <button type="button" class="btn btn-secondary" @click="emit('close')">关闭</button>
      </div>
    </div>
  </ModalDialog>
</template>

<style scoped>
.test-detail-overlay {
  display: grid;
  place-items: center;
  background: rgb(0 0 0 / 45%);
}

.test-detail-dialog {
  display: flex;
  flex-direction: column;
  width: min(760px, 94vw);
  max-height: 88dvh;
  background: var(--card-bg);
  color: var(--text-primary);
  border-radius: var(--radius-lg);
  overflow: hidden;
}

.test-detail-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
  padding: 16px 20px;
  border-bottom: 1px solid color-mix(in srgb, var(--border) 60%, transparent);
}

.test-detail-header h2 {
  margin: 0;
  font-size: 17px;
  font-weight: 600;
}

.test-detail-header h2:focus {
  outline: none;
}

.test-detail-close {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 32px;
  height: 32px;
  border: 0;
  border-radius: var(--radius-sm);
  background: transparent;
  color: var(--text-secondary);
  font-size: 20px;
  line-height: 1;
  cursor: pointer;
}

.test-detail-close:hover {
  background: var(--bg-secondary);
  color: var(--text-primary);
}

.test-detail-close:focus-visible {
  outline: 2px solid var(--focus-ring);
  outline-offset: 2px;
}

.test-detail-content {
  display: flex;
  flex-direction: column;
  gap: 12px;
  flex: 1 1 auto;
  min-height: 0;
  padding: 16px 20px;
  overflow-y: auto;
}

.test-detail-summary {
  margin: 0;
  padding: 8px 12px;
  border-radius: var(--radius-sm);
  font-size: 13px;
  font-weight: 600;
  overflow-wrap: anywhere;
}

.test-detail-summary.is-success {
  background: var(--success-soft);
  color: var(--success);
}

.test-detail-summary.is-error {
  background: var(--danger-soft);
  color: var(--danger);
}

.test-detail-meta {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px 12px;
  font-size: 13px;
  color: var(--text-secondary);
}

.chip {
  display: inline-flex;
  align-items: center;
  padding: 2px 8px;
  border-radius: var(--radius-xs);
  font-size: 12px;
  font-weight: 600;
  font-variant-numeric: tabular-nums;
}

.chip.st-ok {
  background: var(--success-soft);
  color: var(--success);
}

.chip.st-err {
  background: var(--danger-soft);
  color: var(--danger);
}

.chip.st-none {
  background: var(--warning-soft);
  color: var(--warning);
}

.meta-duration {
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
}

.meta-connection {
  padding: 2px 8px;
  border-radius: var(--radius-xs);
  background: var(--bg-secondary);
  color: var(--text-secondary);
  font-size: 12px;
  overflow-wrap: anywhere;
}

.meta-url {
  font-size: 12px;
  overflow-wrap: anywhere;
}

.detail-tabs {
  display: flex;
  flex-direction: column;
  flex: 1 1 auto;
  min-height: 0;
}

.detail-tabs :deep(.sliding-tabs-rail) {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 10px;
  flex-shrink: 0;
  margin-bottom: 12px;
}

.detail-tabs :deep(.sliding-tabs-scroll) {
  flex: 1 1 240px;
  min-width: 0;
  margin-bottom: 0;
}

.detail-tabs :deep(.tab) {
  min-height: 36px;
  padding: 7px 12px;
}

.copy-body-btn {
  margin-left: auto;
  flex-shrink: 0;
  white-space: nowrap;
}

.detail-body {
  margin: 0;
  padding: 12px 14px;
  max-height: 44dvh;
  overflow: auto;
  border-radius: var(--radius-sm);
  background: var(--bg-secondary);
  color: var(--text-primary);
  font-family: 'SF Mono', 'Menlo', 'Consolas', monospace;
  font-size: 12.5px;
  line-height: 1.55;
  white-space: pre-wrap;
  overflow-wrap: anywhere;
}

.test-detail-footer {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 10px 16px;
  padding: 12px 20px;
  border-top: 1px solid color-mix(in srgb, var(--border) 60%, transparent);
}

.footer-note {
  font-size: 12px;
  color: var(--text-secondary);
}
</style>
