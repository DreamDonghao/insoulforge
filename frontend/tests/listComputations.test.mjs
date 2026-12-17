import assert from 'node:assert/strict'
import {readFileSync} from 'node:fs'
import {createRequire} from 'node:module'
import {dirname, resolve} from 'node:path'
import {fileURLToPath} from 'node:url'
import {test} from 'node:test'
import {compileScript, parse} from 'vue/compiler-sfc'
import ts from 'typescript'
import * as vue from 'vue'

const require = createRequire(import.meta.url)
const root = resolve(dirname(fileURLToPath(import.meta.url)), '..')

// Run actual setup computations without mounted network requests or browser UI.
function setup(page, fetch = () => { throw new Error('Unexpected request') }) {
  const executions = new WeakMap()
  const modules = new Map()
  let conversions = 0
  const api = {
    ...vue, onMounted() {}, onUnmounted() {}, onBeforeUnmount() {},
    inject: (key, fallback) => key === 'showToast' ? () => {} : fallback,
    computed(getter) {
      const result = vue.computed(() => {
        executions.set(result, (executions.get(result) || 0) + 1)
        return getter()
      })
      return result
    }
  }
  function load(path) {
    if (modules.has(path)) return modules.get(path).exports
    const module = {exports: {}}
    modules.set(path, module)
    const source = readFileSync(path, 'utf8')
    const script = path.endsWith('.vue') ? compileScript(parse(source).descriptor, {id: path}).content : source
    const {outputText} = ts.transpileModule(script, {
      compilerOptions: {module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020}
    })
    new Function('require', 'module', 'exports', 'BigInt', 'fetch', 'document', outputText)(specifier => {
      if (specifier === 'vue') return api
      if (!specifier.startsWith('.')) return require(specifier)
      if (specifier.endsWith('.vue')) return {default: {}}
      return load(resolve(dirname(path), `${specifier}.ts`))
    }, module, module.exports, value => { conversions++; return BigInt(value) }, fetch, {querySelectorAll: () => []})
    return module.exports
  }
  const scope = vue.effectScope()
  const raw = scope.run(() => load(resolve(root, `src/features/${page}.vue`)).default.setup({}, {expose() {}}))
  return {
    state: vue.proxyRefs(raw), runs: name => executions.get(raw[name]) || 0,
    conversions: () => conversions, dispose: () => scope.stop()
  }
}

test('700+ people retain search and string identity ordering while searches reuse cached sorting', () => {
  const view = setup('conversation/PeopleManager')
  try {
    const people = Array.from({length: 700}, (_, i) => ({
      user_id: String(9007199254740000n + BigInt(699 - i) * 2n), name: `Person ${i}`,
      affinity: i % 11 - 5, name_pending: false, pending_count: 0, updated_at: ''
    }))
    people.push(...['10', '2', '0010', 'user:alpha', '用户'].map(user_id => ({...people[0], user_id})))
    const originalOrder = people.map(person => person.user_id)
    view.state.people = people
    const expected = () => people.filter(person =>
      `${person.user_id} ${person.name}`.toLowerCase().includes(view.state.search.trim().toLowerCase()))
      .sort((a, b) => (view.state.ascending ? a.affinity - b.affinity : b.affinity - a.affinity) ||
        (a.user_id < b.user_id ? -1 : a.user_id > b.user_id ? 1 : 0))
      .map(person => person.user_id)
    for (const ascending of [false, true]) {
      view.state.ascending = ascending
      for (const search of ['', 'person 2', '  PERSON 12  ', '900719925474', 'none']) {
        view.state.search = search
        assert.deepEqual(view.state.filtered.map(person => person.user_id), expected())
      }
    }
    assert.equal(view.runs('sortedPeople'), 2)
    assert.equal(view.conversions(), 0)
    assert.deepEqual(people.map(person => person.user_id), originalOrder)

    const person = view.state.people[0]
    person.name = 'Renamed'
    view.state.search = 'renamed'
    assert.equal(view.state.filtered[0], person)
    assert.equal(view.runs('sortedPeople'), 2)
    assert.equal(view.conversions(), 0)
    person.affinity = 100
    view.state.search = ''
    assert.equal(view.state.filtered.at(-1), person)
    assert.equal(view.runs('sortedPeople'), 3)
    assert.equal(view.conversions(), 0)

    person.user_id = '9007199254740993'
    assert.deepEqual(view.state.filtered.map(person => person.user_id), expected())
    assert.equal(view.conversions(), 0)
    view.state.people = []
    assert.deepEqual(view.state.filtered, [])
    view.state.people = [{...people[0], user_id: '7'}]
    assert.equal(view.state.filtered[0].user_id, '7')
  } finally { view.dispose() }
})

test('memory settings save the affinity switch as a boolean with the other parameters', async () => {
  let saved
  const view = setup('conversation/MemoryConfig', async (url, options) => {
    assert.equal(url, '/admin/api/memory-config')
    saved = JSON.parse(options.body)
    return {ok: true, json: async () => ({success: true})}
  })
  try {
    assert.equal(view.state.memoryConfig.affinityEnabled, true)
    assert.equal(view.state.memoryConfig.routerWindowSize, 10)
    assert.equal(view.state.memoryConfig.conversationSummaryMaxChars, 100)
    assert.equal(view.state.memoryConfig.conversationSummaryMaxCount, 10)
    assert.equal(view.state.textLimitFields.length, 9)
    view.state.memoryConfig.conversationSummaryMaxChars = 80
    view.state.memoryConfig.conversationSummaryMaxCount = 5
    view.state.memoryConfig.personProfileMaxChars = 200
    view.state.memoryConfig.routerWindowSize = 15
    view.state.memoryConfig.affinityEnabled = false
    view.state.loaded = true
    await view.state.saveMemoryConfig()
    assert.equal(saved.affinityEnabled, false)
    assert.equal(saved.routerWindowSize, 15)
    assert.equal(saved.conversationSummaryMaxChars, 80)
    assert.equal(saved.conversationSummaryMaxCount, 5)
    assert.equal(saved.personProfileMaxChars, 200)
    assert.equal(saved.memorySummaryBatchSize, 50)
    assert.equal(view.state.saving, false)
  } finally { view.dispose() }
})

test('execution settings default missing fields and save reply delay with private enablement and tool limits', async () => {
  let saved
  const loaded = {maxToolRounds: 8, mcpToolPageSize: 10, mcpMaxToolsPerEnable: 4, mcpMaxToolsPerReply: 12}
  const view = setup('agent/ExecutionConfig', async (url, options) => {
    assert.equal(url, '/admin/api/execution-config')
    if (!options) return {ok: true, json: async () => loaded}
    saved = JSON.parse(options.body)
    return {ok: true, json: async () => ({success: true})}
  })
  try {
    await view.state.loadConfig()
    assert.equal(view.state.config.defaultPrivateEnabled, false)
    assert.equal(view.state.config.replyDelaySeconds, 0)
    await view.state.saveConfig()
    assert.deepEqual(saved, {...loaded, defaultPrivateEnabled: false, replyDelaySeconds: 0})
    view.state.config.defaultPrivateEnabled = true
    view.state.config.replyDelaySeconds = 0.5
    await view.state.saveConfig()
    assert.deepEqual(saved, {...loaded, defaultPrivateEnabled: true, replyDelaySeconds: 0.5})
    assert.equal(view.state.saving, false)
  } finally { view.dispose() }
})

test('tool grouping preserves category and tool order, global counts, and existing search rules', () => {
  const view = setup('tools/CustomTools')
  try {
    const builtin = (name, category, enabled = true) => ({
      name, category, enabled, description: 'Original description', defaultDescription: '', customDescription: false
    })
    view.state.builtinTools = [builtin('send_message_and_finish', '回复'), builtin('action', '动作', false),
      builtin('send_message', '回复'), builtin('unknown', '其他')]
    view.state.tools = [{id: 1, name: 'LuaOne', description: ' Useful tool ', enabled: true},
      {id: 2, name: 'LuaTwo', description: 'Other', enabled: false}]
    assert.deepEqual(view.state.builtinGroups.map(group => [group.category, group.tools.map(tool => tool.name)]),
      [['消息发送与结束', ['send_message_and_finish', 'send_message']], ['信息', []], ['动作', ['action']], ['其他', ['unknown']]])
    assert.equal(view.state.builtinGroups[0].tools[0], view.state.builtinTools[0])
    assert.equal(view.state.enabledBuiltinCount, 3)
    assert.equal(view.state.enabledCustomCount, 1)
    const groups = view.state.builtinGroups
    view.state.editingBuiltin = {...view.state.builtinTools[0]}
    view.state.pendingTools.add('builtin:send_message_and_finish')
    view.state.builtinTools[0].enabled = false
    assert.equal(view.state.enabledBuiltinCount, 2)
    assert.equal(view.state.builtinGroups, groups)
    assert.equal(view.runs('builtinGroups'), 1)

    view.state.builtinFilter = 'SEND'
    assert.equal(view.state.builtinGroups[0].tools.length, 2)
    assert.equal(view.state.enabledBuiltinCount, 2)
    assert.equal(view.runs('enabledBuiltinCount'), 2)
    view.state.builtinFilter = ' send '
    assert.equal(view.state.visibleBuiltins.length, 0)
    view.state.builtinFilter = 'new description'
    view.state.builtinTools[1].description = 'New description'
    assert.deepEqual(view.state.builtinGroups[2].tools.map(tool => tool.name), ['action'])
    view.state.builtinTools[1].category = '信息'
    assert.deepEqual(view.state.builtinGroups[1].tools.map(tool => tool.name), ['action'])

    view.state.customFilter = 'LUAONE'
    assert.equal(view.state.visibleCustomTools[0], view.state.tools[0])
    view.state.customFilter = ' useful '
    assert.equal(view.state.visibleCustomTools.length, 1)
    view.state.tools[0].description = 'Changed'
    assert.equal(view.state.visibleCustomTools.length, 0)
    view.state.tools[1].enabled = true
    assert.equal(view.state.enabledCustomCount, 2)
    view.state.builtinTools = []
    view.state.tools = []
    assert.equal(view.state.builtinGroups.length, 3)
    assert.ok(view.state.builtinGroups.every(group => group.tools.length === 0))
    assert.equal(view.state.enabledBuiltinCount, 0)
    assert.equal(view.state.enabledCustomCount, 0)
  } finally { view.dispose() }
})

test('usage totals, cache rates and merged role data are unchanged after removing unused state', async () => {
  const role = (role, calls, prompt, cached, total) => ({role, model: role, calls, prompt, cached, total, completion: total - prompt})
  const data = {
    total_calls: 12, total_tokens: 5000, total_prompt: 3700, total_completion: 1300, total_cached: 1800,
    today: {calls: 8, prompt: 1399, completion: 351, total: 1750, cached: 1189},
    today_by_role: [role('router', 2, 100, 40, 150), role('executor', 4, 300, 150, 400), role('memory', 2, 999, 999, 1200)],
    by_role: [role('router', 4, 1000, 600, 1400), role('executor', 6, 2000, 500, 2600), role('memory', 2, 700, 700, 1000)],
    by_day: [{day: '2026-10-20', calls: 6, total: 2000}, {day: '2026-10-21', calls: 6, total: 3000}],
    recent: [role('router', 1, 100, 40, 150)]
  }
  const view = setup('llm/UsageStats', async () => ({ok: true, json: async () => data}))
  try {
    await view.state.loadUsage()
    assert.equal(view.state.totalCalls, 12)
    assert.equal(view.state.totalTokens, 5000)
    assert.equal(view.state.todayTotalCalls, 8)
    assert.equal(view.state.todayTotalTokens, 1750)
    assert.equal(view.state.todayPromptTotal, 1399)
    assert.equal(view.state.todayCompletionTotal, 351)
    assert.equal(view.state.todayHitRate, 47.5)
    assert.equal(view.state.monthHitRate, 1100 / 3000 * 100)
    assert.equal(view.state.dailyAvgTokens, 2500)
    assert.equal(view.state.maxDayTotal, 3000)
    assert.deepEqual(view.state.recent, data.recent)
    assert.deepEqual(view.state.mergedRoles.map(item => [item.role, item.todayCalls, item.todayTokens,
      item.todayCacheRate, item.periodCalls, item.periodTokens, item.share, item.avgPerCall, item.cacheRate]), [
      ['router', 2, 150, '40.0%', 4, 1400, 1400 / 5000 * 100, 350, '60.0%'],
      ['executor', 4, 400, '50.0%', 6, 2600, 52, 433, '25.0%'],
      ['memory', 2, 1200, '—', 2, 1000, 20, 500, '—']
    ])
    for (const key of ['totalPrompt', 'totalCompletion', 'totalCached', 'dailyAvgCalls'])
      assert.equal(Object.hasOwn(view.state, key), false)
  } finally { view.dispose() }
})

test('session helpers preserve typed string identities on each page', () => {
  const groupView = setup('conversation/GroupManager')
  const logView = setup('diagnostics/LogViewer')
  const requestView = setup('diagnostics/RequestDebug')
  const peopleView = setup('conversation/PeopleManager')
  try {
    const group = {sessionId: 'group:123', sessionType: 'group', targetId: '123', sessionName: 'Named group'}
    const privateSession = {sessionId: 'private:123', sessionType: 'private', targetId: '123', sessionName: 'Alice'}
    assert.equal(groupView.state.sessionKey(privateSession), 'private:123')
    assert.equal(groupView.state.sessionKey(group), 'group:123')
    assert.equal(groupView.state.isPrivateSession(privateSession), true)
    assert.equal(groupView.state.isPrivateSession(group), false)
    for (const view of [groupView, logView]) {
      assert.equal(view.state.sessionLabel(group), 'Named group')
      assert.equal(view.state.sessionLabel({...group, sessionName: ''}), '群 123')
      assert.equal(view.state.sessionLabel(privateSession), 'Alice (123)')
      assert.equal(view.state.sessionLabel({...privateSession, sessionName: ''}), '私聊 123')
    }
    logView.state.groups = [group, privateSession]
    assert.deepEqual(logView.state.scopeOptions, [
      {value: 'all', label: '全部日志'},
      {value: 'system', label: '系统日志'},
      {value: 'group:123', label: 'Named group'},
      {value: 'private:123', label: 'Alice (123)'}
    ])
    logView.state.groups = [privateSession]
    assert.equal(logView.state.scopeOptions.length, 3)
    assert.equal(logView.state.groupTag('private:123'), 'Alice (123)')
    logView.state.groups = []
    for (const [id, label] of [['private:0', '私聊 0'], ['private:00123', '私聊 00123'],
      ['private:some-user', '私聊 some-user'], ['group:9007199254740993', '群 9007199254740993'],
      ['group:a%3Ab%2F%25', '群 a:b/%']]) {
      assert.equal(logView.state.groupTag(id), label)
      assert.equal(requestView.state.sessionLabel(id), label)
      assert.equal(peopleView.state.sourceLabel(id), label)
    }
    for (const id of [null, undefined, '']) assert.equal(requestView.state.sessionLabel(id), '系统请求')
    assert.equal(logView.state.groupTag(null), '系统')
    assert.equal(requestView.state.sessionLabel('invalid'), 'invalid')
    assert.equal(peopleView.state.sourceLabel('invalid'), 'invalid')
  } finally { for (const view of [groupView, logView, requestView, peopleView]) view.dispose() }
})

test('opening a new custom tool restores all defaults without replacing the reactive draft', async () => {
  const originalWindow = globalThis.window
  globalThis.window = {scrollY: 0, scrollTo() {}}
  const view = setup('tools/CustomTools')
  try {
    const original = view.state.editTool
    const defaults = {...original}
    const first = view.state.createDefaultTool()
    const second = view.state.createDefaultTool()
    assert.notEqual(first, second)
    assert.deepEqual(first, defaults)
    for (let i = 0; i < 2; i++) {
      view.state.openEditEditor({id: 99, name: 'Old', description: 'Changed', parameters: '[]',
        executorType: 'lua', scriptContent: 'old', readme: 'Old readme', enabled: false})
      view.state.testArgs = '{"old":true}'
      view.state.testResult = 'old result'
      view.state.openAddEditor()
      await vue.nextTick()
      assert.equal(view.state.editTool, original)
      assert.deepEqual(view.state.editTool, defaults)
      assert.equal(view.state.isEdit, false)
      assert.equal(view.state.showEditor, true)
      assert.equal(view.state.testArgs, '{}')
      assert.equal(view.state.testResult, '')
    }
  } finally { view.dispose(); if (originalWindow === undefined) delete globalThis.window; else globalThis.window = originalWindow }
})

 test('people token sorting supports both directions, missing counts and deterministic ties', () => {
  const view = setup('conversation/PeopleManager')
  try {
    view.state.people = [
      {user_id: '3', estimated_tokens: 50}, {user_id: '2', estimated_tokens: 100},
      {user_id: '1', estimated_tokens: 50}, {user_id: '4'}
    ]
    view.state.sortBy = 'tokens'
    assert.deepEqual(view.state.filtered.map(p => p.user_id), ['2', '1', '3', '4'])
    view.state.ascending = true
    assert.deepEqual(view.state.filtered.map(p => p.user_id), ['4', '1', '3', '2'])
    view.state.sortBy = 'affinity'
    view.state.affinityEnabled = false
    assert.deepEqual(view.state.filtered.map(p => p.user_id), ['4', '1', '3', '2'])
  } finally { view.dispose() }
})
