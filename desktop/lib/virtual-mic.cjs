const { execFile: defaultExecFile } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const { promisify } = require('node:util');

const execFileAsync = promisify(defaultExecFile);

const HAL_PLUGIN_DIR = '/Library/Audio/Plug-Ins/HAL';
const DRIVER_NAME = 'SideLanternMic.driver';
const DEVICE_NAME = 'SideLantern Virtual Mic';
const DEFAULT_INSTALL_PATH = path.posix.join(HAL_PLUGIN_DIR, DRIVER_NAME);
const COREAUDIOD_RESTARTED_MARKER = 'SIDELANTERN_COREAUDIOD_RESTARTED';
const COREAUDIOD_RESTART_FAILED_MARKER = 'SIDELANTERN_COREAUDIOD_RESTART_FAILED';
const DEFAULT_WAIT_TIMEOUT_MS = 10000;
const DEFAULT_POLL_INTERVAL_MS = 400;

function defaultSleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

function buildRestartCoreAudioSnippet() {
  return (
    'if /usr/bin/killall coreaudiod >/dev/null 2>&1 || /bin/launchctl kill SIGTERM system/com.apple.audio.coreaudiod >/dev/null 2>&1; ' +
    `then echo ${COREAUDIOD_RESTARTED_MARKER}; ` +
    `else echo ${COREAUDIOD_RESTART_FAILED_MARKER}; fi`
  );
}

function extractAudioDeviceNames(node, names = []) {
  if (!node) return names;
  if (Array.isArray(node)) {
    for (const entry of node) {
      extractAudioDeviceNames(entry, names);
    }
    return names;
  }
  if (typeof node === 'object') {
    if (
      typeof node._name === 'string' &&
      ('coreaudio_device_input' in node || 'coreaudio_device_output' in node || 'coreaudio_device_manufacturer' in node)
    ) {
      names.push(node._name);
    }
    if (Array.isArray(node._items)) {
      extractAudioDeviceNames(node._items, names);
    }
  }
  return names;
}

function pathImplFor(targetPath) {
  return String(targetPath || '').startsWith('/') ? path.posix : path;
}

function escapeAppleScriptString(value) {
  return String(value).replace(/\\/g, '\\\\').replace(/"/g, '\\"');
}

function shellQuote(value) {
  return `'${String(value).replace(/'/g, "'\\''")}'`;
}

function resolveBundledDriverPath({
  resourcesPath = process.resourcesPath || '',
  repoRoot = path.join(__dirname, '..', '..'),
  existsSync = fs.existsSync
} = {}) {
  const candidates = [];
  if (resourcesPath) {
    candidates.push(pathImplFor(resourcesPath).join(resourcesPath, 'drivers', DRIVER_NAME));
  }
  const repoPathImpl = pathImplFor(repoRoot);
  candidates.push(
    repoPathImpl.join(repoRoot, 'cmake-build-sidelantern', 'Sunshine.app', 'Contents', 'Resources', 'drivers', DRIVER_NAME),
    repoPathImpl.join(repoRoot, 'cmake-build-sidelantern', DRIVER_NAME)
  );
  for (const candidate of candidates) {
    const candidatePathImpl = pathImplFor(candidate);
    if (
      existsSync(candidate) &&
      existsSync(candidatePathImpl.join(candidate, 'Contents', 'MacOS', 'SideLanternMic')) &&
      existsSync(candidatePathImpl.join(candidate, 'Contents', 'Info.plist'))
    ) {
      return candidate;
    }
  }
  return '';
}

function createVirtualMicManager({
  platform = process.platform,
  installPath = DEFAULT_INSTALL_PATH,
  resourcesPath = process.resourcesPath || '',
  repoRoot = path.join(__dirname, '..', '..'),
  existsSync = fs.existsSync,
  runExec = execFileAsync,
  sleep = defaultSleep,
  now = Date.now,
  waitTimeoutMs = DEFAULT_WAIT_TIMEOUT_MS,
  pollIntervalMs = DEFAULT_POLL_INTERVAL_MS
} = {}) {
  let needsReboot = false;

  function getStatus() {
    if (platform !== 'darwin') {
      return {
        platform,
        supported: false,
        installed: false,
        bundled: false,
        bundledPath: '',
        installPath: ''
      };
    }
    const bundledPath = resolveBundledDriverPath({ resourcesPath, repoRoot, existsSync });
    const installed = existsSync(pathImplFor(installPath).join(installPath, 'Contents', 'MacOS', 'SideLanternMic'));
    return {
      platform,
      supported: true,
      installed,
      bundled: Boolean(bundledPath),
      bundledPath,
      installPath,
      needsReboot
    };
  }

  async function runPrivilegedShell(shellScript) {
    const script = `do shell script "${escapeAppleScriptString(shellScript)}" with administrator privileges`;
    try {
      const result = await runExec('/usr/bin/osascript', ['-e', script], { timeout: 60000 });
      return String(result?.stdout || '');
    } catch (error) {
      const msg = String(error?.stderr || error?.message || '');
      if (/User canceled|-128/i.test(msg)) {
        throw new Error('已取消管理员授权，未更改虚拟麦克风驱动。');
      }
      throw new Error(`虚拟麦克风驱动操作失败：${msg.trim() || '系统授权执行失败。'}`);
    }
  }

  async function getCoreAudioPid() {
    try {
      const result = await runExec('/usr/bin/pgrep', ['-x', 'coreaudiod'], { timeout: 3000 });
      return String(result?.stdout || '').trim().split(/\s+/)[0] || '';
    } catch {
      return '';
    }
  }

  async function queryCoreAudioDeviceEnumerated() {
    try {
      const result = await runExec('/usr/sbin/system_profiler', ['SPAudioDataType', '-json'], { timeout: 5000 });
      const parsed = JSON.parse(String(result?.stdout || '{}'));
      const names = extractAudioDeviceNames(parsed?.SPAudioDataType);
      return { ok: true, present: names.includes(DEVICE_NAME) };
    } catch {
      return { ok: false, present: false };
    }
  }

  async function waitForCoreAudioState({ expectedPresent, previousPid }) {
    const deadline = now() + Math.max(0, waitTimeoutMs);
    let lastCoreAudioRunning = false;
    let lastDeviceEnumerated = false;

    while (true) {
      const currentPid = await getCoreAudioPid();
      const restarted = Boolean(currentPid) && (!previousPid || currentPid !== previousPid);
      lastCoreAudioRunning = Boolean(currentPid);
      if (restarted) {
        const probe = await queryCoreAudioDeviceEnumerated();
        if (probe.ok) {
          lastDeviceEnumerated = probe.present;
          if (probe.present === expectedPresent) {
            return {
              ready: true,
              coreAudioRunning: true,
              deviceEnumerated: probe.present
            };
          }
        }
      }

      const remaining = deadline - now();
      if (remaining <= 0) {
        return {
          ready: false,
          coreAudioRunning: lastCoreAudioRunning,
          deviceEnumerated: lastDeviceEnumerated
        };
      }
      await sleep(Math.min(Math.max(1, pollIntervalMs), remaining));
    }
  }

  async function install() {
    if (platform !== 'darwin') {
      throw new Error('当前平台无需手动安装 macOS 虚拟麦克风驱动。');
    }
    const bundledPath = resolveBundledDriverPath({ resourcesPath, repoRoot, existsSync });
    if (!bundledPath) {
      throw new Error('未找到内置的 SideLanternMic.driver 驱动包，请重新安装或构建 SideLantern。');
    }
    const previousPid = await getCoreAudioPid();
    const fileOps = [
      `mkdir -p ${shellQuote(pathImplFor(installPath).dirname(installPath))}`,
      `rm -rf ${shellQuote(installPath)}`,
      `ditto ${shellQuote(bundledPath)} ${shellQuote(installPath)}`,
      `chown -R root:wheel ${shellQuote(installPath)}`,
      `chmod -R a+rX,go-w ${shellQuote(installPath)}`
    ].join(' && ');
    const cmd = `${fileOps} && { ${buildRestartCoreAudioSnippet()}; }`;
    const stdout = await runPrivilegedShell(cmd);
    const coreAudioRestarted =
      stdout.includes(COREAUDIOD_RESTARTED_MARKER) && !stdout.includes(COREAUDIOD_RESTART_FAILED_MARKER);

    if (!coreAudioRestarted) {
      needsReboot = true;
      return {
        ...getStatus(),
        coreAudioRestarted: false,
        deviceReady: false,
        needsReboot: true,
        message: '已安装 SideLantern 虚拟麦克风，但未能自动重启音频服务，请注销或重启 Mac 后生效。'
      };
    }

    const wait = await waitForCoreAudioState({ expectedPresent: true, previousPid });
    if (wait.ready) {
      needsReboot = false;
      return {
        ...getStatus(),
        coreAudioRestarted: true,
        deviceReady: true,
        needsReboot: false,
        message: ''
      };
    }

    needsReboot = true;
    return {
      ...getStatus(),
      coreAudioRestarted: true,
      deviceReady: false,
      needsReboot: true,
      message: '已安装 SideLantern 虚拟麦克风，但系统尚未识别到设备，请注销或重启 Mac 后生效。'
    };
  }

  async function uninstall() {
    if (platform !== 'darwin') {
      throw new Error('当前平台无需手动卸载 macOS 虚拟麦克风驱动。');
    }
    const previousPid = await getCoreAudioPid();
    const cmd = `rm -rf ${shellQuote(installPath)} && { ${buildRestartCoreAudioSnippet()}; }`;
    const stdout = await runPrivilegedShell(cmd);
    const coreAudioRestarted =
      stdout.includes(COREAUDIOD_RESTARTED_MARKER) && !stdout.includes(COREAUDIOD_RESTART_FAILED_MARKER);

    if (!coreAudioRestarted) {
      needsReboot = true;
      return {
        ...getStatus(),
        coreAudioRestarted: false,
        deviceReady: false,
        needsReboot: true,
        message: '已卸载 SideLantern 虚拟麦克风，但未能自动重启音频服务，请注销或重启 Mac 后完全生效。'
      };
    }

    const wait = await waitForCoreAudioState({ expectedPresent: false, previousPid });
    if (wait.ready) {
      needsReboot = false;
      return {
        ...getStatus(),
        coreAudioRestarted: true,
        deviceReady: false,
        needsReboot: false,
        message: ''
      };
    }

    needsReboot = true;
    return {
      ...getStatus(),
      coreAudioRestarted: true,
      deviceReady: wait.deviceEnumerated,
      needsReboot: true,
      message: '已卸载 SideLantern 虚拟麦克风，请注销或重启 Mac 后完全生效。'
    };
  }

  return {
    getStatus,
    install,
    uninstall
  };
}

module.exports = {
  COREAUDIOD_RESTARTED_MARKER,
  COREAUDIOD_RESTART_FAILED_MARKER,
  DEFAULT_INSTALL_PATH,
  DEVICE_NAME,
  DRIVER_NAME,
  HAL_PLUGIN_DIR,
  createVirtualMicManager,
  extractAudioDeviceNames,
  resolveBundledDriverPath
};
