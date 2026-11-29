// Tests the VTOL Mixer page logic against a running Betaflight SITL (TCP 5761).
// 1. load the core functions from the page
// 2. write a preset through the CLI and save
// 3. after the reboot read it back with the same parser and compare
const fs = require('fs');
const net = require('net');
const vm = require('vm');
const assert = require('assert');
const { execSync, spawn } = require('child_process');

const html = fs.readFileSync(process.argv[2], 'utf8');
const core = html.split('// CORE-START')[1].split('// CORE-END')[0].replace(/^[^\n]*/, '');
const sandbox = { module: { exports: {} } };
vm.runInNewContext(core, sandbox);
const M = sandbox.module.exports;
// values from the vm context have other prototypes: compare as JSON
const same = (a, b, msg) => assert.strictEqual(JSON.stringify(a), JSON.stringify(b), msg);

function cli() {
  const sock = net.connect(5761, '127.0.0.1');
  let rx = '';
  sock.on('data', d => { rx += d.toString(); });
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  async function waitPrompt(t = 3000) {
    const end = Date.now() + t;
    while (Date.now() < end) {
      if (/(^|\n)# $/.test(rx)) { const l = rx.length; await sleep(60); if (rx.length === l) return true; continue; }
      await sleep(15);
    }
    throw new Error('timeout: ' + JSON.stringify(rx.slice(-200)));
  }
  return {
    ready: new Promise(r => sock.on('connect', r)),
    async enter() { rx = ''; sock.write('#'); await waitPrompt(); },
    async cmd(line) {
      rx = ''; sock.write(line + '\n'); await waitPrompt();
      if (/ERROR IN/i.test(rx)) throw new Error(`rejected: ${line}: ${rx}`);
      return rx;
    },
    async save() { sock.write('save\n'); await sleep(1500); sock.destroy(); },
    close() { sock.destroy(); },
  };
}

function startSitl() {
  execSync("pkill -f '[b]etaflight_SITL.elf' || true");
  const p = spawn('/home/claude/betaflight/obj/main/betaflight_SITL.elf', [], { cwd: '/tmp/sitlrun', stdio: 'ignore', detached: true });
  p.unref();
  return new Promise(r => setTimeout(r, 3000));
}

async function readConfig(c) {
  const cfg = M.emptyConfig();
  await c.cmd('mixer_profile 1');
  cfg.mixer = M.parseMixerName(await c.cmd('mixer'));
  cfg.profiles[0] = M.parseMixerSection((await c.cmd('mmix')) + '\n' + (await c.cmd('smix')));
  await c.cmd('mixer_profile 2');
  cfg.profiles[1] = M.parseMixerSection((await c.cmd('mmix')) + '\n' + (await c.cmd('smix')));
  await c.cmd('mixer_profile 1');
  const st = M.parseSettings(await c.cmd('get mixer_'));
  cfg.profile2Platform = st.mixer_profile2_platform;
  cfg.pidLinking = st.mixer_pid_profile_linking === 'ON';
  cfg.motorStop = [st.mixer_profile1_motor_stop, st.mixer_profile2_motor_stop];
  cfg.aux = M.parseAux(await c.cmd('aux'));
  return cfg;
}

function round(cfg) {
  return JSON.parse(JSON.stringify(cfg.profiles, (k, v) => typeof v === 'number' ? Math.round(v * 1000) / 1000 : v));
}

(async () => {
  // unit checks
  assert.strictEqual(M.motorKind(1), 'normal');
  assert.strictEqual(M.motorKind(-1), 'stopped');
  assert.strictEqual(M.motorKind(-1.2), 'transition');
  assert.strictEqual(M.motorKind(-2.5), 'stopped');
  for (const name of ['tilttri', 'quadpusher']) {
    const errs = M.validate(M.PRESETS[name]()).filter(w => w[0] === 'err');
    same(errs, [], `${name} preset has errors`);
  }
  const freeAux = Array.from({ length: 20 }, (_, i) => ({ slot: i, mode: 0, channel: 0, start: 900, end: 900 }));
  freeAux[0] = { slot: 0, mode: 0, channel: 0, start: 1700, end: 2100 };   // ARM in slot 0
  let plan = M.planAux(freeAux, 1, '3pos');
  same(plan.lines, ['aux 1 59 1 1300 2100 0 0', 'aux 2 60 1 1300 1700 0 0']);
  freeAux[5] = { slot: 5, mode: 59, channel: 3, start: 1700, end: 2100 };
  plan = M.planAux(freeAux, 1, '3pos');
  same(plan.lines, ['aux 5 59 1 1300 2100 0 0', 'aux 1 60 1 1300 1700 0 0']);
  console.log('unit checks: ok');

  for (const name of ['tilttri', 'quadpusher']) {
    await startSitl();
    let c = cli(); await c.ready; await c.enter();
    const before = await readConfig(c);
    const want = M.PRESETS[name]();
    want.aux = before.aux;
    const cmds = M.buildCommands(want, { aux: { channel: 1, scheme: '3pos' } });
    for (const line of cmds) await c.cmd(line);
    await c.save();

    await startSitl();
    c = cli(); await c.ready; await c.enter();
    const got = await readConfig(c);
    c.close();

    same(round(got), round(want), `${name}: profiles differ`);
    assert.strictEqual(got.mixer, want.mixer);
    assert.strictEqual(got.profile2Platform, want.profile2Platform);
    assert.strictEqual(got.pidLinking, want.pidLinking);
    same(got.motorStop, want.motorStop);
    const modes = got.aux.filter(a => a.mode === 59 || a.mode === 60).map(a => [a.mode, a.channel, a.start, a.end]);
    same(modes.sort(), [[59, 1, 1300, 2100], [60, 1, 1300, 1700]]);
    console.log(`${name}: written ${cmds.length} commands, read back identical`);
  }
  execSync("pkill -f '[b]etaflight_SITL.elf' || true");
})().catch(e => { console.error('FAIL', e.message); execSync("pkill -f '[b]etaflight_SITL.elf' || true"); process.exit(1); });
