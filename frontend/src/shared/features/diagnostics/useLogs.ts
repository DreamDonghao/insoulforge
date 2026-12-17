import {inject, computed, nextTick, onMounted, onUnmounted, ref} from 'vue'
import {requestError} from '../../../utils/api'
import type {SessionSummary, LogEntry, LogQueryResult} from '../../../vite-env.d'
import {sessionIdLabel, sessionKey, sessionLabel} from '../../../utils/session'

const levelOptions = [
  {value: 'all', label: '全部'},
  {value: 'trace', label: 'trace'},
  {value: 'debug', label: 'debug'},
  {value: 'info', label: 'info'},
  {value: 'warn', label: 'warn'},
  {value: 'error', label: 'error'}
] as const

export function useLogs() {
const groups = ref<SessionSummary[]>([])

const scopeOptions = computed(() => [
  {value: 'all', label: '全部日志'},
  {value: 'system', label: '系统日志'},
  ...groups.value.map(g => ({value: sessionKey(g), label: sessionLabel(g)}))
])

const entries = ref<LogEntry[]>([])

const loading = ref(false)

const loadError = ref('')

const loaded = ref(false)

const retryAppend = ref(false)

const groupsError = ref('')

const groupsLoading = ref(false)

const followLatest = ref(true)

const connectionState = ref<'connecting' | 'connected' | 'reconnecting'>('connecting')

const connectionLabel = computed(() => ({connecting: '正在连接实时日志…', connected: '实时日志已连接', reconnecting: '实时日志已断开，正在重连；数据可能过期'}[connectionState.value]))

const hasMore = ref(false)

const nextBeforeId = ref(0)

const currentLevel = ref('info')

const size = ref(0)

const groupId = ref<'all' | 'system' | string>('all')

const level = ref<'all' | string>('all')

const keyword = ref('')

const limit = ref(200)

const activeFilters = ref({sessionId: 'all', level: 'all', keyword: ''})

let replacingSnapshot = false

let liveDuringSnapshot: LogEntry[] = []

const matchesFilters = (entry: LogEntry): boolean => {
  const filter = activeFilters.value
  return (filter.sessionId === 'all' || entry.sessionId === (filter.sessionId === 'system' ? null : filter.sessionId)) &&
      (filter.level === 'all' || entry.level === filter.level) &&
      (!filter.keyword || entry.source.includes(filter.keyword) || entry.content.includes(filter.keyword))
}

const logListEl = ref<HTMLElement | null>(null)

let logWs: WebSocket | null = null

let reconnectTimer: number | undefined

let scrollFrame: number | undefined

let forceScroll = false

let disposed = false

let logRequest = 0

let logController: AbortController | undefined

let groupsController: AbortController | undefined


const scrollToBottom = async (force = false): Promise<void> => {
  forceScroll ||= force
  if (scrollFrame !== undefined || disposed) return
  await nextTick()
  if (scrollFrame !== undefined || disposed) return
  // 同一帧内的日志共用一次布局读取和滚动，避免逐条强制布局。
  scrollFrame = window.requestAnimationFrame(() => {
    scrollFrame = undefined
    if ((forceScroll || followLatest.value) && logListEl.value) {
      logListEl.value.scrollTop = logListEl.value.scrollHeight
    }
    forceScroll = false
  })
}


const groupLabels = computed(() => new Map(groups.value.map(g => [sessionKey(g), sessionLabel(g)])))

const groupTag = (sessionId: string | null): string =>
  sessionId ? groupLabels.value.get(sessionId) || sessionIdLabel(sessionId) : '系统'


const currentGroupLabel = computed(() => {
  if (groupId.value === 'all') return '全部日志'
  if (groupId.value === 'system') return '系统日志'
  const group = groups.value.find(item => sessionKey(item) === groupId.value)
  return group ? sessionLabel(group) : groupTag(groupId.value)
})


const levelClass = (entryLevel: string): string => `level-${entryLevel}`


const subscribe = (): void => {
  if (!logWs || logWs.readyState !== WebSocket.OPEN) return
  logWs.send(JSON.stringify({
    action: 'subscribe',
    ...activeFilters.value
  }))
}


const connectWebSocket = (): void => {
  if (disposed) return
  if (logWs && logWs.readyState <= WebSocket.OPEN) return
  const protocol = location.protocol === 'https:' ? 'wss:' : 'ws:'
  logWs = new WebSocket(`${protocol}//${location.host}/admin/logs/ws`)
  logWs.onopen = () => {
    connectionState.value = 'connected'
    subscribe()
    // 重连后补查断线期间的日志。
    if (loaded.value) void refresh()
  }
  logWs.onmessage = handleWsMessage
  logWs.onerror = () => { connectionState.value = 'reconnecting' }
  logWs.onclose = () => {
    logWs = null
    connectionState.value = 'reconnecting'
    reconnectTimer = window.setTimeout(connectWebSocket, 3000)
  }
}


const disconnectWebSocket = (): void => {
  if (reconnectTimer) window.clearTimeout(reconnectTimer)
  reconnectTimer = undefined
  if (logWs) {
    logWs.onopen = null
    logWs.onmessage = null
    logWs.onerror = null
    logWs.onclose = null
    logWs.close()
    logWs = null
  }
}


const loadGroups = async (): Promise<void> => {
  if (disposed || groupsLoading.value) return
  groupsController = new AbortController()
  groupsLoading.value = true
  try {
    const resp = await fetch('/admin/api/groups', {signal: groupsController.signal})
    if (!resp.ok) throw new Error(`HTTP ${resp.status}`)
    const data = await resp.json()
    if (disposed) return
    if (!Array.isArray(data)) throw new Error('会话列表数据无效')
    groups.value = data
    groupsError.value = ''
  } catch (cause) {
    if (!disposed) groupsError.value = requestError(cause, '日志范围加载失败')
  } finally {
    if (!disposed) groupsLoading.value = false
  }
}


const buildQuery = (beforeId?: number): string => {
  const params = new URLSearchParams()
  params.set('limit', String(limit.value))
  const filter = activeFilters.value
  if (filter.sessionId !== 'all') params.set('sessionId', filter.sessionId)
  if (filter.level !== 'all') params.set('level', filter.level)
  if (filter.keyword) params.set('keyword', filter.keyword)
  if (beforeId && beforeId > 0) params.set('beforeId', String(beforeId))
  return params.toString()
}


const applySnapshot = (data: LogQueryResult, append = false): void => {
  const list = data.entries || []
  if (append) {
    entries.value = [...list, ...entries.value]
  } else {
    entries.value = [...new Map([...list, ...liveDuringSnapshot].map(entry => [entry.id, entry])).values()].sort((a, b) => a.id - b.id)
    void scrollToBottom(true)
  }
  hasMore.value = data.hasMore
  nextBeforeId.value = data.nextBeforeId || 0
  currentLevel.value = data.currentLevel || 'info'
  size.value = data.size || 0
}


const loadLogs = async (append = false): Promise<boolean> => {
  if (disposed || (append && loading.value)) return false
  if (!append) {
    const next = {sessionId: groupId.value, level: level.value, keyword: keyword.value.trim()}
    const changed = JSON.stringify(next) !== JSON.stringify(activeFilters.value)
    activeFilters.value = next
    if (changed) {
      entries.value = entries.value.filter(matchesFilters)
      hasMore.value = false
      nextBeforeId.value = 0
    }
    replacingSnapshot = true
    liveDuringSnapshot = []
    subscribe()
  }
  const request = ++logRequest
  logController?.abort()
  const controller = new AbortController()
  logController = controller
  loading.value = true
  try {
    const resp = await fetch(`/admin/api/logs?${buildQuery(append ? nextBeforeId.value : undefined)}`, {signal: controller.signal})
    if (!resp.ok) {
      throw new Error(`HTTP ${resp.status}`)
    }
    const data: LogQueryResult = await resp.json()
    if (disposed || request !== logRequest) return false
    if (!Array.isArray(data.entries)) throw new Error('日志数据无效')
    applySnapshot(data, append)
    loadError.value = ''
    loaded.value = true
    return true
  } catch (cause) {
    if (disposed || request !== logRequest || controller.signal.aborted) return false
    retryAppend.value = append
    loadError.value = requestError(cause, '日志加载失败')
    return false
  } finally {
    if (!disposed && request === logRequest) {
      replacingSnapshot = false
      liveDuringSnapshot = []
      loading.value = false
      logController = undefined
    }
  }
}


const refresh = async (): Promise<void> => {
  await loadLogs(false)
}


const loadOlder = async (): Promise<void> => {
  await loadLogs(true)
}


const resetFilters = async (): Promise<void> => {
  groupId.value = 'all'
  level.value = 'all'
  keyword.value = ''
  await refresh()
}


const handleWsMessage = (event: MessageEvent<string>): void => {
  if (disposed) return
  const payload = JSON.parse(event.data) as { type?: string; data?: LogEntry | LogQueryResult }
  if (payload.type === 'log' && payload.data && 'content' in payload.data) {
    const entry = payload.data as LogEntry
    if (!matchesFilters(entry)) return
    if (replacingSnapshot) liveDuringSnapshot.push(entry)
    const lastEntry = entries.value.length > 0 ? entries.value[entries.value.length - 1] : undefined
    if (entry.id > (lastEntry?.id || 0)) {
      entries.value.push(entry)
      if (followLatest.value) void scrollToBottom()
    }
  } else if (payload.type === 'status' && payload.data && 'size' in payload.data) {
    const snapshot = payload.data as LogQueryResult
    currentLevel.value = snapshot.currentLevel || currentLevel.value
    size.value = snapshot.size || size.value
  }
}


const onScroll = (event: Event): void => {
  const target = event.target as HTMLElement
  followLatest.value = target.scrollTop + target.clientHeight >= target.scrollHeight - 20
}


const toggleFollow = (): void => {
  followLatest.value = !followLatest.value
  if (followLatest.value) void scrollToBottom()
}


const mobileCache = inject<Map<string, Record<string, unknown>> | null>('mobileViewCache', null)
const preferences = {groupId, level, keyword, followLatest}
const cachedPreferences = mobileCache?.get('logs')
for (const [key, field] of Object.entries(preferences)) { if (cachedPreferences && key in cachedPreferences) (field as {value: unknown}).value = cachedPreferences[key] }
onUnmounted(() => mobileCache?.set('logs', Object.fromEntries(Object.entries(preferences).map(([key, field]) => [key, field.value]))))
onMounted(async () => {
  void loadGroups()
  await loadLogs(false)
  connectWebSocket()
})


onUnmounted(() => {
  disposed = true
  logController?.abort()
  groupsController?.abort()
  disconnectWebSocket()
  if (scrollFrame !== undefined) window.cancelAnimationFrame(scrollFrame)
})
return {sessionKey, sessionLabel, scopeOptions, levelOptions, groups, entries, loading, loadError, loaded, retryAppend, groupsError, groupsLoading, followLatest, connectionState, connectionLabel, hasMore, nextBeforeId, currentLevel, size, groupId, level, keyword, limit, activeFilters, replacingSnapshot, liveDuringSnapshot, matchesFilters, logListEl, logWs, reconnectTimer, scrollFrame, forceScroll, disposed, logRequest, logController, groupsController, scrollToBottom, groupLabels, groupTag, currentGroupLabel, levelClass, subscribe, connectWebSocket, disconnectWebSocket, loadGroups, buildQuery, applySnapshot, loadLogs, refresh, loadOlder, resetFilters, handleWsMessage, onScroll, toggleFollow}
}
