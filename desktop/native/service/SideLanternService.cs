using System;
using System.Collections;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.ServiceProcess;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.Win32.SafeHandles;

namespace SideLantern.HostService
{
    internal sealed class BoundedLogFile
    {
        private const long MaxBytes = 2 * 1024 * 1024;
        private readonly object gate = new object();
        private readonly string path;

        internal BoundedLogFile(string filePath)
        {
            path = filePath;
        }

        internal void Append(string line)
        {
            if (String.IsNullOrEmpty(line)) return;
            string safe = HostProtocol.RedactSecrets(line.TrimEnd('\r', '\n'));
            string entry = DateTime.UtcNow.ToString("o", CultureInfo.InvariantCulture) + " " + safe + "\n";
            lock (gate)
            {
                try
                {
                    string dir = Path.GetDirectoryName(path);
                    if (!String.IsNullOrEmpty(dir) && !Directory.Exists(dir))
                        Directory.CreateDirectory(dir);
                    if (File.Exists(path) && new FileInfo(path).Length > MaxBytes)
                    {
                        string rotated = path + ".1";
                        try { if (File.Exists(rotated)) File.Delete(rotated); } catch (IOException) { }
                        File.Move(path, rotated);
                    }
                    File.AppendAllText(path, entry, new UTF8Encoding(false));
                }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
        }

        internal static List<string> ReadTail(string filePath, int maxLines)
        {
            var result = new List<string>();
            int limit = Math.Max(1, Math.Min(maxLines, 500));
            try
            {
                if (!File.Exists(filePath)) return result;
                long len;
                if (!ProtectedDataPath.IsSafeLeafFile(filePath, out len) || len <= 0)
                    return result;
                int bytesToRead = (int)Math.Min(len, 256 * 1024);
                string text;
                using (var fs = new FileStream(filePath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
                {
                    if (len > bytesToRead)
                        fs.Seek(len - bytesToRead, SeekOrigin.Begin);
                    var buf = new byte[bytesToRead];
                    int read = 0;
                    while (read < bytesToRead)
                    {
                        int n = fs.Read(buf, read, bytesToRead - read);
                        if (n == 0) break;
                        read += n;
                    }
                    text = Encoding.UTF8.GetString(buf, 0, read);
                }
                string[] lines = text.Split(new[] { "\r\n", "\n" }, StringSplitOptions.None);
                int start = Math.Max(0, lines.Length - limit);
                for (int i = start; i < lines.Length; i++)
                {
                    if (lines[i].Length > 0)
                        result.Add(HostProtocol.RedactSecrets(lines[i]));
                }
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
            return result;
        }
    }

    internal sealed class ServicePolicy
    {
        internal bool AllowRemoteControl;
        internal bool PreLoginEnabled = true;
        internal bool PreventSleep;
        internal int HostPort = HostProtocol.DefaultHostPort;
        internal bool RemoteOnlyMode;
        internal string RemoteOnlyPreviousBindAddress = "";
        internal string GamepadDriver = "vigembus";
        internal string Gamepad = "auto";
        internal string OwnerSid = "";

        internal Dictionary<string, object> ToDictionary()
        {
            var dict = new Dictionary<string, object>(StringComparer.Ordinal);
            dict["allowRemoteControl"] = AllowRemoteControl;
            dict["preLoginEnabled"] = PreLoginEnabled;
            dict["preventSleep"] = PreventSleep;
            dict["hostPort"] = HostPort;
            dict["remoteOnlyMode"] = RemoteOnlyMode;
            dict["remoteOnlyPreviousBindAddress"] = RemoteOnlyPreviousBindAddress ?? "";
            dict["gamepadDriver"] = DataMigration.NormalizeGamepadDriver(GamepadDriver);
            dict["gamepad"] = DataMigration.NormalizeGamepadMode(Gamepad);
            return dict;
        }

        internal ServicePolicy Clone()
        {
            return new ServicePolicy
            {
                AllowRemoteControl = AllowRemoteControl,
                PreLoginEnabled = PreLoginEnabled,
                PreventSleep = PreventSleep,
                HostPort = HostPort,
                RemoteOnlyMode = RemoteOnlyMode,
                RemoteOnlyPreviousBindAddress = RemoteOnlyPreviousBindAddress ?? "",
                GamepadDriver = DataMigration.NormalizeGamepadDriver(GamepadDriver),
                Gamepad = DataMigration.NormalizeGamepadMode(Gamepad),
                OwnerSid = OwnerSid ?? ""
            };
        }
    }

    internal sealed class OverlayConfig
    {
        internal bool Enabled;
        internal int ListenPort;
        internal string NetworkName = "";
        internal string NetworkSecret = "";
        internal List<string> CustomPeers = new List<string>();

        internal OverlayConfig Clone()
        {
            return new OverlayConfig
            {
                Enabled = Enabled,
                ListenPort = ListenPort,
                NetworkName = NetworkName ?? "",
                NetworkSecret = NetworkSecret ?? "",
                CustomPeers = new List<string>(CustomPeers)
            };
        }
    }

    internal static class ServiceConfigPolicy
    {
        internal static bool ShouldRunHost(ServicePolicy policy, bool clientAttached)
        {
            if (policy == null || !policy.AllowRemoteControl) return false;
            return policy.PreLoginEnabled || clientAttached;
        }

        internal static bool ShouldRunOverlay(string provider, ServicePolicy policy, OverlayConfig config, bool clientAttached)
        {
            if (config == null || !config.Enabled) return false;
            if (provider == "easytier" && config.CustomPeers.Count == 0) return false;
            bool preLogin = policy != null && policy.PreLoginEnabled;
            return preLogin || clientAttached;
        }
    }

    internal sealed class OverlaySupervisor
    {
        private static readonly int[] RestartDelaysMs = new[] { 1500, 3000, 6000, 12000, 30000, 60000 };
        private readonly string provider;
        private readonly string binaryPath;
        private readonly string stateDir;
        private readonly string hostname;
        private readonly BoundedLogFile log;
        private readonly Action<string, object> emitEvent;
        private readonly object gate = new object();

        private Process process;
        private SafeFileHandle job;
        private StreamWriter stdin;
        private bool desiredRunning;
        private bool hostingEnabled;
        private bool disableUpnp;
        private int basePort = HostProtocol.DefaultHostPort;
        private OverlayConfig config = new OverlayConfig();
        private bool stopping;
        private int restartAttempts;
        private Timer restartTimer;
        private string lastPhase = "stopped";
        private Dictionary<string, object> lastStatusEvent;
        private Dictionary<string, object> lastPeersEvent;
        private string lastAuthUrl = "";
        private readonly ManualResetEvent stopEvent;

        internal OverlaySupervisor(string providerName, string binPath, string stateDirectory,
            string hostLabel, BoundedLogFile logFile, ManualResetEvent serviceStop,
            Action<string, object> eventCallback)
        {
            provider = providerName;
            binaryPath = binPath;
            stateDir = stateDirectory;
            hostname = hostLabel;
            log = logFile;
            stopEvent = serviceStop;
            emitEvent = eventCallback;
        }

        internal OverlayConfig GetConfig()
        {
            lock (gate) { return config.Clone(); }
        }

        internal void LoadConfig()
        {
            string file = Path.Combine(stateDir, "config.json");
            var loaded = new OverlayConfig();
            try
            {
                long len;
                if (ProtectedDataPath.IsSafeLeafFile(file, out len) && len > 0 && len <= 1024 * 1024)
                {
                    var obj = SimpleJson.ParseObject(Encoding.UTF8.GetString(ProtectedDataPath.ReadFileNoFollowBounded(file, 1024 * 1024)));
                    loaded.Enabled = SimpleJson.GetBool(obj, "enabled", false);
                    int lp = SimpleJson.GetInt(obj, "listenPort", 0);
                    loaded.ListenPort = HostProtocol.IsValidListenPort(lp) ? lp : 0;
                    if (provider == "easytier")
                    {
                        loaded.NetworkName = SimpleJson.GetString(obj, "networkName", "");
                        loaded.NetworkSecret = SimpleJson.GetString(obj, "networkSecret", "");
                        List<string> rawPeers = SimpleJson.GetStringList(obj, "customPeers");
                        for (int i = 0; i < rawPeers.Count; i++)
                        {
                            if (HostProtocol.IsValidPeerUrl(rawPeers[i]))
                                loaded.CustomPeers.Add(rawPeers[i].Trim());
                        }
                    }
                }
            }
            catch (Exception error)
            {
                log.Append("failed to load config.json: " + error.Message);
            }
            lock (gate) { config = loaded; }
        }

        internal void SaveConfig(OverlayConfig next)
        {
            var dict = new Dictionary<string, object>(StringComparer.Ordinal);
            dict["enabled"] = next.Enabled;
            if (next.ListenPort > 0)
                dict["listenPort"] = next.ListenPort;
            if (provider == "easytier")
            {
                dict["networkName"] = next.NetworkName ?? "";
                dict["networkSecret"] = next.NetworkSecret ?? "";
                dict["customPeers"] = next.CustomPeers;
            }
            string file = Path.Combine(stateDir, "config.json");
            ProtectedDataPath.EnsureDirectory(stateDir, null);
            ProtectedDataPath.WriteFileAtomic(file, Encoding.UTF8.GetBytes(SimpleJson.Serialize(dict) + "\n"));
            lock (gate) { config = next.Clone(); }
        }

        internal Dictionary<string, object> BuildSnapshot()
        {
            lock (gate)
            {
                var snap = new Dictionary<string, object>(StringComparer.Ordinal);
                snap["provider"] = provider;
                snap["available"] = File.Exists(binaryPath);
                snap["enabled"] = config.Enabled;
                snap["listenPort"] = config.ListenPort;
                snap["phase"] = lastPhase;
                snap["hostingEnabled"] = hostingEnabled;
                snap["authUrl"] = lastAuthUrl ?? "";
                if (lastStatusEvent != null)
                    snap["lastStatus"] = lastStatusEvent;
                if (lastPeersEvent != null)
                    snap["lastPeers"] = lastPeersEvent;
                if (provider == "easytier")
                {
                    snap["networkName"] = config.NetworkName ?? "";
                    snap["hasCredentials"] = !String.IsNullOrEmpty(config.NetworkName) && !String.IsNullOrEmpty(config.NetworkSecret);
                    snap["customPeers"] = new List<string>(config.CustomPeers);
                    snap["disableUpnp"] = disableUpnp;
                }
                return snap;
            }
        }

        internal void UpdateDesired(bool shouldRun, bool hosting, int port, bool upnpDisabled)
        {
            bool needStart = false;
            bool needStop = false;
            bool needRestart = false;
            bool sendHosting = false;
            lock (gate)
            {
                bool portChanged = basePort != port;
                bool upnpChanged = disableUpnp != upnpDisabled;
                bool hostingChanged = hostingEnabled != hosting;
                basePort = port;
                hostingEnabled = hosting;
                disableUpnp = upnpDisabled;
                desiredRunning = shouldRun;
                if (!shouldRun)
                {
                    CancelRestartTimerLocked();
                    restartAttempts = 0;
                    needStop = (process != null);
                }
                else if (process == null)
                {
                    needStart = true;
                }
                else if (portChanged || (provider == "easytier" && upnpChanged))
                {
                    needRestart = true;
                }
                else if (hostingChanged)
                {
                    sendHosting = true;
                }
            }

            if (needStop)
                StopProcess();
            else if (needRestart)
            {
                StopProcess();
                StartProcess();
            }
            else if (needStart)
                StartProcess();
            else if (sendHosting)
            {
                var cmd = new Dictionary<string, object>(StringComparer.Ordinal);
                cmd["type"] = "set_hosting";
                cmd["enabled"] = hosting;
                cmd["hostingEnabled"] = hosting;
                cmd["basePort"] = port;
                SendCommand(cmd);
            }
        }

        internal void RestartIfDesired()
        {
            bool shouldRun;
            lock (gate) { shouldRun = desiredRunning; }
            StopProcess();
            if (shouldRun) StartProcess();
        }

        internal void ClearOutboundTarget()
        {
            var cmd = new Dictionary<string, object>(StringComparer.Ordinal);
            cmd["type"] = "clear_target";
            SendCommand(cmd);
        }

        internal bool SendCommand(Dictionary<string, object> command)
        {
            StreamWriter writer;
            lock (gate) { writer = stdin; }
            if (writer == null) return false;
            try
            {
                string line = SimpleJson.Serialize(command);
                lock (writer)
                {
                    writer.WriteLine(line);
                    writer.Flush();
                }
                return true;
            }
            catch (IOException) { return false; }
            catch (ObjectDisposedException) { return false; }
        }

        internal void StartProcess()
        {
            Process started = null;
            SafeFileHandle createdJob = null;
            StreamWriter writer = null;
            StreamReader stdoutReader = null;
            StreamReader stderrReader = null;
            Dictionary<string, object> startCmd;
            lock (gate)
            {
                if (process != null || !desiredRunning || stopEvent.WaitOne(0))
                    return;
                if (!File.Exists(binaryPath))
                {
                    log.Append("binary missing: " + binaryPath);
                    return;
                }
                CancelRestartTimerLocked();
                stopping = false;
                ProtectedDataPath.EnsureDirectory(stateDir, null);
                createdJob = Native.CreateKillOnCloseJob();
                try
                {
                    started = Native.LaunchPipedSession0(binaryPath, createdJob);
                }
                catch (Exception error)
                {
                    createdJob.Dispose();
                    log.Append("failed to spawn " + provider + ": " + error.Message);
                    ScheduleRestartLocked();
                    return;
                }
                writer = started.StandardInput;
                writer.AutoFlush = true;
                stdoutReader = started.StandardOutput;
                stderrReader = started.StandardError;
                process = started;
                job = createdJob;
                stdin = writer;
                lastPhase = "starting";
                lastAuthUrl = "";

                startCmd = new Dictionary<string, object>(StringComparer.Ordinal);
                startCmd["type"] = "start";
                startCmd["stateDir"] = stateDir;
                startCmd["hostname"] = hostname;
                startCmd["basePort"] = basePort;
                startCmd["hostingEnabled"] = hostingEnabled;
                if (provider == "tailscale")
                {
                    if (config.ListenPort > 0)
                        startCmd["wgPort"] = config.ListenPort;
                }
                else
                {
                    startCmd["networkName"] = config.NetworkName;
                    startCmd["networkSecret"] = config.NetworkSecret;
                    startCmd["peers"] = new List<string>(config.CustomPeers);
                    if (config.ListenPort > 0)
                        startCmd["listenPort"] = config.ListenPort;
                    if (disableUpnp)
                        startCmd["disableUpnp"] = true;
                }
            }

            log.Append("started " + provider + " pid=" + started.Id.ToString(CultureInfo.InvariantCulture));
            SendCommand(startCmd);

            var outThread = new Thread(delegate() { ReadStdoutLoop(started, stdoutReader); }) { IsBackground = true };
            var errThread = new Thread(delegate() { ReadStderrLoop(stderrReader); }) { IsBackground = true };
            outThread.Start();
            errThread.Start();
        }

        internal void StopProcess()
        {
            Process proc;
            SafeFileHandle procJob;
            StreamWriter writer;
            lock (gate)
            {
                CancelRestartTimerLocked();
                stopping = true;
                proc = process;
                procJob = job;
                writer = stdin;
                process = null;
                job = null;
                stdin = null;
                lastPhase = "stopped";
                lastAuthUrl = "";
                lastPeersEvent = null;
            }
            if (proc == null)
            {
                if (procJob != null) procJob.Dispose();
                return;
            }
            try
            {
                if (writer != null)
                {
                    lock (writer)
                    {
                        writer.WriteLine("{\"type\":\"stop\"}");
                        writer.Flush();
                    }
                }
            }
            catch (IOException) { }
            catch (ObjectDisposedException) { }
            try { proc.WaitForExit(3000); } catch (InvalidOperationException) { }
            if (procJob != null) procJob.Dispose();
            try { proc.WaitForExit(2000); } catch (InvalidOperationException) { }
            try { proc.Dispose(); } catch (InvalidOperationException) { }

            var stoppedEv = new Dictionary<string, object>(StringComparer.Ordinal);
            stoppedEv["type"] = "status";
            stoppedEv["phase"] = "stopped";
            stoppedEv["hostingEnabled"] = hostingEnabled;
            emitEvent(provider + ".event", stoppedEv);
        }

        private void ReadStdoutLoop(Process ownerProc, StreamReader reader)
        {
            try
            {
                string line;
                while ((line = reader.ReadLine()) != null)
                {
                    string trimmed = line.Trim();
                    if (trimmed.Length == 0) continue;
                    Dictionary<string, object> ev;
                    try { ev = SimpleJson.ParseObject(trimmed); }
                    catch (FormatException) { continue; }
                    string type = SimpleJson.GetString(ev, "type", "");
                    lock (gate)
                    {
                        if (type == "status" || type == "state")
                        {
                            string phase = SimpleJson.GetString(ev, "phase", "stopped");
                            lastPhase = phase;
                            lastStatusEvent = ev;
                            if (phase == "running")
                            {
                                restartAttempts = 0;
                                lastAuthUrl = "";
                            }
                        }
                        else if (type == "peers")
                        {
                            lastPeersEvent = ev;
                        }
                        else if (type == "auth_url")
                        {
                            lastAuthUrl = SimpleJson.GetString(ev, "url", "");
                        }
                    }
                    emitEvent(provider + ".event", ev);
                }
            }
            catch (IOException) { }
            catch (ObjectDisposedException) { }
            finally
            {
                bool shouldRestart = false;
                lock (gate)
                {
                    if (process == ownerProc)
                    {
                        process = null;
                        stdin = null;
                        if (job != null) { job.Dispose(); job = null; }
                        lastPhase = stopping ? "stopped" : "error";
                        shouldRestart = !stopping && desiredRunning && !stopEvent.WaitOne(0);
                        if (shouldRestart)
                            ScheduleRestartLocked();
                    }
                }
                if (shouldRestart)
                    log.Append(provider + " exited unexpectedly; restart scheduled");
                try { ownerProc.Dispose(); } catch (InvalidOperationException) { }
            }
        }

        private void ReadStderrLoop(StreamReader reader)
        {
            try
            {
                string line;
                while ((line = reader.ReadLine()) != null)
                {
                    if (line.Length > 0) log.Append(line);
                }
            }
            catch (IOException) { }
            catch (ObjectDisposedException) { }
        }

        private void CancelRestartTimerLocked()
        {
            if (restartTimer != null)
            {
                restartTimer.Dispose();
                restartTimer = null;
            }
        }

        private void ScheduleRestartLocked()
        {
            CancelRestartTimerLocked();
            int index = restartAttempts < RestartDelaysMs.Length
                ? restartAttempts
                : RestartDelaysMs.Length - 1;
            int delay = RestartDelaysMs[index];
            if (restartAttempts < RestartDelaysMs.Length)
                restartAttempts++;
            restartTimer = new Timer(delegate(object unused)
            {
                StartProcess();
            }, null, delay, Timeout.Infinite);
        }
    }

    internal static class HostRestartPolicy
    {
        internal const long HealthyUptimeResetMs = 30000;

        internal static bool ShouldResetCrashAttempts(long uptimeMs)
        {
            return uptimeMs >= HealthyUptimeResetMs;
        }

        internal static string FormatFailureMessage(bool launched, uint exitCode, string launchError, bool repeated)
        {
            if (launched)
            {
                return (repeated ? "Engine exited repeatedly (" : "Engine exited (")
                    + exitCode.ToString(CultureInfo.InvariantCulture) + ").";
            }
            return !String.IsNullOrEmpty(launchError) ? launchError : "Engine failed to launch.";
        }
    }

    internal sealed class SideLanternService : ServiceBase
    {
        internal const string Name = "SideLanternService";
        private const string FirewallGroup = "SideLantern Windows Host";
        private const string TcpFirewallRule = "SideLantern-Host-In-TCP";
        private const string UdpFirewallRule = "SideLantern-Host-In-UDP";
        private const uint InvalidEngineExit = 1067;
        private static readonly int[] HostRestartDelaysMs = new[] { 3000, 10000, 30000, 30000, 30000 };

        private static readonly string InstallDirectory = Path.GetDirectoryName(Path.GetDirectoryName(typeof(SideLanternService).Assembly.Location));
        private static readonly string ServiceBinary = Path.Combine(InstallDirectory, "resources", Name + ".exe");
        private static readonly string DesktopBinary = Path.Combine(InstallDirectory, "SideLantern.exe");
        private static readonly string EngineBinary = Path.Combine(InstallDirectory, "resources", "engine", "sunshine.exe");
        private static readonly string TsnetBinary = Path.Combine(InstallDirectory, "resources", "engine", "side-lantern-tsnet.exe");
        private static readonly string EasytierBinary = Path.Combine(InstallDirectory, "resources", "engine", "side-lantern-easytier.exe");
        private static readonly string DataDirectory = ProtectedDataPath.DefaultDataDirectory();
        private static readonly string HostConfigDirectory = Path.Combine(DataDirectory, "host", "config");
        private static readonly string HostLogDirectory = Path.Combine(DataDirectory, "host", "logs");
        private static readonly string ServiceConfigPath = Path.Combine(DataDirectory, "service-config.json");
        private static readonly string ServiceLogsDirectory = Path.Combine(DataDirectory, "logs");

        private readonly SecurityIdentifier owner;
        private readonly ManualResetEvent stop = new ManualResetEvent(false);
        private readonly AutoResetEvent hostWake = new AutoResetEvent(false);
        private readonly AutoResetEvent consoleChanged = new AutoResetEvent(false);
        private readonly object stateLock = new object();
        private readonly object pipeWriteLock = new object();
        private readonly object engineSeqLock = new object();
        private readonly BoundedLogFile serviceLog;
        private readonly OverlaySupervisor tsnet;
        private readonly OverlaySupervisor easytier;
        private readonly Native.SystemSleepGuard sleepGuard = new Native.SystemSleepGuard();

        private ServicePolicy policy = new ServicePolicy();
        private volatile bool clientAttached;
        private volatile bool hostManuallyStopped;
        private NamedPipeServerStream activePipe;
        private volatile uint activeEngineSessionId;
        private volatile string hostPhase = "stopped";
        private volatile string hostError = "";
        private volatile bool hostForceRestart;
        private volatile bool credsInvalidatedByAclRepair;
        private bool engineStarting;
        private bool engineRunning;
        private long engineExitSeq;
        private string lastLaunchError = "";
        private readonly object vddGate = new object();
        private readonly List<DateTime> vddAutoRecoveryAttempts = new List<DateTime>();
        private DateTime nextVddCheckUtc = DateTime.MinValue;
        private string lastVddState = "unknown";
        private uint lastVddProblemCode;
        private Thread startupThread;
        private Thread hostThread;
        private Thread pipeThread;

        private SideLanternService(SecurityIdentifier user, bool initialCredsInvalidated)
        {
            owner = user;
            credsInvalidatedByAclRepair = initialCredsInvalidated;
            ServiceName = Name;
            CanStop = true;
            CanShutdown = true;
            CanHandleSessionChangeEvent = true;
            AutoLog = false;
            serviceLog = new BoundedLogFile(Path.Combine(ServiceLogsDirectory, "service.log"));
            string hostLabel = HostProtocol.FormatHostLabel(Environment.MachineName);
            tsnet = new OverlaySupervisor(
                "tailscale",
                TsnetBinary,
                Path.Combine(DataDirectory, "tailscale"),
                hostLabel,
                new BoundedLogFile(Path.Combine(ServiceLogsDirectory, "tsnet.log")),
                stop,
                PushEvent);
            easytier = new OverlaySupervisor(
                "easytier",
                EasytierBinary,
                Path.Combine(DataDirectory, "easytier"),
                hostLabel,
                new BoundedLogFile(Path.Combine(ServiceLogsDirectory, "easytier.log")),
                stop,
                PushEvent);
        }

        private static int Main(string[] args)
        {
            uint target;
#if HOST_SERVICE_SELF_TEST
            if (args.Length == 2 && args[0] == "--self-test")
                return SelfTest.Run(args[1]);
            if (args.Length == 1 && args[0] == "--self-test-worker")
            {
                Thread.Sleep(15000);
                return 0;
            }
#endif
            if (args.Length == 2 && args[0] == "--stop-engine" &&
                UInt32.TryParse(args[1], NumberStyles.None, CultureInfo.InvariantCulture, out target))
                return SignalEngine(target);

            if (args.Length != 2 || args[0] != "--owner-sid") return 87;
            try
            {
                var ownerSid = new SecurityIdentifier(args[1]);
                if (!ownerSid.IsAccountSid() || ownerSid.IsWellKnown(WellKnownSidType.LocalSystemSid)) return 87;
                string ownPath;
                using (var current = Process.GetCurrentProcess())
                    ownPath = current.MainModule.FileName;
                ProtectedInstallPath.Verify(InstallDirectory);
                if (!String.Equals(ServiceBinary, ownPath, StringComparison.OrdinalIgnoreCase) ||
                    !ProtectedFilesExist(ServiceBinary) || !ProtectedFilesExist(DesktopBinary) || !ProtectedFilesExist(EngineBinary))
                    return 5;
                bool startupRepaired = false;
                if (Directory.Exists(DataDirectory))
                {
                    string startupDetail;
                    ProtectedDataPath.VerifyOrRepairTree(DataDirectory, ownerSid, delegate()
                    {
                        DataMigration.SanitizeExistingHostConfig(HostConfigDirectory, false, HostProtocol.DefaultHostPort, false, "", null);
                    }, out startupRepaired, out startupDetail);
                    if (startupRepaired)
                    {
                        var bootLog = new BoundedLogFile(Path.Combine(ServiceLogsDirectory, "service.log"));
                        bootLog.Append("warning: auto-repaired unexpected non-admin write ACE on protected data directory (" + startupDetail + ")");
                    }
                }
                ProtectedDataPath.EnsureLayout(DataDirectory, ownerSid);
                ProtectedDataPath.Verify(DataDirectory);
                using (var service = new SideLanternService(ownerSid, startupRepaired)) Run(service);
                return 0;
            }
            catch (ArgumentException) { return 87; }
            catch (IOException) { return 5; }
            catch (UnauthorizedAccessException) { return 5; }
        }

        private static bool ProtectedFilesExist(string file)
        {
            if (!File.Exists(file)) return false;
            for (string entry = file; !String.IsNullOrEmpty(entry); entry = Path.GetDirectoryName(entry))
                if ((File.GetAttributes(entry) & FileAttributes.ReparsePoint) != 0) return false;
            return true;
        }

        protected override void OnStart(string[] args)
        {
            // Keep OnStart non-blocking so SCM marks the service running immediately during cold boot.
            startupThread = new Thread(delegate()
            {
                if (stop.WaitOne(0)) return;
                LoadServicePolicy();
                tsnet.LoadConfig();
                easytier.LoadConfig();
                if (stop.WaitOne(0)) return;
                ApplyDesiredStates();
                serviceLog.Append("service started (owner=" + owner.Value + ")");
                hostThread = new Thread(HostSupervisorLoop) { IsBackground = true };
                pipeThread = new Thread(ControlPipeLoop) { IsBackground = true };
                hostThread.Start();
                pipeThread.Start();
            }) { IsBackground = true };
            startupThread.Start();
        }

        protected override void OnStop()
        {
            try { RequestAdditionalTime(25000); } catch (InvalidOperationException) { }
            stop.Set();
            sleepGuard.Dispose();
            hostWake.Set();
            consoleChanged.Set();

            var stopTasks = new List<Task>();
            stopTasks.Add(Task.Factory.StartNew(delegate() { tsnet.StopProcess(); }));
            stopTasks.Add(Task.Factory.StartNew(delegate() { easytier.StopProcess(); }));
            Thread ht = hostThread;
            if (ht != null && ht != Thread.CurrentThread)
                stopTasks.Add(Task.Factory.StartNew(delegate() { ht.Join(18000); }));
            try { Task.WaitAll(stopTasks.ToArray(), 20000); } catch (AggregateException) { }

            if (startupThread != null && startupThread != Thread.CurrentThread) startupThread.Join(3000);
            if (pipeThread != null && pipeThread != Thread.CurrentThread) pipeThread.Join(5000);
            serviceLog.Append("service stopped");
        }

        protected override void OnShutdown() { OnStop(); }

        protected override void OnSessionChange(SessionChangeDescription change)
        {
            // Only restart Sunshine when a DIFFERENT session connects to the physical console
            // (e.g. Fast User Switching or RDP console takeover). Lock/unlock/logoff/disconnect
            // on the same console session keep Sunshine and overlays running uninterrupted.
            if (change.Reason != SessionChangeReason.ConsoleConnect) return;
            uint current = activeEngineSessionId;
            uint console = Native.WTSGetActiveConsoleSessionId();
            if (current != 0 && console != Native.InvalidSessionId && console != current)
            {
                serviceLog.Append("console session changed from " + current.ToString(CultureInfo.InvariantCulture) +
                    " to " + console.ToString(CultureInfo.InvariantCulture) + "; respawning engine");
                consoleChanged.Set();
                hostWake.Set();
            }
        }

        private static string LoadGamepadDriverFromSunshineConf(string confPath)
        {
            try
            {
                long len;
                if (ProtectedDataPath.IsSafeLeafFile(confPath, out len) && len > 0 && len <= 1024 * 1024)
                {
                    string existing = Encoding.UTF8.GetString(ProtectedDataPath.ReadFileNoFollowBounded(confPath, 1024 * 1024));
                    string parsed = DataMigration.ReadGamepadDriverFromSunshineConf(existing);
                    if (parsed != null)
                        return parsed;
                }
            }
            catch (IOException) { }
            return "vigembus";
        }

        private static string LoadGamepadFromSunshineConf(string confPath)
        {
            try
            {
                long len;
                if (ProtectedDataPath.IsSafeLeafFile(confPath, out len) && len > 0 && len <= 1024 * 1024)
                {
                    string existing = Encoding.UTF8.GetString(ProtectedDataPath.ReadFileNoFollowBounded(confPath, 1024 * 1024));
                    string parsed = DataMigration.ReadGamepadFromSunshineConf(existing);
                    if (parsed != null)
                        return parsed;
                }
            }
            catch (IOException) { }
            return "auto";
        }

        private void LoadServicePolicy()
        {
            var loaded = new ServicePolicy { OwnerSid = owner.Value };
            bool hasGamepadDriver = false;
            bool hasGamepadMode = false;
            try
            {
                long len;
                if (ProtectedDataPath.IsSafeLeafFile(ServiceConfigPath, out len) && len > 0 && len <= 256 * 1024)
                {
                    var obj = SimpleJson.ParseObject(Encoding.UTF8.GetString(ProtectedDataPath.ReadFileNoFollowBounded(ServiceConfigPath, 256 * 1024)));
                    loaded.AllowRemoteControl = SimpleJson.GetBool(obj, "allowRemoteControl", false);
                    loaded.PreLoginEnabled = SimpleJson.GetBool(obj, "preLoginEnabled", true);
                    loaded.PreventSleep = SimpleJson.GetBool(obj, "preventSleep", false);
                    int port = SimpleJson.GetInt(obj, "hostPort", HostProtocol.DefaultHostPort);
                    loaded.HostPort = HostProtocol.IsValidHostPort(port) ? port : HostProtocol.DefaultHostPort;
                    loaded.RemoteOnlyMode = SimpleJson.GetBool(obj, "remoteOnlyMode", false);
                    loaded.RemoteOnlyPreviousBindAddress = SimpleJson.GetString(obj, "remoteOnlyPreviousBindAddress", "").Trim();
                    if (obj.ContainsKey("gamepadDriver"))
                    {
                        string parsedDriver;
                        loaded.GamepadDriver = DataMigration.TryParseGamepadDriver(SimpleJson.GetString(obj, "gamepadDriver", ""), out parsedDriver)
                            ? parsedDriver
                            : "vigembus";
                        hasGamepadDriver = true;
                    }
                    if (obj.ContainsKey("gamepad"))
                    {
                        string parsedGamepad;
                        loaded.Gamepad = DataMigration.TryParseGamepadMode(SimpleJson.GetString(obj, "gamepad", ""), out parsedGamepad)
                            ? parsedGamepad
                            : "auto";
                        hasGamepadMode = true;
                    }
                }
            }
            catch (Exception error)
            {
                serviceLog.Append("failed to load service-config.json: " + error.Message);
            }
            string confPath = Path.Combine(HostConfigDirectory, "sunshine.conf");
            if (!hasGamepadDriver)
            {
                loaded.GamepadDriver = LoadGamepadDriverFromSunshineConf(confPath);
            }
            if (!hasGamepadMode)
            {
                loaded.Gamepad = LoadGamepadFromSunshineConf(confPath);
            }
            lock (stateLock) { policy = loaded; }
            EnsureSunshineConfMatchesPolicy(loaded);
            EnsureAppsJsonHasEnvObject();
        }

        private void SaveServicePolicy(ServicePolicy next)
        {
            var dict = next.ToDictionary();
            dict["schemaVersion"] = 1;
            dict["ownerSid"] = owner.Value;
            ProtectedDataPath.WriteFileAtomic(ServiceConfigPath, Encoding.UTF8.GetBytes(SimpleJson.Serialize(dict) + "\n"));
            lock (stateLock) { policy = next.Clone(); }
        }

        private void EnsureSunshineConfMatchesPolicy(ServicePolicy active)
        {
            string confPath = Path.Combine(HostConfigDirectory, "sunshine.conf");
            string existing = "";
            try
            {
                long len;
                if (ProtectedDataPath.IsSafeLeafFile(confPath, out len) && len > 0 && len <= 1024 * 1024)
                    existing = Encoding.UTF8.GetString(ProtectedDataPath.ReadFileNoFollowBounded(confPath, 1024 * 1024));
            }
            catch (IOException) { }
            string sanitized = DataMigration.SanitizeSunshineConf(
                existing,
                active.HostPort,
                active.RemoteOnlyMode,
                active.RemoteOnlyPreviousBindAddress,
                true,
                DataMigration.NormalizeGamepadDriver(active.GamepadDriver),
                DataMigration.NormalizeGamepadMode(active.Gamepad));
            if (!String.Equals(existing, sanitized, StringComparison.Ordinal))
            {
                ProtectedDataPath.EnsureDirectory(HostConfigDirectory, null);
                ProtectedDataPath.WriteFileAtomic(confPath, Encoding.UTF8.GetBytes(sanitized));
            }
        }

        private void EnsureAppsJsonHasEnvObject()
        {
            string appsPath = Path.Combine(HostConfigDirectory, "apps.json");
            DataMigration.EnsureAppsJsonEnvObject(appsPath, serviceLog.Append);
        }

        private ServicePolicy GetPolicySnapshot()
        {
            lock (stateLock) { return policy.Clone(); }
        }

        private static bool EnsureEasyTierCredentials(OverlayConfig cfg)
        {
            if (cfg == null) return false;
            bool needName = String.IsNullOrEmpty(cfg.NetworkName);
            bool needSecret = String.IsNullOrEmpty(cfg.NetworkSecret);
            if (!needName && !needSecret) return false;
            var nameBytes = new byte[8];
            var secretBytes = new byte[16];
            using (var rng = System.Security.Cryptography.RandomNumberGenerator.Create())
            {
                if (needName) rng.GetBytes(nameBytes);
                if (needSecret) rng.GetBytes(secretBytes);
            }
            if (needName)
                cfg.NetworkName = "sl-" + BitConverter.ToString(nameBytes).Replace("-", "").ToLowerInvariant();
            if (needSecret)
                cfg.NetworkSecret = BitConverter.ToString(secretBytes).Replace("-", "").ToLowerInvariant();
            return true;
        }

        private void ApplyDesiredStates()
        {
            if (stop.WaitOne(0)) return;
            ServicePolicy p = GetPolicySnapshot();
            bool attached = clientAttached;
            bool shouldRunHost = !hostManuallyStopped && ServiceConfigPolicy.ShouldRunHost(p, attached);
            if (!stop.WaitOne(0))
            {
                sleepGuard.SetActive(
                    shouldRunHost && p.PreventSleep,
                    "SideLantern is keeping this computer awake for remote access");
            }
            tsnet.UpdateDesired(
                ServiceConfigPolicy.ShouldRunOverlay("tailscale", p, tsnet.GetConfig(), attached),
                p.AllowRemoteControl,
                p.HostPort,
                p.RemoteOnlyMode);
            easytier.UpdateDesired(
                ServiceConfigPolicy.ShouldRunOverlay("easytier", p, easytier.GetConfig(), attached),
                p.AllowRemoteControl,
                p.HostPort,
                p.RemoteOnlyMode);
            hostWake.Set();
        }

        private void HostSupervisorLoop()
        {
            int crashAttempts = 0;
            while (!stop.WaitOne(0))
            {
                MaybeCheckVddHealth();
                ServicePolicy p = GetPolicySnapshot();
                if (hostManuallyStopped || !ServiceConfigPolicy.ShouldRunHost(p, clientAttached))
                {
                    SetHostState("stopped", "", 0);
                    hostWake.WaitOne(2000);
                    crashAttempts = 0;
                    continue;
                }

                uint consoleSessionId = Native.WTSGetActiveConsoleSessionId();
                if (consoleSessionId == Native.InvalidSessionId)
                {
                    SetHostState("waiting_for_session", "", 0);
                    hostWake.WaitOne(2000);
                    continue;
                }

                hostForceRestart = false;
                uint exitCode = InvalidEngineExit;
                bool normalStop = false;
                bool launched = false;
                long uptimeMs = 0;
                string launchError = "";
                try
                {
                    RunSunshineOnce(consoleSessionId, p, out exitCode, out normalStop, out launched, out uptimeMs);
                }
                catch (Exception error)
                {
                    launchError = error.Message ?? error.GetType().Name;
                    if (!String.Equals(lastLaunchError, launchError, StringComparison.Ordinal))
                    {
                        serviceLog.Append("engine launch error: " + launchError);
                        lastLaunchError = launchError;
                    }
                    SetHostState("error", launchError, 0);
                }

                if (stop.WaitOne(0)) break;
                if (normalStop || hostForceRestart || HostRestartPolicy.ShouldResetCrashAttempts(uptimeMs))
                {
                    crashAttempts = 0;
                    if (normalStop || hostForceRestart)
                        continue;
                }
                if (launched && exitCode == 0)
                {
                    crashAttempts = 0;
                    hostWake.WaitOne(1000);
                    continue;
                }
                if (crashAttempts >= HostRestartDelaysMs.Length)
                {
                    SetHostState("error", HostRestartPolicy.FormatFailureMessage(launched, exitCode, launchError, true), 0);
                    hostWake.WaitOne(10000);
                    crashAttempts = 0;
                    continue;
                }
                int delay = HostRestartDelaysMs[crashAttempts];
                crashAttempts++;
                if (launched)
                    serviceLog.Append("engine exited (" + exitCode.ToString(CultureInfo.InvariantCulture) + "); retrying in " + delay.ToString(CultureInfo.InvariantCulture) + "ms");
                SetHostState("error", HostRestartPolicy.FormatFailureMessage(launched, exitCode, launchError, false), 0);
                hostWake.WaitOne(delay);
            }
            SetHostState("stopped", "", 0);
        }

        private void RunSunshineOnce(uint consoleSessionId, ServicePolicy p, out uint exitCode, out bool normalStop, out bool launched, out long uptimeMs)
        {
            exitCode = InvalidEngineExit;
            normalStop = false;
            launched = false;
            uptimeMs = 0;
            lock (engineSeqLock) { engineStarting = true; }
            try
            {
                ProtectedInstallPath.Verify(InstallDirectory);
                bool aclRepaired;
                string aclDetail;
                ProtectedDataPath.VerifyOrRepairTree(DataDirectory, owner, delegate()
                {
                    DataMigration.SanitizeExistingHostConfig(
                        HostConfigDirectory,
                        true,
                        p.HostPort,
                        p.RemoteOnlyMode,
                        p.RemoteOnlyPreviousBindAddress,
                        p.GamepadDriver,
                        p.Gamepad,
                        serviceLog.Append);
                }, out aclRepaired, out aclDetail);
                if (aclRepaired)
                {
                    credsInvalidatedByAclRepair = true;
                    serviceLog.Append("warning: auto-repaired unexpected non-admin write ACE on protected data directory (" + aclDetail + "); host config re-sanitized");
                }
                EnsureSunshineConfMatchesPolicy(p);
                EnsureAppsJsonHasEnvObject();
                SyncFirewallRules(p.HostPort);

                var environment = new SortedDictionary<string, string>(StringComparer.OrdinalIgnoreCase);
                foreach (DictionaryEntry entry in Environment.GetEnvironmentVariables())
                {
                    string k = entry.Key as string;
                    string v = entry.Value as string;
                    if (!String.IsNullOrEmpty(k) && v != null)
                        environment[k] = v;
                }
                // Explicit fork config directory under protected ProgramData; remove ProgramData env
                // so Sunshine continues to skip NVIDIA profile mutations (nvprefs invariant).
                environment["SIDELANTERN_ENGINE_CONFIG_DIR"] = HostConfigDirectory;
                environment.Remove("ProgramData");
                environment.Remove("ELECTRON_RUN_AS_NODE");

                string[] args = {
                    "port=" + p.HostPort.ToString(CultureInfo.InvariantCulture),
                    "origin_web_ui_allowed=pc",
                    "system_tray=disabled",
                    "upnp=disabled",
                    "credentials_file=sl-management.json",
                    "file_state=sunshine_state.json",
                    "file_apps=apps.json",
                    "pkey=credentials/cakey.pem",
                    "cert=credentials/cacert.pem",
                    "log_path=sunshine.log",
                    "install_steam_audio_drivers=disabled",
                    "nvenc_opengl_vulkan_on_dxgi=disabled"
                };

                using (var engineToken = Native.DuplicateProcessTokenForSession(consoleSessionId))
                using (var job = Native.CreateKillOnCloseJob())
                using (var engine = Native.Launch(engineToken, EngineBinary, args, environment, Native.Suspended | Native.NoWindow))
                {
                    if (!Native.AssignProcessToJobObject(job, engine.Process))
                    {
                        int err = Marshal.GetLastWin32Error();
                        Native.TerminateProcess(engine.Process, InvalidEngineExit);
                        throw new Win32Exception(err);
                    }
                    if (Native.ResumeThread(engine.Thread) == UInt32.MaxValue)
                        Native.ThrowLastError();

                    launched = true;
                    exitCode = 0;
                    lastLaunchError = "";
                    Stopwatch uptime = Stopwatch.StartNew();
                    activeEngineSessionId = consoleSessionId;
                    lock (engineSeqLock)
                    {
                        engineStarting = false;
                        engineRunning = true;
                    }
                    SetHostState("running", "", consoleSessionId);
                    serviceLog.Append("sunshine started session=" + consoleSessionId.ToString(CultureInfo.InvariantCulture) +
                        " port=" + p.HostPort.ToString(CultureInfo.InvariantCulture));

                    while (!stop.WaitOne(0))
                    {
                        if (!Alive(engine.Process))
                        {
                            Native.GetExitCodeProcess(engine.Process, out exitCode);
                            break;
                        }
                        if (hostManuallyStopped || !ServiceConfigPolicy.ShouldRunHost(GetPolicySnapshot(), clientAttached) || hostForceRestart)
                        {
                            normalStop = true;
                            break;
                        }
                        if (consoleChanged.WaitOne(0))
                        {
                            uint latestConsole = Native.WTSGetActiveConsoleSessionId();
                            if (latestConsole != Native.InvalidSessionId && latestConsole != consoleSessionId)
                            {
                                normalStop = true;
                                break;
                            }
                        }
                        MaybeCheckVddHealth();
                        hostWake.WaitOne(500);
                    }

                    if (Alive(engine.Process))
                    {
                        RequestGracefulStop(engine, engineToken, environment);
                    }
                    uptime.Stop();
                    uptimeMs = uptime.ElapsedMilliseconds;
                    serviceLog.Append("sunshine stopped (exit=" + exitCode.ToString(CultureInfo.InvariantCulture) + ", normal=" + (normalStop ? "true" : "false") + ")");
                }
            }
            finally
            {
                activeEngineSessionId = 0;
                lock (engineSeqLock)
                {
                    engineStarting = false;
                    engineRunning = false;
                    engineExitSeq++;
                    Monitor.PulseAll(engineSeqLock);
                }
            }
        }

        private void SetHostState(string phase, string error, uint sessionId)
        {
            hostPhase = phase;
            hostError = error ?? "";
            PushEvent("host.state", BuildHostSnapshot(sessionId));
        }

        private Dictionary<string, object> BuildHostSnapshot(uint sessionId)
        {
            ServicePolicy p = GetPolicySnapshot();
            var dict = new Dictionary<string, object>(StringComparer.Ordinal);
            dict["phase"] = hostPhase;
            dict["port"] = p.HostPort;
            dict["sessionId"] = (int)sessionId;
            dict["error"] = hostError ?? "";
            dict["running"] = hostPhase == "running";
            return dict;
        }

        private Dictionary<string, object> BuildFullSnapshot()
        {
            var snap = new Dictionary<string, object>(StringComparer.Ordinal);
            snap["host"] = BuildHostSnapshot(activeEngineSessionId);
            snap["policy"] = GetPolicySnapshot().ToDictionary();
            snap["tailscale"] = tsnet.BuildSnapshot();
            snap["easytier"] = easytier.BuildSnapshot();
            VddHealth.Status vdd = VddHealth.Query();
            UpdateVddStateCache(vdd, false);
            snap["vddState"] = vdd.State;
            snap["vddProblemCode"] = (int)vdd.ProblemCode;
            return snap;
        }

        private void ControlPipeLoop()
        {
            while (!stop.WaitOne(0))
            {
                try
                {
                    using (var pipe = Native.CreateControlPipe(owner, HostProtocol.ControlPipeName))
                    {
                        var pending = pipe.BeginWaitForConnection(null, null);
                        using (var connected = pending.AsyncWaitHandle)
                        {
                            while (!stop.WaitOne(0))
                            {
                                if (connected.WaitOne(250)) break;
                            }
                            if (stop.WaitOne(0)) return;
                            pipe.EndWaitForConnection(pending);
                        }
                        HandleClientConnection(pipe);
                    }
                }
                catch (Exception error)
                {
                    if (!stop.WaitOne(0))
                    {
                        serviceLog.Append("control pipe error: " + error.Message);
                        stop.WaitOne(500);
                    }
                }
            }
        }

        private static string FormatClientAttached(uint sessionId, uint pid)
        {
            return "desktop client attached (session=" +
                sessionId.ToString(CultureInfo.InvariantCulture) +
                ", pid=" +
                pid.ToString(CultureInfo.InvariantCulture) +
                ")";
        }

        private static string FormatClientDetached(uint pid, bool waitedTimeout, bool hasExitCode, uint exitCode)
        {
            string pidText = pid.ToString(CultureInfo.InvariantCulture);
            if (waitedTimeout)
                return "desktop client detached (pid=" + pidText + ", alive=true)";
            if (!hasExitCode)
                return "desktop client detached (pid=" + pidText + ", exit=unknown)";
            return "desktop client detached (pid=" + pidText +
                ", alive=false, exit=0x" +
                exitCode.ToString("X8", CultureInfo.InvariantCulture) +
                " (" +
                unchecked((int)exitCode).ToString(CultureInfo.InvariantCulture) +
                "))";
        }

        private void HandleClientConnection(NamedPipeServerStream pipe)
        {
            uint processId, actualSession;
            if (!Native.GetNamedPipeClientProcessId(pipe.SafePipeHandle, out processId)) Native.ThrowLastError();
            if (!Native.GetNamedPipeClientSessionId(pipe.SafePipeHandle, out actualSession)) Native.ThrowLastError();
            if (actualSession == 0)
            {
                serviceLog.Append("rejected connection from session 0");
                return;
            }
            using (var desktop = Native.OpenProcess(Native.Synchronize | Native.QueryProcess, false, processId))
            {
                if (desktop.IsInvalid) Native.ThrowLastError();
                if (!String.Equals(DesktopBinary, Native.ImagePath(desktop), StringComparison.OrdinalIgnoreCase))
                {
                    serviceLog.Append("rejected connection from unexpected executable path");
                    return;
                }
                SafeFileHandle desktopToken;
                if (!Native.OpenProcessToken(desktop, Native.TokenQuery, out desktopToken)) Native.ThrowLastError();
                using (desktopToken)
                {
                    if (!owner.Equals(Native.User(desktopToken)))
                    {
                        serviceLog.Append("rejected connection from unexpected user SID");
                        return;
                    }
                }

                lock (pipeWriteLock) { activePipe = pipe; }
                readRemainder.Clear();
                clientAttached = true;
                serviceLog.Append(FormatClientAttached(actualSession, processId));
                ApplyDesiredStates();
                PushEvent("snapshot", BuildFullSnapshot());

                try
                {
                    while (!stop.WaitOne(0) && Alive(desktop))
                    {
                        string line = ReadJsonLine(pipe, desktop);
                        if (line == null) break;
                        HandleRpcLine(line);
                    }
                }
                catch (IOException) { }
                finally
                {
                    lock (pipeWriteLock) { activePipe = null; }
                    clientAttached = false;
                    // Tear down ephemeral outbound client forwarders & wipe riKeyHex on disconnect,
                    // while keeping host Sunshine and overlay tunnels online when preLoginEnabled is true.
                    tsnet.ClearOutboundTarget();
                    easytier.ClearOutboundTarget();
                    ApplyDesiredStates();
                    bool waitedTimeout = false;
                    bool hasExitCode = false;
                    uint exitCode = 0;
                    if (!desktop.IsInvalid && !desktop.IsClosed)
                    {
                        // Wait briefly so a client closing its pipe during teardown yields its exit code.
                        // Use WAIT_TIMEOUT (Native.Running) rather than exit code 259 to avoid misreporting
                        // a genuine exit code of 259 as still alive.
                        uint waitResult = Native.WaitForSingleObject(desktop, 150);
                        if (waitResult == Native.Running)
                            waitedTimeout = true;
                        else
                            hasExitCode = Native.GetExitCodeProcess(desktop, out exitCode);
                    }
                    serviceLog.Append(FormatClientDetached(processId, waitedTimeout, hasExitCode, exitCode));
                }
            }
        }

        private void HandleRpcLine(string line)
        {
            Dictionary<string, object> req;
            try { req = SimpleJson.ParseObject(line); }
            catch (FormatException)
            {
                WritePipeLine(HostProtocol.BuildResponse("", false, null, "BAD_JSON", "Malformed JSON request."));
                return;
            }
            string id = SimpleJson.GetString(req, "id", "");
            string method = SimpleJson.GetString(req, "method", "");
            IDictionary<string, object> p = SimpleJson.GetObject(req, "params") ?? new Dictionary<string, object>(StringComparer.Ordinal);
            try
            {
                object result = DispatchRpc(method, p);
                WritePipeLine(HostProtocol.BuildResponse(id, true, result, null, null));
            }
            catch (ArgumentException error)
            {
                WritePipeLine(HostProtocol.BuildResponse(id, false, null, "INVALID_ARGUMENT", error.Message));
            }
            catch (Exception error)
            {
                serviceLog.Append("rpc " + method + " failed: " + error.Message);
                WritePipeLine(HostProtocol.BuildResponse(id, false, null, "FAILED", error.Message));
            }
        }

        private object DispatchRpc(string method, IDictionary<string, object> p)
        {
            if (method == "attach")
                return BuildFullSnapshot();

            if (method == "host.set_policy")
            {
                ServicePolicy next = GetPolicySnapshot();
                bool boolVal;
                int intVal;
                bool needHostRestart = false;
                if (SimpleJson.HasBool(p, "allowRemoteControl", out boolVal))
                {
                    next.AllowRemoteControl = boolVal;
                    if (boolVal) hostManuallyStopped = false;
                }
                if (SimpleJson.HasBool(p, "preLoginEnabled", out boolVal))
                    next.PreLoginEnabled = boolVal;
                if (SimpleJson.HasBool(p, "preventSleep", out boolVal))
                    next.PreventSleep = boolVal;
                if (SimpleJson.HasInt(p, "hostPort", out intVal))
                {
                    if (!HostProtocol.IsValidHostPort(intVal))
                        throw new ArgumentException("Invalid hostPort.");
                    if (next.HostPort != intVal) needHostRestart = true;
                    next.HostPort = intVal;
                }
                if (SimpleJson.HasBool(p, "remoteOnlyMode", out boolVal))
                {
                    if (next.RemoteOnlyMode != boolVal) needHostRestart = true;
                    next.RemoteOnlyMode = boolVal;
                }
                if (p.ContainsKey("remoteOnlyPreviousBindAddress"))
                {
                    string prevBind = SimpleJson.GetString(p, "remoteOnlyPreviousBindAddress", "").Trim();
                    next.RemoteOnlyPreviousBindAddress = (prevBind.Length == 0 || DataMigration.IsValidStrictIpAddress(prevBind)) ? prevBind : "";
                }
                if (p.ContainsKey("gamepadDriver"))
                {
                    string rawDriver = SimpleJson.GetString(p, "gamepadDriver", "");
                    string normalizedDriver;
                    if (!DataMigration.TryParseGamepadDriver(rawDriver, out normalizedDriver))
                        throw new ArgumentException("Invalid gamepadDriver.");
                    if (!String.Equals(next.GamepadDriver, normalizedDriver, StringComparison.OrdinalIgnoreCase))
                        needHostRestart = true;
                    next.GamepadDriver = normalizedDriver;
                }
                if (p.ContainsKey("gamepad"))
                {
                    string rawGamepad = SimpleJson.GetString(p, "gamepad", "");
                    string normalizedGamepad;
                    if (!DataMigration.TryParseGamepadMode(rawGamepad, out normalizedGamepad))
                        throw new ArgumentException("Invalid gamepad.");
                    if (!String.Equals(next.Gamepad, normalizedGamepad, StringComparison.OrdinalIgnoreCase))
                        needHostRestart = true;
                    next.Gamepad = normalizedGamepad;
                }
                bool deferRestart = false;
                SimpleJson.HasBool(p, "deferRestart", out deferRestart);
                SaveServicePolicy(next);
                EnsureSunshineConfMatchesPolicy(next);
                if (needHostRestart && !deferRestart) hostForceRestart = true;
                ApplyDesiredStates();
                PushEvent("policy", next.ToDictionary());
                return next.ToDictionary();
            }

            if (method == "host.get_cert")
            {
                string certPath = Path.Combine(HostConfigDirectory, "credentials", "cacert.pem");
                long certLen;
                if (!ProtectedDataPath.IsSafeLeafFile(certPath, out certLen) || certLen <= 0 || certLen > 1024 * 1024)
                    throw new ArgumentException("Host certificate is not available.");
                byte[] certBytes = ProtectedDataPath.ReadFileNoFollowBounded(certPath, 1024 * 1024);
                var result = new Dictionary<string, object>(StringComparer.Ordinal);
                result["certPem"] = Encoding.UTF8.GetString(certBytes);
                return result;
            }

            if (method == "host.set_management_creds")
            {
                string username = SimpleJson.GetString(p, "username", "");
                string salt = SimpleJson.GetString(p, "salt", "");
                string hash = SimpleJson.GetString(p, "passwordHash", "");
                if (!HostProtocol.IsValidUsername(username) || !HostProtocol.IsValidHex(salt, 32) || !HostProtocol.IsValidHex(hash, 64))
                    throw new ArgumentException("Invalid management credentials format.");
                var creds = new Dictionary<string, object>(StringComparer.Ordinal);
                creds["username"] = username;
                creds["salt"] = salt;
                creds["password"] = hash.ToUpperInvariant();
                string credsPath = Path.Combine(HostConfigDirectory, "sl-management.json");
                bool credsExisted = File.Exists(credsPath);
                bool wasLocked = credsExisted && DataMigration.IsLockedManagementCredsFile(credsPath);
                ProtectedDataPath.EnsureDirectory(HostConfigDirectory, null);
                ProtectedDataPath.WriteFileAtomic(
                    credsPath,
                    Encoding.UTF8.GetBytes(SimpleJson.Serialize(creds) + "\n"));
                bool needsReload = credsInvalidatedByAclRepair || !credsExisted || wasLocked;
                credsInvalidatedByAclRepair = false;
                if (needsReload)
                {
                    bool engineActive;
                    lock (engineSeqLock) { engineActive = engineRunning || engineStarting; }
                    if (engineActive)
                    {
                        hostForceRestart = true;
                        ApplyDesiredStates();
                    }
                }
                return true;
            }

            if (method == "host.start")
            {
                hostManuallyStopped = false;
                ApplyDesiredStates();
                return BuildHostSnapshot(activeEngineSessionId);
            }

            if (method == "host.stop")
            {
                // Transient stop only: allowRemoteControl policy is persisted solely via host.set_policy.
                hostManuallyStopped = true;
                ApplyDesiredStates();
                return BuildHostSnapshot(activeEngineSessionId);
            }

            if (method == "host.restart")
            {
                bool shouldWait;
                long targetSeq;
                lock (engineSeqLock)
                {
                    shouldWait = engineRunning || engineStarting;
                    targetSeq = engineExitSeq;
                }
                hostManuallyStopped = false;
                hostForceRestart = true;
                ApplyDesiredStates();
                if (shouldWait)
                {
                    int remainingMs = 9000;
                    int startedTick = Environment.TickCount;
                    bool exited = false;
                    lock (engineSeqLock)
                    {
                        while (engineExitSeq == targetSeq && !stop.WaitOne(0) && remainingMs > 0)
                        {
                            Monitor.Wait(engineSeqLock, remainingMs);
                            int elapsed = unchecked(Environment.TickCount - startedTick);
                            remainingMs = 9000 - elapsed;
                        }
                        exited = (engineExitSeq != targetSeq);
                    }
                    if (!exited)
                        throw new System.TimeoutException("Timed out waiting for the previous streaming engine instance to exit.");
                }
                return BuildHostSnapshot(activeEngineSessionId);
            }

            if (method == "overlay.set_enabled")
            {
                string provider = SimpleJson.GetString(p, "provider", "");
                OverlaySupervisor sup = ResolveOverlay(provider);
                bool enabled;
                if (!SimpleJson.HasBool(p, "enabled", out enabled))
                    throw new ArgumentException("Missing enabled boolean.");
                OverlayConfig cfg = sup.GetConfig();
                cfg.Enabled = enabled;
                if (provider == "easytier" && enabled)
                    EnsureEasyTierCredentials(cfg);
                sup.SaveConfig(cfg);
                ApplyDesiredStates();
                return sup.BuildSnapshot();
            }

            if (method == "overlay.set_listen_port")
            {
                OverlaySupervisor sup = ResolveOverlay(SimpleJson.GetString(p, "provider", ""));
                int listenPort;
                if (!SimpleJson.HasInt(p, "listenPort", out listenPort) || !HostProtocol.IsValidListenPort(listenPort))
                    throw new ArgumentException("Invalid listenPort.");
                OverlayConfig cfg = sup.GetConfig();
                cfg.ListenPort = listenPort;
                sup.SaveConfig(cfg);
                sup.RestartIfDesired();
                return sup.BuildSnapshot();
            }

            if (method == "overlay.login")
            {
                OverlaySupervisor sup = ResolveOverlay(SimpleJson.GetString(p, "provider", ""));
                var cmd = new Dictionary<string, object>(StringComparer.Ordinal);
                cmd["type"] = "login";
                return sup.SendCommand(cmd);
            }

            if (method == "overlay.logout")
            {
                OverlaySupervisor sup = ResolveOverlay(SimpleJson.GetString(p, "provider", ""));
                var cmd = new Dictionary<string, object>(StringComparer.Ordinal);
                cmd["type"] = "logout";
                return sup.SendCommand(cmd);
            }

            if (method == "easytier.set_config")
            {
                OverlayConfig cfg = easytier.GetConfig();
                if (p.ContainsKey("networkName"))
                {
                    string nn = SimpleJson.GetString(p, "networkName", "").Trim();
                    if (nn.Length > 0 && !HostProtocol.IsValidNetworkField(nn, 64))
                        throw new ArgumentException("Invalid networkName.");
                    cfg.NetworkName = nn;
                }
                if (p.ContainsKey("networkSecret"))
                {
                    string ns = SimpleJson.GetString(p, "networkSecret", "").Trim();
                    if (ns.Length > 0 && !HostProtocol.IsValidNetworkField(ns, 128))
                        throw new ArgumentException("Invalid networkSecret.");
                    cfg.NetworkSecret = ns;
                }
                if (p.ContainsKey("customPeers"))
                {
                    List<string> rawPeers = SimpleJson.GetStringList(p, "customPeers");
                    var validated = new List<string>();
                    for (int i = 0; i < rawPeers.Count; i++)
                    {
                        if (!HostProtocol.IsValidPeerUrl(rawPeers[i]))
                            throw new ArgumentException("Invalid peer URL.");
                        string trimmed = rawPeers[i].Trim();
                        if (!validated.Contains(trimmed)) validated.Add(trimmed);
                    }
                    cfg.CustomPeers = validated;
                }
                int lp;
                if (SimpleJson.HasInt(p, "listenPort", out lp))
                {
                    if (!HostProtocol.IsValidListenPort(lp))
                        throw new ArgumentException("Invalid listenPort.");
                    cfg.ListenPort = lp;
                }
                bool wasEnabled = easytier.GetConfig().Enabled;
                bool en;
                if (SimpleJson.HasBool(p, "enabled", out en))
                    cfg.Enabled = en;
                if (cfg.Enabled)
                    EnsureEasyTierCredentials(cfg);
                easytier.SaveConfig(cfg);
                if (cfg.Enabled && wasEnabled)
                    easytier.RestartIfDesired();
                ApplyDesiredStates();
                return easytier.BuildSnapshot();
            }

            if (method == "easytier.get_invite")
            {
                OverlayConfig cfg = easytier.GetConfig();
                string token = HostProtocol.EncodeEasyTierInvite(cfg.NetworkName, cfg.NetworkSecret, cfg.CustomPeers);
                var result = new Dictionary<string, object>(StringComparer.Ordinal);
                result["token"] = token;
                return result;
            }

            if (method == "easytier.regenerate")
            {
                OverlayConfig cfg = easytier.GetConfig();
                var nameBytes = new byte[8];
                var secretBytes = new byte[16];
                using (var rng = System.Security.Cryptography.RandomNumberGenerator.Create())
                {
                    rng.GetBytes(nameBytes);
                    rng.GetBytes(secretBytes);
                }
                cfg.NetworkName = "sl-" + BitConverter.ToString(nameBytes).Replace("-", "").ToLowerInvariant();
                cfg.NetworkSecret = BitConverter.ToString(secretBytes).Replace("-", "").ToLowerInvariant();
                easytier.SaveConfig(cfg);
                easytier.RestartIfDesired();
                return easytier.BuildSnapshot();
            }

            if (method == "overlay.refresh_peers" || method == "overlay.clear_target")
            {
                OverlaySupervisor sup = ResolveOverlay(SimpleJson.GetString(p, "provider", ""));
                var cmd = new Dictionary<string, object>(StringComparer.Ordinal);
                cmd["type"] = method == "overlay.refresh_peers" ? "refresh_peers" : "clear_target";
                return sup.SendCommand(cmd);
            }

            if (method == "overlay.probe_host")
            {
                OverlaySupervisor sup = ResolveOverlay(SimpleJson.GetString(p, "provider", ""));
                string targetIp = SimpleJson.GetString(p, "targetIp", "");
                int basePort = SimpleJson.GetInt(p, "basePort", HostProtocol.DefaultHostPort);
                if (!HostProtocol.IsValidIpAddress(targetIp) || !HostProtocol.IsValidHostPort(basePort))
                    throw new ArgumentException("Invalid probe target.");
                int timeoutMs = Math.Max(100, Math.Min(SimpleJson.GetInt(p, "timeoutMs", 2000), 10000));
                var cmd = new Dictionary<string, object>(StringComparer.Ordinal);
                cmd["type"] = "probe_host";
                cmd["targetIp"] = targetIp.Trim();
                cmd["basePort"] = basePort;
                cmd["timeoutMs"] = timeoutMs;
                cmd["requestId"] = SimpleJson.GetString(p, "requestId", "");
                return sup.SendCommand(cmd);
            }

            if (method == "overlay.warmup")
            {
                OverlaySupervisor sup = ResolveOverlay(SimpleJson.GetString(p, "provider", ""));
                List<string> ips = SimpleJson.GetStringList(p, "targetIps");
                var safeIps = new List<string>();
                for (int i = 0; i < ips.Count; i++)
                {
                    if (HostProtocol.IsValidIpAddress(ips[i]))
                        safeIps.Add(ips[i].Trim());
                }
                var cmd = new Dictionary<string, object>(StringComparer.Ordinal);
                cmd["type"] = "warmup";
                cmd["targetIps"] = safeIps;
                return sup.SendCommand(cmd);
            }

            if (method == "overlay.wait_direct")
            {
                OverlaySupervisor sup = ResolveOverlay(SimpleJson.GetString(p, "provider", ""));
                string targetIp = SimpleJson.GetString(p, "targetIp", "");
                if (!HostProtocol.IsValidIpAddress(targetIp))
                    throw new ArgumentException("Invalid targetIp.");
                int timeoutMs = Math.Max(100, Math.Min(SimpleJson.GetInt(p, "timeoutMs", 1500), 3000));
                var cmd = new Dictionary<string, object>(StringComparer.Ordinal);
                cmd["type"] = "wait_direct";
                cmd["targetIp"] = targetIp.Trim();
                cmd["timeoutMs"] = timeoutMs;
                cmd["requestId"] = SimpleJson.GetString(p, "requestId", "");
                return sup.SendCommand(cmd);
            }

            if (method == "overlay.select_target")
            {
                OverlaySupervisor sup = ResolveOverlay(SimpleJson.GetString(p, "provider", ""));
                string targetIp = SimpleJson.GetString(p, "targetIp", "");
                int basePort = SimpleJson.GetInt(p, "basePort", HostProtocol.DefaultHostPort);
                if (!HostProtocol.IsValidIpAddress(targetIp) || !HostProtocol.IsValidHostPort(basePort))
                    throw new ArgumentException("Invalid select_target params.");
                string riKeyHex = SimpleJson.GetString(p, "riKeyHex", "");
                if (riKeyHex.Length > 0 && !HostProtocol.IsValidHex(riKeyHex, 32))
                    throw new ArgumentException("Invalid riKeyHex.");
                var cmd = new Dictionary<string, object>(StringComparer.Ordinal);
                cmd["type"] = "select_target";
                cmd["targetIp"] = targetIp.Trim();
                cmd["basePort"] = basePort;
                if (riKeyHex.Length > 0)
                    cmd["riKeyHex"] = riKeyHex;
                cmd["requestId"] = SimpleJson.GetString(p, "requestId", "");
                return sup.SendCommand(cmd);
            }

            if (method == "overlay.set_target_rtsp_key")
            {
                OverlaySupervisor sup = ResolveOverlay(SimpleJson.GetString(p, "provider", ""));
                string keyHex = SimpleJson.GetString(p, "riKeyHex", "");
                if (keyHex.Length > 0 && !HostProtocol.IsValidHex(keyHex, 32))
                    throw new ArgumentException("Invalid riKeyHex.");
                var cmd = new Dictionary<string, object>(StringComparer.Ordinal);
                cmd["type"] = "set_target_rtsp_key";
                cmd["riKeyHex"] = keyHex;
                cmd["requestId"] = SimpleJson.GetString(p, "requestId", "");
                return sup.SendCommand(cmd);
            }

            if (method == "vdd.restart")
            {
                bool restarted;
                VddHealth.Status after = VddHealth.Restart(out restarted);
                UpdateVddStateCache(after, true);
                serviceLog.Append("vdd.restart completed (restarted=" + (restarted ? "true" : "false") +
                    ", state=" + after.State + ", problem=" + after.ProblemCode.ToString(CultureInfo.InvariantCulture) + ")");
                var result = new Dictionary<string, object>(StringComparer.Ordinal);
                result["restarted"] = restarted;
                result["vddState"] = after.State;
                result["vddProblemCode"] = (int)after.ProblemCode;
                return result;
            }

            if (method == "logs.tail")
            {
                string source = SimpleJson.GetString(p, "source", "service");
                int limit = SimpleJson.GetInt(p, "limit", 200);
                string logFile;
                if (source == "service") logFile = Path.Combine(ServiceLogsDirectory, "service.log");
                else if (source == "tsnet") logFile = Path.Combine(ServiceLogsDirectory, "tsnet.log");
                else if (source == "easytier") logFile = Path.Combine(ServiceLogsDirectory, "easytier.log");
                else if (source == "sunshine") logFile = Path.Combine(HostConfigDirectory, "sunshine.log");
                else if (source == "engine-console") logFile = Path.Combine(HostLogDirectory, "engine-console.log");
                else throw new ArgumentException("Unknown log source.");
                return BoundedLogFile.ReadTail(logFile, limit);
            }

            throw new ArgumentException("Unknown method: " + method);
        }

        private OverlaySupervisor ResolveOverlay(string provider)
        {
            if (provider == "tailscale") return tsnet;
            if (provider == "easytier") return easytier;
            throw new ArgumentException("Unknown overlay provider.");
        }

        private void PushEvent(string eventName, object data)
        {
            WritePipeLine(HostProtocol.BuildEvent(eventName, data));
        }

        private void WritePipeLine(string jsonLine)
        {
            NamedPipeServerStream pipe;
            lock (pipeWriteLock) { pipe = activePipe; }
            if (pipe == null) return;
            try
            {
                byte[] payload = Encoding.UTF8.GetBytes(jsonLine + "\n");
                lock (pipeWriteLock)
                {
                    if (activePipe != pipe) return;
                    pipe.WriteAsync(payload, 0, payload.Length).Wait(1500);
                }
            }
            catch (IOException) { }
            catch (ObjectDisposedException) { }
            catch (AggregateException) { }
        }

        private readonly List<byte> readRemainder = new List<byte>(4096);

        private string ReadJsonLine(NamedPipeServerStream pipe, SafeFileHandle desktop)
        {
            var lineBytes = new List<byte>(256);
            var chunk = new byte[4096];
            while (lineBytes.Count < HostProtocol.MaxCommandLineBytes)
            {
                int newlineIdx = readRemainder.IndexOf(10);
                if (newlineIdx >= 0)
                {
                    int take = newlineIdx;
                    if (lineBytes.Count + take > HostProtocol.MaxCommandLineBytes)
                        return null;
                    if (take > 0)
                        lineBytes.AddRange(readRemainder.GetRange(0, take));
                    readRemainder.RemoveRange(0, newlineIdx + 1);
                    return Encoding.UTF8.GetString(lineBytes.ToArray()).TrimEnd('\r');
                }
                if (readRemainder.Count > 0)
                {
                    if (lineBytes.Count + readRemainder.Count > HostProtocol.MaxCommandLineBytes)
                        return null;
                    lineBytes.AddRange(readRemainder);
                    readRemainder.Clear();
                }
                Task<int> read = pipe.ReadAsync(chunk, 0, chunk.Length);
                while (!read.IsCompleted)
                {
                    if (stop.WaitOne(90) || !Alive(desktop)) return null;
                }
                int count = read.GetAwaiter().GetResult();
                if (count == 0) return null;
                for (int i = 0; i < count; i++)
                    readRemainder.Add(chunk[i]);
            }
            return null;
        }

        private void UpdateVddStateCache(VddHealth.Status status, bool forcePush)
        {
            bool changed = false;
            lock (vddGate)
            {
                if (!String.Equals(lastVddState, status.State, StringComparison.Ordinal) ||
                    lastVddProblemCode != status.ProblemCode)
                {
                    lastVddState = status.State;
                    lastVddProblemCode = status.ProblemCode;
                    changed = true;
                }
            }
            if (changed || forcePush)
            {
                var payload = new Dictionary<string, object>(StringComparer.Ordinal);
                payload["vddState"] = status.State;
                payload["vddProblemCode"] = (int)status.ProblemCode;
                PushEvent("vdd.status", payload);
            }
        }

        private void MaybeCheckVddHealth()
        {
            DateTime now = DateTime.UtcNow;
            lock (vddGate)
            {
                if (now < nextVddCheckUtc) return;
                nextVddCheckUtc = now.AddSeconds(30);
            }
            try
            {
                VddHealth.Status status = VddHealth.Query();
                UpdateVddStateCache(status, false);
                if (!VddHealth.ShouldAutoRecover(status.ProblemCode))
                    return;

                bool allowed = false;
                lock (vddGate)
                {
                    DateTime cutoff = now.AddHours(-1);
                    for (int i = vddAutoRecoveryAttempts.Count - 1; i >= 0; i--)
                    {
                        if (vddAutoRecoveryAttempts[i] < cutoff)
                            vddAutoRecoveryAttempts.RemoveAt(i);
                    }
                    if (vddAutoRecoveryAttempts.Count < VddHealth.MaxAutoRecoveryPerHour)
                    {
                        vddAutoRecoveryAttempts.Add(now);
                        allowed = true;
                    }
                }
                if (!allowed)
                    return;

                serviceLog.Append("auto-recovering SideLanternVDD from transient problem=" +
                    status.ProblemCode.ToString(CultureInfo.InvariantCulture));
                bool restarted;
                VddHealth.Status after = VddHealth.Restart(out restarted);
                UpdateVddStateCache(after, true);
                serviceLog.Append("auto-recovery finished (restarted=" + (restarted ? "true" : "false") +
                    ", state=" + after.State + ", problem=" + after.ProblemCode.ToString(CultureInfo.InvariantCulture) + ")");
            }
            catch (Exception error)
            {
                serviceLog.Append("vdd health check failed: " + error.Message);
            }
        }

        private static void SyncFirewallRules(int port)
        {
            try
            {
                string tcpPorts = HostProtocol.FormatTcpPorts(port);
                string udpPorts = HostProtocol.FormatUdpPorts(port);
                Type policyType = Type.GetTypeFromProgID("HNetCfg.FwPolicy2", false);
                if (policyType == null) return;
                dynamic fwPolicy = Activator.CreateInstance(policyType);
                dynamic rules = fwPolicy.Rules;
                foreach (dynamic rule in (IEnumerable)rules)
                {
                    string ruleName = rule.Name as string;
                    string appName = rule.ApplicationName as string;
                    string grouping = rule.Grouping as string;
                    if (!String.Equals(appName, EngineBinary, StringComparison.OrdinalIgnoreCase) ||
                        !String.Equals(grouping, FirewallGroup, StringComparison.Ordinal))
                        continue;
                    if (String.Equals(ruleName, TcpFirewallRule, StringComparison.OrdinalIgnoreCase) &&
                        !String.Equals(rule.LocalPorts as string, tcpPorts, StringComparison.Ordinal))
                        rule.LocalPorts = tcpPorts;
                    else if (String.Equals(ruleName, UdpFirewallRule, StringComparison.OrdinalIgnoreCase) &&
                        !String.Equals(rule.LocalPorts as string, udpPorts, StringComparison.Ordinal))
                        rule.LocalPorts = udpPorts;
                }
            }
            catch (Exception) { }
        }

        private static void RequestGracefulStop(Native.Child engine, SafeFileHandle token,
            SortedDictionary<string, string> environment)
        {
            try
            {
                using (var helper = Native.Launch(token, ServiceBinary,
                    new[] { "--stop-engine", engine.Id.ToString(CultureInfo.InvariantCulture) },
                    environment, Native.NoWindow))
                {
                    if (Native.WaitForSingleObject(helper.Process, 1300) != 0)
                        Native.TerminateProcess(helper.Process, InvalidEngineExit);
                    uint result;
                    if (Native.GetExitCodeProcess(helper.Process, out result) && result == 0)
                        Native.WaitForSingleObject(engine.Process, 7000);
                }
            }
            catch (Win32Exception) { }
        }

        private static bool Alive(SafeFileHandle process)
        {
            return Native.WaitForSingleObject(process, 0) == Native.Running;
        }

        private delegate bool WindowCallback(IntPtr window, IntPtr unused);
        [DllImport("user32.dll")]
        private static extern bool EnumWindows(WindowCallback callback, IntPtr unused);
        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetClassName(IntPtr window, StringBuilder name, int capacity);
        [DllImport("user32.dll")]
        private static extern bool PostMessage(IntPtr window, uint command, IntPtr wParam, IntPtr lParam);

        private static int SignalEngine(uint target)
        {
            using (var process = Native.OpenProcess(Native.QueryProcess | Native.Synchronize, false, target))
            {
                if (process.IsInvalid || !Alive(process)) return 3;
                if (!String.Equals(Native.ImagePath(process), EngineBinary, StringComparison.OrdinalIgnoreCase)) return 5;
                bool posted = false;
                EnumWindows(delegate(IntPtr window, IntPtr unused)
                {
                    uint processId;
                    if (GetWindowThreadProcessId(window, out processId) == 0 || processId != target) return true;
                    var name = new StringBuilder(128);
                    if (GetClassName(window, name, name.Capacity) == 0 || name.ToString() != "SunshineSessionMonitorClass")
                        return true;
                    posted = PostMessage(window, 0x0016, new IntPtr(1), IntPtr.Zero);
                    return false;
                }, IntPtr.Zero);
                return posted ? 0 : 3;
            }
        }
    }

    internal static class VddHealth
    {
        internal const uint DnHasProblem = 0x00000400;
        internal const uint CrNoSuchDevnode = 13;
        internal const uint CmProbFailedStart = 10;
        internal const uint CmProbDisabled = 22;
        internal const uint CmProbFailedPostStart = 43;
        internal const uint CmDisableUiNotOk = 0x00000002;
        internal const uint HardwareIdsProperty = 2;
        internal const int MaxAutoRecoveryPerHour = 2;

        private static readonly IntPtr InvalidHandle = new IntPtr(-1);
        private static readonly Guid DisplayClassGuid = new Guid("4d36e968-e325-11ce-bfc1-08002be10318");
        private static readonly string[] TargetHardwareIds = new[] { @"Root\SideLantern\VDD", "SideLanternVDD" };

        internal struct Status
        {
            internal string State;
            internal uint ProblemCode;
            internal bool Found;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct DeviceInfo
        {
            public uint Size;
            public Guid ClassId;
            public uint Node;
            public IntPtr Reserved;
        }

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr SetupDiGetClassDevs(ref Guid classId, string enumerator, IntPtr parent, uint flags);

        [DllImport("setupapi.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiEnumDeviceInfo(IntPtr set, uint index, ref DeviceInfo info);

        [DllImport("setupapi.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);

        [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)]
        private static extern uint CM_Get_DevNode_Registry_Property(uint node, uint property,
            out uint propertyType, [Out] byte[] buffer, ref uint length, uint flags);

        [DllImport("cfgmgr32.dll")]
        private static extern uint CM_Get_DevNode_Status(out uint status, out uint problemNumber, uint devInst, uint flags);

        [DllImport("cfgmgr32.dll")]
        private static extern uint CM_Disable_DevNode(uint devInst, uint flags);

        [DllImport("cfgmgr32.dll")]
        private static extern uint CM_Enable_DevNode(uint devInst, uint flags);

        internal static bool ShouldAutoRecover(uint problemCode)
        {
            return problemCode == CmProbFailedPostStart || problemCode == CmProbFailedStart;
        }

        private static bool MatchesHardwareIds(uint node)
        {
            var ids = new byte[4096];
            uint length = (uint)ids.Length;
            uint type;
            if (CM_Get_DevNode_Registry_Property(node, HardwareIdsProperty, out type, ids, ref length, 0) != 0 ||
                length > ids.Length)
                return false;
            string[] entries = Encoding.Unicode.GetString(ids, 0, (int)length).Split('\0');
            for (int i = 0; i < entries.Length; i++)
            {
                for (int j = 0; j < TargetHardwareIds.Length; j++)
                {
                    if (String.Equals(entries[i], TargetHardwareIds[j], StringComparison.OrdinalIgnoreCase))
                        return true;
                }
            }
            return false;
        }

        private static List<uint> FindNodes()
        {
            var nodes = new List<uint>();
            Guid classGuid = DisplayClassGuid;
            IntPtr set = SetupDiGetClassDevs(ref classGuid, null, IntPtr.Zero, 0);
            if (set == InvalidHandle) return nodes;
            try
            {
                for (uint index = 0; ; index++)
                {
                    var device = new DeviceInfo { Size = (uint)Marshal.SizeOf(typeof(DeviceInfo)) };
                    if (!SetupDiEnumDeviceInfo(set, index, ref device))
                        break;
                    if (MatchesHardwareIds(device.Node))
                        nodes.Add(device.Node);
                }
            }
            finally
            {
                SetupDiDestroyDeviceInfoList(set);
            }
            return nodes;
        }

        internal static Status Query()
        {
            List<uint> nodes = FindNodes();
            if (nodes.Count == 0)
                return new Status { Found = false, State = "absent", ProblemCode = 0 };

            Status best = new Status { Found = false, State = "unknown", ProblemCode = 0 };
            for (int i = 0; i < nodes.Count; i++)
            {
                uint devStatus = 0;
                uint problem = 0;
                uint cr = CM_Get_DevNode_Status(out devStatus, out problem, nodes[i], 0);
                // Skip non-present phantom devnodes left behind by uninstalled/superseded installs.
                if (cr == CrNoSuchDevnode)
                    continue;
                if (cr != 0)
                {
                    if (!best.Found)
                        best = new Status { Found = true, State = "unknown", ProblemCode = cr };
                    continue;
                }
                bool disabled = (problem == CmProbDisabled);
                bool hasProblem = ((devStatus & DnHasProblem) != 0 && problem != 0);
                Status candidate = new Status
                {
                    Found = true,
                    ProblemCode = problem,
                    State = disabled ? "disabled" : (hasProblem ? "problem" : "ready")
                };
                if (!best.Found || String.Equals(candidate.State, "ready", StringComparison.Ordinal))
                    best = candidate;
                if (String.Equals(best.State, "ready", StringComparison.Ordinal))
                    return best;
            }
            return best;
        }

        internal static Status Restart(out bool restarted)
        {
            restarted = false;
            List<uint> nodes = FindNodes();
            if (nodes.Count == 0)
                return new Status { Found = false, State = "absent", ProblemCode = 0 };

            for (int i = 0; i < nodes.Count; i++)
            {
                uint devStatus = 0;
                uint problem = 0;
                uint cr = CM_Get_DevNode_Status(out devStatus, out problem, nodes[i], 0);
                if (cr == CrNoSuchDevnode)
                    continue;
                if (cr != 0 || problem != CmProbDisabled)
                {
                    CM_Disable_DevNode(nodes[i], CmDisableUiNotOk);
                    Thread.Sleep(300);
                }
                if (CM_Enable_DevNode(nodes[i], 0) == 0)
                    restarted = true;
            }

            Status finalStatus = Query();
            for (int attempt = 0; attempt < 6; attempt++)
            {
                if (String.Equals(finalStatus.State, "ready", StringComparison.Ordinal))
                    break;
                Thread.Sleep(500);
                finalStatus = Query();
            }
            return finalStatus;
        }
    }
}
