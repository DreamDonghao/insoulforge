import assert from 'node:assert/strict'
import {readFileSync} from 'node:fs'
import {dirname, resolve} from 'node:path'
import {fileURLToPath} from 'node:url'
import {test} from 'node:test'
import {compileScript, compileTemplate, parse} from 'vue/compiler-sfc'
import {renderToString} from 'vue/server-renderer'
import ts from 'typescript'
import * as vue from 'vue'

const sourcePath = fileURLToPath(new URL('../src/features/llm/ModelNameField.vue', import.meta.url))
const source = readFileSync(sourcePath, 'utf8')
const {descriptor} = parse(source)
const script = compileScript(descriptor, {id: 'model-name-field-test'}).content
const {outputText} = ts.transpileModule(script, {
  compilerOptions: {module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020}
})
const template = compileTemplate({
  source: descriptor.template.content,
  filename: 'ModelNameField.vue',
  id: 'model-name-field-test',
  compilerOptions: {mode: 'function'}
})
assert.deepEqual(template.errors, [])
const render = new Function('Vue', template.code)(vue)

let toastMessages = []
function loadDependency(name, base = dirname(sourcePath)) {
  if (name === 'vue') return {...vue, inject: () => (msg, isError = false) => toastMessages.push({msg, isError}), onBeforeUnmount() {}}
  const filePath = resolve(base, `${name}.ts`)
  const mod = {exports: {}}
  const code = ts.transpileModule(readFileSync(filePath, 'utf8'), {
    compilerOptions: {module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020}
  }).outputText
  new Function('require', 'module', 'exports', code)(child => loadDependency(child, dirname(filePath)), mod, mod.exports)
  return mod.exports
}

const mod = {exports: {}}
new Function('require', 'module', 'exports', outputText)(name => loadDependency(name), mod, mod.exports)

function createField(extraProps = {}) {
  const props = vue.reactive({
    modelValue: 'gpt-4o',
    id: 'demo-model',
    disabled: false,
    ariaInvalid: undefined,
    ariaDescribedby: undefined,
    placeholder: 'gpt-4',
    baseUrl: 'https://api.example.com/v1',
    apiKey: 'sk-secret',
    path: '/chat/completions',
    proxyEnabled: false,
    proxyUrl: '',
    contextKey: 'slot-0',
    ...extraProps
  })
  const emitted = []
  const focused = []
  const scope = vue.effectScope()
  const state = vue.proxyRefs(scope.run(() => mod.exports.default.setup(props, {
    expose() {},
    emit(name, value) {
      emitted.push([name, value])
      if (name === 'update:modelValue') props.modelValue = value
    }
  })))

  state.inputRow = {
    getBoundingClientRect: () => ({top: 120, bottom: 156, left: 40, right: 480, width: 440, height: 36}),
    closest: () => null,
    contains: () => false
  }
  state.inputRef = {
    focus: () => focused.push('input'),
    select: () => focused.push('select')
  }
  state.searchInput = {
    focus: () => focused.push('search')
  }
  state.popup = {
    scrollHeight: 200,
    offsetWidth: 440,
    contains: () => false
  }
  state.listRef = {
    querySelector: () => ({scrollIntoView() {}})
  }

  return {
    state,
    props,
    emitted,
    focused,
    dispose: () => scope.stop(),
    html: () => renderToString(vue.createSSRApp({
      setup: () => ({...state, ...props}),
      render
    }))
  }
}

function keyEvent(key) {
  return {
    key,
    prevented: false,
    stopped: false,
    preventDefault() { this.prevented = true },
    stopPropagation() { this.stopped = true }
  }
}

test('validates baseUrl and proxyUrl before sending fetch request', async () => {
  const originalFetch = globalThis.fetch
  let called = 0
  globalThis.fetch = async () => { called++; return {ok: true, json: async () => ({success: true, models: []})} }

  const view = createField({baseUrl: ''})
  try {
    await view.state.fetchModels()
    assert.equal(called, 0)
    assert.match(view.state.fetchError, /接口地址/)

    view.props.baseUrl = 'ftp://invalid.example.com'
    await vue.nextTick()
    assert.equal(view.state.fetchError, '')
    await view.state.fetchModels()
    assert.equal(called, 0)
    assert.match(view.state.fetchError, /HTTP 或 HTTPS/)

    view.props.baseUrl = 'https://api.example.com/v1'
    view.props.proxyEnabled = true
    view.props.proxyUrl = 'https://bad-proxy.example.com'
    await vue.nextTick()
    await view.state.fetchModels()
    assert.equal(called, 0)
    assert.match(view.state.fetchError, /HTTP 代理地址/)
  } finally {
    globalThis.fetch = originalFetch
    view.dispose()
  }
})

test('fetches models, opens searchable picker, filters with multi-token search and selects by keyboard', async () => {
  const originalFetch = globalThis.fetch
  const requests = []
  globalThis.fetch = async (url, options) => {
    requests.push({url, body: JSON.parse(options.body)})
    return {
      ok: true,
      json: async () => ({
        success: true,
        models: ['anthropic/claude-sonnet-4.5', 'gpt-4o', 'gpt-4o-mini']
      })
    }
  }

  const view = createField()
  try {
    await view.state.fetchModels()
    assert.equal(requests.length, 1)
    assert.equal(requests[0].url, '/admin/api/llm-models')
    assert.deepEqual(requests[0].body, {
      baseUrl: 'https://api.example.com/v1',
      apiKey: 'sk-secret',
      path: '/chat/completions',
      proxyEnabled: false,
      proxyUrl: ''
    })
    assert.equal(view.state.open, true)
    assert.equal(view.state.activeIndex, 1)
    assert.equal(view.focused.at(-1), 'search')

    let html = await view.html()
    assert.ok(html.includes('role="listbox"'))
    assert.ok(html.includes('anthropic/claude-sonnet-4.5'))
    assert.ok(html.includes('3 个'))

    view.state.searchQuery = 'claude 4.5'
    await vue.nextTick()
    assert.deepEqual(view.state.filteredModels, ['anthropic/claude-sonnet-4.5'])
    assert.equal(view.state.activeIndex, 0)

    view.state.searchQuery = 'nonexistent-model'
    await vue.nextTick()
    assert.deepEqual(view.state.filteredModels, [])
    html = await view.html()
    assert.ok(html.includes('没有匹配的模型') && html.includes('清除搜索'))

    view.state.clearSearch()
    await vue.nextTick()
    assert.equal(view.state.filteredModels.length, 3)

    const down = keyEvent('ArrowDown')
    view.state.handleSearchKeydown(down)
    assert.equal(down.prevented, true)
    assert.equal(view.state.activeIndex, 1)

    const enter = keyEvent('Enter')
    view.state.handleSearchKeydown(enter)
    assert.equal(enter.prevented, true)
    assert.equal(view.state.open, false)
    assert.equal(view.props.modelValue, 'gpt-4o')
    assert.equal(view.focused.at(-1), 'input')

    // ArrowDown on the text input reopens the previously fetched list
    const reopen = keyEvent('ArrowDown')
    view.state.handleInputKeydown(reopen)
    await vue.nextTick()
    assert.equal(reopen.prevented, true)
    assert.equal(view.state.open, true)

    const esc = keyEvent('Escape')
    view.state.handleSearchKeydown(esc)
    assert.equal(esc.prevented, true)
    assert.equal(esc.stopped, true)
    assert.equal(view.state.open, false)
    assert.equal(view.focused.at(-1), 'input')
  } finally {
    globalThis.fetch = originalFetch
    view.dispose()
  }
})

test('shows status hint on empty model list and retains previously fetched models on refresh error', async () => {
  const originalFetch = globalThis.fetch
  const view = createField()
  try {
    globalThis.fetch = async () => ({ok: true, json: async () => ({success: true, models: []})})
    await view.state.fetchModels()
    assert.equal(view.state.open, false)
    assert.equal(view.state.fetchError, '')
    assert.ok((await view.html()).includes('未返回可用模型'))

    globalThis.fetch = async () => ({ok: true, json: async () => ({success: true, models: ['gpt-4o', 'o3-mini']})})
    await view.state.fetchModels()
    assert.deepEqual(view.state.fetchedModels, ['gpt-4o', 'o3-mini'])
    view.state.closeMenu(false)

    globalThis.fetch = async () => ({
      ok: false,
      status: 502,
      json: async () => ({success: false, error: '上游接口认证失败（HTTP 401），请检查 API 密钥'})
    })
    await view.state.fetchModels()
    assert.match(view.state.fetchError, /HTTP 401/)
    assert.deepEqual(view.state.fetchedModels, ['gpt-4o', 'o3-mini'])
  } finally {
    globalThis.fetch = originalFetch
    view.dispose()
  }
})

test('switching slot or changing connection aborts in-flight fetch and ignores stale responses', async () => {
  const originalFetch = globalThis.fetch
  let resolveFetch
  let aborted = false
  globalThis.fetch = (_url, options) => new Promise(resolve => {
    options.signal?.addEventListener('abort', () => { aborted = true })
    resolveFetch = resolve
  })

  const view = createField()
  try {
    const pending = view.state.fetchModels()
    assert.equal(view.state.fetching, true)

    view.props.contextKey = 'slot-1'
    await vue.nextTick()
    assert.equal(aborted, true)
    assert.equal(view.state.fetching, false)

    resolveFetch({ok: true, json: async () => ({success: true, models: ['stale-model']})})
    await pending
    assert.deepEqual(view.state.fetchedModels, [])
    assert.equal(view.state.open, false)
    assert.equal(view.state.fetchError, '')
  } finally {
    globalThis.fetch = originalFetch
    view.dispose()
  }
})

test('copies all fetched models as JSON with models key even while filtered and handles copy failure', async () => {
  const originalFetch = globalThis.fetch
  const originalDescriptor = Object.getOwnPropertyDescriptor(globalThis, 'navigator')
  const copiedTexts = []
  toastMessages = []
  Object.defineProperty(globalThis, 'navigator', {
    configurable: true,
    value: {
      clipboard: {
        writeText: async text => { copiedTexts.push(text) }
      }
    }
  })
  globalThis.fetch = async () => ({
    ok: true,
    json: async () => ({
      success: true,
      models: ['anthropic/claude-sonnet-4.5', 'gpt-4o', 'gpt-4o-mini']
    })
  })

  const view = createField()
  try {
    await view.state.fetchModels()
    view.state.searchQuery = 'claude'
    await vue.nextTick()
    assert.deepEqual(view.state.filteredModels, ['anthropic/claude-sonnet-4.5'])

    let html = await view.html()
    assert.ok(html.includes('复制全部模型 (JSON)'))

    await view.state.copyAllModelsJson()
    assert.equal(copiedTexts.length, 1)
    assert.deepEqual(JSON.parse(copiedTexts[0]), {
      models: ['anthropic/claude-sonnet-4.5', 'gpt-4o', 'gpt-4o-mini']
    })
    assert.equal(view.state.copied, true)
    assert.equal(view.state.copyError, '')
    assert.equal(view.state.open, true)
    assert.match(toastMessages.at(-1).msg, /已复制全部 3 个模型/)

    html = await view.html()
    assert.ok(html.includes('已复制 JSON'))

    // Simulate clipboard failure with no document fallback
    Object.defineProperty(globalThis, 'navigator', {
      configurable: true,
      value: {
        clipboard: {
          writeText: async () => { throw new Error('denied') }
        }
      }
    })
    await view.state.copyAllModelsJson()
    assert.equal(view.state.copied, false)
    assert.match(view.state.copyError, /复制失败/)
    assert.equal(toastMessages.at(-1).isError, true)
  } finally {
    globalThis.fetch = originalFetch
    if (originalDescriptor) Object.defineProperty(globalThis, 'navigator', originalDescriptor)
    else delete globalThis.navigator
    view.state.closeMenu(false)
    view.dispose()
  }
})
