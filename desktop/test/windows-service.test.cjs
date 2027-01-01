const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const path = require('node:path');
const { Duplex } = require('node:stream');
const test = require('node:test');
const { launchServiceEngine } = require('../lib/windows-service.cjs');
const { isInactiveSessionError } = require('../lib/host-controller.cjs');

function desktopConnection(onCommand) {
  const socket = new Duplex({
    read() {},
    write(data, _, callback) {
      onCommand(data.toString(), socket);
      callback();
    }
  });
  queueMicrotask(() => socket.emit('connect'));
  return socket;
}

function missingConnection() {
  const socket = new Duplex({read() {}, write(_, __, next) { next(); }});
  queueMicrotask(() => socket.destroy(Object.assign(new Error('missing pipe'), {code: 'ENOENT'})));
  return socket;
}

test('starts the service on demand, validates greeting, then waits for confirmed stop', async () => {
  let starts = 0;
  let attempts = 0;
  let stops = 0;
  const engine = await launchServiceEngine({
    port: 47989,
    connect(name) {
      assert.equal(name, String.raw`\\.\pipe\SideLantern.Host.v1`);
      if (++attempts === 1) return missingConnection();
      return desktopConnection((line, socket) => {
        if (line === 'OPEN 47989\n') {
          socket.push(Buffer.from('REA'));
          socket.push(Buffer.from('DY\n'));
        } else if (line === 'STOP\n') {
          stops++;
          queueMicrotask(() => {
            socket.push(Buffer.from('EXIT 0\n'));
            socket.push(null);
          });
        } else assert.fail(line);
      });
    },
    startService: async () => { starts++; }
  });
  await Promise.all([engine.stop(), engine.stop()]);
  assert.equal(await engine.exited, 0);
  assert.equal(engine.failure(), 0);
  assert.equal(starts, 1);
  assert.equal(stops, 1);
});

test('retries demand start after a previous service is still stopping', async () => {
  let attempts = 0;
  const engine = await launchServiceEngine({
    port: 47989,
    timeout: 700,
    connect: () => attempts < 2 ? missingConnection() : desktopConnection((line, socket) => {
      if (line.startsWith('OPEN')) socket.push(Buffer.from('READY\n'));
      else socket.push(Buffer.from('EXIT 0\n'));
    }),
    startService: async () => { attempts++; }
  });
  assert.equal(attempts, 2);
  await engine.stop();
});

test('rejects malformed commands and fails closed on a rejected or disconnected service', async () => {
  await assert.rejects(launchServiceEngine({port: '47989\nSTOP'}), /port/);
  await assert.rejects(launchServiceEngine({
    port: 47989,
    connect: () => desktopConnection((_, socket) => socket.push(Buffer.from('ERROR 5\n')))
  }), error => {
    assert.match(error.message, /5/);
    assert.equal(error.code, 'SIDE_LANTERN_SERVICE_REJECTED');
    assert.equal(error.serviceErrorCode, 5);
    assert.equal(isInactiveSessionError(error), true);
    return true;
  });
  await assert.rejects(launchServiceEngine({
    port: 47989,
    connect: () => desktopConnection((_, socket) => socket.push(Buffer.from('ERROR 87\n')))
  }), error => {
    assert.match(error.message, /87/);
    assert.equal(error.code, 'SIDE_LANTERN_SERVICE_REJECTED');
    assert.equal(error.serviceErrorCode, 87);
    assert.equal(isInactiveSessionError(error), false);
    return true;
  });
  const engine = await launchServiceEngine({
    port: 47989,
    connect: () => desktopConnection((line, socket) => {
      if (line.startsWith('OPEN')) socket.push(Buffer.from('READY\n'));
      else socket.push(null);
    })
  });
  await assert.rejects(engine.stop(), /shutdown/);
  assert.equal(engine.failure(), 'SIDE_LANTERN_SERVICE_DISCONNECTED');
});

test('SideLanternService implements persistent dual-role Item 190 invariants and strict security checks', async () => {
  const nativeDir = path.join(__dirname, '..', 'native');
  const serviceDir = path.join(nativeDir, 'service');
  const serviceSource = await fs.readFile(path.join(serviceDir, 'SideLanternService.cs'), 'utf8');
  const nativeSource = await fs.readFile(path.join(serviceDir, 'Native.cs'), 'utf8');
  const protocolSource = await fs.readFile(path.join(serviceDir, 'HostProtocol.cs'), 'utf8');
  const dataPathSource = await fs.readFile(path.join(nativeDir, 'ProtectedDataPath.cs'), 'utf8');
  const migrationSource = await fs.readFile(path.join(nativeDir, 'DataMigration.cs'), 'utf8');
  const setupSource = await fs.readFile(path.join(__dirname, '..', 'installer', 'SetupSupport.cs'), 'utf8');

  // Persistent control pipe & strict caller auth.
  assert.match(protocolSource, /\\\\\.\\pipe\\SideLantern\.Control\.v1/);
  assert.match(serviceSource, /actualSession == 0/);
  assert.match(serviceSource, /String\.Equals\(DesktopBinary,\s*Native\.ImagePath\(desktop\),\s*StringComparison\.OrdinalIgnoreCase\)/);
  assert.match(serviceSource, /!owner\.Equals\(Native\.User\(desktopToken\)\)/);
  assert.doesNotMatch(serviceSource, /\bIsElevated\b/);
  assert.doesNotMatch(nativeSource, /\bIsElevated\b/);
  assert.doesNotMatch(nativeSource, /\bTokenElevation\b/);

  // Session 1 Sunshine restarts ONLY on ConsoleConnect to a different active console session.
  assert.match(serviceSource, /SessionChangeReason\.ConsoleConnect/);
  assert.match(serviceSource, /WTSGetActiveConsoleSessionId/);
  assert.match(serviceSource, /environment\.Remove\("ProgramData"\)/);
  assert.match(serviceSource, /ClearOutboundTarget\(\)/);
  assert.doesNotMatch(serviceSource, /SessionChangeReason\.SessionLogoff/);
  assert.doesNotMatch(serviceSource, /SessionChangeReason\.ConsoleDisconnect/);
  assert.doesNotMatch(serviceSource, /SessionChangeReason\.RemoteDisconnect/);
  assert.doesNotMatch(serviceSource, /WTSQueryUserToken/);

  // ProtectedDataPath & safe migration + auto-start service with network dependencies.
  assert.match(dataPathSource, /FileFlagOpenReparsePoint/);
  assert.match(dataPathSource, /SetSecurityInfo/);
  assert.match(dataPathSource, /GetFinalPathNameByHandleW/);
  assert.match(dataPathSource, /HardenTreeNoFollow/);
  assert.match(migrationSource, /ProfileList\\/);
  assert.match(migrationSource, /SanitizeSunshineConf/);
  assert.match(migrationSource, /SanitizeAppsJson/);
  assert.match(migrationSource, /root\["env"\]\s*=\s*new Dictionary<string,\s*object>\(StringComparer\.Ordinal\)/);
  assert.match(migrationSource, /EnsureAppsJsonEnvObject/);
  assert.match(serviceSource, /EnsureAppsJsonHasEnvObject/);
  assert.match(setupSource, /"start=",\s*"auto"/);
  assert.match(setupSource, /"depend=",\s*"RpcSs\/Tcpip\/NDIS\/AFD"/);
  assert.match(setupSource, /"failure",\s*ServiceName/);
  assert.match(setupSource, /DataMigration\.MigrateFromUserProfile/);
  assert.match(serviceSource, /host\.get_cert/);
  assert.match(serviceSource, /easytier\.get_invite/);
  assert.match(serviceSource, /SystemSleepGuard/);
  assert.match(nativeSource, /PowerCreateRequest/);
  assert.match(nativeSource, /PowerRequestSystemRequired/);

  // Item 196: safe ACL self-heal (strict CheckAccessRules + AssertExistingTreeTrusted),
  // AllowedSunshineKeys completeness, non-zero pre-launch exitCode backoff, and synchronized host.restart.
  assert.match(dataPathSource, /class UnexpectedWriteAclException\s*:\s*UnauthorizedAccessException/);
  assert.match(dataPathSource, /throw new UnexpectedWriteAclException\(/);
  assert.match(dataPathSource, /VerifyOrRepairTree\(/);
  assert.match(dataPathSource, /catch \(UnexpectedWriteAclException error\)\s*\{[\s\S]*AssertExistingTreeTrusted\(full\);[\s\S]*EnsureLayout\(full,\s*ownerSid\);[\s\S]*Verify\(full\);/);
  assert.match(migrationSource, /"encoding_quality_preset"/);
  assert.match(migrationSource, /"virtual_display_sync_resolution"/);
  assert.match(migrationSource, /SanitizeExistingHostConfig\(/);
  assert.match(migrationSource, /BuildLockedManagementCredsJson\(/);
  assert.match(migrationSource, /RNGCryptoServiceProvider/);
  assert.match(migrationSource, /LockedCredentialUsernamePrefix\s*=\s*"sl-locked-"/);
  assert.match(migrationSource, /IsLockedManagementCredsFile\(/);
  assert.doesNotMatch(migrationSource, /File\.Delete\(credsPath\)/);
  assert.doesNotMatch(migrationSource, /AllowedSunshineKeys[\s\S]*?"global_prep_cmd"/);
  assert.doesNotMatch(migrationSource, /AllowedSunshineKeys[\s\S]*?"file_apps"/);
  assert.doesNotMatch(migrationSource, /AllowedSunshineKeys[\s\S]*?"credentials_file"/);
  assert.match(serviceSource, /class HostRestartPolicy/);
  assert.match(serviceSource, /ShouldResetCrashAttempts/);
  assert.match(serviceSource, /FormatFailureMessage/);
  assert.match(serviceSource, /exitCode = InvalidEngineExit;/);
  assert.match(serviceSource, /credsInvalidatedByAclRepair/);
  assert.match(serviceSource, /new SideLanternService\(ownerSid,\s*startupRepaired\)/);
  assert.match(serviceSource, /IsLockedManagementCredsFile\(credsPath\)/);
  assert.match(serviceSource, /engineStarting/);
  assert.match(serviceSource, /throw new System\.TimeoutException\(/);
  assert.match(serviceSource, /ProtectedDataPath\.VerifyOrRepairTree\(/);
  assert.match(serviceSource, /lastLaunchError/);
  assert.match(serviceSource, /engineExitSeq/);
  assert.match(serviceSource, /Monitor\.Wait\(engineSeqLock/);

  // Item 203: client attach/detach PID + exit-code forensics in strict C# 5.0.
  assert.match(nativeSource, /internal const uint StillActive = 259;/);
  assert.match(serviceSource, /private static string FormatClientAttached\(uint sessionId, uint pid\)/);
  assert.match(serviceSource, /private static string FormatClientDetached\(uint pid, bool waitedTimeout, bool hasExitCode, uint exitCode\)/);
  assert.match(serviceSource, /desktop client attached \(session=/);
  assert.match(serviceSource, /, pid=/);
  assert.match(serviceSource, /desktop client detached \(pid=/);
  assert.match(serviceSource, /alive=true/);
  assert.match(serviceSource, /alive=false, exit=0x/);
  assert.match(serviceSource, /exit=unknown/);
  assert.match(serviceSource, /uint waitResult = Native\.WaitForSingleObject\(desktop, 150\);/);
  assert.match(serviceSource, /if \(waitResult == Native\.Running\)/);
  assert.match(serviceSource, /Native\.GetExitCodeProcess\(desktop, out exitCode\)/);
  assert.match(serviceSource, /class VddHealth/);
  assert.match(serviceSource, /CM_Get_DevNode_Status/);
  assert.match(serviceSource, /CM_Enable_DevNode/);
  assert.match(serviceSource, /method == "vdd\.restart"/);
  assert.match(serviceSource, /MaxAutoRecoveryPerHour = 2/);
  assert.doesNotMatch(serviceSource, /\bnameof\s*\(/);
  assert.doesNotMatch(serviceSource, /\$\"/);
  assert.doesNotMatch(serviceSource, /\?\./);
  assert.doesNotMatch(serviceSource, /\bout\s+var\b/);
  assert.doesNotMatch(nativeSource, /\bnameof\s*\(/);
  assert.doesNotMatch(nativeSource, /\$\"/);
  assert.doesNotMatch(nativeSource, /\?\./);
  assert.doesNotMatch(nativeSource, /\bout\s+var\b/);
});
