import assert from 'node:assert/strict'
import {readFileSync} from 'node:fs'
import {test} from 'node:test'
import {compileScript, compileTemplate, parse} from 'vue/compiler-sfc'
import {renderToString} from 'vue/server-renderer'
import ts from 'typescript'
import * as vue from 'vue'

const source = readFileSync(new URL('../src/components/SelectField.vue', import.meta.url), 'utf8')
const {descriptor} = parse(source)
const script = compileScript(descriptor, {id: 'select-field-test'}).content
const {outputText} = ts.transpileModule(script, {
  compilerOptions: {module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020}
})
let currentAttrs = {}
const mod = {exports: {}}
const position = {exports: {}}
new Function('exports', ts.transpileModule(
  readFileSync(new URL('../src/utils/dropdownPosition.ts', import.meta.url), 'utf8'),
  {compilerOptions: {module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020}}
).outputText)(position.exports)
new Function('require', 'module', 'exports', outputText)(name => name === 'vue' ? ({
  ...vue,
  useAttrs: () => currentAttrs,
  onBeforeUnmount() {}
}) : position.exports, mod, mod.exports)
const template = compileTemplate({
  source: descriptor.template.content,
  filename: 'SelectField.vue',
  id: 'select-field-test',
  compilerOptions: {mode: 'function'}
})
assert.deepEqual(template.errors, [])
const render = new Function('Vue', template.code)(vue)

function createSelect(extraProps = {}, extraAttrs = {}) {
  currentAttrs = extraAttrs
  const props = vue.reactive({
    modelValue: 'medium',
    id: 'demo-select',
    disabled: false,
    placeholder: '请选择',
    options: [
      {value: 'low', label: '低强度 (low)'},
      {value: 'medium', label: '中等思考 (medium)'},
      {value: 'high', label: '深度思考 (high)'},
      {value: 'max', label: '最大强度 (max)'}
    ],
    ...extraProps
  })
  const emitted = []
  const focused = []
  const scrolled = []
  const scope = vue.effectScope()
  const state = vue.proxyRefs(scope.run(() => mod.exports.default.setup(props, {
    attrs: extraAttrs,
    slots: {},
    expose() {},
    emit(name, value) {
      emitted.push([name, value])
      if (name === 'update:modelValue') props.modelValue = value
    }
  })))

  let triggerRect = {top: 120, bottom: 160, left: 40, right: 260, width: 220, height: 40}
  state.trigger = {
    focus: () => focused.push('trigger'),
    getBoundingClientRect: () => triggerRect,
    labels: [],
    closest: () => null,
    contains: () => false
  }
  state.popup = {
    scrollHeight: 168,
    offsetWidth: 220,
    contains: () => false,
    querySelector: selector => ({scrollIntoView: () => scrolled.push(selector)})
  }

  return {
    state,
    props,
    emitted,
    focused,
    scrolled,
    setRect(rect) { triggerRect = rect },
    dispose: () => scope.stop(),
    html: () => renderToString(vue.createSSRApp({
      setup: () => ({...state, ...props}),
      render
    }))
  }
}

function keyEvent(key, extra = {}) {
  return {
    key,
    ctrlKey: false,
    metaKey: false,
    altKey: false,
    prevented: false,
    stopped: false,
    preventDefault() { this.prevented = true },
    stopPropagation() { this.stopped = true },
    ...extra
  }
}

test('renders combobox trigger and listbox ARIA attributes when opened', async () => {
  const view = createSelect()
  try {
    let html = await view.html()
    assert.ok(html.includes('role="combobox"'))
    assert.ok(html.includes('aria-haspopup="listbox"'))
    assert.ok(html.includes('aria-expanded="false"'))
    assert.ok(html.includes('中等思考 (medium)'))
    assert.equal(html.includes('role="listbox"'), false)

    await view.state.openMenu()
    html = await view.html()
    assert.ok(html.includes('aria-expanded="true"'))
    assert.ok(html.includes('aria-controls="demo-select-listbox"'))
    assert.ok(html.includes('aria-activedescendant="demo-select-listbox-opt-1"'))
    assert.ok(html.includes('role="listbox"'))
    assert.equal((html.match(/role="option"/g) || []).length, 4)
    assert.equal((html.match(/aria-selected="true"/g) || []).length, 1)
  } finally {
    view.dispose()
  }
})

test('keyboard navigation moves active option, skips disabled items, and selects with Enter', async () => {
  const view = createSelect({
    modelValue: 'a',
    options: [
      {value: 'a', label: 'Alpha'},
      {value: 'b', label: 'Beta', disabled: true},
      {value: 'c', label: 'Gamma'},
      {value: 'd', label: 'Delta'}
    ]
  })
  try {
    const openEvt = keyEvent('ArrowDown')
    view.state.handleKeydown(openEvt)
    await vue.nextTick()
    assert.equal(openEvt.prevented, true)
    assert.equal(view.state.open, true)
    assert.equal(view.state.activeIndex, 0)

    view.state.handleKeydown(keyEvent('ArrowDown'))
    assert.equal(view.state.activeIndex, 2)

    view.state.handleKeydown(keyEvent('End'))
    assert.equal(view.state.activeIndex, 3)

    view.state.handleKeydown(keyEvent('Home'))
    assert.equal(view.state.activeIndex, 0)

    view.state.handleKeydown(keyEvent('ArrowDown'))
    assert.equal(view.state.activeIndex, 2)

    view.state.handleKeydown(keyEvent('Enter'))
    assert.equal(view.state.open, false)
    assert.equal(view.props.modelValue, 'c')
    assert.deepEqual(view.emitted, [['update:modelValue', 'c'], ['change', 'c']])
    assert.equal(view.focused.at(-1), 'trigger')
  } finally {
    view.dispose()
  }
})

test('Escape closes popup without emitting change and stops propagation', async () => {
  const view = createSelect()
  try {
    await view.state.openMenu()
    view.state.handleKeydown(keyEvent('ArrowDown'))
    assert.equal(view.state.activeIndex, 2)

    const esc = keyEvent('Escape')
    view.state.handleKeydown(esc)
    assert.equal(esc.prevented, true)
    assert.equal(esc.stopped, true)
    assert.equal(view.state.open, false)
    assert.equal(view.props.modelValue, 'medium')
    assert.deepEqual(view.emitted, [])
    assert.equal(view.focused.at(-1), 'trigger')
  } finally {
    view.dispose()
  }
})

test('selecting the already-selected option closes menu without duplicate change events', async () => {
  const view = createSelect()
  try {
    await view.state.openMenu()
    view.state.selectIndex(1)
    assert.equal(view.state.open, false)
    assert.deepEqual(view.emitted, [])
  } finally {
    view.dispose()
  }
})

test('typeahead selects matching option when closed and highlights when open', async () => {
  const view = createSelect({
    modelValue: 'all',
    options: [
      {value: 'all', label: '全部'},
      {value: 'trace', label: 'trace'},
      {value: 'debug', label: 'debug'},
      {value: 'info', label: 'info'},
      {value: 'warn', label: 'warn'},
      {value: 'error', label: 'error'}
    ]
  })
  try {
    view.state.handleKeydown(keyEvent('w'))
    assert.equal(view.props.modelValue, 'warn')
    assert.deepEqual(view.emitted, [['update:modelValue', 'warn'], ['change', 'warn']])

    await view.state.openMenu()
    view.state.handleKeydown(keyEvent('e'))
    assert.equal(view.state.activeIndex, 5)
    assert.equal(view.props.modelValue, 'warn')
  } finally {
    view.dispose()
  }
})

test('disabled state prevents opening and closes an already open menu', async () => {
  const view = createSelect()
  try {
    await view.state.openMenu()
    assert.equal(view.state.open, true)
    view.props.disabled = true
    await vue.nextTick()
    assert.equal(view.state.open, false)

    await view.state.openMenu()
    assert.equal(view.state.open, false)
  } finally {
    view.dispose()
  }
})

test('positioning places menu below trigger by default and flips above when bottom space is tight', async () => {
  const originalWindow = globalThis.window
  globalThis.window = {
    innerWidth: 1280,
    innerHeight: 720,
    addEventListener() {},
    removeEventListener() {}
  }
  const view = createSelect()
  try {
    view.setRect({top: 120, bottom: 156, left: 100, right: 320, width: 220, height: 36})
    await view.state.openMenu()
    assert.equal(view.state.placement, 'bottom')
    assert.equal(view.state.popupStyle.top, '162px')
    assert.equal(view.state.popupStyle.left, '100px')
    assert.equal(view.state.popupStyle.minWidth, '220px')

    view.setRect({top: 640, bottom: 676, left: 1150, right: 1270, width: 120, height: 36})
    view.state.updatePosition()
    assert.equal(view.state.placement, 'top')
    assert.equal(view.state.popupStyle.bottom, '86px')
    assert.ok(parseInt(view.state.popupStyle.left, 10) + 220 <= 1280 - 8)

    window.visualViewport = {offsetTop: 100, height: 200}
    view.setRect({top: 180, bottom: 220, left: 40, right: 260, width: 220, height: 40})
    view.state.updatePosition()
    assert.equal(view.state.popupStyle.maxHeight, '66px')
    assert.equal(view.state.popupStyle.top, '226px')

    view.setRect({top: 200, bottom: 240, left: 40, right: 260, width: 220, height: 40})
    view.state.updatePosition()
    assert.equal(view.state.popupStyle.maxHeight, '86px')
    assert.equal(view.state.popupStyle.bottom, '526px')
  } finally {
    view.dispose()
    if (originalWindow === undefined) delete globalThis.window
    else globalThis.window = originalWindow
  }
})

test('blur closes popup and emits blur event for parent form validation', async () => {
  const view = createSelect()
  try {
    await view.state.openMenu()
    const focusEvt = {relatedTarget: null}
    view.state.handleBlur(focusEvt)
    assert.equal(view.state.open, false)
    assert.deepEqual(view.emitted, [['blur', focusEvt]])
  } finally {
    view.dispose()
  }
})

test('teleported listbox shares the accessible name of its trigger', async () => {
  for (const attrs of [{'aria-labelledby': 'scope-label'}, {'aria-label': '排序依据'}]) {
    const view = createSelect({}, attrs)
    try {
      await view.state.openMenu()
      const html = await view.html()
      const [[name, value]] = Object.entries(attrs)
      for (const role of ['combobox', 'listbox']) {
        const tag = html.match(new RegExp(`<[^>]+role="${role}"[^>]*>`))?.[0]
        assert.ok(tag?.includes(`${name}="${value}"`))
      }
    } finally {
      view.dispose()
    }
  }
})

test('associated label keeps focus until its forwarded click toggles the menu', async () => {
  const view = createSelect()
  try {
    const child = {}
    view.state.trigger.labels = [{contains: target => target === child}]
    await view.state.openMenu()
    let prevented = false
    view.state.handleOutsidePointerDown({target: child, preventDefault() { prevented = true }})
    assert.equal(prevented, true)
    assert.equal(view.state.open, true)
    view.state.toggleMenu()
    assert.equal(view.state.open, false)

    await view.state.openMenu()
    view.state.handleOutsidePointerDown({target: {}})
    assert.equal(view.state.open, false)
  } finally {
    view.dispose()
  }
})
