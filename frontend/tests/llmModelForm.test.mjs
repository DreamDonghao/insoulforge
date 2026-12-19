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

const SelectFieldStub = {
  props: ['modelValue', 'options', 'id', 'disabled'],
  render() {
    const current = (this.options || []).find(opt => opt.value === this.modelValue)
    return vue.h('button', {id: this.id, type: 'button', role: 'combobox', disabled: this.disabled}, current ? current.label : '')
  }
}

const ModelNameFieldStub = {
  props: ['modelValue', 'id', 'disabled', 'baseUrl', 'apiKey', 'path', 'proxyEnabled', 'proxyUrl'],
  render() {
    return vue.h('div', {
      'data-model-field': 'true',
      'data-base-url': this.baseUrl,
      'data-path': this.path,
      'data-proxy-enabled': String(Boolean(this.proxyEnabled))
    }, [
      vue.h('input', {id: this.id, value: this.modelValue, disabled: this.disabled, type: 'text'}),
      vue.h('button', {type: 'button', disabled: this.disabled}, '获取模型')
    ])
  }
}

function loadDependency(name, base = fileURLToPath(new URL('../src/features/llm', import.meta.url))) {
  if (name === 'vue') {
    return {
      ...vue,
      inject: () => () => {},
      onMounted() {},
      onBeforeUnmount() {}
    }
  }
  if (name.endsWith('SelectField.vue')) return {default: SelectFieldStub}
  if (name.endsWith('ModelNameField.vue')) return {default: ModelNameFieldStub}
  if (name.endsWith('.vue')) return {default: {render: () => null}}
  const path = resolve(base, `${name}.ts`), module = {exports: {}}
  const code = ts.transpileModule(readFileSync(path, 'utf8'), {
    compilerOptions: {module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020}
  }).outputText
  new Function('require', 'module', 'exports', code)(child => loadDependency(child, dirname(path)), module, module.exports)
  return module.exports
}

function defaultModel(overrides = {}) {
  return {
    maxTokens: 1024, temperature: 0.7, topP: 1, timeoutSeconds: 90, maxRetries: 3, minConfidence: 0.6,
    apiKey: 'fixture', baseUrl: 'https://proxy.example.com/v1', path: '/images/generations',
    model: 'gpt-image-2.5-sunburst', apiType: 'openai', editPath: '/images/edits', ...overrides
  }
}

function form(name = 'imageGeneration', overrides = {}, extraProps = {}, fetchImpl) {
  const requests = [], events = []
  const module = {exports: {}}
  new Function('require', 'module', 'exports', 'fetch', outputText)(name => loadDependency(name),
    module, module.exports, async (url, options) => {
      const body = JSON.parse(options.body)
      requests.push({url, body})
      if (fetchImpl) return fetchImpl(url, body, options)
      return {ok: true, json: async () => ({success: true})}
    })
  const props = vue.reactive({
    name,
    initialModels: Array.isArray(overrides) ? overrides.map(item => defaultModel(item)) : [defaultModel(overrides)],
    initialEnabled: false,
    initialActionCriteria: name === 'routerJev' ? {skip: '已回答', reply: '还有问题', unclear: '待确认'} : undefined,
    ...extraProps
  })
  const scope = vue.effectScope()
  const state = vue.proxyRefs(scope.run(() => module.exports.default.setup(props, {
    expose() {}, emit: (...args) => events.push(args)
  })))
  return {state, props, requests, events, dispose: () => scope.stop(),
    html: () => renderToString(vue.createSSRApp({components: {SelectField: SelectFieldStub, ModelNameField: ModelNameFieldStub}, setup: () => ({...state, ...props}), render}))}
}

test('image API selector switches standard paths but preserves custom paths, credentials and edit path', async () => {
  const view = form()
  try {
    let html = await view.html()
    assert.ok(html.includes('OpenAI / CLIProxyAPI') && html.includes('编辑路径（Edit Path）'))
    view.state.activeConfig.apiType = 'openrouter'
    await vue.nextTick()
    assert.equal(view.state.activeConfig.path, '/images')
    html = await view.html()
    assert.equal(html.includes('编辑路径（Edit Path）'), false)
    view.state.activeConfig.apiType = 'openai'
    await vue.nextTick()
    assert.equal(view.state.activeConfig.path, '/images/generations')
    view.state.activeConfig.path = '/custom/generation'
    view.state.activeConfig.apiType = 'openrouter'
    await vue.nextTick()
    assert.equal(view.state.activeConfig.path, '/custom/generation')
    assert.equal(view.state.activeConfig.baseUrl, 'https://proxy.example.com/v1')
    assert.equal(view.state.activeConfig.apiKey, 'fixture')
    assert.equal(view.state.activeConfig.editPath, '/images/edits')
    await view.state.saveLLMConfig()
    assert.equal(view.requests[0].url, '/admin/api/llm-config')
    assert.equal(view.requests[0].body.models[0].apiType, 'openrouter')
    assert.equal(view.requests[0].body.models[0].editPath, '/images/edits')
    assert.equal(view.events[0][0], 'saved')
  } finally { view.dispose() }
})

test('chat model forms do not expose image API controls or rewrite paths', async () => {
  const view = form('executor', {path: '/chat/completions'})
  try {
    const html = await view.html()
    assert.equal(html.includes('OpenAI / CLIProxyAPI'), false)
    view.state.activeConfig.apiType = 'openrouter'
    await vue.nextTick()
    assert.equal(view.state.activeConfig.path, '/chat/completions')
  } finally { view.dispose() }
})

test('API key visibility stays masked by default and toggles without changing the credential', async () => {
  const view = form('executor')
  try {
    let html = await view.html()
    assert.ok(html.includes('type="password"'))
    assert.ok(html.includes('aria-label="显示 API 密钥"'))
    assert.ok(html.includes('aria-controls="model-executor-0-apiKey"'))
    view.state.showApiKey = true
    html = await view.html()
    assert.equal(html.includes('type="password"'), false)
    assert.ok(html.includes('aria-label="隐藏 API 密钥"'))
    assert.ok(html.includes('aria-pressed="true"'))
    assert.equal(view.state.activeConfig.apiKey, 'fixture')
  } finally { view.dispose() }
})

test('model proxy is opt-in and retains the address when disabled', async () => {
  const view = form('routerJev', {proxyEnabled: false, proxyUrl: ''})
  const previousDocument = globalThis.document
  globalThis.document = {getElementById: () => null}
  try {
    assert.ok((await view.html()).includes('启用出站代理'))
    assert.equal((await view.html()).includes('id="model-routerJev-0-proxyUrl"'), false)
    view.state.activeConfig.proxyEnabled = true
    await view.state.saveLLMConfig()
    assert.equal(view.requests.length, 0)
    assert.equal(view.state.errors['model-routerJev-0-proxyUrl'], '请输入代理地址')
    view.state.activeConfig.proxyUrl = 'http://proxy.example.com:8080'
    await view.state.saveLLMConfig()
    assert.equal(view.requests[0].body.models[0].proxyEnabled, true)
    view.state.activeConfig.proxyEnabled = false
    await view.state.saveLLMConfig()
    assert.equal(view.requests[1].body.models[0].proxyEnabled, false)
    assert.equal(view.requests[1].body.models[0].proxyUrl, 'http://proxy.example.com:8080')
  } finally {
    globalThis.document = previousDocument
    view.dispose()
  }
})

const statsSource = readFileSync(new URL('../src/features/llm/LLMRequestStats.vue', import.meta.url), 'utf8')
const statsScript = compileScript(parse(statsSource).descriptor, {id: 'stats', inlineTemplate: true})
const statsModule = {exports: {}}
new Function('require', 'module', 'exports', ts.transpileModule(statsScript.content, {
  compilerOptions: {module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020}
}).outputText)(name => loadDependency(name), statsModule, statsModule.exports)

test('both stats layouts follow list positions and allow clearing deleted model history', async () => {
  const view = form('routerLlm', [{model: 'primary-router', path: '/chat/completions'}])
  const stats = {
    '0': {totalRequests: 20, totalFailures: 2, totalSuccessRate: 90, last24hRequests: 10, last24hFailures: 1, last24hSuccessRate: 90},
    '1': {totalRequests: 5, totalFailures: 0, totalSuccessRate: 100, last24hRequests: 5, last24hFailures: 0, last24hSuccessRate: 100}
  }
  const renderStats = aside => renderToString(vue.createSSRApp(statsModule.exports.default, {
    role: 'routerLlm', slot: view.state.slotSummary, stats, clearing: false, aside
  }))
  try {
    let html = await renderStats(false)
    assert.ok(html.includes('routerLlm:0') && html.includes('90.0%'))
    assert.ok(!html.includes('#1 请求稳定性'))
    view.state.addModelSlot()
    assert.equal(view.state.models.length, 2)
    assert.equal(view.state.activeSlot, 1)
    assert.equal(view.state.activeConfig.maxRetries, 0)
    view.state.activeConfig.baseUrl = 'https://backup.example.com/v1'
    view.state.activeConfig.model = 'backup-router'
    html = await renderStats(true)
    assert.ok(html.includes('#2 请求稳定性'))
    assert.ok(html.includes('routerLlm:1') && html.includes('100.0%'))
    view.state.moveModelSlot(-1)
    assert.equal(view.state.activeSlot, 0)
    for (const aside of [true, false]) {
      html = await renderStats(aside)
      assert.ok(html.includes('#1 请求稳定性') && html.includes('90.0%'))
      assert.ok(!html.includes('backup-router'))
    }
    assert.equal(view.state.models[0].model, 'backup-router')
    assert.equal(view.state.models[1].model, 'primary-router')
    await view.state.saveLLMConfig()
    assert.deepEqual(view.requests[0].body.models.map(item => item.model), ['backup-router', 'primary-router'])
    view.state.removeModelSlot(0)
    assert.equal(view.state.models.length, 1)
    assert.equal(view.state.models[0].model, 'primary-router')
    delete stats[0]
    for (const aside of [true, false]) {
      html = await renderStats(aside)
      assert.match(html, /disabled[^>]*>清空当前统计/)
      assert.ok(html.includes('清空全部统计'))
    }
    delete stats[1]
    assert.ok(!(await renderStats(false)).includes('清空全部统计'))
  } finally {
    view.dispose()
  }
})

test('queue labels include the preset name even when models match', async () => {
  const presets = ['primary', 'backup'].map(id => ({id, name: id, model: 'same-model'}))
  const view = form('executor', presets.map(({id}) => ({presetId: id})), {presets})
  try {
    const buttons = (await view.html()).match(/<button[^>]*role="tab"[^>]*>.*?<\/button>/gs)
    assert.equal(buttons.length, 2)
    buttons.forEach((button, index) => {
      assert.ok(!button.includes('aria-label='))
      assert.ok(button.includes(presets[index].name) && button.includes('same-model'))
    })
  } finally { view.dispose() }
})

test('all model forms show and save independent request timeout and retry settings', async () => {
  for (const name of ['routerLlm', 'routerJev', 'executor', 'executorThinking', 'image',
    'memory', 'imageGeneration', 'embedding']) {
    const view = form(name, {timeoutSeconds: 180, maxRetries: 0})
    try {
      const html = await view.html()
      assert.ok(html.includes('请求超时（秒）') && html.includes('失败重试次数'))
      assert.equal(html.includes('回复判定文案'), name === 'routerJev')
      assert.ok(html.includes('min="1"') && html.includes('max="3600"') && html.includes('max="10"'))
      assert.equal(html.includes('可能重复生成并计费'), name === 'imageGeneration')
      assert.equal(html.includes('相同向量模型'), name === 'embedding')
      assert.equal(view.state.dirty, false)
      view.state.activeConfig.timeoutSeconds = 600
      view.state.activeConfig.maxRetries = 2
      assert.equal(view.state.dirty, true)
      assert.ok((await view.html()).includes('有未保存的修改'))
      await view.state.saveLLMConfig()
      assert.equal(view.state.dirty, false)
      assert.equal((await view.html()).includes('有未保存的修改'), false)
      assert.equal(view.requests[0].body.models[0].timeoutSeconds, 600)
      assert.equal(view.requests[0].body.models[0].maxRetries, 2)
      assert.equal(view.requests[0].body.name, name)
      assert.deepEqual(view.requests[0].body.actionCriteria, view.props.initialActionCriteria)
      view.props.initialModels = [{...view.props.initialModels[0], timeoutSeconds: 45, maxRetries: 1}]
      await vue.nextTick()
      assert.equal(view.state.activeConfig.timeoutSeconds, 45)
      assert.equal(view.state.activeConfig.maxRetries, 1)
    } finally { view.dispose() }
  }
})

test('linked slots submit a preset reference, support detaching to manual copy, and can unlink cleanly', async () => {
  const view = form('executor', {}, {
    presets: [{id: 'shared', name: 'Shared', apiKey: 'preset-secret', baseUrl: 'https://example.org', path: '/chat', model: 'preset-chat'}]
  })
  try {
    view.state.choosePreset('shared')
    const html = await view.html()
    assert.ok(html.includes('https://example.org/chat') && !html.includes('fixture'))
    await view.state.saveLLMConfig()
    const slot = view.requests[0].body.models[0]
    assert.equal(slot.presetId, 'shared')
    for (const key of ['apiKey', 'baseUrl', 'proxyEnabled', 'proxyUrl']) assert.ok(!(key in slot))

    view.state.detachPresetToManual()
    assert.equal(view.state.activeConfig.presetId, undefined)
    assert.equal(view.state.activeConfig.apiKey, 'preset-secret')
    assert.equal(view.state.activeConfig.baseUrl, 'https://example.org')
    assert.equal(view.state.activeConfig.path, '/chat')
    assert.equal(view.state.activeConfig.model, 'preset-chat')
    assert.ok((await view.html()).includes('API 密钥'))

    view.state.choosePreset('shared')
    await view.state.saveLLMConfig()
    view.state.choosePreset('')
    assert.ok((await view.html()).includes('API 密钥'))
    view.state.activeConfig.apiKey = 'manual'
    await view.state.saveLLMConfig()
    assert.equal(view.requests[2].body.models[0].apiKey, 'manual')
    assert.ok(!('presetId' in view.requests[2].body.models[0]))
  } finally {
    view.dispose()
  }
})

test('preset model takes precedence without erasing the local model', async () => {
  const view = form('executor', {model: 'local', presetId: 'shared'}, {
    presets: [{id: 'shared', name: 'Shared', model: 'shared-chat', baseUrl: 'https://example.org', apiKey: 'k'}]
  })
  try {
    const html = await view.html()
    assert.ok(html.includes('Shared · shared-chat'))
    assert.ok(!html.includes('id="model-executor-0-model"'))
    assert.equal(view.state.slotBadgeText(view.state.activeConfig), 'shared-chat')
    await view.state.saveLLMConfig()
    assert.equal(view.requests[0].body.models[0].model, 'local')
    view.props.presets[0].model = ''
    assert.equal(view.state.slotBadgeText(view.state.activeConfig), 'local')
    const unpinnedHtml = await view.html()
    assert.ok(unpinnedHtml.includes('id="model-executor-0-model"'))
    assert.ok(unpinnedHtml.includes('data-base-url="https://example.org"'))
    assert.ok(unpinnedHtml.includes('获取模型'))
  } finally {
    view.dispose()
  }
})

test('test model request sends effective current config, shows success or error, and links to RequestDebug', async () => {
  const view = form('executor', {
    model: 'local-chat',
    presetId: 'shared',
    maxTokens: 256,
    temperature: 0.4,
    topP: 0.85,
    reasoningEffort: 'high',
    promptCacheKeyEnabled: true,
    sessionMarkerEnabled: true,
    timeoutSeconds: 45
  }, {
    presets: [{
      id: 'shared',
      name: 'Shared',
      apiKey: 'preset-key',
      baseUrl: 'https://preset.example.com/v1',
      path: '/chat/completions',
      model: 'preset-model',
      proxyEnabled: true,
      proxyUrl: 'http://proxy.example.com:8080'
    }]
  }, async (url) => {
    if (url === '/admin/api/llm-test') {
      return {
        ok: true,
        status: 200,
        json: async () => ({
          success: true,
          durationMs: 320,
          trace: {
            method: 'POST',
            url: 'https://preset.example.com/v1/chat/completions',
            status: 200,
            durationMs: 320,
            requestBody: '{"model":"preset-model"}',
            responseBody: '{"choices":[{"message":{"content":"OK"}}]}'
          }
        })
      }
    }
    return {ok: true, status: 200, json: async () => ({success: true})}
  })

  try {
    let html = await view.html()
    assert.ok(html.includes('测试请求'))

    await view.state.testLLMConfig()
    assert.equal(view.requests.length, 1)
    assert.equal(view.requests[0].url, '/admin/api/llm-test')
    assert.equal(view.requests[0].body.role, 'executor')
    assert.equal(view.requests[0].body.model.apiKey, 'preset-key')
    assert.equal(view.requests[0].body.model.baseUrl, 'https://preset.example.com/v1')
    assert.equal(view.requests[0].body.model.model, 'preset-model')
    assert.equal(view.requests[0].body.model.proxyEnabled, true)
    assert.equal(view.requests[0].body.model.proxyUrl, 'http://proxy.example.com:8080')
    assert.equal(view.requests[0].body.model.maxTokens, 256)
    assert.equal(view.requests[0].body.model.reasoningEffort, 'high')
    assert.equal(view.requests[0].body.model.promptCacheKeyEnabled, true)
    assert.equal(view.requests[0].body.model.sessionMarkerEnabled, true)
    assert.equal(view.state.testResult.ok, true)
    assert.equal(view.state.testResult.trace.status, 200)

    html = await view.html()
    assert.ok(html.includes('测试成功（320 ms）'))
    assert.ok(html.includes('查看请求详情'))

    // Editing the draft invalidates both the result and its open detail view.
    view.state.testDetailOpen = true
    view.state.activeConfig.temperature = 0.9
    assert.equal(view.state.testResult, null)
    assert.equal(view.state.testDetailOpen, false)
    assert.equal(view.state.dirty, true)
    view.state.testDetailOpen = false
    assert.equal(view.state.activeConfig.temperature, 0.9)
  } finally {
    view.dispose()
  }

  const failingView = form('executor', {
    apiKey: 'k',
    baseUrl: 'https://api.example.com/v1',
    path: '/chat/completions',
    model: 'gpt-4o'
  }, {}, async () => ({
    ok: false,
    status: 502,
    json: async () => ({
      success: false,
      error: '模型 HTTP 请求失败: status=401',
      durationMs: 1250,
      trace: {
        method: 'POST',
        url: 'https://api.example.com/v1/chat/completions',
        status: 401,
        durationMs: 1250,
        requestBody: '{"model":"gpt-4o"}',
        responseBody: '{"error":{"message":"invalid api key"}}'
      }
    })
  }))
  try {
    await failingView.state.testLLMConfig()
    assert.equal(failingView.state.testResult.ok, false)
    assert.equal(failingView.state.testResult.trace.status, 401)
    const html = await failingView.html()
    assert.ok(html.includes('测试失败（1.25 s）：模型 HTTP 请求失败: status=401'))
    assert.ok(html.includes('查看请求详情'))

    // Missing model fails locally without sending request or pointing to RequestDebug
    failingView.state.activeConfig.model = ''
    await failingView.state.testLLMConfig()
    assert.equal(failingView.requests.length, 1)
    assert.equal(failingView.state.testResult.ok, false)
    assert.match(failingView.state.testResult.message, /请先填写模型名称/)
  } finally {
    failingView.dispose()
  }
})

test('pending test cannot publish stale results after the effective preset changes', async () => {
  let finish
  const view = form('executor', {presetId: 'a'}, {
    presets: [{id: 'a', name: 'A', baseUrl: 'https://example.org', apiKey: 'a', model: 'a'}]
  }, () => new Promise(resolve => { finish = resolve }))
  try {
    const pending = view.state.testLLMConfig()
    assert.equal(view.state.testing, true)
    assert.match(await view.html(), /class="slot-pill active"[^>]*disabled/)
    view.props.presets[0].model = 'b'
    finish({ok: true, status: 200, json: async () => ({success: true})})
    await pending
    assert.equal(view.state.testing, false)
    assert.equal(view.state.testResult, null)
  } finally {
    view.dispose()
  }
})
