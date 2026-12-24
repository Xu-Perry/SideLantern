const { spawn } = require('node:child_process');
const { createBoundedLogWriter } = require('./diagnostics-log.cjs');

const EXIT_STREAM_GRACE_MS = 250;

let child;
let terminationHelper;
let executable;
let stopping = false;
let consoleLogWriter = null;
let exiting = false;
let exitPayload = null;
let exitGraceTimer = null;
let stdoutEnded = false;
let stderrEnded = false;

function tell(message) {
  if (process.connected) process.send(message, () => {});
}

function closeConsoleLog() {
  if (!consoleLogWriter) return;
  try {
    consoleLogWriter.close();
  } catch {}
  consoleLogWriter = null;
}

function finish() {
  if (exiting) return;
  exiting = true;
  if (exitGraceTimer) {
    clearTimeout(exitGraceTimer);
    exitGraceTimer = null;
  }
  closeConsoleLog();
  if (process.connected) process.disconnect();
}

function maybeFinishExit() {
  if (!exitPayload || !stdoutEnded || !stderrEnded) return;
  const payload = exitPayload;
  exitPayload = null;
  tell(payload);
  finish();
}

function stop() {
  if (stopping || !child?.pid || child.exitCode !== null || child.signalCode !== null) return;
  stopping = true;
  const force = () => {
    if (child.exitCode === null && child.signalCode === null) child.kill('SIGKILL');
  };
  if (process.platform !== 'win32' || !terminationHelper) {
    if (process.platform !== 'win32') {
      try {
        child.kill('SIGTERM');
      } catch {
        force();
        return;
      }
      const timer = setTimeout(force, 10000);
      child.once('exit', () => clearTimeout(timer));
      return;
    }
    force();
    return;
  }

  let helper;
  try {
    helper = spawn(terminationHelper, [String(child.pid), executable], {
      windowsHide: true, stdio: 'ignore'
    });
  } catch {
    force();
    return;
  }
  helper.once('error', force);
  helper.once('exit', code => { if (code !== 0) force(); });
  const timer = setTimeout(() => {
    if (helper.exitCode === null) helper.kill();
    force();
  }, 12000);
  child.once('exit', () => {
    clearTimeout(timer);
    if (helper.exitCode === null) helper.kill();
  });
}

process.on('message', message => {
  if (message.type === 'stop') {
    stop();
    return;
  }
  if (child) return;
  try {
    terminationHelper = message.terminationHelper;
    executable = message.executable;
    const writer = createBoundedLogWriter({
      filePath: message.consoleLog,
      maxBytes: message.consoleLogMaxBytes
    });
    consoleLogWriter = writer;
    const forward = chunk => {
      try {
        writer.write(chunk);
      } catch {}
    };
    const env = {...process.env};
    delete env.ELECTRON_RUN_AS_NODE;
    if (message.disableGlobalNvidiaPreferences) {
      // Sunshine skips all NVIDIA profile changes when ProgramData is unavailable.
      for (const key of Object.keys(env)) if (key.toLowerCase() === 'programdata') delete env[key];
    }
    if (message.envOverrides && typeof message.envOverrides === 'object' && !Array.isArray(message.envOverrides)) {
      for (const [key, value] of Object.entries(message.envOverrides)) {
        if (typeof value === 'string') env[key] = value;
      }
    }
    const proc = spawn(executable, message.args, {
      cwd: message.cwd, env, stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true
    });
    child = proc;
    stdoutEnded = false;
    stderrEnded = false;
    proc.stdout?.on('data', forward);
    proc.stdout?.once('end', () => { stdoutEnded = true; maybeFinishExit(); });
    proc.stdout?.once('close', () => { stdoutEnded = true; maybeFinishExit(); });
    proc.stderr?.on('data', forward);
    proc.stdout?.on('error', () => {});
    proc.stderr?.on('error', () => {});
    proc.stderr?.once('end', () => { stderrEnded = true; maybeFinishExit(); });
    proc.stderr?.once('close', () => { stderrEnded = true; maybeFinishExit(); });
    proc.once('spawn', () => tell({type: 'started', pid: proc.pid}));
    proc.once('error', error => {
      tell({type: 'error', code: error.code ?? 'ENGINE_ERROR'});
      finish();
    });
    proc.once('exit', (code, signal) => {
      exitPayload = {type: 'exit', code, signal};
      maybeFinishExit();
      if (!exitPayload) return;
      exitGraceTimer = setTimeout(() => {
        exitGraceTimer = null;
        try { proc.stdout?.destroy(); } catch {}
        try { proc.stderr?.destroy(); } catch {}
        stdoutEnded = true;
        stderrEnded = true;
        maybeFinishExit();
      }, EXIT_STREAM_GRACE_MS);
    });
  } catch (error) {
    tell({type: 'error', code: error.code ?? 'ENGINE_ERROR'});
    finish();
  }
});
process.once('disconnect', stop);
