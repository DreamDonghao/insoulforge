import {createModuleLoader, renderer} from './helpers/vueSetup.mjs'
import assert from 'node:assert/strict'
import {dirname, resolve} from 'node:path'
import {fileURLToPath} from 'node:url'
import {beforeEach, afterEach, test} from 'node:test'
import * as vue from 'vue'

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..')
const load = createModuleLoader()
const response = data => ({ok: true, status: 200, headers: new Headers({'content-type': 'application/json'}), json: async () => data})
const flush = async () => { await vue.nextTick(); await new Promise(resolve => setImmediate(resolve)) }
let apps, originals, guards, confirmResult, confirmations, events, toasts
beforeEach(() => {
  apps = []
  guards = new Set()
  confirmResult = false
  confirmations = 0
  events = new EventTarget()
  toasts = []
  originals = Object.fromEntries(['window', 'document', 'fetch', 'WebSocket'].map(key => [key, globalThis[key]]))
  globalThis.window = {
    confirm() { confirmations++; return confirmResult },
    addEventListener: (...args) => events.addEventListener(...args),
    removeEventListener: (...args) => events.removeEventListener(...args)
  }
  globalThis.document = {body: {style: {}}, querySelectorAll: () => []}
  globalThis.WebSocket = {OPEN: 1}
  globalThis.fetch = async url => {
    if (url === '/admin/api/character-image') return {...response({}), ok: false, status: 404}
    if (url === '/admin/api/prompts') return response({executor_system: 'original A', router_system: 'original B'})
    return response([])
  }
})
afterEach(() => {
  apps.forEach(app => app.unmount())
  for (const [key, value] of Object.entries(originals)) {
    if (value === undefined) delete globalThis[key]
    else globalThis[key] = value
  }
})
function mount(page, props = {}) {
  const app = renderer.createApp(load(resolve(root, `src/features/${page}.vue`)).default, props)
  app.provide('leaveGuards', guards)
  app.provide('showToast', (...args) => toasts.push(args))
  app.provide('qqConfig', {})
  app.provide('wsConnected', vue.ref(false))
  app.provide('ws', {get: () => null})
  app.mount({})
  apps.push(app)
  return app._instance.setupState
}



const modelConfig = () => ({model: 'example', baseUrl: 'https://example.com/v1', apiKey: '', path: '/chat/completions',
  maxTokens: 1024, temperature: 0.7, topP: 1, timeoutSeconds: 90, maxRetries: 3, minConfidence: 0.6})
function observeFocus() {
  const focused = []
  document.getElementById = id => ({focus: () => focused.push(id)})
  return focused
}

test('user ID validation rejects empty IDs and preserves arbitrary string identities', async () => {
  const state = mount('access/AccessManager')
  await flush()
  const focused = observeFocus(), submitted = []
  globalThis.fetch = async (url, options) => {
    if (options?.method) submitted.push({url, body: options.body && JSON.parse(options.body)})
    return response(options?.method ? {success: true} : [])
  }
  assert.deepEqual(state.adminForm.errors.value, {})
  for (const value of ['', 'a\0b']) {
    state.newAdminQQ = value
    await state.addAdmin()
    assert.ok(state.adminForm.errors.value['admin-user-id'])
  }
  assert.equal(submitted.length, 0)
  assert.equal(focused.at(-1), 'admin-user-id')
  state.newAdminQQ = '9007199254740993'
  await state.addAdmin()
  assert.equal(submitted[0].body.user_id, '9007199254740993')
  await state.removeAdmin('9007199254740993')
  assert.ok(submitted.at(-1).url.endsWith('/9007199254740993'))
  state.newBlacklistQQ = '18446744073709551615'
  await state.addBlacklistEntry()
  assert.equal(submitted.at(-1).body.user_id, '18446744073709551615')
  for (const id of ['00123', 'user:alpha/测试', '18446744073709551616', ' account ']) {
    state.newAdminQQ = id
    await state.addAdmin()
    assert.equal(submitted.at(-1).body.user_id, id)
    await state.removeAdmin(id)
    assert.ok(submitted.at(-1).url.endsWith(`/${encodeURIComponent(id)}`))
    state.newBlacklistQQ = id
    await state.addBlacklistEntry()
    assert.equal(submitted.at(-1).body.user_id, id)
    await state.removeBlacklistEntry(id)
    assert.ok(submitted.at(-1).url.endsWith(`/${encodeURIComponent(id)}`))
  }
})

test('OneBot validates only the selected transport and saves the exact QQ string', async () => {
  globalThis.fetch = async () => response({oneBotImplementation: 'napcat', oneBotTransport: 'http', selfQQNumber: '42', qqHttpHost: 'http://localhost:3000', qqWebSocketHost: 'invalid hidden address'})
  const state = mount('onebot/OneBotConfig')
  await flush()
  assert.equal(state.isDirty(), false)
  assert.equal(state.activeTransport, 'http')
  const focused = observeFocus(), submitted = []
  globalThis.fetch = async (_url, options) => { submitted.push(JSON.parse(options.body)); return response({success: true}) }
  state.qqConfig.selfQQNumber = '9007199254740993'
  assert.equal(state.isDirty(), true)
  await state.saveQQConfig()
  assert.equal(state.isDirty(), false)
  assert.equal(submitted[0].selfQQNumber, '9007199254740993')
  state.qqConfig.oneBotImplementation = 'snowluma'
  state.qqConfig.oneBotTransport = 'websocket'
  assert.equal(state.isDirty(), true)
  assert.equal(state.activeTransport, 'http')
  await state.saveQQConfig()
  assert.equal(submitted.length, 1)
  assert.ok(state.errors['onebot-ws-host'])
  assert.equal(focused.at(-1), 'onebot-ws-host')
  state.qqConfig.qqWebSocketHost = 'wss://example.com/ws'
  await state.saveQQConfig()
  assert.equal(submitted.length, 2)
  assert.equal(submitted[1].oneBotImplementation, 'snowluma')
  assert.equal(submitted[1].qqHttpHost, 'http://localhost:3000')
  assert.equal(state.activeTransport, 'websocket')
  assert.equal(state.isDirty(), false)
})

test('memory validation preserves invalid drafts and reports both numeric and dependent limits', async () => {
  globalThis.fetch = async () => response({contextWindowLimit: 100})
  const state = mount('conversation/MemoryConfig')
  await flush()
  assert.equal(state.isDirty(), false)
  const focused = observeFocus()
  let posts = 0
  globalThis.fetch = async () => { posts++; return response({success: true}) }
  assert.deepEqual(state.errors, {})
  state.memoryConfig.contextWindowLimit = 101
  assert.equal(state.isDirty(), true)
  state.memoryConfig.contextWindowLimit = 100
  assert.equal(state.isDirty(), false)
  state.memoryConfig.contextWindowLimit = ''
  state.memoryConfig.memorySummaryBatchSize = 101
  state.memoryConfig.routerWindowSize = 0
  state.memoryConfig.longTermRecallThreshold = 1
  await state.saveMemoryConfig()
  assert.equal(posts, 0)
  assert.equal(state.memoryConfig.contextWindowLimit, '')
  assert.equal(focused[0], 'memory-contextWindowLimit')
  for (const key of ['contextWindowLimit','memorySummaryBatchSize','routerWindowSize','longTermRecallThreshold']) assert.ok(state.errors[`memory-${key}`])
  Object.assign(state.memoryConfig, {contextWindowLimit: 100, memorySummaryBatchSize: 50, routerWindowSize: 10, longTermRecallThreshold: 0.65})
  await state.saveMemoryConfig()
  assert.equal(posts, 1)
  assert.equal(state.isDirty(), false)
})

test('model numeric validation runs across priority slots, allows fractional sampling, and uses unique IDs', async () => {
  const state = mount('llm/LLMModelForm', {name: 'executor', initialModels: [modelConfig(), modelConfig()]})
  const focused = observeFocus()
  let posts = 0
  globalThis.fetch = async () => { posts++; return response({success: true}) }
  state.activeConfig.timeoutSeconds = 0
  state.activeConfig.maxRetries = 1.5
  await state.saveLLMConfig()
  assert.equal(posts, 0)
  assert.ok(state.errors['model-executor-0-timeoutSeconds'])
  assert.ok(state.errors['model-executor-0-maxRetries'])
  assert.equal(state.fieldAttrs('model-executor-0-timeoutSeconds')['aria-invalid'], true)
  assert.match(state.fieldAttrs('model-executor-0-timeoutSeconds')['aria-describedby'], /-error/)
  Object.assign(state.activeConfig, {timeoutSeconds: 90, maxRetries: 0, temperature: 0.75, topP: 0.95})
  state.models[1].timeoutSeconds = 0
  await state.saveLLMConfig()
  assert.equal(posts, 0)
  assert.equal(state.activeSlot, 1)
  assert.equal(focused.at(-1), 'model-executor-1-timeoutSeconds')
  state.models[1].timeoutSeconds = 60
  await state.saveLLMConfig()
  assert.equal(posts, 1)
  const routerLlm = mount('llm/LLMModelForm', {name: 'routerLlm', initialModels: [modelConfig()]})
  assert.notEqual(state.fieldId('model'), routerLlm.fieldId('model'))
})

test('hidden model generation parameters are omitted from requests', async () => {
  const state = mount('llm/LLMModelForm', {name: 'embedding', initialModels: [{...modelConfig(), maxTokens: 'invalid hidden value'}]})
  let submitted
  globalThis.fetch = async (_url, options) => { submitted = JSON.parse(options.body); return response({success: true}) }
  await state.saveLLMConfig()
  assert.equal('maxTokens' in submitted.models[0], false)
  assert.equal('temperature' in submitted.models[0], false)
})

test('tool JSON errors stay at the schema field and corrected drafts submit once', async () => {
  const state = mount('tools/CustomTools')
  await flush()
  state.openAddEditor()
  state.editTool.name = 'example'
  state.editTool.description = 'description'
  state.editTool.parameters = '[]'
  const focused = observeFocus()
  let posts = 0
  globalThis.fetch = async (_url, options) => { if (options) posts++; return response(options ? {success: true} : []) }
  await state.saveTool()
  assert.equal(posts, 0)
  assert.equal(focused.at(-1), 'tool-parameters')
  assert.ok(state.errors['tool-parameters'])
  state.editTool.parameters = '{}'
  state.editTool.enabled = false
  await state.saveTool()
  assert.equal(posts, 1)
})

test('execution settings identify the exact invalid field on submit', async () => {
  globalThis.fetch = async () => response({maxToolRounds: 8, replyDelaySeconds: 0.5,
    mcpToolPageSize: 10, mcpMaxToolsPerEnable: 4, mcpMaxToolsPerReply: 12})
  const state = mount('agent/ExecutionConfig')
  await flush()
  const focused = observeFocus()
  assert.equal(state.config.replyDelaySeconds, 0.5)
  state.config.replyDelaySeconds = -0.5
  await state.saveConfig()
  assert.ok(state.errors['reply-delay'])
  assert.equal(focused.at(-1), 'reply-delay')
  state.config.replyDelaySeconds = 0.5
  state.config.mcpMaxToolsPerEnable = 15
  await state.saveConfig()
  assert.ok(state.errors.mcpMaxToolsPerEnable)
  assert.equal(focused.at(-1), 'mcpMaxToolsPerEnable')
})

test('execution unsaved status follows edits, reversions, failures and the submitted snapshot', async () => {
  globalThis.fetch = async () => response({maxToolRounds: 8, defaultPrivateEnabled: false,
    mcpToolPageSize: 10, mcpMaxToolsPerEnable: 4, mcpMaxToolsPerReply: 12})
  const state = mount('agent/ExecutionConfig')
  await flush()
  assert.equal(state.hasUnsavedChanges, false)
  state.config.maxToolRounds = 9
  assert.equal(state.hasUnsavedChanges, true)
  state.config.maxToolRounds = 8
  assert.equal(state.hasUnsavedChanges, false)
  state.config.defaultPrivateEnabled = true
  assert.equal(state.hasUnsavedChanges, true)

  globalThis.fetch = async () => response({success: false, error: '保存失败'})
  await state.saveConfig()
  assert.equal(state.hasUnsavedChanges, true)

  let completeSave
  globalThis.fetch = () => new Promise(resolve => { completeSave = resolve })
  const pendingSave = state.saveConfig()
  assert.equal(state.saving, true)
  state.config.maxToolRounds = 10
  completeSave(response({success: true}))
  await pendingSave
  assert.equal(state.hasUnsavedChanges, true)
  state.config.maxToolRounds = 8
  assert.equal(state.hasUnsavedChanges, false)

  state.config.maxToolRounds = 9
  globalThis.fetch = async () => response({success: true})
  await state.saveConfig()
  assert.equal(state.hasUnsavedChanges, false)
})

test('model preset validation switches to the invalid preset tab, checks duplicate names and proxy URLs', async () => {
  const presets = [
    {id: 'a', name: 'Primary', baseUrl: 'https://example.org', apiKey: 'k1'},
    {id: 'b', name: 'Primary', baseUrl: 'not-a-url', apiKey: '', proxyEnabled: true, proxyUrl: 'https://bad-proxy'}
  ]
  const state = mount('llm/LLMPresetForm', {presets, usage: new Map()})
  const focused = observeFocus()
  let posts = 0
  globalThis.fetch = async () => { posts++; return response({success: true}) }
  await state.save()
  assert.equal(posts, 0)
  assert.equal(state.activeIndex, 1)
  assert.equal(focused.at(-1), 'preset-1-name')
  assert.match(state.errors['preset-1-name'], /重复/)
  assert.ok(state.errors['preset-1-apiKey'])
  assert.ok(state.errors['preset-1-baseUrl'])
  assert.ok(state.errors['preset-1-proxyUrl'])

  Object.assign(state.draft[1], {
    name: 'Secondary',
    apiKey: 'k2',
    baseUrl: 'https://backup.example.org/v1',
    proxyUrl: 'http://proxy.example.org:8080'
  })
  await state.save()
  assert.equal(posts, 1)
})
