const assert = require('node:assert/strict');
const { fork } = require('node:child_process');
const { once } = require('node:events');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const { test } = require('node:test');

test('engine worker bounds engine-console.log output with .1 rotation', { timeout: 8000 }, async (t) => {
  const dir = await fs.realpath(await fs.mkdtemp(path.join(os.tmpdir(), 'sl-engineworker-log-')));
  t.after(() => fs.rm(dir, { recursive: true, force: true }));
  const consoleLog = path.join(dir, 'host', 'logs', 'engine-console.log');

  const worker = fork(path.join(__dirname, '../lib/engine-worker.cjs'), [], {
    stdio: ['ignore', 'ignore', 'ignore', 'ipc']
  });
  t.after(() => {
    if (worker.connected) worker.disconnect();
  });
  const exited = once(worker, 'exit');
  const messages = [];
  worker.on('message', (message) => messages.push(message));
  worker.send({
    executable: process.execPath,
    args: ['-e', `
      let n = 0;
      function next() {
        n += 1;
        process.stdout.write('engine worker line ' + n + ' ' + 'z'.repeat(96) + '\\n', () => {
          if (n < 12) next();
        });
      }
      next();
    `],
    cwd: dir,
    consoleLog,
    consoleLogMaxBytes: 256
  });

  await exited;
  assert.ok(messages.some((message) => message.type === 'started'));
  assert.ok(messages.some((message) => message.type === 'exit' && message.code === 0));

  const currentStat = await fs.stat(consoleLog);
  const rotatedStat = await fs.stat(`${consoleLog}.1`);
  assert.ok(currentStat.size > 0);
  assert.ok(currentStat.size <= 256);
  assert.ok(rotatedStat.size > 0);
  assert.ok(rotatedStat.size <= 256);
});
