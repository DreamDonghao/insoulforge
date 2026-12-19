/// <reference types="vite/client" />

export interface QQConfig {
    accessToken: string
    selfQQNumber: string
    oneBotImplementation: 'napcat' | 'snowluma'
    oneBotTransport: 'http' | 'websocket' | 'reverse_websocket'
    qqHttpHost: string
    qqWebSocketHost: string
    botName: string
    defaultPrivateEnabled: boolean
}

export type LLMRoleName =
    | 'routerLlm'
    | 'routerJev'
    | 'executor'
    | 'executorThinking'
    | 'image'
    | 'asr'
    | 'imageGeneration'
    | 'memory'
    | 'embedding'

export interface LLMPreset {
    model?: string
    id: string
    name: string
    apiKey: string
    baseUrl: string
    path?: string
    proxyEnabled?: boolean
    proxyUrl?: string
}

export interface LLMConfig {
    presetId?: string
    name?: string
    apiKey: string
    baseUrl: string
    path: string
    model: string
    maxTokens: number
    temperature: number
    topP: number
    promptCacheKeyEnabled?: boolean
    sessionMarkerEnabled?: boolean
    reasoningEffort: string
    timeoutSeconds?: number
    proxyEnabled?: boolean
    proxyUrl?: string
    maxRetries?: number
    minConfidence?: number
    enabled?: boolean
    apiType?: 'openai' | 'openrouter'
    editPath?: string
}

export interface RouterJevActionCriteria {
    skip: string
    reply: string
    unclear: string
}

export interface LLMConfigsPayload {
    presets?: LLMPreset[]
    routerJevEnabled: boolean
    routerJevActionCriteria: RouterJevActionCriteria
    routerLlm: LLMConfig[]
    routerJev: LLMConfig[]
    executor: LLMConfig[]
    executorThinking: LLMConfig[]
    image: LLMConfig[]
    asr: LLMConfig[]
    imageGeneration: LLMConfig[]
    memory: LLMConfig[]
    embedding: LLMConfig[]
}

export interface ModelSlotStats {
    totalRequests: number
    totalFailures: number
    totalSuccessRate: number
    last24hRequests: number
    last24hFailures: number
    last24hSuccessRate: number
}

export interface MemoryConfig {
    affinityEnabled: boolean
    contextWindowLimit: number
    sharedConversationMessageCount: number
    memorySummaryTriggerCount: number
    memorySummaryBatchSize: number
    memorySummaryContextCount: number
    conversationSummaryMaxChars: number
    conversationSummaryMaxCount: number
    personMemoryEntryMaxChars: number
    longTermMemoryEntryMaxChars: number
    personProfileEntryMaxChars: number
    personCompressionTriggerTokens: number
    personCompressionTargetTokens: number
    personProfileMaxChars: number
    personRelationshipEntryMaxChars: number
    personRelationshipMaxChars: number
    personInteractionEntryMaxChars: number
    personInteractionMaxChars: number
    routerWindowSize: number
    longTermRecallThreshold: number
    longTermInjectThreshold: number
}

export interface ExecutionConfig {
    maxToolRounds: number
  replyDelaySeconds: number
  defaultPrivateEnabled?: boolean
  mcpToolPageSize: number
  mcpMaxToolsPerEnable: number
  mcpMaxToolsPerReply: number
}

export interface LongTermMemoryEntry {
    id: number
    sessionId: string
    content: string
    createdAt: string
}

export interface LongTermMemoryListResult {
    items: LongTermMemoryEntry[]
    total: number
}

export interface Emoji {
    name: string
    summary: string
    emoji_id: string
    emoji_package_id: string
    key: string
    url: string
    md5: string
    res_id: string
    is_mark_face: boolean
}

export interface Admin {
    user_id: string
}

export interface BlacklistEntry {
    user_id: string
}

export interface SessionSummary {
    sessionId: string
    sessionType: 'group' | 'private'
    targetId: string
    sessionName: string
    messageCount: number
    sendGroupCard?: boolean
    autoReply?: boolean
    commandEnabled?: boolean
    crossSessionSharing?: boolean
    hasAdditionalPrompt?: boolean
    enabled?: boolean
}

export interface ChatMessage {
    id?: number
    role: 'user' | 'assistant'
    content: string
}

export interface AffinityEntry {
    /** 用户 ID 字符串（大数安全） */
    user_id: string
    /** 昵称（运行时映射缺失且 OneBot 查询失败时缺省） */
    name?: string
    affinity: number
}

export interface ScheduledTask {
    id: number
    /** 触发时间（unix 秒） */
    remindTime: number
    content: string
    /** 是否每日重复任务 */
    daily: boolean
}

export interface ApiResponse {
    success: boolean
    error?: string
    data?: any
}

export interface LogEntry {
    id: number
    timestamp: string
    level: string
    /** 规范会话 ID，形如 group:123 或 private:some-user */
    sessionId: string
    /** 日志来源，例如 Executor、OneBot 或 Config */
    source: string
    /** 由业务模块提供的完整日志内容 */
    content: string
}

export interface LogQueryResult {
    entries: LogEntry[]
    hasMore: boolean
    nextAfterId: number
    nextBeforeId: number
    oldestId: number
    newestId: number
    size: number
    currentLevel: string
}

export interface HttpTraceEntry {
    pending: boolean
    elapsedMs?: number
    id: number
    timestamp: string
    tag: string
    method: string
    url: string
    durationMs?: number | null
    /** 0 表示请求未得到响应（超时/异常） */
    status: number
    /** 规范会话 ID，形如 group:123 或 private:some-user，null 表示系统级请求 */
    sessionId?: string | null
    requestBody?: string | null
    responseBody?: string | null
}

export interface HttpTraceListResult {
    entries: HttpTraceEntry[]
    total: number
}
