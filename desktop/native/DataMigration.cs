using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Security.Principal;
using System.Text;
using Microsoft.Win32;

internal static class DataMigration
{
    private const int MaxConfigBytes = 8 * 1024 * 1024;
    private const int MaxCertBytes = 1024 * 1024;
    private const int MaxInstanceIdBytes = 128;
    private const int MaxTailscaleCertFiles = 16;

    private static readonly string[] ForbiddenAppFields = new[]
    {
        "cmd", "prep-cmd", "detached", "working-dir", "output", "env", "elevated", "auto-detach"
    };

    private static readonly HashSet<string> AllowedSunshineKeys = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
    {
        "port", "bind_address", "lan_discovery", "address_family",
        "origin_web_ui_allowed", "system_tray", "upnp",
        "hostname", "sunshine_name", "locale", "min_log_level",
        "encoder", "encoding_quality_preset", "capture", "adapter_name", "output_name",
        "virtual_display_sync_resolution",
        "hevc_mode", "av1_mode", "sw_preset", "sw_tune",
        "nvenc_preset", "nvenc_twopass", "nvenc_spatial_aq", "nvenc_vbv_increase",
        "nvenc_opengl_vulkan_on_dxgi", "nvenc_h264_cavlc",
        "nvenc_realtime_hags", "nvenc_latency_over_power", "nvenc_split_encode",
        "qsv_preset", "qsv_coder", "qsv_slow_hevc",
        "amd_usage", "amd_rc", "amd_quality", "amd_coder",
        "amd_preanalysis", "amd_vbaq", "amd_enforce_hrd",
        "qp", "min_threads", "max_bitrate", "max_stream_resolution",
        "minimum_fps_target", "fp16_sdr_gamma_encoded",
        "fec_percentage", "dscp_tagging", "packetsize",
        "channels", "audio_sink", "virtual_sink", "stream_audio", "external_audio",
        "install_steam_audio_drivers", "gamepad", "gamepad_driver",
        "dd_configuration_option", "dd_resolution_option", "dd_refresh_rate_option",
        "dd_manual_resolution", "dd_manual_refresh_rate",
        "dd_hdr_option", "dd_wa_hdr_toggle_delay", "dd_config_revert_delay",
        "dd_config_revert_on_disconnect", "dd_mode_remapping", "dd_always_restore_from_golden",
        "fps", "resolutions", "adaptive_streaming", "clipboard_sync", "mic_forwarding",
        "always_send_scancodes", "back_button_timeout", "ds4_back_as_touchpad_click",
        "high_resolution_scrolling", "key_rightalt_to_key_win", "motion_as_ds4",
        "touchpad_as_ds4", "native_pen_touch", "virtualhid_randomize_mac",
        "key_repeat_delay", "key_repeat_frequency", "mouse_acceleration",
        "ping_timeout", "stream_timeout", "lan_encryption_mode", "wan_encryption_mode"
    };

    internal static string ResolveOwnerLocalAppData(string ownerSid)
    {
        var sid = new SecurityIdentifier(ownerSid);
        using (var baseKey = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
        using (var profileKey = baseKey.OpenSubKey(@"SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList\" + sid.Value))
        {
            if (profileKey == null)
                return null;
            string profilePath = profileKey.GetValue("ProfileImagePath", null, RegistryValueOptions.None) as string;
            if (String.IsNullOrWhiteSpace(profilePath))
                return null;
            return Path.Combine(profilePath, "AppData", "Local", "SideLantern");
        }
    }

    internal static bool IsValidHostPort(int port)
    {
        return port >= 1029 && port <= 65514 && port != 47959 && port != 47980 && port != 47985;
    }

    /// Strictly accepts canonical dotted-quad IPv4 (no integer/octal/hex shorthand) or colon IPv6.
    internal static bool IsValidStrictIpAddress(string raw)
    {
        if (String.IsNullOrWhiteSpace(raw))
            return false;
        string trimmed = raw.Trim();
        if (trimmed.IndexOf(':') >= 0)
        {
            IPAddress v6;
            return IPAddress.TryParse(trimmed, out v6) && v6.AddressFamily == AddressFamily.InterNetworkV6;
        }
        string[] parts = trimmed.Split('.');
        if (parts.Length != 4)
            return false;
        for (int i = 0; i < 4; i++)
        {
            string part = parts[i];
            if (part.Length == 0 || part.Length > 3)
                return false;
            if (part.Length > 1 && part[0] == '0')
                return false;
            for (int j = 0; j < part.Length; j++)
            {
                if (part[j] < '0' || part[j] > '9')
                    return false;
            }
            int octet;
            if (!Int32.TryParse(part, NumberStyles.None, CultureInfo.InvariantCulture, out octet) || octet < 0 || octet > 255)
                return false;
        }
        return true;
    }

    internal static string NormalizeGamepadDriver(string raw)
    {
        if (raw != null && String.Equals(raw.Trim(), "sidelantern_hid", StringComparison.OrdinalIgnoreCase))
            return "sidelantern_hid";
        return "vigembus";
    }

    internal static bool TryParseGamepadDriver(string raw, out string normalized)
    {
        normalized = "vigembus";
        if (raw == null)
            return false;
        string trimmed = raw.Trim();
        if (String.Equals(trimmed, "vigembus", StringComparison.OrdinalIgnoreCase))
        {
            normalized = "vigembus";
            return true;
        }
        if (String.Equals(trimmed, "sidelantern_hid", StringComparison.OrdinalIgnoreCase))
        {
            normalized = "sidelantern_hid";
            return true;
        }
        return false;
    }

    internal static string ReadGamepadDriverFromSunshineConf(string content)
    {
        if (String.IsNullOrEmpty(content))
            return null;
        string[] lines = content.Split(new[] { "\r\n", "\n" }, StringSplitOptions.None);
        for (int i = 0; i < lines.Length; i++)
        {
            string raw = lines[i].Trim();
            if (raw.Length == 0 || raw.StartsWith("#", StringComparison.Ordinal))
                continue;
            int eq = raw.IndexOf('=');
            if (eq <= 0)
                continue;
            string key = raw.Substring(0, eq).Trim();
            if (!String.Equals(key, "gamepad_driver", StringComparison.OrdinalIgnoreCase))
                continue;
            string value = raw.Substring(eq + 1);
            int comment = value.IndexOf('#');
            if (comment >= 0)
                value = value.Substring(0, comment);
            string normalized;
            if (TryParseGamepadDriver(value, out normalized))
                return normalized;
        }
        return null;
    }

    internal static string NormalizeGamepadMode(string raw)
    {
        string normalized;
        if (TryParseGamepadMode(raw, out normalized))
            return normalized;
        return "auto";
    }

    internal static bool TryParseGamepadMode(string raw, out string normalized)
    {
        normalized = "auto";
        if (raw == null)
            return false;
        string trimmed = raw.Trim().ToLowerInvariant();
        switch (trimmed)
        {
            case "auto":
            case "x360":
            case "xone":
            case "xseries":
            case "ds4":
            case "ds5":
            case "switch":
                normalized = trimmed;
                return true;
            default:
                return false;
        }
    }

    internal static string ReadGamepadFromSunshineConf(string content)
    {
        if (String.IsNullOrEmpty(content))
            return null;
        string[] lines = content.Split(new[] { "\r\n", "\n" }, StringSplitOptions.None);
        for (int i = 0; i < lines.Length; i++)
        {
            string raw = lines[i].Trim();
            if (raw.Length == 0 || raw.StartsWith("#", StringComparison.Ordinal))
                continue;
            int eq = raw.IndexOf('=');
            if (eq <= 0)
                continue;
            string key = raw.Substring(0, eq).Trim();
            if (!String.Equals(key, "gamepad", StringComparison.OrdinalIgnoreCase))
                continue;
            string value = raw.Substring(eq + 1);
            int comment = value.IndexOf('#');
            if (comment >= 0)
                value = value.Substring(0, comment);
            string normalized;
            if (TryParseGamepadMode(value, out normalized))
                return normalized;
        }
        return null;
    }

    internal static string SanitizeSunshineConf(string content, int fallbackPort, bool remoteOnlyMode)
    {
        return SanitizeSunshineConf(content, fallbackPort, remoteOnlyMode, "", false, null, null);
    }

    internal static string SanitizeSunshineConf(string content, int fallbackPort, bool remoteOnlyMode, string restoreBindAddress, bool forcePort)
    {
        return SanitizeSunshineConf(content, fallbackPort, remoteOnlyMode, restoreBindAddress, forcePort, null, null);
    }

    internal static string SanitizeSunshineConf(string content, int fallbackPort, bool remoteOnlyMode, string restoreBindAddress, bool forcePort, string gamepadDriver)
    {
        return SanitizeSunshineConf(content, fallbackPort, remoteOnlyMode, restoreBindAddress, forcePort, gamepadDriver, null);
    }

    internal static string SanitizeSunshineConf(string content, int fallbackPort, bool remoteOnlyMode, string restoreBindAddress, bool forcePort, string gamepadDriver, string gamepad)
    {
        int effectivePort = IsValidHostPort(fallbackPort) ? fallbackPort : 47989;
        string restoreBind = restoreBindAddress == null ? "" : restoreBindAddress.Trim();
        if (restoreBind.Length > 0 && !IsValidStrictIpAddress(restoreBind))
            restoreBind = "";
        bool enforceGamepadDriver = gamepadDriver != null;
        string effectiveGamepadDriver = enforceGamepadDriver ? NormalizeGamepadDriver(gamepadDriver) : null;
        bool enforceGamepadMode = gamepad != null;
        string effectiveGamepadMode = enforceGamepadMode ? NormalizeGamepadMode(gamepad) : null;
        var kept = new List<string>();
        bool wrotePort = false;
        bool wroteBind = false;
        bool wroteLanDiscovery = false;
        bool wroteGamepadDriver = false;
        bool wroteGamepadMode = false;

        if (!String.IsNullOrEmpty(content))
        {
            string[] lines = content.Split(new[] { "\r\n", "\n" }, StringSplitOptions.None);
            for (int i = 0; i < lines.Length; i++)
            {
                string raw = lines[i].Trim();
                if (raw.Length == 0 || raw.StartsWith("#", StringComparison.Ordinal))
                    continue;
                int eq = raw.IndexOf('=');
                if (eq <= 0)
                    continue;
                string key = raw.Substring(0, eq).Trim();
                string value = raw.Substring(eq + 1);
                int comment = value.IndexOf('#');
                if (comment >= 0)
                    value = value.Substring(0, comment);
                value = value.Trim();

                if (!AllowedSunshineKeys.Contains(key))
                    continue;
                if (key.IndexOfAny(new[] { '\r', '\n', '\0' }) >= 0 || value.IndexOfAny(new[] { '\r', '\n', '\0' }) >= 0)
                    continue;

                if (String.Equals(key, "port", StringComparison.OrdinalIgnoreCase))
                {
                    if (!forcePort)
                    {
                        int parsedPort;
                        if (Int32.TryParse(value, NumberStyles.None, CultureInfo.InvariantCulture, out parsedPort) && IsValidHostPort(parsedPort))
                        {
                            effectivePort = parsedPort;
                        }
                    }
                    kept.Add("port = " + effectivePort.ToString(CultureInfo.InvariantCulture));
                    wrotePort = true;
                }
                else if (String.Equals(key, "origin_web_ui_allowed", StringComparison.OrdinalIgnoreCase) ||
                         String.Equals(key, "system_tray", StringComparison.OrdinalIgnoreCase) ||
                         String.Equals(key, "upnp", StringComparison.OrdinalIgnoreCase))
                {
                    continue;
                }
                else if (String.Equals(key, "bind_address", StringComparison.OrdinalIgnoreCase))
                {
                    if (remoteOnlyMode)
                    {
                        if (!wroteBind)
                        {
                            kept.Add("bind_address = 127.0.0.1");
                            wroteBind = true;
                        }
                    }
                    else
                    {
                        if (!IsValidStrictIpAddress(value))
                            continue;
                        if (String.Equals(value, "127.0.0.1", StringComparison.Ordinal))
                        {
                            if (restoreBind.Length > 0 && !wroteBind)
                            {
                                kept.Add("bind_address = " + restoreBind);
                                wroteBind = true;
                            }
                            continue;
                        }
                        kept.Add("bind_address = " + value);
                        wroteBind = true;
                    }
                }
                else if (String.Equals(key, "lan_discovery", StringComparison.OrdinalIgnoreCase))
                {
                    if (remoteOnlyMode)
                    {
                        if (!wroteLanDiscovery)
                        {
                            kept.Add("lan_discovery = disabled");
                            wroteLanDiscovery = true;
                        }
                    }
                    else
                    {
                        if (String.Equals(value, "disabled", StringComparison.OrdinalIgnoreCase))
                            continue;
                        kept.Add("lan_discovery = " + value);
                        wroteLanDiscovery = true;
                    }
                }
                else if (String.Equals(key, "gamepad_driver", StringComparison.OrdinalIgnoreCase))
                {
                    if (enforceGamepadDriver)
                    {
                        if (!wroteGamepadDriver)
                        {
                            kept.Add("gamepad_driver = " + effectiveGamepadDriver);
                            wroteGamepadDriver = true;
                        }
                    }
                    else
                    {
                        string parsedDriver;
                        if (TryParseGamepadDriver(value, out parsedDriver) && !wroteGamepadDriver)
                        {
                            kept.Add("gamepad_driver = " + parsedDriver);
                            wroteGamepadDriver = true;
                        }
                    }
                }
                else if (String.Equals(key, "gamepad", StringComparison.OrdinalIgnoreCase))
                {
                    if (enforceGamepadMode)
                    {
                        if (!wroteGamepadMode)
                        {
                            kept.Add("gamepad = " + effectiveGamepadMode);
                            wroteGamepadMode = true;
                        }
                    }
                    else
                    {
                        string parsedGamepad;
                        if (TryParseGamepadMode(value, out parsedGamepad) && !wroteGamepadMode)
                        {
                            kept.Add("gamepad = " + parsedGamepad);
                            wroteGamepadMode = true;
                        }
                    }
                }
                else
                {
                    kept.Add(key + " = " + value);
                }
            }
        }

        if (!wrotePort)
            kept.Add("port = " + effectivePort.ToString(CultureInfo.InvariantCulture));
        if (enforceGamepadDriver && !wroteGamepadDriver)
            kept.Add("gamepad_driver = " + effectiveGamepadDriver);
        if (enforceGamepadMode && !wroteGamepadMode)
            kept.Add("gamepad = " + effectiveGamepadMode);
        if (remoteOnlyMode && !wroteBind)
            kept.Add("bind_address = 127.0.0.1");
        else if (!remoteOnlyMode && !wroteBind && restoreBind.Length > 0)
            kept.Add("bind_address = " + restoreBind);
        if (remoteOnlyMode && !wroteLanDiscovery)
            kept.Add("lan_discovery = disabled");
        kept.Add("origin_web_ui_allowed = pc");
        kept.Add("system_tray = disabled");
        kept.Add("upnp = disabled");
        kept.Add("credentials_file = sl-management.json");
        kept.Add("file_state = sunshine_state.json");
        kept.Add("file_apps = apps.json");
        kept.Add("pkey = credentials/cakey.pem");
        kept.Add("cert = credentials/cacert.pem");
        kept.Add("log_path = sunshine.log");
        return String.Join("\n", kept.ToArray()) + "\n";
    }

    /// Strips all executable/command fields from apps.json so user-writable profiles can never
    /// inject LocalSystem commands during migration. Always ensures a safe Desktop entry exists.
    internal static string SanitizeAppsJson(string rawJson, out int strippedCommands)
    {
        strippedCommands = 0;
        var safeApps = new List<object>();
        bool hasDesktop = false;
        Dictionary<string, object> parsed = null;
        try { parsed = SimpleJson.ParseObject(rawJson, MaxConfigBytes); }
        catch (FormatException) { parsed = null; }

        if (parsed != null)
        {
            object appsObj;
            if (parsed.TryGetValue("apps", out appsObj) && appsObj is IList)
            {
                var appsList = (IList)appsObj;
                for (int i = 0; i < appsList.Count; i++)
                {
                    var entry = appsList[i] as IDictionary<string, object>;
                    if (entry == null) continue;
                    string name = SimpleJson.GetString(entry, "name", "").Trim();
                    if (name.Length == 0 || name.Length > 128) continue;
                    bool hadCommand = false;
                    for (int k = 0; k < ForbiddenAppFields.Length; k++)
                    {
                        if (entry.ContainsKey(ForbiddenAppFields[k]))
                        {
                            hadCommand = true;
                            break;
                        }
                    }
                    if (hadCommand)
                    {
                        strippedCommands++;
                        // Drop entries that carried arbitrary executable fields, keeping only Desktop metadata.
                        if (!String.Equals(name, "Desktop", StringComparison.OrdinalIgnoreCase))
                            continue;
                    }
                    var clean = new Dictionary<string, object>(StringComparer.Ordinal);
                    clean["name"] = name;
                    string imagePath = SimpleJson.GetString(entry, "image-path", "").Trim();
                    if (imagePath.Length > 0 && imagePath.Length <= 256 &&
                        imagePath.IndexOf('\\') < 0 && imagePath.IndexOf('/') < 0 && imagePath.IndexOf("..", StringComparison.Ordinal) < 0)
                    {
                        clean["image-path"] = imagePath;
                    }
                    if (String.Equals(name, "Desktop", StringComparison.OrdinalIgnoreCase))
                    {
                        clean["image-path"] = "desktop.png";
                        hasDesktop = true;
                    }
                    safeApps.Add(clean);
                }
            }
        }
        if (!hasDesktop)
        {
            var desktop = new Dictionary<string, object>(StringComparer.Ordinal);
            desktop["name"] = "Desktop";
            desktop["image-path"] = "desktop.png";
            safeApps.Insert(0, desktop);
        }
        var root = new Dictionary<string, object>(StringComparer.Ordinal);
        root["env"] = new Dictionary<string, object>(StringComparer.Ordinal);
        root["apps"] = safeApps;
        return SimpleJson.Serialize(root) + "\n";
    }

    /// Ensures apps.json contains a top-level "env" JSON object and "apps" array so Sunshine
    /// proc::parse() does not fail with "No such node (env)" when upgrading from earlier builds.
    internal static string RepairAppsJsonEnv(string rawJson, out bool changed)
    {
        changed = false;
        Dictionary<string, object> parsed = null;
        if (!String.IsNullOrEmpty(rawJson))
        {
            try { parsed = SimpleJson.ParseObject(rawJson, MaxConfigBytes); }
            catch (FormatException) { parsed = null; }
        }
        if (parsed == null)
        {
            int unused;
            changed = true;
            return SanitizeAppsJson("{}", out unused);
        }

        object envObj;
        bool hasEnvObject = parsed.TryGetValue("env", out envObj) && envObj is IDictionary<string, object>;
        object appsObj;
        bool hasAppsList = parsed.TryGetValue("apps", out appsObj) && appsObj is IList;
        if (hasEnvObject && hasAppsList)
            return rawJson;

        var repaired = new Dictionary<string, object>(StringComparer.Ordinal);
        repaired["env"] = hasEnvObject ? envObj : new Dictionary<string, object>(StringComparer.Ordinal);
        if (hasAppsList)
        {
            repaired["apps"] = appsObj;
        }
        else
        {
            var desktop = new Dictionary<string, object>(StringComparer.Ordinal);
            desktop["name"] = "Desktop";
            desktop["image-path"] = "desktop.png";
            repaired["apps"] = new List<object> { desktop };
        }
        foreach (KeyValuePair<string, object> kv in parsed)
        {
            if (String.Equals(kv.Key, "env", StringComparison.Ordinal) ||
                String.Equals(kv.Key, "apps", StringComparison.Ordinal))
                continue;
            repaired[kv.Key] = kv.Value;
        }
        changed = true;
        return SimpleJson.Serialize(repaired) + "\n";
    }

    internal static bool EnsureAppsJsonEnvObject(string appsPath, Action<string> log)
    {
        Action<string> emit = log ?? delegate(string unused) { };
        try
        {
            string raw = null;
            if (File.Exists(appsPath))
            {
                long len;
                if (!ProtectedDataPath.IsSafeLeafFile(appsPath, out len))
                {
                    emit("Skipping apps.json self-heal: path is not a safe leaf file.");
                    return false;
                }
                if (len > MaxConfigBytes)
                {
                    emit("Skipping apps.json self-heal: file exceeds maximum allowed size.");
                    return false;
                }
                if (len > 0)
                {
                    byte[] bytes = ProtectedDataPath.ReadFileNoFollowBounded(appsPath, MaxConfigBytes);
                    raw = Encoding.UTF8.GetString(bytes);
                }
            }
            bool changed;
            string repaired = RepairAppsJsonEnv(raw, out changed);
            if (!changed)
                return false;
            string dir = Path.GetDirectoryName(appsPath);
            if (!String.IsNullOrEmpty(dir))
                ProtectedDataPath.EnsureDirectory(dir, null);
            ProtectedDataPath.WriteFileAtomic(appsPath, Encoding.UTF8.GetBytes(repaired));
            emit("Repaired apps.json to ensure top-level env object exists.");
            return true;
        }
        catch (Exception error)
        {
            emit("Failed to self-heal apps.json: " + error.Message);
            return false;
        }
    }

    internal const string LockedCredentialUsernamePrefix = "sl-locked-";

    /// Generates an unguessable, schema-valid Sunshine management credential payload so
    /// config::sunshine.username stays non-empty and unauthenticated /api/password stays closed.
    internal static string BuildLockedManagementCredsJson()
    {
        var userBytes = new byte[16];
        var saltBytes = new byte[16];
        var secretBytes = new byte[32];
        using (var rng = new System.Security.Cryptography.RNGCryptoServiceProvider())
        {
            rng.GetBytes(userBytes);
            rng.GetBytes(saltBytes);
            rng.GetBytes(secretBytes);
        }
        string username = LockedCredentialUsernamePrefix + BitConverter.ToString(userBytes).Replace("-", "").ToLowerInvariant();
        string salt = BitConverter.ToString(saltBytes).Replace("-", "").ToLowerInvariant();
        byte[] material = Encoding.UTF8.GetBytes(BitConverter.ToString(secretBytes).Replace("-", "").ToLowerInvariant() + salt);
        string passwordHash;
        using (var sha = System.Security.Cryptography.SHA256.Create())
        {
            passwordHash = BitConverter.ToString(sha.ComputeHash(material)).Replace("-", "").ToUpperInvariant();
        }
        var creds = new Dictionary<string, object>(StringComparer.Ordinal);
        creds["username"] = username;
        creds["salt"] = salt;
        creds["password"] = passwordHash;
        return SimpleJson.Serialize(creds) + "\n";
    }

    /// Returns true when sl-management.json currently holds a locked placeholder credential.
    internal static bool IsLockedManagementCredsFile(string credsPath)
    {
        try
        {
            long len;
            if (!ProtectedDataPath.IsSafeLeafFile(credsPath, out len) || len <= 0 || len > 64 * 1024)
                return false;
            byte[] raw = ProtectedDataPath.ReadFileNoFollowBounded(credsPath, 64 * 1024);
            Dictionary<string, object> parsed = SimpleJson.ParseObject(Encoding.UTF8.GetString(raw), 64 * 1024);
            string username = SimpleJson.GetString(parsed, "username", "");
            return username.StartsWith(LockedCredentialUsernamePrefix, StringComparison.Ordinal);
        }
        catch (Exception)
        {
            return false;
        }
    }

    /// Defense-in-depth sanitization of existing host\config\apps.json, sl-management.json,
    /// and (optionally) sunshine.conf after repairing an unexpected non-trusted write ACE on ProgramData.
    /// Replaces sl-management.json with a CSPRNG locked credential rather than deleting it, so
    /// Sunshine never enters unauthenticated first-run /api/password mode.
    internal static void SanitizeExistingHostConfig(string hostConfigDir, bool sanitizeSunshineConf,
        int hostPort, bool remoteOnlyMode, string restoreBindAddress, Action<string> log)
    {
        SanitizeExistingHostConfig(hostConfigDir, sanitizeSunshineConf, hostPort, remoteOnlyMode, restoreBindAddress, null, null, log);
    }

    internal static void SanitizeExistingHostConfig(string hostConfigDir, bool sanitizeSunshineConf,
        int hostPort, bool remoteOnlyMode, string restoreBindAddress, string gamepadDriver, Action<string> log)
    {
        SanitizeExistingHostConfig(hostConfigDir, sanitizeSunshineConf, hostPort, remoteOnlyMode, restoreBindAddress, gamepadDriver, null, log);
    }

    internal static void SanitizeExistingHostConfig(string hostConfigDir, bool sanitizeSunshineConf,
        int hostPort, bool remoteOnlyMode, string restoreBindAddress, string gamepadDriver, string gamepad, Action<string> log)
    {
        Action<string> emit = log ?? delegate(string unused) { };
        string credsPath = Path.Combine(hostConfigDir, "sl-management.json");
        if (File.Exists(credsPath))
        {
            long credsLen;
            if (!ProtectedDataPath.IsSafeLeafFile(credsPath, out credsLen))
                throw new IOException("Refusing to invalidate unsafe sl-management.json.");
        }
        ProtectedDataPath.WriteFileAtomic(credsPath, Encoding.UTF8.GetBytes(BuildLockedManagementCredsJson()));
        emit("Replaced sl-management.json with locked random credentials after ACL repair; desktop app will re-sync on attach.");
        string appsPath = Path.Combine(hostConfigDir, "apps.json");
        if (File.Exists(appsPath))
        {
            long appsLen;
            if (!ProtectedDataPath.IsSafeLeafFile(appsPath, out appsLen) || appsLen > MaxConfigBytes)
                throw new IOException("Refusing to sanitize unsafe apps.json.");
            string rawApps = appsLen > 0
                ? Encoding.UTF8.GetString(ProtectedDataPath.ReadFileNoFollowBounded(appsPath, MaxConfigBytes))
                : "";
            int stripped;
            string safeApps = SanitizeAppsJson(rawApps, out stripped);
            if (!String.Equals(rawApps, safeApps, StringComparison.Ordinal))
            {
                ProtectedDataPath.WriteFileAtomic(appsPath, Encoding.UTF8.GetBytes(safeApps));
                if (stripped > 0)
                    emit("Stripped " + stripped.ToString(CultureInfo.InvariantCulture) + " command-bearing entries from apps.json after ACL repair.");
            }
        }
        if (sanitizeSunshineConf)
        {
            string confPath = Path.Combine(hostConfigDir, "sunshine.conf");
            if (File.Exists(confPath))
            {
                long confLen;
                if (!ProtectedDataPath.IsSafeLeafFile(confPath, out confLen) || confLen > 1024 * 1024)
                    throw new IOException("Refusing to sanitize unsafe sunshine.conf.");
                string rawConf = confLen > 0
                    ? Encoding.UTF8.GetString(ProtectedDataPath.ReadFileNoFollowBounded(confPath, 1024 * 1024))
                    : "";
                string safeConf = SanitizeSunshineConf(rawConf, hostPort, remoteOnlyMode, restoreBindAddress, true, gamepadDriver, gamepad);
                if (!String.Equals(rawConf, safeConf, StringComparison.Ordinal))
                {
                    ProtectedDataPath.WriteFileAtomic(confPath, Encoding.UTF8.GetBytes(safeConf));
                    emit("Re-sanitized sunshine.conf after ACL repair.");
                }
            }
        }
    }

    internal static void MigrateFromUserProfile(string ownerSid, string machineDataDir)
    {
        MigrateFromUserProfile(ownerSid, machineDataDir, null);
    }

    internal static void MigrateFromUserProfile(string ownerSid, string machineDataDir, Action<string> log)
    {
        Action<string> emit = log ?? delegate(string unused) { };
        var sid = new SecurityIdentifier(ownerSid);
        ProtectedDataPath.EnsureLayout(machineDataDir, sid);
        string serviceConfigPath = Path.Combine(machineDataDir, "service-config.json");

        // Only skip migration if an already-hardened, valid service-config.json belongs to this owner.
        if (File.Exists(serviceConfigPath))
        {
            try
            {
                long existingLen;
                if (ProtectedDataPath.IsSafeLeafFile(serviceConfigPath, out existingLen) && existingLen > 0 && existingLen <= 256 * 1024)
                {
                    byte[] raw = ProtectedDataPath.ReadFileNoFollowBounded(serviceConfigPath, 256 * 1024);
                    Dictionary<string, object> existingCfg = SimpleJson.ParseObject(Encoding.UTF8.GetString(raw), 256 * 1024);
                    string existingOwner = SimpleJson.GetString(existingCfg, "ownerSid", "");
                    int schema = SimpleJson.GetInt(existingCfg, "schemaVersion", 0);
                    if (schema == 1 && String.Equals(existingOwner, sid.Value, StringComparison.OrdinalIgnoreCase))
                    {
                        EnsureAppsJsonEnvObject(Path.Combine(machineDataDir, "host", "config", "apps.json"), emit);
                        return;
                    }
                    emit("Existing service-config.json is invalid or owned by a different SID; regenerating from migration.");
                }
            }
            catch (Exception error)
            {
                emit("Failed validating existing service-config.json (" + error.Message + "); regenerating.");
            }
        }

        string userDataDir = ResolveOwnerLocalAppData(ownerSid);
        bool hasUserDir = false;
        if (!String.IsNullOrEmpty(userDataDir) && Directory.Exists(userDataDir))
        {
            try
            {
                ProtectedDataPath.CheckNoReparsePointsToRoot(userDataDir, true);
                hasUserDir = true;
            }
            catch (IOException error)
            {
                emit("Skipping migration because user profile path failed reparse check: " + error.Message);
                hasUserDir = false;
            }
        }

        bool allowRemoteControl = false;
        bool preLoginEnabled = true;
        bool preventSleep = false;
        int hostPort = 47989;
        bool remoteOnlyMode = false;
        string remoteOnlyPrevBind = "";
        bool migratedFromUser = false;

        if (hasUserDir)
        {
            string clientStatePath = Path.Combine(userDataDir, "client-state.json");
            string legacyStatePath = Path.Combine(userDataDir, "host", "config", "sunshine_state.json");
            bool clientStateLoaded = false;
            Dictionary<string, object> clientState = TryReadJsonObject(clientStatePath, userDataDir, MaxConfigBytes, emit);
            if (clientState != null)
            {
                allowRemoteControl = SimpleJson.GetBool(clientState, "allowRemoteControl", false);
                clientStateLoaded = true;
            }
            if (!clientStateLoaded)
            {
                long legacyLen;
                if (ProtectedDataPath.IsSafeLeafFile(legacyStatePath, out legacyLen))
                    allowRemoteControl = true;
            }

            string prefsPath = Path.Combine(userDataDir, "preferences.json");
            Dictionary<string, object> prefs = TryReadJsonObject(prefsPath, userDataDir, MaxConfigBytes, emit);
            if (prefs != null)
            {
                int parsedPort = SimpleJson.GetInt(prefs, "hostPort", 47989);
                if (IsValidHostPort(parsedPort))
                    hostPort = parsedPort;
                remoteOnlyMode = SimpleJson.GetBool(prefs, "remoteOnlyMode", false);
                preventSleep = SimpleJson.GetBool(prefs, "preventSleep", false);
                string prevBind = SimpleJson.GetString(prefs, "remoteOnlyPreviousBindAddress", "").Trim();
                remoteOnlyPrevBind = IsValidStrictIpAddress(prevBind) ? prevBind : "";
            }

            string srcHostConfig = Path.Combine(userDataDir, "host", "config");
            string dstHostConfig = Path.Combine(machineDataDir, "host", "config");
            if (Directory.Exists(srcHostConfig))
            {
                migratedFromUser = true;
                CopySanitizedSunshineConf(
                    Path.Combine(srcHostConfig, "sunshine.conf"),
                    userDataDir,
                    Path.Combine(dstHostConfig, "sunshine.conf"),
                    hostPort,
                    remoteOnlyMode,
                    emit);
                CopyValidatedJsonObjectSingleRead(
                    Path.Combine(srcHostConfig, "sunshine_state.json"),
                    userDataDir,
                    Path.Combine(dstHostConfig, "sunshine_state.json"),
                    "root",
                    emit);
                CopySanitizedAppsJson(
                    Path.Combine(srcHostConfig, "apps.json"),
                    userDataDir,
                    Path.Combine(dstHostConfig, "apps.json"),
                    emit);
                CopyValidatedJsonObjectSingleRead(
                    Path.Combine(srcHostConfig, "sl-management.json"),
                    userDataDir,
                    Path.Combine(dstHostConfig, "sl-management.json"),
                    "username",
                    emit);
                CopyPemFile(
                    Path.Combine(srcHostConfig, "credentials", "cakey.pem"),
                    userDataDir,
                    Path.Combine(dstHostConfig, "credentials", "cakey.pem"),
                    emit);
                CopyPemFile(
                    Path.Combine(srcHostConfig, "credentials", "cacert.pem"),
                    userDataDir,
                    Path.Combine(dstHostConfig, "credentials", "cacert.pem"),
                    emit);
            }

            string srcTailscale = Path.Combine(userDataDir, "tailscale");
            string dstTailscale = Path.Combine(machineDataDir, "tailscale");
            if (Directory.Exists(srcTailscale))
            {
                migratedFromUser = true;
                CopyValidatedJsonObjectSingleRead(
                    Path.Combine(srcTailscale, "config.json"),
                    userDataDir,
                    Path.Combine(dstTailscale, "config.json"),
                    null,
                    emit);
                CopyRawSafeFile(
                    Path.Combine(srcTailscale, "tailscaled.state"),
                    userDataDir,
                    Path.Combine(dstTailscale, "tailscaled.state"),
                    MaxConfigBytes,
                    emit);
                CopyTailscaleCerts(
                    Path.Combine(srcTailscale, "certs"),
                    userDataDir,
                    Path.Combine(dstTailscale, "certs"),
                    emit);
            }

            string srcEasytier = Path.Combine(userDataDir, "easytier");
            string dstEasytier = Path.Combine(machineDataDir, "easytier");
            if (Directory.Exists(srcEasytier))
            {
                migratedFromUser = true;
                CopyValidatedJsonObjectSingleRead(
                    Path.Combine(srcEasytier, "config.json"),
                    userDataDir,
                    Path.Combine(dstEasytier, "config.json"),
                    null,
                    emit);
                CopyRawSafeFile(
                    Path.Combine(srcEasytier, "instance_id"),
                    userDataDir,
                    Path.Combine(dstEasytier, "instance_id"),
                    MaxInstanceIdBytes,
                    emit);
            }
        }

        var cfg = new Dictionary<string, object>(StringComparer.Ordinal);
        cfg["schemaVersion"] = 1;
        cfg["ownerSid"] = sid.Value;
        cfg["allowRemoteControl"] = allowRemoteControl;
        cfg["preLoginEnabled"] = preLoginEnabled;
        cfg["preventSleep"] = preventSleep;
        cfg["hostPort"] = hostPort;
        cfg["remoteOnlyMode"] = remoteOnlyMode;
        cfg["remoteOnlyPreviousBindAddress"] = remoteOnlyPrevBind;
        cfg["migratedFromUser"] = migratedFromUser;

        string json = SimpleJson.Serialize(cfg) + "\n";
        ProtectedDataPath.WriteFileAtomic(serviceConfigPath, Encoding.UTF8.GetBytes(json));
    }

    private static Dictionary<string, object> TryReadJsonObject(string path, string userRoot, int maxBytes, Action<string> log)
    {
        if (!File.Exists(path)) return null;
        try
        {
            byte[] bytes = ProtectedDataPath.ReadFileNoFollowBoundedWithin(path, userRoot, maxBytes);
            return SimpleJson.ParseObject(Encoding.UTF8.GetString(bytes), maxBytes);
        }
        catch (Exception error)
        {
            log("Migration skipped unreadable JSON " + Path.GetFileName(path) + ": " + error.Message);
            return null;
        }
    }

    private static void CopySanitizedSunshineConf(string src, string userRoot, string dst, int hostPort, bool remoteOnlyMode, Action<string> log)
    {
        if (!File.Exists(src)) return;
        try
        {
            byte[] bytes = ProtectedDataPath.ReadFileNoFollowBoundedWithin(src, userRoot, MaxConfigBytes);
            string sanitized = SanitizeSunshineConf(Encoding.UTF8.GetString(bytes), hostPort, remoteOnlyMode, "", false);
            ProtectedDataPath.WriteFileAtomic(dst, Encoding.UTF8.GetBytes(sanitized));
        }
        catch (Exception error)
        {
            log("Migration skipped sunshine.conf: " + error.Message);
        }
    }

    private static void CopySanitizedAppsJson(string src, string userRoot, string dst, Action<string> log)
    {
        string raw = "{}";
        if (File.Exists(src))
        {
            try
            {
                byte[] bytes = ProtectedDataPath.ReadFileNoFollowBoundedWithin(src, userRoot, MaxConfigBytes);
                raw = Encoding.UTF8.GetString(bytes);
            }
            catch (Exception error)
            {
                log("Migration could not read apps.json (" + error.Message + "); generating Desktop-only apps.json.");
            }
        }
        int stripped;
        string sanitized = SanitizeAppsJson(raw, out stripped);
        if (stripped > 0)
            log("Migration stripped " + stripped.ToString(CultureInfo.InvariantCulture) + " custom command app entry/entries from apps.json for security.");
        ProtectedDataPath.WriteFileAtomic(dst, Encoding.UTF8.GetBytes(sanitized));
    }

    private static void CopyValidatedJsonObjectSingleRead(string src, string userRoot, string dst, string requiredKey, Action<string> log)
    {
        if (!File.Exists(src)) return;
        try
        {
            byte[] bytes = ProtectedDataPath.ReadFileNoFollowBoundedWithin(src, userRoot, MaxConfigBytes);
            Dictionary<string, object> obj = SimpleJson.ParseObject(Encoding.UTF8.GetString(bytes), MaxConfigBytes);
            if (requiredKey != null && !obj.ContainsKey(requiredKey))
            {
                log("Migration skipped " + Path.GetFileName(src) + " (missing required key '" + requiredKey + "').");
                return;
            }
            ProtectedDataPath.WriteFileAtomic(dst, bytes);
        }
        catch (Exception error)
        {
            log("Migration skipped " + Path.GetFileName(src) + ": " + error.Message);
        }
    }

    private static void CopyPemFile(string src, string userRoot, string dst, Action<string> log)
    {
        if (!File.Exists(src)) return;
        try
        {
            byte[] bytes = ProtectedDataPath.ReadFileNoFollowBoundedWithin(src, userRoot, MaxCertBytes);
            string text = Encoding.UTF8.GetString(bytes);
            if (!text.Contains("-----BEGIN "))
            {
                log("Migration skipped invalid PEM " + Path.GetFileName(src));
                return;
            }
            ProtectedDataPath.WriteFileAtomic(dst, bytes);
        }
        catch (Exception error)
        {
            log("Migration skipped PEM " + Path.GetFileName(src) + ": " + error.Message);
        }
    }

    private static void CopyRawSafeFile(string src, string userRoot, string dst, int maxBytes, Action<string> log)
    {
        if (!File.Exists(src)) return;
        try
        {
            byte[] bytes = ProtectedDataPath.ReadFileNoFollowBoundedWithin(src, userRoot, maxBytes);
            ProtectedDataPath.WriteFileAtomic(dst, bytes);
        }
        catch (Exception error)
        {
            log("Migration skipped " + Path.GetFileName(src) + ": " + error.Message);
        }
    }

    private static void CopyTailscaleCerts(string srcDir, string userRoot, string dstDir, Action<string> log)
    {
        if (!Directory.Exists(srcDir))
            return;
        try
        {
            ProtectedDataPath.CheckNoReparsePointsToRoot(srcDir, true);
            ProtectedDataPath.EnsureDirectory(dstDir, null);
            string[] files = Directory.GetFiles(srcDir);
            int copied = 0;
            for (int i = 0; i < files.Length && copied < MaxTailscaleCertFiles; i++)
            {
                string file = files[i];
                string ext = Path.GetExtension(file);
                if (!String.Equals(ext, ".crt", StringComparison.OrdinalIgnoreCase) &&
                    !String.Equals(ext, ".key", StringComparison.OrdinalIgnoreCase) &&
                    !String.Equals(ext, ".pem", StringComparison.OrdinalIgnoreCase))
                    continue;
                string name = Path.GetFileName(file);
                if (String.IsNullOrEmpty(name) || name.IndexOfAny(new[] { '\\', '/' }) >= 0)
                    continue;
                CopyRawSafeFile(file, userRoot, Path.Combine(dstDir, name), MaxCertBytes, log);
                copied++;
            }
        }
        catch (Exception error)
        {
            log("Migration skipped tailscale certs: " + error.Message);
        }
    }
}
