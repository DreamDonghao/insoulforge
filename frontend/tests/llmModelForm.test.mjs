import assert from 'node:assert/strict'
import {readFileSync} from 'node:fs'
import {resolve, dirname} from 'node:path'
import {fileURLToPath} from 'node:url'
import {test} from 'node:test'
import {compileScript, compileTemplate, parse} from 'vue/compiler-sfc'
import {renderToString} from 'vue/server-renderer'
import ts from 'typescript'
import * as vue from 'vue'

const {descriptor} = parse(readFileSync(new URL('../src/features/llm/LLMModelForm.vue', import.meta.url), 'utf8'))
const script = compileScript(descriptor, {id: 'llm-model-test'}).content
const {outputText} = ts.transpileModule(script, {
  compilerOptions: {module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020}
})
const template = compileTemplate({source: descriptor.template.content, filename: 'LLMModelForm.vue',
  id: 'llm-model-test', compilerOptions: {mode: 'function'}})
assert.deepEqual(template.errors, [])
const render = new Function('Vue', template.code)(vue)

function loadDependency(name, base = fileURLToPath(new URL('../src/features/llm', import.meta.url))) {
  if (name === 'vue') return {...vue, inject: () => () => {}, onMounted() {}, onBeforeUnmount() {}}
  if (name.endsWith('.vue')) return {default: {render: () => null}}
  const path = resolve(base, `${name}.ts`), module = {exports: {}}
  const code = ts.transpileModule(readFileSync(path, 'utf8'), {
    compilerOptions: {module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020}
  }).outputText
  new Function('require', 'module', 'exports', code)(child => loadDependency(child, dirname(path)), module, module.exports)
  return module.exports
}

function form(name = 'imageGeneration', overrides = {}) {
  const requests = [], events = []
  const module = {exports: {}}
  new Function('require', 'module', 'exports', 'fetch', outputText)(name => loadDependency(name),
    module, module.exports, async (url, options) => {
      requests.push({url, body: JSON.parse(options.body)})
      return {ok: true, json: async () => ({success: true})}
    })
  const props = vue.reactive({name, initialConfig: {
    maxTokens: 1024, temperature: 0.7, topP: 1, timeoutSeconds: 90, maxRetries: 3, minConfidence: 0.6,
    apiKey: 'fixture', baseUrl: 'https://proxy.example.com/v1', path: '/images/generations',
    model: 'gpt-image-2.5-sunburst', apiType: 'openai', editPath: '/images/edits', ...overrides
  }})
  const scope = vue.effectScope()
  const state = vue.proxyRefs(scope.run(() => module.exports.default.setup(props, {
    expose() {}, emit: (...args) => events.push(args)
  })))
  return {state, props, requests, events, dispose: () => scope.stop(),
    html: () => renderToString(vue.createSSRApp({setup: () => ({...state, name, title: undefined}), render}))}
}

test('image API selector switches standard paths but preserves custom paths, credentials and edit path', async () => {
  const view = form()
  try {
    let html = await view.html()
    assert.ok(html.includes('OpenAI / CLIProxyAPI') && html.includes('编辑路径（Edit Path）'))
    view.state.llmConfig.apiType = 'openrouter'
    await vue.nextTick()
    assert.equal(view.state.llmConfig.path, '/images')
    html = await view.html()
    assert.equal(html.includes('编辑路径（Edit Path）'), false)
    view.state.llmConfig.apiType = 'openai'
    await vue.nextTick()
    assert.equal(view.state.llmConfig.path, '/images/generations')
    view.state.llmConfig.path = '/custom/generation'
    view.state.llmConfig.apiType = 'openrouter'
    await vue.nextTick()
    assert.equal(view.state.llmConfig.path, '/custom/generation')
    assert.equal(view.state.llmConfig.baseUrl, 'https://proxy.example.com/v1')
    assert.equal(view.state.llmConfig.apiKey, 'fixture')
    assert.equal(view.state.llmConfig.editPath, '/images/edits')
    await view.state.saveLLMConfig()
    assert.equal(view.requests[0].url, '/admin/api/llm-config')
    assert.equal(view.requests[0].body.apiType, 'openrouter')
    assert.equal(view.requests[0].body.editPath, '/images/edits')
    assert.equal(view.events[0][0], 'saved')
  } finally { view.dispose() }
})

test('chat model forms do not expose image API controls or rewrite paths', async () => {
  const view = form('executor', {path: '/chat/completions'})
  try {
    const html = await view.html()
    assert.equal(html.includes('OpenAI / CLIProxyAPI'), false)
    view.state.llmConfig.apiType = 'openrouter'
    await vue.nextTick()
    assert.equal(view.state.llmConfig.path, '/chat/completions')
  } finally { view.dispose() }
})

test('API key visibility stays masked by default and toggles without changing the credential', async () => {
  const view = form('executor')
  try {
    let html = await view.html()
    assert.ok(html.includes('type="password"'))
    assert.ok(html.includes('aria-label="显示 API 密钥"'))
    assert.ok(html.includes('aria-controls="model-executor-apiKey"'))
    view.state.showApiKey = true
    html = await view.html()
    assert.equal(html.includes('type="password"'), false)
    assert.ok(html.includes('aria-label="隐藏 API 密钥"'))
    assert.ok(html.includes('aria-pressed="true"'))
    assert.equal(view.state.llmConfig.apiKey, 'fixture')
  } finally { view.dispose() }
})

test('model proxy is opt-in and retains the address when disabled', async () => {
  const view = form('jev', {proxyEnabled: false, proxyUrl: ''})
  const previousDocument = globalThis.document
  globalThis.document = {getElementById: () => null}
  try {
    assert.ok((await view.html()).includes('启用出站代理'))
    assert.equal((await view.html()).includes('id="model-jev-proxyUrl"'), false)
    view.state.llmConfig.proxyEnabled = true
    await view.state.saveLLMConfig()
    assert.equal(view.requests.length, 0)
    assert.equal(view.state.errors['model-jev-proxyUrl'], '请输入代理地址')
    view.state.llmConfig.proxyUrl = 'http://proxy.example.com:8080'
    await view.state.saveLLMConfig()
    assert.equal(view.requests[0].body.proxyEnabled, true)
    view.state.llmConfig.proxyEnabled = false
    await view.state.saveLLMConfig()
    assert.equal(view.requests[1].body.proxyEnabled, false)
    assert.equal(view.requests[1].body.proxyUrl, 'http://proxy.example.com:8080')
  } finally {
    globalThis.document = previousDocument
    view.dispose()
  }
})

test('all model forms show and save independent request timeout and retry settings', async () => {
  for (const name of ['router', 'executor', 'executorFallback', 'executorThinking', 'image',
    'memory', 'imageGeneration', 'embedding', 'jev']) {
    const view = form(name, {timeoutSeconds: 180, maxRetries: 0})
    try {
      const html = await view.html()
      assert.ok(html.includes('请求超时（秒）') && html.includes('失败重试次数'))
      assert.ok(html.includes('min="1"') && html.includes('max="3600"') && html.includes('max="10"'))
      assert.equal(html.includes('可能重复生成并计费'), name === 'imageGeneration')
      assert.equal(view.state.dirty, false)
      view.state.llmConfig.timeoutSeconds = 600
      view.state.llmConfig.maxRetries = 2
      assert.equal(view.state.dirty, true)
      assert.ok((await view.html()).includes('有未保存的修改'))
      await view.state.saveLLMConfig()
      assert.equal(view.state.dirty, false)
      assert.equal((await view.html()).includes('有未保存的修改'), false)
      assert.equal(view.requests[0].body.timeoutSeconds, 600)
      assert.equal(view.requests[0].body.maxRetries, 2)
      assert.equal(view.requests[0].body.name, name)
      view.props.initialConfig = {...view.props.initialConfig, timeoutSeconds: 45, maxRetries: 1}
      await vue.nextTick()
      assert.equal(view.state.llmConfig.timeoutSeconds, 45)
      assert.equal(view.state.llmConfig.maxRetries, 1)
    } finally { view.dispose() }
  }
})
