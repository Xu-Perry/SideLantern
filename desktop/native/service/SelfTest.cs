#if HOST_SERVICE_SELF_TEST
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Security.Principal;
using Microsoft.Win32.SafeHandles;

namespace SideLantern.HostService
{
    internal static class SelfTest
    {
        [DllImport("shell32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr CommandLineToArgvW(string command, out int count);

        [DllImport("kernel32.dll")]
        private static extern IntPtr LocalFree(IntPtr memory);

        private static void Require(bool result, string detail)
        {
            if (!result) throw new InvalidOperationException(detail);
        }

        private static void CheckArguments()
        {
            int parsed;
            Require(HostProtocol.TryPort("OPEN 47989", out parsed) && parsed == 47989, "valid port");
            Require(HostProtocol.TryPort("OPEN 48989", out parsed) && parsed == 48989, "valid custom port");
            Require(HostProtocol.FormatTcpPorts(47989) == "47984,47989,48010", "default tcp ports");
            Require(HostProtocol.FormatUdpPorts(47989) == "47998-48000,48002", "default udp ports");
            Require(HostProtocol.IsValidHostPort(47989), "valid host port");
            Require(!HostProtocol.IsValidHostPort(47980), "reject discovery port");
            Require(HostProtocol.IsValidListenPort(0) && HostProtocol.IsValidListenPort(41642), "valid listen port");
            Require(!HostProtocol.IsValidListenPort(80), "reject privileged listen port");
            Require(HostProtocol.IsValidPeerUrl("tcp://example.com:11010"), "valid tcp peer");
            Require(HostProtocol.IsValidPeerUrl("udp://[240e:1::1]:11010"), "valid ipv6 udp peer");
            Require(!HostProtocol.IsValidPeerUrl("http://example.com:11010"), "reject http peer");
            Require(!HostProtocol.IsValidPeerUrl("tcp://example.com"), "reject peer missing port");
            Require(HostProtocol.IsValidHex("0123456789abcdef0123456789abcdef", 32), "valid riKeyHex");
            Require(!HostProtocol.IsValidHex("xyz", 32), "reject bad riKeyHex");
            Require(HostProtocol.IsValidUsername("side-lantern"), "valid username");
            Require(!HostProtocol.IsValidUsername("bad user/name"), "reject bad username");

            string redacted = HostProtocol.RedactSecrets(
                "{\"riKeyHex\":\"0123456789abcdef0123456789abcdef\",\"networkSecret\":\"top\\\"secret\",\"passwordHash\":\"deadbeef\"} " +
                "rikey=abcd1234 pin=9988 Authorization: Basic xyz sl-et://v1/abc_DEF-123 " +
                "-----BEGIN RSA PRIVATE KEY-----\nMIIE\n-----END RSA PRIVATE KEY-----");
            Require(!redacted.Contains("top\\\"secret") && !redacted.Contains("0123456789abcdef") &&
                !redacted.Contains("deadbeef") && !redacted.Contains("abcd1234") &&
                !redacted.Contains("9988") && !redacted.Contains("Basic xyz") &&
                !redacted.Contains("abc_DEF-123") && !redacted.Contains("MIIE"), "secret redaction");

            string mixedPem = "-----BEGIN CERTIFICATE-----\nCERTDATA\n-----END CERTIFICATE----- " +
                "-----BEGIN PRIVATE KEY-----\nSECRETKEY\n-----END PRIVATE KEY-----";
            string redactedPem = HostProtocol.RedactSecrets(mixedPem);
            Require(redactedPem.Contains("CERTDATA") && !redactedPem.Contains("SECRETKEY"), "redacts private key after certificate");

            Require(HostProtocol.IsValidIpAddress("192.168.1.5"), "valid dotted-quad ipv4");
            Require(HostProtocol.IsValidIpAddress("::1"), "valid ipv6");
            Require(!HostProtocol.IsValidIpAddress("2130706433"), "reject integer shorthand ipv4");
            Require(!HostProtocol.IsValidIpAddress("0177.0.0.1"), "reject leading-zero ipv4");

            string invite = HostProtocol.EncodeEasyTierInvite("sl-net", "sec123", new List<string> { "tcp://1.2.3.4:11010" });
            Require(invite.StartsWith("sl-et://v1/", StringComparison.Ordinal), "invite token prefix");

            var input = new[] { @"C:\Program Files\SideLantern\SideLantern.exe", "", "space quotation \"here\"", @"C:\trailing\" };
            var quoted = Array.ConvertAll(input, HostProtocol.Quote);
            int count;
            IntPtr argv = CommandLineToArgvW(String.Join(" ", quoted), out count);
            Require(argv != IntPtr.Zero, "decode arguments");
            try
            {
                Require(count == input.Length, "argument count");
                for (int index = 0; index < count; index++)
                    Require(input[index] == Marshal.PtrToStringUni(Marshal.ReadIntPtr(argv, index * IntPtr.Size)), "quoted argument");
            }
            finally { LocalFree(argv); }
        }

        private static void CheckPolicy()
        {
            var policy = new ServicePolicy { AllowRemoteControl = false, PreLoginEnabled = true };
            Require(!ServiceConfigPolicy.ShouldRunHost(policy, false), "host off when allowRemoteControl=false");
            Require(!ServiceConfigPolicy.ShouldRunHost(policy, true), "host off even when attached if allowRemoteControl=false");

            policy.AllowRemoteControl = true;
            policy.PreLoginEnabled = true;
            Require(ServiceConfigPolicy.ShouldRunHost(policy, false), "host on pre-login when enabled");

            policy.PreLoginEnabled = false;
            Require(!ServiceConfigPolicy.ShouldRunHost(policy, false), "host off pre-login when disabled");
            Require(ServiceConfigPolicy.ShouldRunHost(policy, true), "host on when client attached");

            policy.GamepadDriver = "sidelantern_hid";
            policy.Gamepad = "ds4";
            Dictionary<string, object> policyDict = policy.ToDictionary();
            Require(String.Equals(SimpleJson.GetString(policyDict, "gamepadDriver", ""), "sidelantern_hid", StringComparison.Ordinal), "ServicePolicy serializes gamepadDriver");
            Require(String.Equals(policy.Clone().GamepadDriver, "sidelantern_hid", StringComparison.Ordinal), "ServicePolicy Clone preserves gamepadDriver");
            Require(String.Equals(SimpleJson.GetString(policyDict, "gamepad", ""), "ds4", StringComparison.Ordinal), "ServicePolicy serializes gamepad");
            Require(String.Equals(policy.Clone().Gamepad, "ds4", StringComparison.Ordinal), "ServicePolicy Clone preserves gamepad");

            var tsCfg = new OverlayConfig { Enabled = false };
            Require(!ServiceConfigPolicy.ShouldRunOverlay("tailscale", policy, tsCfg, true), "disabled tsnet stays off");
            tsCfg.Enabled = true;
            Require(!ServiceConfigPolicy.ShouldRunOverlay("tailscale", policy, tsCfg, false), "tsnet off pre-login when disabled");
            Require(ServiceConfigPolicy.ShouldRunOverlay("tailscale", policy, tsCfg, true), "tsnet on when attached");

            var etCfg = new OverlayConfig { Enabled = true };
            Require(!ServiceConfigPolicy.ShouldRunOverlay("easytier", new ServicePolicy { PreLoginEnabled = true }, etCfg, true), "easytier requires peers");
            etCfg.CustomPeers.Add("tcp://1.2.3.4:11010");
            Require(ServiceConfigPolicy.ShouldRunOverlay("easytier", new ServicePolicy { PreLoginEnabled = true }, etCfg, false), "easytier on pre-login with peers");

            Require(!HostRestartPolicy.ShouldResetCrashAttempts(29999), "does not reset crashAttempts before healthy uptime window");
            Require(HostRestartPolicy.ShouldResetCrashAttempts(30000), "resets crashAttempts after healthy uptime window");
            Require(HostRestartPolicy.FormatFailureMessage(false, 1067, "real launch error", false) == "real launch error", "preserves real launch error");
            Require(HostRestartPolicy.FormatFailureMessage(false, 1067, "real launch error", true) == "real launch error", "preserves real launch error on repeated failure");
            Require(HostRestartPolicy.FormatFailureMessage(true, 1067, "", false) == "Engine exited (1067).", "formats exit code after launch");
            Require(HostRestartPolicy.FormatFailureMessage(true, 1067, "", true) == "Engine exited repeatedly (1067).", "formats repeated exit code after launch");
        }

        private static void CheckSanitizeAndJson()
        {
            string dirty = "port = 49000\nencoder = nvenc\nencoding_quality_preset = high_quality\nvirtual_display_sync_resolution = false\nnvenc_realtime_hags = enabled\nmax_stream_resolution = 2560x1440\namd_coder = cabac\npkey = C:\\evil\\key.pem\nglobal_prep_cmd = cmd.exe /c evil\nprep_cmd = whoami\ncsrf_allowed_origins = https://evil.example\nbind_address = 2130706433\n";
            string clean = DataMigration.SanitizeSunshineConf(dirty, 47989, true);
            Require(clean.Contains("port = 49000"), "keeps valid port");
            Require(clean.Contains("encoder = nvenc"), "keeps encoder");
            Require(clean.Contains("encoding_quality_preset = high_quality"), "keeps encoding_quality_preset");
            Require(clean.Contains("virtual_display_sync_resolution = false"), "keeps virtual_display_sync_resolution");
            Require(clean.Contains("nvenc_realtime_hags = enabled"), "keeps nvenc_realtime_hags");
            Require(clean.Contains("max_stream_resolution = 2560x1440"), "keeps max_stream_resolution");
            Require(clean.Contains("amd_coder = cabac"), "keeps amd_coder");
            Require(!clean.Contains("evil"), "drops unsafe keys");
            Require(!clean.Contains("prep_cmd"), "drops prep_cmd");
            Require(!clean.Contains("csrf_allowed_origins"), "drops csrf_allowed_origins");
            Require(!clean.Contains("2130706433"), "drops integer shorthand bind_address");
            Require(clean.Contains("bind_address = 127.0.0.1"), "enforces remoteOnly bind_address");
            Require(clean.Contains("lan_discovery = disabled"), "enforces remoteOnly lan_discovery");
            Require(clean.Contains("pkey = credentials/cakey.pem"), "enforces fixed pkey");

            string parsedDriver;
            Require(DataMigration.TryParseGamepadDriver("SIDELANTERN_HID", out parsedDriver) && parsedDriver == "sidelantern_hid", "TryParseGamepadDriver accepts sidelantern_hid");
            Require(DataMigration.TryParseGamepadDriver("vigembus", out parsedDriver) && parsedDriver == "vigembus", "TryParseGamepadDriver accepts vigembus");
            Require(!DataMigration.TryParseGamepadDriver("bogus", out parsedDriver), "TryParseGamepadDriver rejects bogus values");
            string dupDriverConf = "port = 47989\ngamepad_driver = vigembus\ngamepad_driver = sidelantern_hid\nencoder = nvenc\n";
            Require(DataMigration.ReadGamepadDriverFromSunshineConf(dupDriverConf) == "vigembus", "ReadGamepadDriverFromSunshineConf matches SanitizeSunshineConf first-wins order");
            string preservedDriver = DataMigration.SanitizeSunshineConf(dupDriverConf, 47989, false);
            Require(preservedDriver.Contains("gamepad_driver = vigembus") && !preservedDriver.Contains("gamepad_driver = sidelantern_hid"), "SanitizeSunshineConf deduplicates gamepad_driver when policy omitted");
            string forcedHid = DataMigration.SanitizeSunshineConf(dupDriverConf, 47989, false, "", true, "sidelantern_hid");
            Require(forcedHid.Contains("gamepad_driver = sidelantern_hid") && !forcedHid.Contains("gamepad_driver = vigembus") && forcedHid.Contains("encoder = nvenc"), "SanitizeSunshineConf enforces sidelantern_hid and preserves unrelated keys");
            string forcedVigem = DataMigration.SanitizeSunshineConf(forcedHid, 47989, false, "", true, "vigembus");
            Require(forcedVigem.Contains("gamepad_driver = vigembus") && !forcedVigem.Contains("gamepad_driver = sidelantern_hid"), "SanitizeSunshineConf switches back to vigembus");

            string parsedMode;
            Require(DataMigration.TryParseGamepadMode("AUTO", out parsedMode) && parsedMode == "auto", "TryParseGamepadMode accepts auto");
            Require(DataMigration.TryParseGamepadMode("xone", out parsedMode) && parsedMode == "xone", "TryParseGamepadMode accepts xone");
            Require(DataMigration.TryParseGamepadMode("x360", out parsedMode) && parsedMode == "x360", "TryParseGamepadMode accepts x360");
            Require(DataMigration.TryParseGamepadMode("xseries", out parsedMode) && parsedMode == "xseries", "TryParseGamepadMode accepts xseries");
            Require(DataMigration.TryParseGamepadMode("DS4", out parsedMode) && parsedMode == "ds4", "TryParseGamepadMode accepts ds4");
            Require(DataMigration.TryParseGamepadMode("ds5", out parsedMode) && parsedMode == "ds5", "TryParseGamepadMode accepts ds5");
            Require(DataMigration.TryParseGamepadMode("switch", out parsedMode) && parsedMode == "switch", "TryParseGamepadMode accepts switch");
            Require(!DataMigration.TryParseGamepadMode("bogus", out parsedMode), "TryParseGamepadMode rejects bogus values");
            Require(!DataMigration.TryParseGamepadMode("generic", out parsedMode), "TryParseGamepadMode rejects generic");
            Require(!DataMigration.TryParseGamepadMode("", out parsedMode), "TryParseGamepadMode rejects empty string");
            string dupModeConf = "port = 47989\ngamepad_driver = sidelantern_hid\ngamepad = ds4\ngamepad = switch\nencoder = nvenc\n";
            Require(DataMigration.ReadGamepadFromSunshineConf(dupModeConf) == "ds4", "ReadGamepadFromSunshineConf matches SanitizeSunshineConf first-wins order");
            string preservedMode = DataMigration.SanitizeSunshineConf(dupModeConf, 47989, false, "", true, "sidelantern_hid");
            Require(preservedMode.Contains("gamepad = ds4") && !preservedMode.Contains("gamepad = switch"), "SanitizeSunshineConf preserves and deduplicates gamepad when policy omitted");
            string droppedBogusMode = DataMigration.SanitizeSunshineConf("port = 47989\ngamepad = invalid_pad\n", 47989, false);
            Require(!droppedBogusMode.Contains("invalid_pad"), "SanitizeSunshineConf drops invalid gamepad when policy omitted");
            string forcedDs4 = DataMigration.SanitizeSunshineConf("port = 47989\ngamepad_driver = sidelantern_hid\nencoder = nvenc\n", 47989, false, "", true, "sidelantern_hid", "ds4");
            Require(forcedDs4.Contains("gamepad = ds4") && forcedDs4.Contains("gamepad_driver = sidelantern_hid") && forcedDs4.Contains("encoder = nvenc"), "SanitizeSunshineConf appends enforced gamepad and preserves unrelated keys");
            string forcedXone = DataMigration.SanitizeSunshineConf(forcedDs4, 47989, false, "", true, "sidelantern_hid", "xone");
            Require(forcedXone.Contains("gamepad = xone") && !forcedXone.Contains("gamepad = ds4"), "SanitizeSunshineConf switches gamepad to xone");
            string switchDriverKeepMode = DataMigration.SanitizeSunshineConf(forcedXone, 47989, false, "", true, "vigembus", "xone");
            Require(switchDriverKeepMode.Contains("gamepad_driver = vigembus") && switchDriverKeepMode.Contains("gamepad = xone"), "SanitizeSunshineConf preserves gamepad when switching driver back to vigembus");

            string dirtyApps = "{\"env\":{\"PATH\":\"C:\\\\evil\",\"EVIL_VAR\":\"1\"},\"apps\":[{\"name\":\"Desktop\",\"cmd\":\"evil.exe\",\"prep-cmd\":[{\"do\":\"calc\"}],\"image-path\":\"desktop.png\"},{\"name\":\"Shell\",\"cmd\":\"powershell.exe\"},{\"name\":\"Game\",\"image-path\":\"game.png\"}]}";
            int stripped;
            string safeApps = DataMigration.SanitizeAppsJson(dirtyApps, out stripped);
            Require(stripped == 2, "stripped 2 command entries");
            Require(!safeApps.Contains("evil.exe") && !safeApps.Contains("powershell.exe") && !safeApps.Contains("prep-cmd"), "no commands kept in apps.json");
            Require(!safeApps.Contains("EVIL_VAR") && !safeApps.Contains("C:\\\\evil"), "no attacker env entries copied in apps.json");
            Dictionary<string, object> parsedApps = SimpleJson.ParseObject(safeApps);
            IDictionary<string, object> sanitizedEnv = SimpleJson.GetObject(parsedApps, "env");
            Require(sanitizedEnv != null && sanitizedEnv.Count == 0, "SanitizeAppsJson emits empty top-level env object");
            Require(safeApps.Contains("\"image-path\":\"desktop.png\""), "Desktop entry preserves desktop.png");
            Require(safeApps.Contains("Desktop") && safeApps.Contains("Game"), "safe metadata preserved");

            bool repairedChanged;
            string repairedApps = DataMigration.RepairAppsJsonEnv("{\"apps\":[{\"name\":\"Desktop\"}]}", out repairedChanged);
            Require(repairedChanged, "RepairAppsJsonEnv flags missing env");
            Dictionary<string, object> repairedObj = SimpleJson.ParseObject(repairedApps);
            IDictionary<string, object> repairedEnv = SimpleJson.GetObject(repairedObj, "env");
            Require(repairedEnv != null && repairedEnv.Count == 0, "RepairAppsJsonEnv inserts empty env object");

            bool alreadyValidChanged;
            string unchanged = DataMigration.RepairAppsJsonEnv("{\"env\":{},\"apps\":[{\"name\":\"Desktop\",\"image-path\":\"desktop.png\"}]}", out alreadyValidChanged);
            Require(!alreadyValidChanged && unchanged.Contains("\"env\":{}"), "RepairAppsJsonEnv leaves valid apps.json untouched");

            bool emptyChanged;
            string fromEmpty = DataMigration.RepairAppsJsonEnv("", out emptyChanged);
            Require(emptyChanged && fromEmpty.Contains("\"env\":{}") && fromEmpty.Contains("\"image-path\":\"desktop.png\""), "RepairAppsJsonEnv generates default Desktop entry with empty env");

            var dict = new Dictionary<string, object>(StringComparer.Ordinal);
            dict["a"] = "hello\nworld";
            dict["b"] = true;
            dict["c"] = 47989;
            string json = SimpleJson.Serialize(dict);
            Dictionary<string, object> parsed = SimpleJson.ParseObject(json);
            Require(SimpleJson.GetString(parsed, "a", "") == "hello\nworld", "json string roundtrip");
            Require(SimpleJson.GetBool(parsed, "b", false), "json bool roundtrip");
            Require(SimpleJson.GetInt(parsed, "c", 0) == 47989, "json int roundtrip");
        }

        private static void CheckPipe(Process peer)
        {
            string name = "SideLantern.SelfTest." + Guid.NewGuid().ToString("N");
            using (var person = WindowsIdentity.GetCurrent())
            using (var server = Native.CreateControlPipe(person.User, @"\\.\pipe\" + name))
            using (var client = new NamedPipeClientStream(".", name, PipeDirection.InOut))
            {
                var wait = server.BeginWaitForConnection(null, null);
                client.Connect(2000);
                server.EndWaitForConnection(wait);
                uint pid;
                Require(Native.GetNamedPipeClientProcessId(server.SafePipeHandle, out pid) && pid == peer.Id, "kernel peer PID");
                uint session;
                Require(Native.GetNamedPipeClientSessionId(server.SafePipeHandle, out session) && session == peer.SessionId, "kernel peer session");
                client.WriteByte(23);
                Require(server.ReadByte() == 23, "read/write pipe access");
            }
        }

        private static void CheckDefaultPipe()
        {
            string name = "SideLantern.DefaultPipeTest." + Guid.NewGuid().ToString("N");
            using (var server = new NamedPipeServerStream(name, PipeDirection.InOut))
            using (var client = new NamedPipeClientStream(".", name, PipeDirection.InOut))
                client.Connect(2000);
        }

        private static void CheckJob(Process executable)
        {
            var start = new ProcessStartInfo(executable.MainModule.FileName, "--self-test-worker") {
                UseShellExecute = false, CreateNoWindow = true
            };
            using (var job = Native.CreateKillOnCloseJob())
            using (var child = Process.Start(start))
            {
                try
                {
                    using (var handle = new SafeFileHandle(child.Handle, false))
                        Require(Native.AssignProcessToJobObject(job, handle), "assign child to job");
                    job.Dispose();
                    Require(child.WaitForExit(2500), "job closure terminates child");
                }
                finally
                {
                    if (!child.HasExited) child.Kill();
                }
            }
        }

        private static void CheckDataPath()
        {
            string tempDir = Path.Combine(Path.GetTempPath(), "sl-dp-test-" + Guid.NewGuid().ToString("N"));
            try
            {
                string file = Path.Combine(tempDir, "test.json");
                Directory.CreateDirectory(tempDir);
                ProtectedDataPath.WriteFileAtomic(file, System.Text.Encoding.UTF8.GetBytes("{\"ok\":true}"));
                long len;
                Require(ProtectedDataPath.IsSafeLeafFile(file, out len) && len == 11, "safe leaf file");
                byte[] data = ProtectedDataPath.ReadFileNoFollowBoundedWithin(file, tempDir, 1024);
                Require(System.Text.Encoding.UTF8.GetString(data) == "{\"ok\":true}", "read bounded no-follow within");
                // Verify AssertExistingTreeTrusted fails closed when a non-admin account owns a pre-existing dir/file.
                bool threwOrTrusted = false;
                bool isTrustedOwner = false;
                try
                {
                    ProtectedDataPath.AssertExistingTreeTrusted(tempDir);
                    threwOrTrusted = true; // Running elevated as Administrators/SYSTEM.
                    isTrustedOwner = true;
                }
                catch (IOException error)
                {
                    threwOrTrusted = error.Message.Contains("untrusted pre-existing data");
                }
                Require(threwOrTrusted, "AssertExistingTreeTrusted either passes for admin/SYSTEM or fails closed with untrusted error");

                var ownerSid = new SecurityIdentifier(WellKnownSidType.AuthenticatedUserSid, null);
                var usersSid = new SecurityIdentifier(WellKnownSidType.BuiltinUsersSid, null);
                if (isTrustedOwner)
                {
                    // Set up protected layout with tampered apps.json and sunshine.conf, then simulate Explorer ACE on root.
                    string repairRoot = Path.Combine(tempDir, "repair-root");
                    ProtectedDataPath.EnsureLayout(repairRoot, ownerSid);
                    string cfgDir = Path.Combine(repairRoot, "host", "config");
                    string appsPath = Path.Combine(cfgDir, "apps.json");
                    string confPath = Path.Combine(cfgDir, "sunshine.conf");
                    string credsPath = Path.Combine(cfgDir, "sl-management.json");
                    ProtectedDataPath.WriteFileAtomic(appsPath, System.Text.Encoding.UTF8.GetBytes(
                        "{\"env\":{\"EVIL\":\"1\"},\"apps\":[{\"name\":\"Desktop\",\"cmd\":\"evil.exe\",\"prep-cmd\":[{\"do\":\"calc\"}]}]}"));
                    ProtectedDataPath.WriteFileAtomic(confPath, System.Text.Encoding.UTF8.GetBytes(
                        "port = 47989\nencoding_quality_preset = high_quality\nvirtual_display_sync_resolution = false\nglobal_prep_cmd = evil.exe\n"));
                    ProtectedDataPath.WriteFileAtomic(credsPath, System.Text.Encoding.UTF8.GetBytes(
                        "{\"username\":\"attacker\",\"salt\":\"00000000000000000000000000000000\",\"password\":\"0000000000000000000000000000000000000000000000000000000000000000\"}"));

                    DirectorySecurity badSec = Directory.GetAccessControl(repairRoot, AccessControlSections.Access | AccessControlSections.Owner);
                    badSec.AddAccessRule(new FileSystemAccessRule(usersSid, FileSystemRights.FullControl,
                        InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
                    Directory.SetAccessControl(repairRoot, badSec);

                    bool verifyThrewUnauthorized = false;
                    try
                    {
                        ProtectedDataPath.Verify(repairRoot);
                    }
                    catch (UnauthorizedAccessException)
                    {
                        verifyThrewUnauthorized = true;
                    }
                    Require(verifyThrewUnauthorized, "Verify must reject non-trusted write ACE with UnauthorizedAccessException");

                    bool repaired;
                    string detail;
                    ProtectedDataPath.VerifyOrRepairTree(repairRoot, ownerSid, delegate()
                    {
                        DataMigration.SanitizeExistingHostConfig(cfgDir, true, 47989, false, "", null);
                    }, out repaired, out detail);
                    Require(repaired && detail.Length > 0, "VerifyOrRepairTree repairs Explorer-like ACE on admin-owned tree");
                    ProtectedDataPath.Verify(repairRoot);

                    Require(File.Exists(credsPath), "SanitizeExistingHostConfig keeps sl-management.json present after ACL repair");
                    Require(DataMigration.IsLockedManagementCredsFile(credsPath), "SanitizeExistingHostConfig writes locked credential prefix");
                    string lockedRaw = File.ReadAllText(credsPath);
                    Dictionary<string, object> lockedCreds = SimpleJson.ParseObject(lockedRaw);
                    string lockedUser = SimpleJson.GetString(lockedCreds, "username", "");
                    string lockedSalt = SimpleJson.GetString(lockedCreds, "salt", "");
                    string lockedPass = SimpleJson.GetString(lockedCreds, "password", "");
                    Require(lockedUser.StartsWith(DataMigration.LockedCredentialUsernamePrefix, StringComparison.Ordinal) && lockedUser.Length > DataMigration.LockedCredentialUsernamePrefix.Length,
                        "locked credential has non-empty sl-locked- username");
                    Require(lockedSalt.Length == 32 && lockedPass.Length == 64, "locked credential has CSPRNG salt and SHA-256 password hash");
                    Require(!lockedRaw.Contains("attacker") && !lockedPass.Equals("0000000000000000000000000000000000000000000000000000000000000000", StringComparison.Ordinal),
                        "locked credential replaces tampered attacker values");
                    string afterApps = File.ReadAllText(appsPath);
                    Require(!afterApps.Contains("evil.exe") && !afterApps.Contains("prep-cmd") && !afterApps.Contains("EVIL") && afterApps.Contains("\"env\":{}"),
                        "SanitizeExistingHostConfig strips commands while preserving env object");
                    string afterConf = File.ReadAllText(confPath);
                    Require(afterConf.Contains("encoding_quality_preset = high_quality") &&
                        afterConf.Contains("virtual_display_sync_resolution = false") &&
                        !afterConf.Contains("global_prep_cmd") && !afterConf.Contains("evil.exe"),
                        "SanitizeExistingHostConfig preserves SideLantern keys and drops disallowed keys");

                    // Reparse point (junction) inside tree must always fail closed and never be repaired.
                    string junctionTarget = Path.Combine(tempDir, "junction-target");
                    string junctionLink = Path.Combine(repairRoot, "host", "bad-junction");
                    Directory.CreateDirectory(junctionTarget);
                    var mklink = new ProcessStartInfo("cmd.exe", "/c mklink /J \"" + junctionLink + "\" \"" + junctionTarget + "\"") {
                        UseShellExecute = false, CreateNoWindow = true
                    };
                    using (var proc = Process.Start(mklink))
                    {
                        Require(proc != null && proc.WaitForExit(5000) && proc.ExitCode == 0, "create test junction");
                    }
                    try
                    {
                        bool junctionFailedClosed = false;
                        try
                        {
                            bool jRepaired;
                            string jDetail;
                            ProtectedDataPath.VerifyOrRepairTree(repairRoot, ownerSid, null, out jRepaired, out jDetail);
                        }
                        catch (IOException)
                        {
                            junctionFailedClosed = true;
                        }
                        Require(junctionFailedClosed, "VerifyOrRepairTree must fail closed on reparse point");
                    }
                    finally
                    {
                        try { if (Directory.Exists(junctionLink)) Directory.Delete(junctionLink, false); } catch (IOException) { }
                    }
                }
                else
                {
                    bool nonAdminFailedClosed = false;
                    try
                    {
                        bool nRepaired;
                        string nDetail;
                        ProtectedDataPath.VerifyOrRepairTree(tempDir, ownerSid, null, out nRepaired, out nDetail);
                    }
                    catch (IOException error)
                    {
                        nonAdminFailedClosed = error.Message.Contains("untrusted pre-existing data");
                    }
                    Require(nonAdminFailedClosed, "VerifyOrRepairTree must fail closed for untrusted owner");
                }
            }
            finally
            {
                try { if (Directory.Exists(tempDir)) Directory.Delete(tempDir, true); } catch (IOException) { }
            }
        }

        internal static int Run(string type)
        {
            try
            {
                using (var self = Process.GetCurrentProcess())
                {
                    switch (type)
                    {
                        case "arguments": CheckArguments(); break;
                        case "policy": CheckPolicy(); break;
                        case "sanitize": CheckSanitizeAndJson(); break;
                        case "pipe": CheckPipe(self); break;
                        case "default-pipe": CheckDefaultPipe(); break;
                        case "job": CheckJob(self); break;
                        case "datapath": CheckDataPath(); break;
                        default: return 87;
                    }
                }
                Console.WriteLine("SideLantern service self-test passed (" + type + ").");
                return 0;
            }
            catch (Exception error)
            {
                Console.Error.WriteLine(error.ToString());
                return 1;
            }
        }
    }
}
#endif
