const { execFile: defaultExecFile } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const { promisify } = require('node:util');

const execFileAsync = promisify(defaultExecFile);

const HAL_PLUGIN_DIR = '/Library/Audio/Plug-Ins/HAL';
const DRIVER_NAME = 'SideLanternMic.driver';
const DEFAULT_INSTALL_PATH = path.posix.join(HAL_PLUGIN_DIR, DRIVER_NAME);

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
  runExec = execFileAsync
} = {}) {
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
      installPath
    };
  }

  async function runPrivilegedShell(shellScript) {
    const script = `do shell script "${escapeAppleScriptString(shellScript)}" with administrator privileges`;
    try {
      await runExec('/usr/bin/osascript', ['-e', script], { timeout: 60000 });
    } catch (error) {
      const msg = String(error?.stderr || error?.message || '');
      if (/User canceled|-128/i.test(msg)) {
        throw new Error('已取消管理员授权，未更改虚拟麦克风驱动。');
      }
      throw new Error(`虚拟麦克风驱动操作失败：${msg.trim() || '系统授权执行失败。'}`);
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
    const cmd = [
      `mkdir -p ${shellQuote(pathImplFor(installPath).dirname(installPath))}`,
      `rm -rf ${shellQuote(installPath)}`,
      `ditto ${shellQuote(bundledPath)} ${shellQuote(installPath)}`,
      `chown -R root:wheel ${shellQuote(installPath)}`,
      `chmod -R a+rX,go-w ${shellQuote(installPath)}`,
      'launchctl kickstart -kp system/com.apple.audio.coreaudiod'
    ].join(' && ');
    await runPrivilegedShell(cmd);
    return getStatus();
  }

  async function uninstall() {
    if (platform !== 'darwin') {
      throw new Error('当前平台无需手动卸载 macOS 虚拟麦克风驱动。');
    }
    const cmd = [
      `rm -rf ${shellQuote(installPath)}`,
      'launchctl kickstart -kp system/com.apple.audio.coreaudiod'
    ].join(' && ');
    await runPrivilegedShell(cmd);
    return getStatus();
  }

  return {
    getStatus,
    install,
    uninstall
  };
}

module.exports = {
  DEFAULT_INSTALL_PATH,
  DRIVER_NAME,
  HAL_PLUGIN_DIR,
  createVirtualMicManager,
  resolveBundledDriverPath
};
