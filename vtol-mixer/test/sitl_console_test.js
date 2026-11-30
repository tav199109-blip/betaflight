// Runs the CLI console code of the VTOL Mixer page against Betaflight SITL (TCP 5761):
// dump, diff, dump all, diff all must return the full output, other commands their answer.
// usage: node sitl_console_test.js <index.html>   (SITL must run)
const fs = require('fs');
const net = require('net');
const assert = require('assert');

const html = fs.readFileSync(process.argv[2], 'utf8');
const grab = (from, to) => {
  const a = html.indexOf(from), b = html.indexOf(to, a);
  if (a < 0 || b < 0) throw new Error('not found: ' + from);
  return html.slice(a, b);
};
const code = [
  grab('  async function waitPrompt(', '  async function enterCli('),
  grab('  function cleanOutput(', '  async function consoleCommand('),
].join('\n');

(async () => {
  const sock = net.connect(5761, '127.0.0.1');
  await new Promise(r => sock.on('connect', r));
  const env = { rxText: '' };
  sock.on('data', d => { env.rxText += d.toString(); });
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  // the page code uses the globals rxText, send and sleep
  const make = new Function('env', 'sleep', 'send', `
    const get = () => env.rxText, set = v => { env.rxText = v; };
    ${code.replace(/\brxText\b(?=\s*=[^=])/g, '__set__').replace(/\brxText\b/g, 'get()').replace(/__set__\s*=\s*([^;]+);/g, 'set($1);')}
    return { cmdRaw, cmd, cleanOutput, isDumpCommand, dumpComplete };
  `);
  const page = make(env, sleep, async t => sock.write(t));

  sock.write('#');
  await sleep(500);
  for (const c of ['dump', 'diff', 'dump all', 'diff all', 'dump hardware', 'diff master']) {
    const out = page.cleanOutput(c, await page.cmdRaw(c, 30000));
    const last = out.trim().split('\n').pop();
    assert.ok(last === 'batch end' || last === 'save', `${c}: last line "${last}"`);
    assert.ok(!out.startsWith(c), `${c}: echo not removed`);
    console.log(`${c.padEnd(14)} ${out.split('\n').length} lines, ends with "${last}"`);
  }
  let out = page.cleanOutput('get mixer_profile2_platform', await page.cmdRaw('get mixer_profile2_platform'));
  assert.ok(/mixer_profile2_platform = /.test(out), out);
  out = page.cleanOutput('foo', await page.cmdRaw('foo'));
  assert.ok(/UNKNOWN COMMAND/i.test(out), out);
  console.log('get and unknown command: ok');
  sock.destroy();
  console.log('ALL OK');
})().catch(e => { console.error('FAIL', e.message); process.exit(1); });
