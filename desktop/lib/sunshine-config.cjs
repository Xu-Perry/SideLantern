const { randomBytes } = require('node:crypto');
const fs = require('node:fs/promises');
const path = require('node:path');
const {
  resolveRemoteOnlyMode,
  resolveRemoteOnlyPreviousBindAddress
} = require('./preferences.cjs');

const LOOPBACK_BIND_ADDRESS = '127.0.0.1';
const DIRECTIVE_PATTERN = /^[ \t]*([A-Za-z0-9_]+)[ \t]*=(.*)$/;

/**
 * Returns the effective remote-only config to apply when launching Sunshine.
 * During an in-flight toggle restart or rollback, `pendingRemoteOnly` overrides
 * stale persisted `preferences` until commit or cleanup completes.
 */
function resolveEffectiveRemoteOnlyConfig(preferences = null, pendingRemoteOnly = null) {
  if (pendingRemoteOnly && typeof pendingRemoteOnly.enabled === 'boolean') {
    return {
      enabled: pendingRemoteOnly.enabled,
      restoreBindAddress: typeof pendingRemoteOnly.restoreBindAddress === 'string'
        ? pendingRemoteOnly.restoreBindAddress.trim()
        : ''
    };
  }
  return {
    enabled: resolveRemoteOnlyMode(preferences),
    restoreBindAddress: resolveRemoteOnlyPreviousBindAddress(preferences)
  };
}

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
 * Orchestrates validating, syncing `sunshine.conf`, restarting the host engine,
 * updating EasyTier UPnP, and committing preferences atomically when toggling
 * Host remote-only mode. On any error, restores previous config, EasyTier flag,
 * and running host state without committing a misleading intermediate preference.
 */
async function applyRemoteOnlyModeChange({
  enabled,
  currentEnabled = false,
  savedBindAddress = '',
  host,
  isPlayerActive = () => false,
  willRestartEasyTier = () => false,
  persistMode,
  syncConfigMode,
  onPendingModeChange = () => {},
  updateEasyTierDisableUpnp = async () => {},
  syncRemoteAccess = async () => {},
  refreshDisplay = async () => {},
  translateError = key => key
}) {
  const next = Boolean(enabled);
  const previousEnabled = Boolean(currentEnabled);
  const normalizedSavedBind = typeof savedBindAddress === 'string' ? savedBindAddress.trim() : '';
  const phase = host.getState().phase;
  if (phase === 'starting' || phase === 'stopping') {
    throw new Error(translateError('remoteOnlyChangeTransition'));
  }

  const wasRunning = phase === 'running';
  if (next === previousEnabled) {
    if (next) await syncConfigMode(true);
    if (!(isPlayerActive() && willRestartEasyTier(next))) {
      await updateEasyTierDisableUpnp(next).catch(() => {});
    }
    return { enabled: next, restarted: false, previousBindAddress: normalizedSavedBind };
  }

  if (isPlayerActive() && willRestartEasyTier(next)) {
    throw new Error(translateError('remoteOnlyClientStreamBusy'));
  }

  if (wasRunning) {
    const { sessions } = await host.refresh();
    if (!Array.isArray(sessions) || sessions.length > 0) {
      const key = Array.isArray(sessions) ? 'remoteOnlyChangeBusy' : 'remoteOnlyChangeCheck';
      throw new Error(translateError(key));
    }
  }

  let syncResult = null;
  let configSynced = false;
  let pendingActive = false;
  let hostStopped = false;
  let hostRestarted = false;
  let easyTierUpdated = false;
  let previousBindToPersist = normalizedSavedBind;

  try {
    const restoreBindAddress = next ? '' : normalizedSavedBind;
    syncResult = await syncConfigMode(next, { restoreBindAddress });
    configSynced = true;
    onPendingModeChange({ enabled: next, restoreBindAddress });
    pendingActive = true;
    previousBindToPersist = next
      ? (syncResult?.previousBindAddress || normalizedSavedBind || '')
      : '';

    if (wasRunning) {
      await host.stop();
      hostStopped = true;
      await host.start();
      hostStopped = false;
      hostRestarted = true;
      await syncRemoteAccess();
      await refreshDisplay(true);
    }

    await updateEasyTierDisableUpnp(next);
    easyTierUpdated = true;

    await persistMode(next, { previousBindAddress: previousBindToPersist });
    return { enabled: next, restarted: hostRestarted, previousBindAddress: previousBindToPersist };
  } catch (error) {
    const rollbackRestoreBind = next
      ? (syncResult?.previousBindAddress || normalizedSavedBind || '')
      : '';
    if (configSynced) {
      onPendingModeChange({ enabled: previousEnabled, restoreBindAddress: rollbackRestoreBind });
      pendingActive = true;
      await syncConfigMode(previousEnabled, {
        restoreBindAddress: rollbackRestoreBind
      }).catch(() => {});
    }
    if (easyTierUpdated) {
      await updateEasyTierDisableUpnp(previousEnabled).catch(() => {});
    }
    if (wasRunning && (hostStopped || hostRestarted)) {
      if (hostRestarted) {
        await host.stop().catch(() => {});
      }
      try {
        await host.start();
        await syncRemoteAccess();
        await refreshDisplay(true);
      } catch {
        // Best-effort restore; still surface original failure.
      }
    }
    throw error;
  } finally {
    if (pendingActive) {
      onPendingModeChange(null);
    }
  }
}

module.exports = {
  LOOPBACK_BIND_ADDRESS,
  applyRemoteOnlyModeChange,
  parseSunshineDirective,
  resolveEffectiveRemoteOnlyConfig,
  syncRemoteOnlyConfig
};
