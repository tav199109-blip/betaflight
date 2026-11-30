// Tests the DfuSe flasher of the VTOL Mixer page against a mock STM32F405 bootloader.
// usage: node test_flash.js <index.html> [real.hex]
const fs = require('fs');
const vm = require('vm');
const assert = require('assert');
const path = require('path');

const html = fs.readFileSync(process.argv[2], 'utf8');
const core = html.split('// FLASH-CORE-START')[1].split('// FLASH-CORE-END')[0].replace(/^[^\n]*/, '');
fs.writeFileSync(path.join(__dirname, 'flash_core.js'), core + '\n');   // the mock uses the same constants
delete require.cache[require.resolve('./flash_core.js')];
const F = require('./flash_core.js');
const { MockDfuSe } = require('./mock_dfuse.js');

function makeHex(segments) {
  const lines = [];
  const rec = (type, addr, data) => {
    const b = [data.length, (addr >> 8) & 0xff, addr & 0xff, type, ...data];
    const sum = (0x100 - (b.reduce((a, x) => a + x, 0) & 0xff)) & 0xff;
    lines.push(':' + [...b, sum].map(x => x.toString(16).padStart(2, '0')).join('').toUpperCase());
  };
  let upper = -1;
  for (const s of segments) {
    for (let i = 0; i < s.data.length; i += 16) {
      const a = s.address + i;
      if ((a >>> 16) !== upper) { upper = a >>> 16; rec(4, 0, [(upper >> 8) & 0xff, upper & 0xff]); }
      rec(0, a & 0xffff, Array.from(s.data.subarray(i, i + 16)));
    }
  }
  rec(5, 0, [0x08, 0x00, 0x01, 0x89]);
  rec(1, 0, []);
  return lines.join('\n') + '\n';
}

function rnd(n, seed) { const d = new Uint8Array(n); let x = seed; for (let i = 0; i < n; i++) { x = (x * 1103515245 + 12345) >>> 0; d[i] = x >>> 24; } return d; }

const quietSleep = () => new Promise(r => setImmediate(r));
const CONFIG = 0x08004000;

async function flashWith(hexText, opts, mockOpts, tweak) {
  const dev = new MockDfuSe(mockOpts);
  if (tweak) tweak(dev);
  dev.flash.fill(0xab, CONFIG - 0x08000000, CONFIG - 0x08000000 + 16384);   // saved settings
  const steps = new Set();
  const fl = new F.DfuSeFlasher(dev, { sleep: quietSleep, progress: s => steps.add(s.replace(/ \d+ из \d+/, '')) });
  await fl.open();
  const hex = F.parseIntelHex(hexText);
  await fl.flash(hex, opts);
  return { dev, hex, fl, steps };
}

function memEquals(dev, hex) {
  for (const s of hex.segments) {
    const off = s.address - 0x08000000;
    for (let i = 0; i < s.data.length; i++) if (dev.flash[off + i] !== s.data[i]) return false;
  }
  return true;
}

(async () => {
  // a firmware like Betaflight: vector table in sector 0, code from sector 2, config sector 1 untouched
  const seg0 = { address: 0x08000000, data: rnd(0x2000, 1) };
  const seg1 = { address: 0x08008000, data: rnd(300001, 2) };
  const text = makeHex([seg0, seg1]);

  const parsed = F.parseIntelHex(text);
  assert.strictEqual(parsed.segments.length, 2);
  assert.strictEqual(parsed.size, 0x2000 + 300001);
  assert.strictEqual(parsed.start, 0x08000189);
  assert.throws(() => F.parseIntelHex(text.replace(/:00000001FF\n$/, '')), /конца файла/);
  const bad = text.split('\n'); bad[3] = bad[3].slice(0, -2) + '00';
  assert.throws(() => F.parseIntelHex(bad.join('\n')), /контрольной суммы/);
  console.log('hex parser: ok');

  // partial erase keeps the settings
  let r = await flashWith(text, { fullErase: false, verify: true });
  assert.ok(memEquals(r.dev, r.hex), 'flash content differs');
  assert.deepStrictEqual(r.dev.stats.erases.map(a => a.toString(16)), ['8000000', '8008000', '800c000', '8010000', '8020000', '8040000']);
  assert.ok(r.dev.flash.subarray(CONFIG - 0x08000000, CONFIG - 0x08000000 + 16384).every(b => b === 0xab), 'settings sector changed');
  assert.ok(r.dev.reset && r.dev.bootAddress === 0x08000000, 'did not start the firmware');
  assert.ok(r.dev.stats.uploads > 0, 'no verify');
  console.log(`partial erase: ok (${r.dev.stats.erases.length} sectors, ${r.dev.stats.writes} blocks, verified, settings kept)`);

  // full chip erase
  r = await flashWith(text, { fullErase: true, verify: true });
  assert.ok(memEquals(r.dev, r.hex));
  assert.strictEqual(r.dev.stats.massErase, 1);
  assert.ok(r.dev.flash.subarray(CONFIG - 0x08000000, CONFIG - 0x08000000 + 16384).every(b => b === 0xff), 'settings not erased');
  console.log('full chip erase: ok');

  // the bootloader does not answer while it erases (as on real hardware)
  r = await flashWith(text, { fullErase: true, verify: true }, { }, dev => { dev.failAfterErase = 8; });
  assert.ok(memEquals(r.dev, r.hex));
  console.log('busy device during erase: ok');

  // a different transfer size from the descriptor
  r = await flashWith(text, { fullErase: false, verify: true }, { transferSize: 1024 });
  assert.strictEqual(r.fl.transferSize, 1024);
  assert.ok(memEquals(r.dev, r.hex));
  console.log('transfer size 1024: ok');

  // write without erase must fail (the device reports errPROG)
  {
    const dev = new MockDfuSe();
    const fl = new F.DfuSeFlasher(dev, { sleep: quietSleep });
    await fl.open();
    await fl.toIdle();
    await assert.rejects(fl.write(F.parseIntelHex(text).segments, 1), /ошибка 6/);
    console.log('write error is reported: ok');
  }

  // firmware for a bigger chip
  {
    const big = makeHex([{ address: 0x080ff000, data: rnd(0x2000, 3) }]);
    const dev = new MockDfuSe();
    const fl = new F.DfuSeFlasher(dev, { sleep: quietSleep });
    await fl.open();
    await assert.rejects(fl.flash(F.parseIntelHex(big)), /не помещается/);
    console.log('too big firmware is refused: ok');
  }

  assert.ok(F.hexContainsText([{ address: 0, data: Uint8Array.from(Buffer.from('xxSPEEDYBEEF405WINGyy')) }], 'SPEEDYBEEF405WING'));
  assert.ok(!F.hexContainsText([{ address: 0, data: Uint8Array.from(Buffer.from('MATEKF405')) }], 'SPEEDYBEEF405WING'));
  console.log('board name check: ok');

  // the real firmware
  if (process.argv[3]) {
    const real = fs.readFileSync(process.argv[3], 'utf8');
    const t0 = Date.now();
    r = await flashWith(real, { fullErase: false, verify: true });
    assert.ok(memEquals(r.dev, r.hex));
    const touchesConfig = r.hex.segments.some(s => s.address < CONFIG + 16384 && s.address + s.data.length > CONFIG);
    console.log(`real hex: ${r.hex.size} bytes in ${r.hex.segments.length} segments, ` +
      `segments ${r.hex.segments.map(s => '0x' + s.address.toString(16) + '+' + s.data.length).join(', ')}, ` +
      `sectors erased ${r.dev.stats.erases.length}, config sector ${touchesConfig ? 'IN HEX' : 'kept'}, ` +
      `board name ${F.hexContainsText(r.hex.segments, 'SPEEDYBEEF405WING') ? 'found' : 'NOT found'}, ${Date.now() - t0} ms`);
  }
  console.log('ALL OK');
})().catch(e => { console.error('FAIL', e); process.exit(1); });
