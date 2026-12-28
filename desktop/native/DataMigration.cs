using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Security.Principal;
using System.Text;
using Microsoft.Win32;

internal static class DataMigration
{
    private const int MaxConfigBytes = 8 * 1024 * 1024;
    private const int MaxCertBytes = 1024 * 1024;
    private const int MaxInstanceIdBytes = 128;
    private const int MaxTailscaleCertFiles = 16;

    private static readonly HashSet<string> AllowedSunshineKeys = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
    {
        "port", "bind_address", "lan_discovery", "address_family",
        "origin_web_ui_allowed", "system_tray", "upnp",
        "hostname", "sunshine_name", "locale", "min_log_level",
        "encoder", "capture", "adapter_name", "output_name",
        "hevc_mode", "av1_mode", "sw_preset", "sw_tune",
        "nvenc_preset", "nvenc_twopass", "nvenc_spatial_aq", "nvenc_vbv_increase",
        "nvenc_opengl_vulkan_on_dxgi", "nvenc_h264_cavlc",
        "qsv_preset", "qsv_coder", "qsv_slow_hevc",
        "amd_usage", "amd_rc", "amd_quality", "amd_preanalysis", "amd_vbaq", "amd_enforce_hrd",
        "qp", "min_threads", "max_bitrate", "fec_percentage",
        "channels", "audio_sink", "virtual_sink", "stream_audio", "external_audio",
        "install_steam_audio_drivers", "gamepad", "gamepad_driver",
        "dd_configuration_option", "dd_resolution_option", "dd_refresh_rate_option",
        "dd_hdr_option", "dd_wa_hdr_toggle_delay", "dd_config_revert_delay",
        "dd_config_revert_on_disconnect", "dd_mode_remapping", "dd_always_restore_from_golden",
        "fps", "resolutions", "adaptive_streaming", "clipboard_sync", "mic_forwarding",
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

    internal static string SanitizeSunshineConf(string content, int fallbackPort, bool remoteOnlyMode)
    {
        return SanitizeSunshineConf(content, fallbackPort, remoteOnlyMode, "", false);
    }

    internal static string SanitizeSunshineConf(string content, int fallbackPort, bool remoteOnlyMode, string restoreBindAddress, bool forcePort)
    {
        int effectivePort = IsValidHostPort(fallbackPort) ? fallbackPort : 47989;
        string restoreBind = restoreBindAddress == null ? "" : restoreBindAddress.Trim();
        var kept = new List<string>();
        bool wrotePort = false;
        bool wroteBind = false;
        bool wroteLanDiscovery = false;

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
                    // Re-emitted with fixed safe defaults below.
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
                else
                {
                    kept.Add(key + " = " + value);
                }
            }
        }

        if (!wrotePort)
            kept.Add("port = " + effectivePort.ToString(CultureInfo.InvariantCulture));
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

    internal static void MigrateFromUserProfile(string ownerSid, string machineDataDir)
    {
        var sid = new SecurityIdentifier(ownerSid);
        ProtectedDataPath.EnsureLayout(machineDataDir, sid);
        string serviceConfigPath = Path.Combine(machineDataDir, "service-config.json");
        if (File.Exists(serviceConfigPath))
            return;

        string userDataDir = ResolveOwnerLocalAppData(ownerSid);
        bool hasUserDir = false;
        if (!String.IsNullOrEmpty(userDataDir) && Directory.Exists(userDataDir))
        {
            try
            {
                ProtectedDataPath.CheckNoReparsePointsToRoot(userDataDir, true);
                hasUserDir = true;
            }
            catch (IOException)
            {
                hasUserDir = false;
            }
        }

        bool allowRemoteControl = false;
        bool preLoginEnabled = true;
        int hostPort = 47989;
        bool remoteOnlyMode = false;
        string remoteOnlyPrevBind = "";
        bool migratedFromUser = false;

        if (hasUserDir)
        {
            string clientStatePath = Path.Combine(userDataDir, "client-state.json");
            string legacyStatePath = Path.Combine(userDataDir, "host", "config", "sunshine_state.json");
            bool clientStateLoaded = false;
            Dictionary<string, object> clientState = TryReadJsonObject(clientStatePath, MaxConfigBytes);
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
            Dictionary<string, object> prefs = TryReadJsonObject(prefsPath, MaxConfigBytes);
            if (prefs != null)
            {
                int parsedPort = SimpleJson.GetInt(prefs, "hostPort", 47989);
                if (IsValidHostPort(parsedPort))
                    hostPort = parsedPort;
                remoteOnlyMode = SimpleJson.GetBool(prefs, "remoteOnlyMode", false);
                remoteOnlyPrevBind = SimpleJson.GetString(prefs, "remoteOnlyPreviousBindAddress", "").Trim();
            }

            string srcHostConfig = Path.Combine(userDataDir, "host", "config");
            string dstHostConfig = Path.Combine(machineDataDir, "host", "config");
            if (Directory.Exists(srcHostConfig))
            {
                migratedFromUser = true;
                CopySanitizedSunshineConf(
                    Path.Combine(srcHostConfig, "sunshine.conf"),
                    Path.Combine(dstHostConfig, "sunshine.conf"),
                    hostPort,
                    remoteOnlyMode);
                CopyValidatedJsonObject(
                    Path.Combine(srcHostConfig, "sunshine_state.json"),
                    Path.Combine(dstHostConfig, "sunshine_state.json"),
                    "root");
                CopyValidatedJsonObject(
                    Path.Combine(srcHostConfig, "apps.json"),
                    Path.Combine(dstHostConfig, "apps.json"),
                    "apps");
                CopyValidatedJsonObject(
                    Path.Combine(srcHostConfig, "sl-management.json"),
                    Path.Combine(dstHostConfig, "sl-management.json"),
                    "username");
                CopyPemFile(
                    Path.Combine(srcHostConfig, "credentials", "cakey.pem"),
                    Path.Combine(dstHostConfig, "credentials", "cakey.pem"));
                CopyPemFile(
                    Path.Combine(srcHostConfig, "credentials", "cacert.pem"),
                    Path.Combine(dstHostConfig, "credentials", "cacert.pem"));
            }

            string srcTailscale = Path.Combine(userDataDir, "tailscale");
            string dstTailscale = Path.Combine(machineDataDir, "tailscale");
            if (Directory.Exists(srcTailscale))
            {
                migratedFromUser = true;
                CopyValidatedJsonObject(
                    Path.Combine(srcTailscale, "config.json"),
                    Path.Combine(dstTailscale, "config.json"),
                    null);
                CopyRawSafeFile(
                    Path.Combine(srcTailscale, "tailscaled.state"),
                    Path.Combine(dstTailscale, "tailscaled.state"),
                    MaxConfigBytes);
                CopyTailscaleCerts(
                    Path.Combine(srcTailscale, "certs"),
                    Path.Combine(dstTailscale, "certs"));
            }

            string srcEasytier = Path.Combine(userDataDir, "easytier");
            string dstEasytier = Path.Combine(machineDataDir, "easytier");
            if (Directory.Exists(srcEasytier))
            {
                migratedFromUser = true;
                CopyValidatedJsonObject(
                    Path.Combine(srcEasytier, "config.json"),
                    Path.Combine(dstEasytier, "config.json"),
                    null);
                CopyRawSafeFile(
                    Path.Combine(srcEasytier, "instance_id"),
                    Path.Combine(dstEasytier, "instance_id"),
                    MaxInstanceIdBytes);
            }
        }

        var cfg = new Dictionary<string, object>(StringComparer.Ordinal);
        cfg["schemaVersion"] = 1;
        cfg["ownerSid"] = sid.Value;
        cfg["allowRemoteControl"] = allowRemoteControl;
        cfg["preLoginEnabled"] = preLoginEnabled;
        cfg["hostPort"] = hostPort;
        cfg["remoteOnlyMode"] = remoteOnlyMode;
        cfg["remoteOnlyPreviousBindAddress"] = remoteOnlyPrevBind;
        cfg["migratedFromUser"] = migratedFromUser;

        string json = SimpleJson.Serialize(cfg) + "\n";
        ProtectedDataPath.WriteFileAtomic(serviceConfigPath, Encoding.UTF8.GetBytes(json));
    }

    private static Dictionary<string, object> TryReadJsonObject(string path, int maxBytes)
    {
        long len;
        if (!ProtectedDataPath.IsSafeLeafFile(path, out len) || len <= 0 || len > maxBytes)
            return null;
        try
        {
            byte[] bytes = ProtectedDataPath.ReadFileNoFollowBounded(path, maxBytes);
            string text = Encoding.UTF8.GetString(bytes);
            return SimpleJson.ParseObject(text);
        }
        catch (Exception)
        {
            return null;
        }
    }

    private static void CopySanitizedSunshineConf(string src, string dst, int hostPort, bool remoteOnlyMode)
    {
        long len;
        if (!ProtectedDataPath.IsSafeLeafFile(src, out len) || len <= 0 || len > MaxConfigBytes)
            return;
        try
        {
            byte[] bytes = ProtectedDataPath.ReadFileNoFollowBounded(src, MaxConfigBytes);
            string sanitized = SanitizeSunshineConf(Encoding.UTF8.GetString(bytes), hostPort, remoteOnlyMode);
            ProtectedDataPath.WriteFileAtomic(dst, Encoding.UTF8.GetBytes(sanitized));
        }
        catch (Exception) { }
    }

    private static void CopyValidatedJsonObject(string src, string dst, string requiredKey)
    {
        Dictionary<string, object> obj = TryReadJsonObject(src, MaxConfigBytes);
        if (obj == null)
            return;
        if (requiredKey != null && !obj.ContainsKey(requiredKey))
            return;
        try
        {
            byte[] bytes = ProtectedDataPath.ReadFileNoFollowBounded(src, MaxConfigBytes);
            ProtectedDataPath.WriteFileAtomic(dst, bytes);
        }
        catch (Exception) { }
    }

    private static void CopyPemFile(string src, string dst)
    {
        long len;
        if (!ProtectedDataPath.IsSafeLeafFile(src, out len) || len <= 0 || len > MaxCertBytes)
            return;
        try
        {
            byte[] bytes = ProtectedDataPath.ReadFileNoFollowBounded(src, MaxCertBytes);
            string text = Encoding.UTF8.GetString(bytes);
            if (!text.Contains("-----BEGIN "))
                return;
            ProtectedDataPath.WriteFileAtomic(dst, bytes);
        }
        catch (Exception) { }
    }

    private static void CopyRawSafeFile(string src, string dst, int maxBytes)
    {
        long len;
        if (!ProtectedDataPath.IsSafeLeafFile(src, out len) || len <= 0 || len > maxBytes)
            return;
        try
        {
            byte[] bytes = ProtectedDataPath.ReadFileNoFollowBounded(src, maxBytes);
            ProtectedDataPath.WriteFileAtomic(dst, bytes);
        }
        catch (Exception) { }
    }

    private static void CopyTailscaleCerts(string srcDir, string dstDir)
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
                CopyRawSafeFile(file, Path.Combine(dstDir, name), MaxCertBytes);
                copied++;
            }
        }
        catch (Exception) { }
    }
}
