const assert = require('node:assert/strict');
const path = require('node:path');
const test = require('node:test');

const { createVirtualMicManager } = require('../lib/virtual-mic.cjs');

test('createVirtualMicManager reports non-macOS platforms as unsupported', async () => {
  const manager = createVirtualMicManager({ platform: 'win32' });
  assert.deepEqual(manager.getStatus(), {
    platform: 'win32',
    supported: false,
    installed: false,
    bundled: false,
    bundledPath: '',
    installPath: ''
  });
  await assert.rejects(manager.install(), /无需手动安装/);
  await assert.rejects(manager.uninstall(), /无需手动卸载/);
});

test('createVirtualMicManager detects bundle, installs via osascript, and uninstalls cleanly', async () => {
  const existing = new Set([
    '/Applications/SideLantern.app/Contents/Resources/drivers/SideLanternMic.driver',
    '/Applications/SideLantern.app/Contents/Resources/drivers/SideLanternMic.driver/Contents/MacOS/SideLanternMic',
    '/Applications/SideLantern.app/Contents/Resources/drivers/SideLanternMic.driver/Contents/Info.plist'
  ]);
  const calls = [];
  const manager = createVirtualMicManager({
    platform: 'darwin',
    installPath: '/Library/Audio/Plug-Ins/HAL/SideLanternMic.driver',
    resourcesPath: '/Applications/SideLantern.app/Contents/Resources',
    repoRoot: '/tmp/sidelantern-repo',
    existsSync: (target) => existing.has(target),
    runExec: async (cmd, args) => {
      calls.push({ cmd, args });
      if (args[1].includes('ditto ')) {
        existing.add('/Library/Audio/Plug-Ins/HAL/SideLanternMic.driver/Contents/MacOS/SideLanternMic');
      } else if (args[1].includes('rm -rf ')) {
        existing.delete('/Library/Audio/Plug-Ins/HAL/SideLanternMic.driver/Contents/MacOS/SideLanternMic');
      }
      return { stdout: '', stderr: '' };
    }
  });

  const before = manager.getStatus();
  assert.equal(before.supported, true);
  assert.equal(before.bundled, true);
  assert.equal(before.installed, false);

  const afterInstall = await manager.install();
  assert.equal(afterInstall.installed, true);
  assert.equal(calls.length, 1);
  assert.equal(calls[0].cmd, '/usr/bin/osascript');
  assert.match(calls[0].args[1], /ditto .*SideLanternMic\.driver/);
  assert.match(calls[0].args[1], /chmod -R a\+rX,go-w /);
  assert.match(calls[0].args[1], /launchctl kickstart -kp system\/com\.apple\.audio\.coreaudiod/);
  assert.match(calls[0].args[1], /with administrator privileges/);

  const afterUninstall = await manager.uninstall();
  assert.equal(afterUninstall.installed, false);
  assert.equal(calls.length, 2);
  assert.match(calls[1].args[1], /rm -rf .*SideLanternMic\.driver/);
});

test('createVirtualMicManager rejects incomplete driver bundle', async () => {
  const manager = createVirtualMicManager({
    platform: 'darwin',
    resourcesPath: '/Applications/SideLantern.app/Contents/Resources',
    repoRoot: '/tmp/sidelantern-repo',
    existsSync: (target) =>
      target.endsWith('SideLanternMic.driver') ||
      target.endsWith(path.posix.join('Contents', 'MacOS', 'SideLanternMic'))
  });
  const status = manager.getStatus();
  assert.equal(status.bundled, false);
  await assert.rejects(manager.install(), /未找到内置的 SideLanternMic\.driver/);
});

test('createVirtualMicManager surfaces user cancel clearly', async () => {
  const manager = createVirtualMicManager({
    platform: 'darwin',
    resourcesPath: '/Applications/SideLantern.app/Contents/Resources',
    repoRoot: '/tmp/sidelantern-repo',
    existsSync: (target) =>
      target.endsWith('SideLanternMic.driver') ||
      target.endsWith(path.posix.join('Contents', 'MacOS', 'SideLanternMic')) ||
      target.endsWith(path.posix.join('Contents', 'Info.plist')),
    runExec: async () => {
      const err = new Error('User canceled.');
      err.stderr = 'execution error: User canceled. (-128)';
      throw err;
    }
  });

  await assert.rejects(manager.install(), /已取消管理员授权/);
});
