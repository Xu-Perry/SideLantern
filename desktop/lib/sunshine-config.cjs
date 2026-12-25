const { randomBytes } = require('node:crypto');
const fs = require('node:fs/promises');
const path = require('node:path');

const LOOPBACK_BIND_ADDRESS = '127.0.0.1';
const DIRECTIVE_PATTERN = /^[ \t]*([A-Za-z0-9_]+)[ \t]*=(.*)$/;

function stripInlineComment(rawValue) {
  const hashIndex = rawValue.indexOf('#');
  const value = hashIndex === -1 ? rawValue : rawValue.slice(0, hashIndex);
  return value.trim();
}

function parseSunshineDirective(line) {
  const match = DIRECTIVE_PATTERN.exec(line);
  if (!match) return null;
  return {
    key: match[1],
    value: stripInlineComment(match[2])
  };
}

async function writeAtomic(filePath, content) {
  await fs.mkdir(path.dirname(filePath), { recursive: true });
  const temporaryFile = `${filePath}.${randomBytes(8).toString('hex')}.tmp`;
  await fs.writeFile(temporaryFile, content, { flag: 'wx', mode: 0o600 });
  try {
    await fs.rename(temporaryFile, filePath);
  } finally {
    await fs.rm(temporaryFile, { force: true });
  }
}

/**
 * Syncs `bind_address` and `lan_discovery` in `sunshine.conf` for Host remote-only mode.
 * When enabled, sets `bind_address = 127.0.0.1` and `lan_discovery = disabled`.
 * When disabled, removes `bind_address` only if it is `127.0.0.1` (leaving custom non-loopback
 * addresses untouched) and switches `lan_discovery = disabled` back to `lan_discovery = enabled`.
 */
async function syncRemoteOnlyConfig(configPath, enabled, { restoreBindAddress = '' } = {}) {
  const nextEnabled = Boolean(enabled);
  let current = '';
  let exists = true;
  try {
    current = await fs.readFile(configPath, 'utf8');
  } catch (error) {
    if (error.code !== 'ENOENT') throw error;
    exists = false;
  }

  if (!exists && !nextEnabled) {
    return { changed: false, previousBindAddress: '' };
  }

  const lineEnding = current.includes('\r\n') ? '\r\n' : '\n';
  const hasTrailingNewline = current.endsWith('\n');
  const rawLines = exists && current.length > 0 ? current.split(/\r?\n/) : [];
  if (hasTrailingNewline) rawLines.pop();

  let previousBindAddress = '';
  let wroteBind = false;
  let wroteLanDiscovery = false;
  const nextLines = [];

  for (const line of rawLines) {
    const parsed = parseSunshineDirective(line);
    if (!parsed) {
      nextLines.push(line);
      continue;
    }

    if (parsed.key === 'bind_address') {
      if (nextEnabled) {
        if (!previousBindAddress && parsed.value && parsed.value !== LOOPBACK_BIND_ADDRESS) {
          previousBindAddress = parsed.value;
        }
        if (!wroteBind) {
          nextLines.push(`bind_address = ${LOOPBACK_BIND_ADDRESS}`);
          wroteBind = true;
        }
        continue;
      }
      if (parsed.value === LOOPBACK_BIND_ADDRESS) {
        if (restoreBindAddress && !wroteBind) {
          nextLines.push(`bind_address = ${restoreBindAddress}`);
          wroteBind = true;
        }
        continue;
      }
      nextLines.push(line);
      continue;
    }

    if (parsed.key === 'lan_discovery') {
      if (nextEnabled) {
        if (!wroteLanDiscovery) {
          nextLines.push('lan_discovery = disabled');
          wroteLanDiscovery = true;
        }
        continue;
      }
      if (parsed.value.toLowerCase() === 'disabled' || parsed.value.toLowerCase() === 'false' || parsed.value === '0') {
        if (!wroteLanDiscovery) {
          nextLines.push('lan_discovery = enabled');
          wroteLanDiscovery = true;
        }
        continue;
      }
      nextLines.push(line);
      continue;
    }

    nextLines.push(line);
  }

  if (nextEnabled) {
    if (!wroteBind) nextLines.push(`bind_address = ${LOOPBACK_BIND_ADDRESS}`);
    if (!wroteLanDiscovery) nextLines.push('lan_discovery = disabled');
  }

  const shouldEndWithNewline = hasTrailingNewline || nextLines.length > 0;
  const updated = nextLines.length > 0
    ? nextLines.join(lineEnding) + (shouldEndWithNewline ? lineEnding : '')
    : '';

  if (exists && updated === current) {
    return { changed: false, previousBindAddress };
  }

  await writeAtomic(configPath, updated);
  return { changed: true, previousBindAddress };
}

/**
 * Orchestrates validating, persisting, syncing `sunshine.conf`, updating EasyTier UPnP,
 * and restarting the host engine when toggling Host remote-only mode.
 */
async function applyRemoteOnlyModeChange({
  enabled,
  currentEnabled = false,
  host,
  persistMode,
  syncConfigMode,
  updateEasyTierDisableUpnp = async () => {},
  syncRemoteAccess = async () => {},
  refreshDisplay = async () => {},
  translateError = key => key
}) {
  const next = Boolean(enabled);
  const phase = host.getState().phase;
  if (phase === 'starting' || phase === 'stopping') {
    throw new Error(translateError('remoteOnlyChangeTransition'));
  }

  const wasRunning = phase === 'running';
  if (next === Boolean(currentEnabled)) {
    if (next) await syncConfigMode(true);
    await updateEasyTierDisableUpnp(next).catch(() => {});
    return { enabled: next, restarted: false };
  }

  if (wasRunning) {
    const { sessions } = await host.refresh();
    if (!Array.isArray(sessions) || sessions.length > 0) {
      const key = Array.isArray(sessions) ? 'remoteOnlyChangeBusy' : 'remoteOnlyChangeCheck';
      throw new Error(translateError(key));
    }
  }

  await persistMode(next);
  const syncResult = await syncConfigMode(next);
  await updateEasyTierDisableUpnp(next).catch(() => {});

  let restarted = false;
  if (wasRunning) {
    await host.stop();
    try {
      await host.start();
      await syncRemoteAccess();
      await refreshDisplay(true);
      restarted = true;
    } catch (startError) {
      await persistMode(Boolean(currentEnabled)).catch(() => {});
      await syncConfigMode(Boolean(currentEnabled), {
        restoreBindAddress: next ? (syncResult?.previousBindAddress || '') : ''
      }).catch(() => {});
      await updateEasyTierDisableUpnp(Boolean(currentEnabled)).catch(() => {});
      try {
        await host.start();
        await syncRemoteAccess();
        await refreshDisplay(true);
      } catch {
        // Best-effort restore; still surface original restart failure.
      }
      throw startError;
    }
  }

  return { enabled: next, restarted };
}

module.exports = {
  LOOPBACK_BIND_ADDRESS,
  applyRemoteOnlyModeChange,
  parseSunshineDirective,
  syncRemoteOnlyConfig
};
