// 需要 Node.js、playwright-core、Chrome 和 libwebp 的 img2webp。
const {chromium} = require('playwright-core')
const {mkdtempSync, rmSync, mkdirSync} = require('node:fs')
const {tmpdir} = require('node:os')
const {join} = require('node:path')
const {pathToFileURL} = require('node:url')
const {execFileSync} = require('node:child_process')

async function render(lang, file) {
  const tmp = mkdtempSync(join(tmpdir(), 'insoulforge-'))
  const browser = await chromium.launch({channel: 'chrome'})
  try {
    const page = await browser.newPage({viewport: {width: 1600, height: 804}})
    await page.goto(pathToFileURL(join(__dirname, 'index.html')).href + '?render&lang=' + lang)
    const args = ['-loop', '0', '-lossless', '-m', '3']
    // 仅渲染画面发生变化的帧，停顿由 WebP 的帧时长控制。
    const delays = await page.evaluate(() =>
      timeline.map((f, i) => (timeline[i+1] ?? duration) - f))
    for (const [i, delay] of delays.entries()) {
      const path = join(tmp, i + '.png')
      await page.evaluate(index => frame(index), i)
      await page.screenshot({path})
      args.push('-d', String(delay), path)
    }
    if (await page.evaluate(() => document.querySelector('section').getBoundingClientRect().bottom > innerHeight ||
        document.documentElement.scrollWidth > innerWidth)) {
      throw new Error('终端内容超出画面，请检查字体或行宽')
    }
    const assets = join(__dirname, '../assets')
    mkdirSync(assets, {recursive: true})
    execFileSync('img2webp', [...args, '-o', join(assets, file)], {stdio: 'inherit'})
  } finally {
    await browser.close()
    rmSync(tmp, {recursive:true, force:true})
  }
}
render('zh-CN', 'demo.zh-CN.webp').then(() => render('en', 'demo.webp'))
