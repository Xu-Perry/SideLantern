using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Security;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Text.RegularExpressions;
using Microsoft.Win32;

internal static class InstallVirtualDisplay
{
    private const string SideLanternHardwareId = @"Root\SideLantern\VDD";
    private const string SideLanternDeviceName = "SideLanternVDD";
    private const string SideLanternDeviceDescription = "SideLantern Virtual Display Adapter";
    private const string SideLanternRegistryKey = @"SOFTWARE\SideLantern\VDD";
    private const string SideLanternHidRegistryKey = @"SOFTWARE\SideLantern\HID";
    private const string SideLanternManagerValue = "SideLantern";

    private const string LegacyMttHardwareId = @"Root\MttVDD";
    private const string LegacyMttRegistryKey = @"SOFTWARE\MikeTheTech\VirtualDisplayDriver";
    private const string LegacyConfigDirectory = @"C:\VirtualDisplayDriver";
    private const string SettingsFileName = "vdd_settings.xml";
    private const string LegacyOptionsFileName = "option.txt";

    private const string InfFileName = "SideLanternVDD.inf";
    private const string DllFileName = "SideLanternVDD.dll";
    private const string CatFileName = "sidelanternvdd.cat";
    private const string CerFileName = "SideLanternVDD.cer";
    private const string ManifestFileName = "manifest.json";

    private const string CodeSigningEkuOid = "1.3.6.1.5.5.7.3.3";
    private const string ServerAuthEkuOid = "1.3.6.1.5.5.7.3.1";
    private const string BasicConstraintsOid = "2.5.29.19";
    private const string EnhancedKeyUsageOid = "2.5.29.37";

    // Optional pin populated once the dedicated release Code-Signing certificate is finalized.
    private const string PinnedReleaseCertThumbprint = "";

    // All 4 historical SideLantern-bundled MttVDD vdd_settings.xml SHA-256 digests
    // (recorded in docs/superpowers/specs/2026-12-26-windows-dynamic-virtual-display.md).
    private static readonly string[] HistoricalBundledSettingsDigests = new[]
    {
        "E0B46B12F0E8DDD2EF395A058C04EE9257564E6EB6EB3FC5DA940403101CECAE", // 270427874
        "A04A450AC87E18A4434C9AF509FCFCAD59F8B2EBFCDE2B76DDBB0C21A39CAA58", // b31c3f985
        "1AF13E8DBA2D246DE4FBE5250D73F475AE2393F1C07828BE94C46C7580A3A44A", // 6041ca5c8
        "99D5E8A9B8A0D2741F6281C988F7A87E1EAEE738FF8D3A7C14363D915094A6C5"  // acd55bd24
    };

    private static readonly string[] StandaloneControlExecutables = new[]
    {
        "VirtualDriverControl.exe",
        "VDD Control.exe",
        "Virtual Display Driver Control.exe"
    };

    private static readonly string[] UninstallRegistryPaths = new[]
    {
        @"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall",
        @"SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall"
    };

    private static readonly Regex OemInfNameRegex = new Regex(@"^oem\d+\.inf$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
    private static readonly Regex Sha1ThumbprintRegex = new Regex(@"^[0-9A-F]{40}$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);

    private const uint DigcfPresent = 2;
    private const uint GenerateInstanceId = 1;
    private const uint HardwareIdsProperty = 1;
    private const uint RegisterDevice = 0x19;
    private const uint RemoveDevice = 5;
    private const uint InstallFlagForce = 0x00000001;
    private const uint SuoiForceDelete = 0x00000001;
    private const uint DevPropTypeString = 18;
    private const int NoMoreItems = 259;
    private const int ErrorInsufficientBuffer = 122;
    private static readonly IntPtr InvalidHandle = new IntPtr(-1);
    private static readonly Guid DisplayClassGuid = new Guid("4d36e968-e325-11ce-bfc1-08002be10318");

    // DEVPKEY_Device_DriverInfPath = {A8B865DD-2E3D-4094-AD97-E593A70C75D6}, pid 5
    private static readonly DevPropKey DriverInfPathPropertyKey = new DevPropKey
    {
        FormatId = new Guid("a8b865dd-2e3d-4094-ad97-e593a70c75d6"),
        PropertyId = 5
    };

    [StructLayout(LayoutKind.Sequential)]
    private struct DeviceInfo
    {
        public uint Size;
        public Guid ClassGuid;
        public uint DeviceInstance;
        public IntPtr Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct DevPropKey
    {
        public Guid FormatId;
        public uint PropertyId;
    }

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr SetupDiGetClassDevs(ref Guid classGuid, string enumerator, IntPtr parent, uint flags);

    [DllImport("setupapi.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiEnumDeviceInfo(IntPtr devices, uint index, ref DeviceInfo device);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiGetDevicePropertyW(IntPtr devices, ref DeviceInfo device, ref DevPropKey propertyKey,
        out uint propertyType, [Out] byte[] propertyBuffer, uint propertyBufferSize, out uint requiredSize, uint flags);

    [DllImport("setupapi.dll", SetLastError = true)]
    private static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid classGuid, IntPtr parent);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiCreateDeviceInfo(IntPtr devices, string name, ref Guid classGuid,
        string description, IntPtr parent, uint flags, ref DeviceInfo device);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiSetDeviceRegistryProperty(IntPtr devices, ref DeviceInfo device, uint property, byte[] value, uint length);

    [DllImport("setupapi.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiCallClassInstaller(uint operation, IntPtr devices, ref DeviceInfo device);

    [DllImport("setupapi.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiDestroyDeviceInfoList(IntPtr devices);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupUninstallOEMInfW(string infFileName, uint flags, IntPtr reserved);

    [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr parent, string hardwareId, string infPath, uint flags,
        [MarshalAs(UnmanagedType.Bool)] out bool reboot);

    [DllImport("newdev.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DiUninstallDevice(IntPtr parent, IntPtr devices, ref DeviceInfo device, uint flags,
        [MarshalAs(UnmanagedType.Bool)] out bool needReboot);

    [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)]
    private static extern uint CM_Get_DevNode_Registry_Property(uint node, uint property,
        out uint propertyType, [Out] byte[] buffer, ref uint length, uint flags);

    private sealed class ManifestInfo
    {
        public string Version;
        public string HardwareId;
        public string CertThumbprint;
        public bool EphemeralCert;
        public Dictionary<string, string> Sha256 = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
    }

    private sealed class SimpleJsonReader
    {
        private readonly string _text;
        private int _pos;

        public SimpleJsonReader(string text)
        {
            _text = text ?? "";
            if (_text.Length > 0 && _text[0] == '\uFEFF')
                _pos = 1;
        }

        private void SkipWhitespace()
        {
            while (_pos < _text.Length)
            {
                char c = _text[_pos];
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                    _pos++;
                else
                    break;
            }
        }

        private char Peek()
        {
            SkipWhitespace();
            if (_pos >= _text.Length)
                throw new InvalidOperationException("Unexpected end of manifest.json.");
            return _text[_pos];
        }

        private void Expect(char expected)
        {
            char actual = Peek();
            if (actual != expected)
                throw new InvalidOperationException("Malformed manifest.json: expected '" + expected + "'.");
            _pos++;
        }

        public object ParseValue()
        {
            char c = Peek();
            if (c == '{') return ParseObject();
            if (c == '[') return ParseArray();
            if (c == '"') return ParseString();
            if (c == 't')
            {
                ConsumeLiteral("true");
                return true;
            }
            if (c == 'f')
            {
                ConsumeLiteral("false");
                return false;
            }
            if (c == 'n')
            {
                ConsumeLiteral("null");
                return null;
            }
            return ParseRawToken();
        }

        private void ConsumeLiteral(string literal)
        {
            SkipWhitespace();
            if (_pos + literal.Length > _text.Length ||
                String.Compare(_text, _pos, literal, 0, literal.Length, StringComparison.Ordinal) != 0)
            {
                throw new InvalidOperationException("Malformed manifest.json literal.");
            }
            _pos += literal.Length;
        }

        private string ParseRawToken()
        {
            SkipWhitespace();
            int start = _pos;
            while (_pos < _text.Length)
            {
                char c = _text[_pos];
                if (c == ',' || c == '}' || c == ']' || c == ' ' || c == '\t' || c == '\r' || c == '\n')
                    break;
                _pos++;
            }
            if (_pos == start)
                throw new InvalidOperationException("Malformed manifest.json value.");
            return _text.Substring(start, _pos - start);
        }

        private string ParseString()
        {
            Expect('"');
            var sb = new StringBuilder();
            while (_pos < _text.Length)
            {
                char c = _text[_pos++];
                if (c == '"')
                    return sb.ToString();
                if (c != '\\')
                {
                    sb.Append(c);
                    continue;
                }
                if (_pos >= _text.Length)
                    throw new InvalidOperationException("Unterminated escape in manifest.json.");
                char esc = _text[_pos++];
                switch (esc)
                {
                    case '"': sb.Append('"'); break;
                    case '\\': sb.Append('\\'); break;
                    case '/': sb.Append('/'); break;
                    case 'b': sb.Append('\b'); break;
                    case 'f': sb.Append('\f'); break;
                    case 'n': sb.Append('\n'); break;
                    case 'r': sb.Append('\r'); break;
                    case 't': sb.Append('\t'); break;
                    case 'u':
                        if (_pos + 4 > _text.Length)
                            throw new InvalidOperationException("Invalid unicode escape in manifest.json.");
                        string hex = _text.Substring(_pos, 4);
                        _pos += 4;
                        sb.Append((char)Convert.ToUInt16(hex, 16));
                        break;
                    default:
                        throw new InvalidOperationException("Invalid escape sequence in manifest.json.");
                }
            }
            throw new InvalidOperationException("Unterminated string in manifest.json.");
        }

        private List<object> ParseArray()
        {
            Expect('[');
            var list = new List<object>();
            if (Peek() == ']')
            {
                _pos++;
                return list;
            }
            while (true)
            {
                list.Add(ParseValue());
                char next = Peek();
                if (next == ']')
                {
                    _pos++;
                    return list;
                }
                Expect(',');
            }
        }

        public Dictionary<string, object> ParseObject()
        {
            Expect('{');
            var map = new Dictionary<string, object>(StringComparer.OrdinalIgnoreCase);
            if (Peek() == '}')
            {
                _pos++;
                return map;
            }
            while (true)
            {
                string key = ParseString();
                Expect(':');
                object value = ParseValue();
                map[key] = value;
                char next = Peek();
                if (next == '}')
                {
                    _pos++;
                    return map;
                }
                Expect(',');
            }
        }
    }

    private static void RequireRegularFile(string path)
    {
        if (String.IsNullOrWhiteSpace(path) || !File.Exists(path))
            throw new FileNotFoundException("Required SideLanternVDD file is missing.", path);
        if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
            throw new InvalidOperationException("SideLanternVDD package file cannot be a reparse point: " + path);
    }

    private static string ComputeSha256Hex(string path)
    {
        using (var file = File.OpenRead(path))
        using (var sha = SHA256.Create())
        {
            return BitConverter.ToString(sha.ComputeHash(file)).Replace("-", "");
        }
    }

    private static string NormalizeThumbprint(string raw)
    {
        if (String.IsNullOrWhiteSpace(raw)) return "";
        return raw.Replace(" ", "").Replace(":", "").Trim().ToUpperInvariant();
    }

    private static ManifestInfo LoadAndValidateManifest(string packageDir)
    {
        string manifestPath = Path.Combine(packageDir, ManifestFileName);
        RequireRegularFile(manifestPath);
        string text = File.ReadAllText(manifestPath, Encoding.UTF8);
        Dictionary<string, object> root = new SimpleJsonReader(text).ParseObject();

        object value;
        var info = new ManifestInfo();
        if (root.TryGetValue("version", out value) && value is string)
            info.Version = ((string)value).Trim();
        if (root.TryGetValue("hardwareId", out value) && value is string)
            info.HardwareId = ((string)value).Trim();
        if (root.TryGetValue("certThumbprint", out value) && value is string)
            info.CertThumbprint = NormalizeThumbprint((string)value);
        if (root.TryGetValue("ephemeralCert", out value) && value is bool)
            info.EphemeralCert = (bool)value;

        if (!String.Equals(info.HardwareId, SideLanternHardwareId, StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("SideLanternVDD manifest hardwareId mismatch: " + info.HardwareId);
        if (!Sha1ThumbprintRegex.IsMatch(info.CertThumbprint))
            throw new InvalidOperationException("SideLanternVDD manifest certThumbprint is invalid.");

        if (!root.TryGetValue("sha256", out value) || !(value is Dictionary<string, object>))
            throw new InvalidOperationException("SideLanternVDD manifest is missing sha256 digests.");

        var shaObj = (Dictionary<string, object>)value;
        foreach (var entry in shaObj)
        {
            if (String.IsNullOrWhiteSpace(entry.Key) ||
                entry.Key.IndexOf('/') >= 0 ||
                entry.Key.IndexOf('\\') >= 0 ||
                entry.Key == "." ||
                entry.Key == "..")
            {
                throw new InvalidOperationException("SideLanternVDD manifest contains an invalid file path: " + entry.Key);
            }
            string digest = entry.Value as string;
            if (String.IsNullOrWhiteSpace(digest))
                continue;
            info.Sha256[entry.Key] = digest.Trim().ToUpperInvariant();
        }

        string[] requiredFiles = new[] { InfFileName, DllFileName, CatFileName, CerFileName };
        foreach (string name in requiredFiles)
        {
            string fullPath = Path.Combine(packageDir, name);
            RequireRegularFile(fullPath);
            string expected;
            if (!info.Sha256.TryGetValue(name, out expected))
                throw new InvalidOperationException("SideLanternVDD manifest is missing SHA-256 for " + name);
            string actual = ComputeSha256Hex(fullPath);
            if (!String.Equals(actual, expected, StringComparison.OrdinalIgnoreCase))
                throw new InvalidOperationException("SideLanternVDD integrity check failed for " + name);
        }

        foreach (string optionalName in new[] { "LICENSE.txt", "NOTICE.txt" })
        {
            string expected;
            if (info.Sha256.TryGetValue(optionalName, out expected))
            {
                string fullPath = Path.Combine(packageDir, optionalName);
                RequireRegularFile(fullPath);
                string actual = ComputeSha256Hex(fullPath);
                if (!String.Equals(actual, expected, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidOperationException("SideLanternVDD integrity check failed for " + optionalName);
            }
        }

        return info;
    }

    private static X509Certificate2 LoadAndValidateCertificate(string cerPath, ManifestInfo manifest)
    {
        RequireRegularFile(cerPath);
        var cert = new X509Certificate2(cerPath);
        bool valid = false;
        try
        {
            string thumbprint = NormalizeThumbprint(cert.Thumbprint);
            if (!String.Equals(thumbprint, manifest.CertThumbprint, StringComparison.OrdinalIgnoreCase))
                throw new InvalidOperationException("SideLanternVDD certificate thumbprint does not match manifest.json.");

            if (!String.IsNullOrEmpty(PinnedReleaseCertThumbprint) &&
                !String.Equals(thumbprint, NormalizeThumbprint(PinnedReleaseCertThumbprint), StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidOperationException("SideLanternVDD certificate thumbprint does not match the pinned release certificate.");
            }

            X509EnhancedKeyUsageExtension ekuExtension = null;
            X509BasicConstraintsExtension basicConstraints = null;
            foreach (X509Extension ext in cert.Extensions)
            {
                if (ext.Oid != null && ext.Oid.Value == EnhancedKeyUsageOid)
                    ekuExtension = ext as X509EnhancedKeyUsageExtension;
                else if (ext.Oid != null && ext.Oid.Value == BasicConstraintsOid)
                    basicConstraints = ext as X509BasicConstraintsExtension;
            }

            if (ekuExtension == null)
                throw new InvalidOperationException("SideLanternVDD certificate is missing Enhanced Key Usage extension.");

            bool hasCodeSigning = false;
            int ekuCount = 0;
            foreach (Oid oid in ekuExtension.EnhancedKeyUsages)
            {
                ekuCount++;
                if (oid.Value == ServerAuthEkuOid)
                    throw new InvalidOperationException("SideLanternVDD certificate must not contain serverAuth EKU (" + ServerAuthEkuOid + ").");
                if (oid.Value == CodeSigningEkuOid)
                    hasCodeSigning = true;
            }
            if (!hasCodeSigning || ekuCount != 1)
                throw new InvalidOperationException("SideLanternVDD certificate must have strictly a single Code Signing EKU (" + CodeSigningEkuOid + ").");

            if (basicConstraints == null || basicConstraints.CertificateAuthority)
                throw new InvalidOperationException("SideLanternVDD certificate must be an end-entity certificate (CA=false).");

            valid = true;
            return cert;
        }
        finally
        {
            if (!valid)
                cert.Reset();
        }
    }

    private static void ResetCertificateCollection(X509Certificate2Collection collection)
    {
        if (collection == null)
            return;
        foreach (X509Certificate2 item in collection)
        {
            if (item != null)
                item.Reset();
        }
    }

    private static bool ImportCertIntoStore(StoreName storeName, X509Certificate2 cert)
    {
        string thumbprint = NormalizeThumbprint(cert.Thumbprint);
        var store = new X509Store(storeName, StoreLocation.LocalMachine);
        store.Open(OpenFlags.ReadWrite);
        X509Certificate2Collection existing = null;
        try
        {
            existing = store.Certificates.Find(X509FindType.FindByThumbprint, thumbprint, false);
            if (existing.Count > 0)
                return false;
            store.Add(cert);
            return true;
        }
        finally
        {
            ResetCertificateCollection(existing);
            store.Close();
        }
    }

    private static bool RemoveCertFromStore(StoreName storeName, string thumbprint)
    {
        string normalized = NormalizeThumbprint(thumbprint);
        if (!Sha1ThumbprintRegex.IsMatch(normalized))
            return true;

        bool removedAll = true;
        var store = new X509Store(storeName, StoreLocation.LocalMachine);
        X509Certificate2Collection existing = null;
        try
        {
            store.Open(OpenFlags.ReadWrite);
            existing = store.Certificates.Find(X509FindType.FindByThumbprint, normalized, false);
            foreach (X509Certificate2 match in existing)
            {
                try
                {
                    store.Remove(match);
                }
                catch (CryptographicException error)
                {
                    Console.Error.WriteLine("Could not remove certificate " + normalized + " from LocalMachine\\" + storeName + ": " + error.Message);
                    removedAll = false;
                }
                catch (SecurityException error)
                {
                    Console.Error.WriteLine("Could not remove certificate " + normalized + " from LocalMachine\\" + storeName + ": " + error.Message);
                    removedAll = false;
                }
            }
            return removedAll;
        }
        catch (CryptographicException error)
        {
            Console.Error.WriteLine("Could not open LocalMachine\\" + storeName + " to remove certificate " + normalized + ": " + error.Message);
            return false;
        }
        catch (SecurityException error)
        {
            Console.Error.WriteLine("Could not open LocalMachine\\" + storeName + " to remove certificate " + normalized + ": " + error.Message);
            return false;
        }
        finally
        {
            ResetCertificateCollection(existing);
            store.Close();
        }
    }

    private static bool NodeMatchesHardwareIds(uint node, string[] targetIds)
    {
        var ids = new byte[4096];
        uint length = (uint)ids.Length;
        uint type;
        if (CM_Get_DevNode_Registry_Property(node, 2, out type, ids, ref length, 0) != 0 || length > ids.Length)
            return false;
        foreach (string id in Encoding.Unicode.GetString(ids, 0, (int)length).Split('\0'))
        {
            foreach (string target in targetIds)
            {
                if (String.Equals(id, target, StringComparison.OrdinalIgnoreCase))
                    return true;
            }
        }
        return false;
    }

    private static string TryReadDriverInfPath(IntPtr devices, ref DeviceInfo device)
    {
        DevPropKey key = DriverInfPathPropertyKey;
        uint propertyType;
        uint required;
        SetupDiGetDevicePropertyW(devices, ref device, ref key, out propertyType, null, 0, out required, 0);
        if (required == 0 || Marshal.GetLastWin32Error() != ErrorInsufficientBuffer)
            return null;

        var buffer = new byte[required];
        if (!SetupDiGetDevicePropertyW(devices, ref device, ref key, out propertyType, buffer, required, out required, 0))
            return null;
        if (propertyType != DevPropTypeString)
            return null;

        string value = Encoding.Unicode.GetString(buffer, 0, (int)required).TrimEnd('\0').Trim();
        if (!OemInfNameRegex.IsMatch(value))
            return null;
        return value.ToLowerInvariant();
    }

    private static string[] CollectDeviceDriverInfPaths(string[] hardwareIds)
    {
        var result = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        Guid classGuid = DisplayClassGuid;
        IntPtr devices = SetupDiGetClassDevs(ref classGuid, null, IntPtr.Zero, 0);
        if (devices == InvalidHandle)
            return new string[0];
        try
        {
            for (uint index = 0; ; index++)
            {
                var device = new DeviceInfo { Size = (uint)Marshal.SizeOf(typeof(DeviceInfo)) };
                if (!SetupDiEnumDeviceInfo(devices, index, ref device))
                    break;
                if (!NodeMatchesHardwareIds(device.DeviceInstance, hardwareIds))
                    continue;
                string infName = TryReadDriverInfPath(devices, ref device);
                if (!String.IsNullOrEmpty(infName))
                    result.Add(infName);
            }
        }
        finally
        {
            SetupDiDestroyDeviceInfoList(devices);
        }
        return new List<string>(result).ToArray();
    }

    private static bool InfFileMatchesDriver(string infPath, string[] requiredTokens)
    {
        try
        {
            if ((File.GetAttributes(infPath) & FileAttributes.ReparsePoint) != 0)
                return false;
            string content;
            using (var reader = new StreamReader(infPath, Encoding.UTF8, true))
            {
                content = reader.ReadToEnd();
            }
            foreach (string token in requiredTokens)
            {
                if (content.IndexOf(token, StringComparison.OrdinalIgnoreCase) < 0)
                    return false;
            }
            return true;
        }
        catch (IOException)
        {
            return false;
        }
        catch (UnauthorizedAccessException)
        {
            return false;
        }
    }

    private static string[] FindMatchingOemInfFiles(string[] hardwareIds, string[] requiredInfTokens, string extraCandidateInf)
    {
        var matched = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        string infDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows), "INF");

        foreach (string infName in CollectDeviceDriverInfPaths(hardwareIds))
        {
            string fullPath = Path.Combine(infDir, infName);
            if (!File.Exists(fullPath) || InfFileMatchesDriver(fullPath, requiredInfTokens))
                matched.Add(infName.ToLowerInvariant());
        }

        if (!String.IsNullOrWhiteSpace(extraCandidateInf) && OemInfNameRegex.IsMatch(extraCandidateInf.Trim()))
        {
            string candidateName = extraCandidateInf.Trim().ToLowerInvariant();
            string candidatePath = Path.Combine(infDir, candidateName);
            if (File.Exists(candidatePath) && InfFileMatchesDriver(candidatePath, requiredInfTokens))
                matched.Add(candidateName);
        }

        if (Directory.Exists(infDir))
        {
            string[] files;
            try
            {
                files = Directory.GetFiles(infDir, "oem*.inf");
            }
            catch (IOException)
            {
                files = new string[0];
            }
            catch (UnauthorizedAccessException)
            {
                files = new string[0];
            }

            foreach (string fullPath in files)
            {
                string fileName = Path.GetFileName(fullPath);
                if (!OemInfNameRegex.IsMatch(fileName))
                    continue;
                if (InfFileMatchesDriver(fullPath, requiredInfTokens))
                    matched.Add(fileName.ToLowerInvariant());
            }
        }

        var list = new List<string>(matched);
        list.Sort(StringComparer.OrdinalIgnoreCase);
        return list.ToArray();
    }

    private static bool RemoveDevicesMatchingHardwareIds(string[] hardwareIds, ref bool rebootRequired, ref int failures)
    {
        bool removedAny = false;
        Guid classGuid = DisplayClassGuid;
        IntPtr devices = SetupDiGetClassDevs(ref classGuid, null, IntPtr.Zero, 0);
        if (devices == InvalidHandle)
        {
            int err = Marshal.GetLastWin32Error();
            Console.Error.WriteLine("SetupDiGetClassDevs failed while removing virtual display device (" + err + ").");
            failures++;
            return false;
        }

        try
        {
            for (uint index = 0; ; index++)
            {
                var device = new DeviceInfo { Size = (uint)Marshal.SizeOf(typeof(DeviceInfo)) };
                if (!SetupDiEnumDeviceInfo(devices, index, ref device))
                {
                    int err = Marshal.GetLastWin32Error();
                    if (err != NoMoreItems)
                    {
                        Console.Error.WriteLine("SetupDiEnumDeviceInfo failed (" + err + ").");
                        failures++;
                    }
                    break;
                }
                if (!NodeMatchesHardwareIds(device.DeviceInstance, hardwareIds))
                    continue;

                bool needReboot = false;
                bool ok;
                try
                {
                    ok = DiUninstallDevice(IntPtr.Zero, devices, ref device, 0, out needReboot);
                }
                catch (EntryPointNotFoundException)
                {
                    ok = SetupDiCallClassInstaller(RemoveDevice, devices, ref device);
                }

                if (ok)
                {
                    removedAny = true;
                    if (needReboot)
                        rebootRequired = true;
                }
                else
                {
                    int err = Marshal.GetLastWin32Error();
                    // Fallback to DIF_REMOVE class installer if DiUninstallDevice failed.
                    if (SetupDiCallClassInstaller(RemoveDevice, devices, ref device))
                    {
                        removedAny = true;
                    }
                    else
                    {
                        Console.Error.WriteLine("Failed to remove virtual display device node (" + err + ").");
                        failures++;
                    }
                }
            }
        }
        finally
        {
            SetupDiDestroyDeviceInfoList(devices);
        }

        return removedAny;
    }

    private static string[] UninstallOemInfPackages(string[] infNames, ref int failures)
    {
        var failedInfs = new List<string>();
        foreach (string infName in infNames)
        {
            if (!OemInfNameRegex.IsMatch(infName))
                continue;
            if (!SetupUninstallOEMInfW(infName, SuoiForceDelete, IntPtr.Zero))
            {
                int err = Marshal.GetLastWin32Error();
                // ERROR_FILE_NOT_FOUND (2) means already removed.
                if (err != 2)
                {
                    Console.Error.WriteLine("SetupUninstallOEMInfW failed for " + infName + " (" + err + ").");
                    failedInfs.Add(infName.ToLowerInvariant());
                    failures++;
                }
            }
        }
        return failedInfs.ToArray();
    }

    private static void RecordInstalledMetadata(ManifestInfo manifest, string installedInf)
    {
        using (var baseKey = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
        using (var key = baseKey.CreateSubKey(SideLanternRegistryKey))
        {
            var thumbprints = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            string existingSingle = key.GetValue("CertThumbprint") as string;
            AddThumbprints(thumbprints, existingSingle);
            string existingList = key.GetValue("ManagedCertThumbprints") as string;
            AddThumbprints(thumbprints, existingList);
            AddThumbprints(thumbprints, manifest.CertThumbprint);

            var ordered = new List<string>(thumbprints);
            ordered.Sort(StringComparer.OrdinalIgnoreCase);

            key.SetValue("ManagedBy", SideLanternManagerValue, RegistryValueKind.String);
            key.SetValue("InstalledBySideLantern", 1, RegistryValueKind.DWord);
            if (!String.IsNullOrEmpty(manifest.Version))
            {
                key.SetValue("InstalledVersion", manifest.Version, RegistryValueKind.String);
                key.SetValue("DriverVersion", manifest.Version, RegistryValueKind.String);
            }
            key.SetValue("CertThumbprint", manifest.CertThumbprint, RegistryValueKind.String);
            key.SetValue("ManagedCertThumbprints", String.Join(",", ordered.ToArray()), RegistryValueKind.String);
            if (!String.IsNullOrEmpty(installedInf) && OemInfNameRegex.IsMatch(installedInf))
                key.SetValue("InstalledInf", installedInf.ToLowerInvariant(), RegistryValueKind.String);
        }
    }

    private static void AddThumbprints(HashSet<string> target, string commaSeparated)
    {
        if (String.IsNullOrWhiteSpace(commaSeparated))
            return;
        foreach (string part in commaSeparated.Split(','))
        {
            string normalized = NormalizeThumbprint(part);
            if (Sha1ThumbprintRegex.IsMatch(normalized))
                target.Add(normalized);
        }
    }

    internal static int Status()
    {
        ProbeVirtualDisplay.AdapterNodeStatus status = ProbeVirtualDisplay.QuerySideLanternStatus(0);
        if (!status.Found) return 10;
        if (!status.Healthy) return 21;
        return 0;
    }

    internal static int Install(string package)
    {
        if (String.IsNullOrWhiteSpace(package) || !Directory.Exists(package))
            throw new DirectoryNotFoundException("SideLanternVDD package directory is missing: " + package);
        if ((File.GetAttributes(package) & FileAttributes.ReparsePoint) != 0)
            throw new InvalidOperationException("SideLanternVDD package directory cannot be a reparse point: " + package);

        ManifestInfo manifest = LoadAndValidateManifest(package);
        string infPath = Path.Combine(package, InfFileName);
        string cerPath = Path.Combine(package, CerFileName);

        bool addedToRoot = false;
        bool addedToTrustedPublisher = false;
        X509Certificate2 cert = LoadAndValidateCertificate(cerPath, manifest);
        try
        {
            addedToRoot = ImportCertIntoStore(StoreName.Root, cert);
            addedToTrustedPublisher = ImportCertIntoStore(StoreName.TrustedPublisher, cert);

            bool deviceAlreadyExists = ProbeVirtualDisplay.FindSideLanternAdapterInstanceIds(0).Length > 0;
            IntPtr createdDevices = InvalidHandle;
            var createdDevice = new DeviceInfo { Size = (uint)Marshal.SizeOf(typeof(DeviceInfo)) };
            bool registeredNew = false;

            try
            {
                if (!deviceAlreadyExists)
                {
                    Guid displayClass = DisplayClassGuid;
                    createdDevices = SetupDiCreateDeviceInfoList(ref displayClass, IntPtr.Zero);
                    if (createdDevices == InvalidHandle)
                        throw new Win32Exception(Marshal.GetLastWin32Error());

                    byte[] ids = Encoding.Unicode.GetBytes(SideLanternHardwareId + "\0\0");
                    if (!SetupDiCreateDeviceInfo(createdDevices, SideLanternDeviceName, ref displayClass,
                            SideLanternDeviceDescription, IntPtr.Zero, GenerateInstanceId, ref createdDevice) ||
                        !SetupDiSetDeviceRegistryProperty(createdDevices, ref createdDevice, HardwareIdsProperty, ids, (uint)ids.Length) ||
                        !SetupDiCallClassInstaller(RegisterDevice, createdDevices, ref createdDevice))
                    {
                        throw new Win32Exception(Marshal.GetLastWin32Error());
                    }
                    registeredNew = true;
                }

                bool reboot;
                if (!UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, SideLanternHardwareId, infPath, InstallFlagForce, out reboot))
                    throw new Win32Exception(Marshal.GetLastWin32Error());
                registeredNew = false;

                string[] infPaths = CollectDeviceDriverInfPaths(ProbeVirtualDisplay.SideLanternHardwareIds);
                string installedInf = infPaths.Length > 0 ? infPaths[0] : null;
                RecordInstalledMetadata(manifest, installedInf);
                return reboot ? 3010 : 0;
            }
            catch
            {
                if (registeredNew && createdDevices != InvalidHandle)
                {
                    if (!SetupDiCallClassInstaller(RemoveDevice, createdDevices, ref createdDevice))
                        Console.Error.WriteLine("Could not remove the newly created SideLanternVDD device after install failed.");
                }
                if (!deviceAlreadyExists)
                {
                    if (addedToTrustedPublisher) RemoveCertFromStore(StoreName.TrustedPublisher, manifest.CertThumbprint);
                    if (addedToRoot) RemoveCertFromStore(StoreName.Root, manifest.CertThumbprint);
                }
                throw;
            }
            finally
            {
                if (createdDevices != InvalidHandle)
                    SetupDiDestroyDeviceInfoList(createdDevices);
            }
        }
        finally
        {
            cert.Reset();
        }
    }

    private static HashSet<string> ReadHidManagedCertThumbprints()
    {
        var shared = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        try
        {
            using (var baseKey = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
            using (var key = baseKey.OpenSubKey(SideLanternHidRegistryKey))
            {
                if (key != null)
                {
                    AddThumbprints(shared, key.GetValue("CertThumbprint") as string);
                    AddThumbprints(shared, key.GetValue("ManagedCertThumbprints") as string);
                }
            }
        }
        catch (SecurityException) { }
        catch (IOException) { }
        return shared;
    }

    internal static int Uninstall()
    {
        bool managed = false;
        string installedInf = null;
        var thumbprints = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        using (var baseKey = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
        using (var key = baseKey.OpenSubKey(SideLanternRegistryKey))
        {
            if (key != null)
            {
                string managedBy = key.GetValue("ManagedBy") as string;
                object installedFlag = key.GetValue("InstalledBySideLantern");
                managed = String.Equals(managedBy, SideLanternManagerValue, StringComparison.OrdinalIgnoreCase) ||
                    (installedFlag is int && (int)installedFlag == 1);
                installedInf = key.GetValue("InstalledInf") as string;
                AddThumbprints(thumbprints, key.GetValue("CertThumbprint") as string);
                AddThumbprints(thumbprints, key.GetValue("ManagedCertThumbprints") as string);
            }
        }

        bool hasDevice = ProbeVirtualDisplay.FindSideLanternAdapterInstanceIds(0).Length > 0;
        if (!managed && !hasDevice)
            return 0;

        string[] oemInfs = FindMatchingOemInfFiles(
            ProbeVirtualDisplay.SideLanternHardwareIds,
            new[] { SideLanternHardwareId, DllFileName, CatFileName },
            installedInf);

        bool rebootRequired = false;
        int failures = 0;

        RemoveDevicesMatchingHardwareIds(ProbeVirtualDisplay.SideLanternHardwareIds, ref rebootRequired, ref failures);
        string[] failedInfs = UninstallOemInfPackages(oemInfs, ref failures);

        HashSet<string> hidThumbprints = ReadHidManagedCertThumbprints();
        var remainingThumbprints = new List<string>();
        foreach (string thumbprint in thumbprints)
        {
            if (hidThumbprints.Contains(thumbprint))
                continue;
            bool rootRemoved = RemoveCertFromStore(StoreName.Root, thumbprint);
            bool publisherRemoved = RemoveCertFromStore(StoreName.TrustedPublisher, thumbprint);
            if (!rootRemoved)
                failures++;
            if (!publisherRemoved)
                failures++;
            if (!rootRemoved || !publisherRemoved)
                remainingThumbprints.Add(thumbprint.ToUpperInvariant());
        }
        remainingThumbprints.Sort(StringComparer.OrdinalIgnoreCase);

        if (failures > 0)
        {
            // Retain HKLM\SOFTWARE\SideLantern\VDD on partial failure so a retry can clean up remaining artifacts.
            Console.Error.WriteLine("Retaining HKLM\\" + SideLanternRegistryKey + " because " + failures + " uninstall step(s) failed; retry uninstall to finish cleanup.");
            try
            {
                using (var baseKey = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
                using (var key = baseKey.OpenSubKey(SideLanternRegistryKey, true))
                {
                    if (key != null)
                    {
                        key.SetValue("ManagedBy", SideLanternManagerValue, RegistryValueKind.String);
                        key.SetValue("InstalledBySideLantern", 1, RegistryValueKind.DWord);
                        key.SetValue("ManagedCertThumbprints", String.Join(",", remainingThumbprints.ToArray()), RegistryValueKind.String);
                        if (remainingThumbprints.Count > 0)
                            key.SetValue("CertThumbprint", remainingThumbprints[0], RegistryValueKind.String);
                        else
                            key.DeleteValue("CertThumbprint", false);

                        if (failedInfs.Length > 0)
                            key.SetValue("InstalledInf", failedInfs[0], RegistryValueKind.String);
                        else
                            key.DeleteValue("InstalledInf", false);
                    }
                }
            }
            catch (SecurityException error)
            {
                Console.Error.WriteLine("Could not update retained registry tracking key: " + error.Message);
            }
            catch (UnauthorizedAccessException error)
            {
                Console.Error.WriteLine("Could not update retained registry tracking key: " + error.Message);
            }
            return 1;
        }

        using (var baseKey = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
        {
            baseKey.DeleteSubKeyTree(SideLanternRegistryKey, false);
        }

        return rebootRequired ? 3010 : 0;
    }

    private static string ConfiguredLegacyConfigDirectory()
    {
        using (var baseKey = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
        using (var key = baseKey.OpenSubKey(LegacyMttRegistryKey))
        {
            if (key == null) return null;
            string value = key.GetValue("VDDPATH") as string;
            if (String.IsNullOrWhiteSpace(value)) return null;
            return value.Trim();
        }
    }

    private static bool PathExists(string path)
    {
        if (String.IsNullOrWhiteSpace(path)) return false;
        try
        {
            File.GetAttributes(path);
            return true;
        }
        catch (FileNotFoundException) { return false; }
        catch (DirectoryNotFoundException) { return false; }
        catch (ArgumentException) { return false; }
        catch (NotSupportedException) { return false; }
        catch (PathTooLongException) { return false; }
    }

    private static string NormalizeDirectoryPath(string path)
    {
        if (String.IsNullOrWhiteSpace(path)) return null;
        try
        {
            string trimmed = path.Trim();
            while (trimmed.Length > 3 && trimmed.EndsWith("\\", StringComparison.Ordinal))
                trimmed = trimmed.Substring(0, trimmed.Length - 1);
            return Path.GetFullPath(trimmed);
        }
        catch (ArgumentException) { return null; }
        catch (NotSupportedException) { return null; }
        catch (PathTooLongException) { return null; }
        catch (SecurityException) { return null; }
    }

    private static bool IsHistoricalBundledSettingsDigest(string digest)
    {
        foreach (string known in HistoricalBundledSettingsDigests)
        {
            if (String.Equals(digest, known, StringComparison.OrdinalIgnoreCase))
                return true;
        }
        return false;
    }

    private static bool CheckUninstallHiveForStandaloneControl(RegistryHive hive, RegistryView view)
    {
        try
        {
            using (var baseKey = RegistryKey.OpenBaseKey(hive, view))
            {
                string[] paths = hive == RegistryHive.CurrentUser
                    ? new[] { UninstallRegistryPaths[0] }
                    : UninstallRegistryPaths;

                foreach (string path in paths)
                {
                    using (var uninstallKey = baseKey.OpenSubKey(path))
                    {
                        if (uninstallKey == null) continue;
                        foreach (string subName in uninstallKey.GetSubKeyNames())
                        {
                            try
                            {
                                using (var entry = uninstallKey.OpenSubKey(subName))
                                {
                                    if (entry == null) continue;
                                    string displayName = entry.GetValue("DisplayName") as string;
                                    if (String.IsNullOrWhiteSpace(displayName)) continue;
                                    if (displayName.IndexOf("SideLantern", StringComparison.OrdinalIgnoreCase) >= 0)
                                        continue;
                                    if (displayName.IndexOf("Virtual Driver Control", StringComparison.OrdinalIgnoreCase) >= 0 ||
                                        displayName.IndexOf("Virtual Display Driver", StringComparison.OrdinalIgnoreCase) >= 0 ||
                                        displayName.IndexOf("VirtualDisplayDriver", StringComparison.OrdinalIgnoreCase) >= 0)
                                    {
                                        return true;
                                    }
                                }
                            }
                            catch (SecurityException) { }
                            catch (UnauthorizedAccessException) { }
                        }
                    }
                }
            }
        }
        catch (SecurityException) { }
        catch (UnauthorizedAccessException) { }
        return false;
    }

    private static bool IsStandaloneVirtualDriverControlInstalled()
    {
        if (CheckUninstallHiveForStandaloneControl(RegistryHive.LocalMachine, RegistryView.Registry64) ||
            CheckUninstallHiveForStandaloneControl(RegistryHive.LocalMachine, RegistryView.Registry32) ||
            CheckUninstallHiveForStandaloneControl(RegistryHive.CurrentUser, RegistryView.Default))
        {
            return true;
        }

        var candidateDirs = new List<string>();
        candidateDirs.Add(LegacyConfigDirectory);
        string configured = NormalizeDirectoryPath(ConfiguredLegacyConfigDirectory());
        if (!String.IsNullOrEmpty(configured))
            candidateDirs.Add(configured);

        string programFiles = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
        string programFilesX86 = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86);
        string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        if (!String.IsNullOrEmpty(programFiles))
        {
            candidateDirs.Add(Path.Combine(programFiles, "Virtual Driver Control"));
            candidateDirs.Add(Path.Combine(programFiles, "VirtualDisplayDriver"));
        }
        if (!String.IsNullOrEmpty(programFilesX86))
        {
            candidateDirs.Add(Path.Combine(programFilesX86, "Virtual Driver Control"));
            candidateDirs.Add(Path.Combine(programFilesX86, "VirtualDisplayDriver"));
        }
        if (!String.IsNullOrEmpty(localAppData))
        {
            candidateDirs.Add(Path.Combine(localAppData, "Programs", "Virtual Driver Control"));
        }

        foreach (string dir in candidateDirs)
        {
            if (String.IsNullOrEmpty(dir) || !PathExists(dir))
                continue;
            foreach (string exe in StandaloneControlExecutables)
            {
                if (PathExists(Path.Combine(dir, exe)))
                    return true;
            }
        }
        return false;
    }

    internal static int ClassifyLegacyMttVdd()
    {
        // Exit 0: no MttVDD device present.
        if (ProbeVirtualDisplay.FindMttAdapterInstanceIds(0).Length == 0)
            return 0;

        // Exit 11: standalone Virtual Driver Control present -> always prompt user.
        if (IsStandaloneVirtualDriverControlInstalled())
            return 11;

        var candidateDirs = new List<string>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        string defaultDir = NormalizeDirectoryPath(LegacyConfigDirectory);
        if (!String.IsNullOrEmpty(defaultDir) && seen.Add(defaultDir))
            candidateDirs.Add(defaultDir);
        string configuredDir = NormalizeDirectoryPath(ConfiguredLegacyConfigDirectory());
        if (!String.IsNullOrEmpty(configuredDir) && seen.Add(configuredDir))
            candidateDirs.Add(configuredDir);

        bool matchedHistoricalXml = false;
        foreach (string dir in candidateDirs)
        {
            if (!PathExists(dir))
                continue;
            if (PathExists(Path.Combine(dir, LegacyOptionsFileName)))
                return 11;

            string xmlPath = Path.Combine(dir, SettingsFileName);
            if (!PathExists(xmlPath))
                continue;
            try
            {
                if ((File.GetAttributes(xmlPath) & FileAttributes.ReparsePoint) != 0)
                    return 11;
                string digest = ComputeSha256Hex(xmlPath);
                if (!IsHistoricalBundledSettingsDigest(digest))
                    return 11;
                matchedHistoricalXml = true;
            }
            catch (IOException)
            {
                return 11;
            }
            catch (UnauthorizedAccessException)
            {
                return 11;
            }
        }

        // Exit 10: AUTO_CLEAN only when XML matched one of the 4 historical SideLantern digests.
        // Missing XML is conservatively classified as PROMPT_USER (11).
        return matchedHistoricalXml ? 10 : 11;
    }

    private static bool DirectoryTreeContainsReparsePoint(string rootDir)
    {
        var pending = new Stack<string>();
        pending.Push(rootDir);
        while (pending.Count > 0)
        {
            string current = pending.Pop();
            if ((File.GetAttributes(current) & FileAttributes.ReparsePoint) != 0)
                return true;
            foreach (string file in Directory.GetFiles(current))
            {
                if ((File.GetAttributes(file) & FileAttributes.ReparsePoint) != 0)
                    return true;
            }
            foreach (string subDir in Directory.GetDirectories(current))
            {
                if ((File.GetAttributes(subDir) & FileAttributes.ReparsePoint) != 0)
                    return true;
                pending.Push(subDir);
            }
        }
        return false;
    }

    private static void TryRemoveLegacyConfigDirectory()
    {
        if (!PathExists(LegacyConfigDirectory))
            return;
        try
        {
            ProtectedInstallPath.Verify(LegacyConfigDirectory);
            if (DirectoryTreeContainsReparsePoint(LegacyConfigDirectory))
            {
                Console.Error.WriteLine("Skipping removal of " + LegacyConfigDirectory + " because it contains a reparse point.");
                return;
            }
            Directory.Delete(LegacyConfigDirectory, true);
        }
        catch (IOException error)
        {
            Console.Error.WriteLine("Skipping removal of " + LegacyConfigDirectory + ": " + error.Message);
        }
        catch (UnauthorizedAccessException error)
        {
            Console.Error.WriteLine("Skipping removal of " + LegacyConfigDirectory + ": " + error.Message);
        }
        catch (InvalidOperationException error)
        {
            Console.Error.WriteLine("Skipping removal of " + LegacyConfigDirectory + ": " + error.Message);
        }
    }

    internal static int CleanupLegacyMttVdd()
    {
        string[] oemInfs = FindMatchingOemInfFiles(
            ProbeVirtualDisplay.MttHardwareIds,
            new[] { LegacyMttHardwareId, "MttVDD.dll" },
            null);

        bool rebootRequired = false;
        int failures = 0;

        RemoveDevicesMatchingHardwareIds(ProbeVirtualDisplay.MttHardwareIds, ref rebootRequired, ref failures);
        UninstallOemInfPackages(oemInfs, ref failures);
        TryRemoveLegacyConfigDirectory();

        if (failures > 0)
            return 1;
        return rebootRequired ? 3010 : 0;
    }
}
