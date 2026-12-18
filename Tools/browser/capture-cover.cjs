// Render both social cards from the live homepage components and local fonts.
'use strict';
const fs = require('node:fs/promises');
const path = require('node:path');
const {pathToFileURL} = require('node:url');
const {chromium} = require(require.resolve('playwright-core', {paths:[path.join(__dirname, '../testserver/graphql')]}));
const root = path.resolve(__dirname, '../..');

(async () => {
  const descriptor = JSON.parse(await fs.readFile(path.join(root, 'VaRest.uplugin'), 'utf8'));
  const browser = await chromium.launch({executablePath:process.env.CHROME});
  try {
    const page = await browser.newPage({viewport:{width:1280, height:640}, reducedMotion:'reduce'});
    await page.goto(pathToFileURL(path.join(root, 'site/index.html')).href);
    await page.evaluate(async version => {
      await document.fonts.ready;
      const one = selector => document.querySelector(selector);
      if (one('.version small').textContent !== 'VaRest ' + version) throw Error('Stale homepage version');
      one('.version small').textContent = 'C++ / ' + version;
      one('.brand b').textContent = version.split('.').slice(0, 2).join('.');
      one('.brand img').remove();
      one('.intro').prepend(one('.brand'));
      one('.history').before(one('.engine'));
      one('.scene > svg').pauseAnimations();
      one('.scene > svg').setCurrentTime(1.35);
    }, descriptor.VersionName);
    await page.addStyleTag({content:`
      header,.skip,footer,.routes,.intro p,.actions,.targets a,main>:not(.sky,.ribbon){display:none}
      .wrap{width:1152px}
      .hero{position:relative;display:flex;height:556px;padding:0}
      .intro{width:520px}
      .brand{font-size:72px;margin:0 0 34px;font-weight:900;gap:12px}
      h1{font-size:104px;line-height:.96;margin:0 0 30px}
      .engine{font-size:27px}
      .engine span{font-size:14px}
      .history{margin-top:30px}
      .scene{position:absolute;width:690px;right:-24px;top:14px;margin:0}
      .targets{height:84px;font-size:16px;padding:0}
      .version{font-size:17px}
      .version small{display:inline;font-size:12px}
      .systems{gap:26px}
    `});
    await page.evaluate(() => document.fonts.ready);
    const bytes = await page.screenshot();
    await Promise.all(['site/preview.png','docs/release/varest2.png'].map(file => fs.writeFile(path.join(root,file), bytes)));
  } finally { await browser.close(); }
})().catch(error => { console.error(error); process.exitCode = 1; });
