<script lang="ts" setup>
/**
 * @file RequestDebug.vue
 * @brief 请求调试 - 查看最近 HTTP 请求与响应（图片数据会被省略）
 */
import {computed, inject, onMounted, onUnmounted, ref, shallowRef, watch} from 'vue'
import {useAdminWebSocket} from '../../composables/useAdminWebSocket'
import RequestError from '../../components/RequestError.vue'
import SlidingTabs from '../../components/SlidingTabs.vue'
import {requestJson, requestError} from '../../utils/api'
import type {HttpTraceEntry, HttpTraceListResult} from '../../vite-env.d'
import {sessionIdLabel} from '../../utils/session'

type BodyTab = 'request' | 'response'

const showToast = inject<(msg: string, isError?: boolean) => void>('showToast')

const entries = shallowRef<HttpTraceEntry[]>([])
const total = ref(0)
const loading = ref(false)
const loadError = ref('')
const loaded = ref(false)
const keyword = ref('')
const autoRefresh = ref(true)
const expandNestedJson = ref(true)
const selected = shallowRef<HttpTraceEntry | null>(null)
const activeBodyTab = ref<BodyTab>('request')
const clearing = ref(false)
let disposed = false
let controller: AbortController | undefined
let loadVersion = 0
let refreshQueued = false
let refreshTimer: number | undefined
let lastLoadStart = -Infinity
const refreshInterval = 300
const initialRetryDelay = 1000
let retryDelay = initialRetryDelay
const connected = ref(false)

const sessionLabel = (sessionId: string | null | undefined): string => sessionId ? sessionIdLabel(sessionId) : '系统请求'

const filtered = computed(() => {
  const kw = keyword.value.trim().toLowerCase()
  if (!kw) return entries.value
  return entries.value.filter(e =>
      `${e.tag} ${e.url} ${e.sessionId ?? ''}`.toLowerCase().includes(kw))
})

// 展开嵌套 JSON 的递归深度上限，防极端深层结构
const kMaxExpandDepth = 32

// 尝试把形如 JSON 对象/数组的字符串解析出来，原始类型或解析失败返回 null
const tryParseNested = (text: string): object | null => {
  const trimmed = text.trim()
  const head = trimmed.charAt(0)
  if (trimmed.length < 2 || (head !== '{' && head !== '[')) return null
  try {
    const parsed: unknown = JSON.parse(trimmed)
    return parsed !== null && typeof parsed === 'object' ? parsed : null
  } catch {
    return null
  }
}

// 递归展开字符串形式的嵌套 JSON（消息 content、工具调用 arguments 等），仅用于展示
const expandNested = (node: unknown, depth: number): unknown => {
  if (depth <= 0) return node
  if (typeof node === 'string') {
    const parsed = tryParseNested(node)
    return parsed ? expandNested(parsed, depth - 1) : node
  }
  if (Array.isArray(node)) return node.map(item => expandNested(item, depth - 1))
  if (node !== null && typeof node === 'object') {
    const out: Record<string, unknown> = {}
    for (const [key, value] of Object.entries(node)) {
      out[key] = expandNested(value, depth - 1)
    }
    return out
  }
  return node
}

// JSON 报文格式化显示，解析失败时原样返回；开启时把字符串形式的嵌套 JSON 展开显示
const pretty = (text: string | null | undefined): string => {
  if (!text) return ''
  try {
    const parsed: unknown = JSON.parse(text)
    return JSON.stringify(expandNestedJson.value ? expandNested(parsed, kMaxExpandDepth) : parsed, null, 2)
  } catch {
    return text
  }
}

const sizeOf = (text: string | null | undefined): number => text?.length ?? 0

// 仅在报文或展开选项变化时格式化，刷新列表与复制操作共用结果。
const requestText = computed(() => pretty(selected.value?.requestBody))
const responseText = computed(() => pretty(selected.value?.responseBody))

const bodyTabs = computed(() => [
  {key: 'request', label: `请求体（${sizeOf(selected.value?.requestBody)} 字符）`},
  {key: 'response', label: `响应体（${sizeOf(selected.value?.responseBody)} 字符）`},
] as const)

const activeBodyLabel = computed(() => activeBodyTab.value === 'request' ? '请求体' : '响应体')
const activeBodyText = computed(() => activeBodyTab.value === 'request' ? requestText.value : responseText.value)

const statusClass = (status: number): string =>
    status === 0 ? 'st-none' : status < 400 ? 'st-ok' : 'st-err'

const formatDuration = (ms: number): string =>
    ms < 1000 ? `${ms} ms` : `${(ms / 1000).toFixed(2)} s`

const sinceRefresh = ref(0)
let snapshotTime = 0
const elapsed = (entry: HttpTraceEntry): number => (entry.elapsedMs ?? 0) + sinceRefresh.value

watch(() => connected.value && autoRefresh.value && !loadError.value && entries.value.some(entry => entry.pending),
    (running, _, onCleanup) => {
      if (!running) return
      const timer = window.setInterval(() => {
        sinceRefresh.value = Math.floor(performance.now() - snapshotTime)
      }, 100)
      onCleanup(() => window.clearInterval(timer))
    })

const statusText = ({pending, status}: HttpTraceEntry): string =>
    pending ? '进行中' : status === 0 ? '无响应' : String(status)

const shortUrl = (url: string): string => url.replace(/^(?:https?|wss?):\/\//, '')

const copyText = async (text: string, label: string): Promise<void> => {
  if (!text) return
  try {
    if (navigator.clipboard?.writeText) {
      try {
        await navigator.clipboard.writeText(text)
        showToast?.(`${label}已复制`)
        return
      } catch {
        // HTTP 页面或浏览器权限限制下，尝试传统复制接口。
      }
    }

    const input = document.createElement('textarea')
    input.value = text
    input.style.position = 'fixed'
    input.style.opacity = '0'
    document.body.appendChild(input)
    try {
      input.focus()
      input.select()
      if (!document.execCommand('copy')) throw new Error('copy failed')
    } finally {
      input.remove()
    }
    showToast?.(`${label}已复制`)
  } catch {
    showToast?.('复制失败', true)
  }
}

const downloadTrace = async (id: number): Promise<void> => {
  try {
    const response = await fetch(`/admin/api/http-traces/download?id=${id}`)
    if (!response.ok) throw new Error('download failed')
    const url = URL.createObjectURL(await response.blob())
    const link = document.createElement('a')
    link.href = url
    link.download = `http-trace-${id}.json`
    document.body.appendChild(link)
    link.click()
    link.remove()
    window.setTimeout(() => URL.revokeObjectURL(url), 0)
  } catch {
    showToast?.('下载失败，记录可能已被清除', true)
  }
}

const cancelRefresh = (): void => {
  if (refreshTimer !== undefined) window.clearTimeout(refreshTimer)
  refreshTimer = undefined
  refreshQueued = false
}

const scheduleRefresh = (delay: number): void => {
  if (!autoRefresh.value || disposed || refreshTimer !== undefined) return
  if (delay <= 0) void load()
  else refreshTimer = window.setTimeout(() => void load(), delay)
}

const load = async (): Promise<void> => {
  if (loading.value || clearing.value || disposed) return
  cancelRefresh()
  lastLoadStart = performance.now()
  const version = ++loadVersion
  controller = new AbortController()
  const signal = controller.signal
  loading.value = true
  try {
    const data = await requestJson<HttpTraceListResult>('/admin/api/http-traces?limit=100', {signal})
    if (disposed || version !== loadVersion) return
    if (!Array.isArray(data.entries)) throw new Error('请求记录数据无效')
    snapshotTime = performance.now()
    sinceRefresh.value = 0
    const previous = new Map(entries.value.map(entry => [entry.id, entry]))
    entries.value = (data.entries || []).map(entry => {
      const old = previous.get(entry.id)
      return old && Object.keys(entry).every(key =>
          old[key as keyof HttpTraceEntry] === entry[key as keyof HttpTraceEntry]) ? old : entry
    })
    total.value = data.total || 0
    retryDelay = initialRetryDelay
    loadError.value = ''
    loaded.value = true
    // 保持选中项跟随最新数据
    if (selected.value) {
      selected.value = entries.value.find(e => e.id === selected.value!.id) ?? (selected.value.pending ? null : selected.value)
    }
  } catch (cause) {
    if (disposed || version !== loadVersion) return
    loadError.value = requestError(cause, '请求记录加载失败')
    scheduleRefresh(retryDelay)
    retryDelay = Math.min(retryDelay * 2, 10000)
  } finally {
    if (version === loadVersion) {
      loading.value = false
      if (refreshQueued) {
        refreshQueued = false
        refresh()
      }
    }
  }
}

const clearAll = async (): Promise<void> => {
  if (clearing.value || !window.confirm('确定清空所有请求记录？')) return
  cancelRefresh()
  clearing.value = true
  ++loadVersion
  controller?.abort()
  loading.value = false
  try {
    const response = await fetch('/admin/api/http-traces', {method: 'DELETE'})
    if (!response.ok) throw new Error(`HTTP ${response.status}`)
    if (disposed) return
    selected.value = null
    entries.value = []
    total.value = 0
    clearing.value = false
    await load()
    showToast?.('已清空')
  } catch {
    if (disposed) return
    showToast?.('清空失败', true)
    scheduleRefresh(initialRetryDelay)
  } finally {
    clearing.value = false
  }
}

const refresh = (immediate = false): void => {
  if (!autoRefresh.value || disposed) return
  // 合并加载期间的通知，避免错过请求结束事件。
  if (loading.value) refreshQueued = true
  else if (immediate) void load()
  else scheduleRefresh(refreshInterval - (performance.now() - lastLoadStart))
}

const handleMessage = (event: MessageEvent): void => {
  try {
    if (JSON.parse(event.data)?.type === 'http_traces_changed') refresh()
  } catch {
    // 忽略非 JSON 消息。
  }
}

useAdminWebSocket(handleMessage, {
  onConnected() {
    connected.value = true
    refresh(true)
  },
  onDisconnected() {
    connected.value = false
    cancelRefresh()
  }
})
watch(autoRefresh, enabled => {
  if (enabled) refresh(true)
  else cancelRefresh()
}, {flush: 'sync'})
onMounted(() => { if (!connected.value) void load() })
onUnmounted(() => { disposed = true; cancelRefresh(); ++loadVersion; controller?.abort() })
</script>

<template>
  <div class="request-debug">
    <div class="page-header">
      <div class="page-title">请求调试</div>
      <div class="page-subtitle">
        {{ entries.length }} / 共 {{ total }} 条 · 内存缓存，重启清空
      </div>
    </div>

    <div class="card toolbar">
      <label for="request-filter" class="form-label">筛选请求记录</label>
      <input id="request-filter" v-model="keyword" class="form-input search" placeholder="筛选 URL / 标签 / 会话 ID">
      <label class="auto-refresh">
        <input v-model="autoRefresh" type="checkbox"> 自动刷新{{ autoRefresh && !connected ? '（重连中）' : '' }}
      </label>
      <label class="auto-refresh">
        <input v-model="expandNestedJson" type="checkbox"> 展开嵌套 JSON
      </label>
      <button :disabled="loading" class="btn btn-secondary" type="button" @click="load">刷新</button>
      <button :disabled="clearing" class="btn btn-danger" type="button" @click="clearAll">{{ clearing ? '清空中…' : '清空' }}</button>
    </div>

    <div class="layout">
      <div class="card trace-list-card">
        <RequestError :message="loadError" :busy="loading" :stale="loaded" @retry="load"/>
        <p v-if="loading && !loaded" role="status">加载中…</p>
        <div v-else-if="!loadError && filtered.length === 0" class="empty">暂无请求记录</div>
        <button
            v-for="e in filtered"
            :key="e.id"
            :class="{ active: selected?.id === e.id }"
            type="button"
            :aria-pressed="selected?.id === e.id"
            class="trace-item"
            @click="selected = e"
        >
          <span class="row1">
            <span class="tid">#{{ e.id }}</span>
            <span class="time">{{ e.timestamp }}</span>
            <span v-if="e.pending" class="duration">{{ formatDuration(elapsed(e)) }}</span>
            <span v-else-if="e.durationMs != null" class="duration">{{ formatDuration(e.durationMs) }}</span>
            <span :class="['chip', statusClass(e.status)]">{{ statusText(e) }}</span>
          </span>
          <span class="row2">
            <span class="tag">{{ e.tag }}</span>
            <span class="method">{{ e.method }}</span>
            <span :title="shortUrl(e.url)" class="url">{{ shortUrl(e.url) }}</span>
          </span>
          <span class="row3">{{ sessionLabel(e.sessionId) }} · 请求 {{ sizeOf(e.requestBody) }} / 响应
            {{ sizeOf(e.responseBody) }} 字符
          </span>
        </button>
      </div>

      <div class="card detail-card">
        <template v-if="selected">
          <div class="detail-meta">
            <span :class="['chip', statusClass(selected.status)]">{{ statusText(selected) }}</span>
            <span v-if="selected.pending" class="duration">已用 {{ elapsed(selected) }} ms</span>
            <span v-else-if="selected.durationMs != null">耗时 {{ selected.durationMs }} ms</span>
            <span>{{ selected.method }} {{ selected.url }}</span>
            <span>· {{ sessionLabel(selected.sessionId) }} · #{{ selected.id }} · {{ selected.timestamp }}</span>
            <button class="btn btn-secondary btn-sm download-button" type="button"
                    @click="downloadTrace(selected.id)">下载原始记录</button>
          </div>
          <SlidingTabs
              v-model="activeBodyTab"
              :items="bodyTabs"
              :item-min-width="120"
              label="报文内容"
              id-prefix="request-debug-body"
              class="detail-tabs"
          >
            <template #aside>
              <button
                  :disabled="!activeBodyText"
                  class="btn btn-secondary btn-sm copy-body-button"
                  type="button"
                  @click="copyText(activeBodyText, activeBodyLabel)"
              >
                复制{{ activeBodyLabel }}
              </button>
            </template>
            <template #panel>
              <pre :key="selected.id" class="body-content">{{ activeBodyTab === 'response' && selected.pending ? '等待响应…' : activeBodyText || '(无)' }}</pre>
            </template>
          </SlidingTabs>
        </template>
        <div v-else class="empty">点击左侧请求查看完整内容</div>
      </div>
    </div>
  </div>
</template>

<style scoped>
.request-debug {
  display: flex;
  flex-direction: column;
  height: calc(100dvh - 32px);
  min-height: 0;
}

.toolbar {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 12px;
  flex-shrink: 0;
  border-top: 0;
  padding: 16px;
  margin-bottom: 16px;
}

.search {
  max-width: 320px;
  flex: 1 1 220px;
}

.auto-refresh {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  color: var(--text-secondary);
  font-size: 13px;
  white-space: nowrap;
}

.layout {
  display: grid;
  grid-template-columns: minmax(240px, 5fr) minmax(0, 7fr);
  gap: 16px;
  align-items: stretch;
  flex: 1;
  min-height: 0;
  border-top: 0;
}

.layout > .card {
  display: flex;
  flex-direction: column;
  min-width: 0;
  min-height: 0;
  border-top: 0;
  margin-bottom: 0;
  overflow-y: auto;
  overscroll-behavior-y: contain;
  scrollbar-gutter: stable;
}

@media (max-width: 1100px) {
  .layout {
    grid-template-columns: minmax(0, 1fr);
    grid-template-rows: minmax(100px, 35%) minmax(0, 1fr);
  }

  .layout > .detail-card {
    border-left: 0;
    border-top: 0;
    padding: 20px;
  }
}

.trace-list-card {
  padding: 0;
}

.trace-item {
  display: block;
  width: 100%;
  text-align: left;
  font: inherit;
  color: inherit;
  background: transparent;
  border: 0;
  flex-shrink: 0;
  padding: 14px 16px;
  border-radius: var(--radius-sm);
  cursor: pointer;
  border-bottom: 1px solid var(--border);
}

.trace-item:focus-visible {
  outline: 2px solid var(--primary);
  outline-offset: -2px;
}

.trace-item:hover {
  background: var(--row-hover);
}

.trace-item.active {
  background: var(--bg-secondary);
  box-shadow: inset 3px 0 var(--primary);
}

.row1,
.row2,
.detail-meta {
  display: flex;
  align-items: center;
  gap: 8px;
}

.download-button {
  margin-left: auto;
}

.tid {
  font-weight: 600;
  color: var(--text-secondary);
  font-size: 12px;
}

.time {
  min-width: 0;
  overflow-wrap: anywhere;
  flex: 1;
  font-size: 12px;
  color: var(--text-light);
}

.duration {
  white-space: nowrap;
  font-size: 12px;
  font-variant-numeric: tabular-nums;
}

.chip {
  padding: 1px 8px;
  border-radius: var(--radius-pill);
  font-size: 12px;
  font-weight: 600;
  white-space: nowrap;
}

.st-ok {
  background: var(--success-soft);
  color: var(--success);
}

.st-err {
  background: var(--danger-soft);
  color: var(--danger);
}

.st-none {
  background: var(--warning-soft);
  color: var(--warning);
}

.tag {
  background: var(--primary-soft);
  color: var(--primary);
  padding: 1px 8px;
  border-radius: var(--radius-pill);
  font-size: 12px;
  white-space: nowrap;
}

.method {
  font-size: 12px;
  font-weight: 700;
  color: var(--text-secondary);
}

.url {
  min-width: 0;
  font-size: 13px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  direction: rtl;
  text-align: left;
}

.row3 {
  display: block;
  margin-top: 4px;
  font-size: 12px;
  color: var(--text-light);
}

.detail-card {
  min-width: 0;
  padding: 20px;
  border-left: 0;
}

.detail-meta {
  flex-shrink: 0;
  flex-wrap: wrap;
  overflow-wrap: anywhere;
  font-size: 13px;
  color: var(--text-secondary);
  padding: 12px;
  border-bottom: 0;
  background: var(--bg-secondary);
  border-radius: var(--radius-sm);
}

.detail-tabs {
  display: flex;
  flex-direction: column;
  flex: 1;
  min-height: 0;
  margin-top: 12px;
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

.detail-tabs :deep(.sliding-tabs-panel:not([hidden])) {
  display: flex;
  flex-direction: column;
  flex: 1;
  min-height: 0;
}

.detail-tabs :deep(.sliding-tabs-panel:focus-visible) {
  outline: 2px solid var(--focus-ring);
  outline-offset: 2px;
  border-radius: var(--radius-sm);
}

.copy-body-button {
  margin-left: auto;
  flex-shrink: 0;
}

.body-content {
  flex: 1;
  min-height: 160px;
  margin: 0;
  padding: 12px;
  overflow: auto;
  overscroll-behavior: contain;
  background: var(--code-bg);
  color: var(--code-text);
  border-radius: var(--radius-sm);
  font-size: 12px;
  line-height: 1.5;
  white-space: pre-wrap;
  word-break: break-all;
}

.empty {
  flex: 1;
  display: grid;
  place-items: center;
  padding: 32px 16px;
  text-align: center;
  color: var(--text-light);
}
</style>
