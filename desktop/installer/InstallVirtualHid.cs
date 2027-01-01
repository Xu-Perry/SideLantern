using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Security;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using Microsoft.Win32;

internal static class InstallVirtualHid
{
    private const string SideLanternHardwareId = @"Root\SideLantern\HID";
    private const string SideLanternSlotHardwareId = @"SWD\SideLantern\HID_Slot";
    private const string SideLanternDualSenseSlotHardwareId = @"SWD\SideLantern\HID_DualSense";
    private const string SideLanternDeviceName = "SideLanternHID";
    private const string SideLanternDeviceDescription = "SideLantern Virtual Gamepad Controller";
    private const string SideLanternRegistryKey = @"SOFTWARE\SideLantern\HID";
    private const string SideLanternVddRegistryKey = @"SOFTWARE\SideLantern\VDD";
    private const string SideLanternManagerValue = "SideLantern";

    private const string InfFileName = "SideLanternHID.inf";
    private const string DllFileName = "SideLanternHID.dll";
    private const string CatFileName = "sidelanternhid.cat";
    private const string CerFileName = "SideLanternHID.cer";
    private const string ManifestFileName = "manifest.json";

    private const string CodeSigningEkuOid = "1.3.6.1.5.5.7.3.3";
    private const string ServerAuthEkuOid = "1.3.6.1.5.5.7.3.1";
    private const string BasicConstraintsOid = "2.5.29.19";
    private const string EnhancedKeyUsageOid = "2.5.29.37";

    // Optional pin populated once the dedicated release Code-Signing certificate is finalized.
    private const string PinnedReleaseCertThumbprint = "";

    private static readonly string[] ControlHardwareIds = new[] { SideLanternHardwareId };
    private static readonly string[] SlotHardwareIds = new[] { SideLanternSlotHardwareId, SideLanternDualSenseSlotHardwareId };
    private static readonly string[] AllHidHardwareIds = new[] { SideLanternSlotHardwareId, SideLanternDualSenseSlotHardwareId, SideLanternHardwareId };

    private static readonly Regex OemInfNameRegex = new Regex(@"^oem\d+\.inf$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
    private static readonly Regex Sha1ThumbprintRegex = new Regex(@"^[0-9A-F]{40}$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);

    private const uint DigcfPresent = 2;
    private const uint DigcfAllClasses = 4;
    private const uint GenerateInstanceId = 1;
    private const uint HardwareIdsProperty = 1;
    private const uint RegisterDevice = 0x19;
    private const uint RemoveDevice = 5;
    private const uint InstallFlagForce = 0x00000001;
    private const uint SuoiForceDelete = 0x00000001;
    private const uint DevPropTypeString = 18;
    private const uint DnHasProblem = 0x00000400;
    private const uint CmProbDisabled = 22;
    private const int NoMoreItems = 259;
    private const int ErrorInsufficientBuffer = 122;
    private static readonly IntPtr InvalidHandle = new IntPtr(-1);
    private static readonly Guid HidClassGuid = new Guid("745a17a0-74d3-11d0-b6fe-00a0c90f57da");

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
    private static extern IntPtr SetupDiGetClassDevs(IntPtr classGuid, string enumerator, IntPtr parent, uint flags);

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

    [DllImport("cfgmgr32.dll")]
    private static extern uint CM_Get_DevNode_Status(out uint status, out uint problemNumber, uint devInst, uint flags);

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
            throw new FileNotFoundException("Required SideLanternHID file is missing.", path);
        if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
            throw new InvalidOperationException("SideLanternHID package file cannot be a reparse point: " + path);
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
            throw new InvalidOperationException("SideLanternHID manifest hardwareId mismatch: " + info.HardwareId);
        if (!Sha1ThumbprintRegex.IsMatch(info.CertThumbprint))
            throw new InvalidOperationException("SideLanternHID manifest certThumbprint is invalid.");

        if (!root.TryGetValue("sha256", out value) || !(value is Dictionary<string, object>))
            throw new InvalidOperationException("SideLanternHID manifest is missing sha256 digests.");

        var shaObj = (Dictionary<string, object>)value;
        foreach (var entry in shaObj)
        {
            if (String.IsNullOrWhiteSpace(entry.Key) ||
                entry.Key.IndexOf('/') >= 0 ||
                entry.Key.IndexOf('\\') >= 0 ||
                entry.Key == "." ||
                entry.Key == "..")
            {
                throw new InvalidOperationException("SideLanternHID manifest contains an invalid file path: " + entry.Key);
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
                throw new InvalidOperationException("SideLanternHID manifest is missing SHA-256 for " + name);
            string actual = ComputeSha256Hex(fullPath);
            if (!String.Equals(actual, expected, StringComparison.OrdinalIgnoreCase))
                throw new InvalidOperationException("SideLanternHID integrity check failed for " + name);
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
                    throw new InvalidOperationException("SideLanternHID integrity check failed for " + optionalName);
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
                throw new InvalidOperationException("SideLanternHID certificate thumbprint does not match manifest.json.");

            if (!String.IsNullOrEmpty(PinnedReleaseCertThumbprint) &&
                !String.Equals(thumbprint, NormalizeThumbprint(PinnedReleaseCertThumbprint), StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidOperationException("SideLanternHID certificate thumbprint does not match the pinned release certificate.");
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
                throw new InvalidOperationException("SideLanternHID certificate is missing Enhanced Key Usage extension.");

            bool hasCodeSigning = false;
            int ekuCount = 0;
            foreach (Oid oid in ekuExtension.EnhancedKeyUsages)
            {
                ekuCount++;
                if (oid.Value == ServerAuthEkuOid)
                    throw new InvalidOperationException("SideLanternHID certificate must not contain serverAuth EKU (" + ServerAuthEkuOid + ").");
                if (oid.Value == CodeSigningEkuOid)
                    hasCodeSigning = true;
            }
            if (!hasCodeSigning || ekuCount != 1)
                throw new InvalidOperationException("SideLanternHID certificate must have strictly a single Code Signing EKU (" + CodeSigningEkuOid + ").");

            if (basicConstraints == null || basicConstraints.CertificateAuthority)
                throw new InvalidOperationException("SideLanternHID certificate must be an end-entity certificate (CA=false).");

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

    private static int ProbeControlNode(uint flags, out bool hasDisabledOrProblem)
    {
        hasDisabledOrProblem = false;
        IntPtr devices = SetupDiGetClassDevs(IntPtr.Zero, null, IntPtr.Zero, DigcfAllClasses | flags);
        if (devices == InvalidHandle)
            return 0;
        int count = 0;
        try
        {
            for (uint index = 0; ; index++)
            {
                var device = new DeviceInfo { Size = (uint)Marshal.SizeOf(typeof(DeviceInfo)) };
                if (!SetupDiEnumDeviceInfo(devices, index, ref device))
                    break;
                if (!NodeMatchesHardwareIds(device.DeviceInstance, ControlHardwareIds))
                    continue;
                count++;
                if ((flags & DigcfPresent) != 0)
                {
                    uint status;
                    uint problem;
                    if (CM_Get_DevNode_Status(out status, out problem, device.DeviceInstance, 0) == 0 &&
                        (((status & DnHasProblem) != 0 && problem != 0) || problem == CmProbDisabled))
                    {
                        hasDisabledOrProblem = true;
                    }
                }
            }
        }
        finally
        {
            SetupDiDestroyDeviceInfoList(devices);
        }
        return count;
    }

    private static bool AnyDeviceMatchingHardwareIds(string[] hardwareIds, uint flags)
    {
        IntPtr devices = SetupDiGetClassDevs(IntPtr.Zero, null, IntPtr.Zero, DigcfAllClasses | flags);
        if (devices == InvalidHandle)
            return false;
        try
        {
            for (uint index = 0; ; index++)
            {
                var device = new DeviceInfo { Size = (uint)Marshal.SizeOf(typeof(DeviceInfo)) };
                if (!SetupDiEnumDeviceInfo(devices, index, ref device))
                    break;
                if (NodeMatchesHardwareIds(device.DeviceInstance, hardwareIds))
                    return true;
            }
        }
        finally
        {
            SetupDiDestroyDeviceInfoList(devices);
        }
        return false;
    }

    private static string[] CollectDeviceDriverInfPaths(string[] hardwareIds)
    {
        var result = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        IntPtr devices = SetupDiGetClassDevs(IntPtr.Zero, null, IntPtr.Zero, DigcfAllClasses);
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
        IntPtr devices = SetupDiGetClassDevs(IntPtr.Zero, null, IntPtr.Zero, DigcfAllClasses);
        if (devices == InvalidHandle)
        {
            int err = Marshal.GetLastWin32Error();
            Console.Error.WriteLine("SetupDiGetClassDevs failed while removing virtual gamepad device (" + err + ").");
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
                    if (SetupDiCallClassInstaller(RemoveDevice, devices, ref device))
                    {
                        removedAny = true;
                    }
                    else
                    {
                        Console.Error.WriteLine("Failed to remove virtual gamepad device node (" + err + ").");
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

    private static void CleanupStaleOemInfs(string activeInf)
    {
        if (String.IsNullOrEmpty(activeInf))
            return;

        string[] matching = FindMatchingOemInfFiles(
            AllHidHardwareIds,
            new[] { SideLanternHardwareId, DllFileName, CatFileName },
            null);

        var stale = new List<string>();
        foreach (string infName in matching)
        {
            if (!String.Equals(infName, activeInf, StringComparison.OrdinalIgnoreCase))
                stale.Add(infName);
        }
        if (stale.Count == 0)
            return;

        int ignoredFailures = 0;
        UninstallOemInfPackages(stale.ToArray(), ref ignoredFailures);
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

    private static HashSet<string> ReadVddManagedCertThumbprints()
    {
        var shared = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        try
        {
            using (var baseKey = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
            using (var key = baseKey.OpenSubKey(SideLanternVddRegistryKey))
            {
                if (key != null)
                {
                    AddThumbprints(shared, key.GetValue("CertThumbprint") as string);
                    AddThumbprints(shared, key.GetValue("ManagedCertThumbprints") as string);
                }
            }
        }
        catch (SecurityException) { }
        catch (UnauthorizedAccessException) { }
        return shared;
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
        bool hasProblem;
        int presentCount = ProbeControlNode(DigcfPresent, out hasProblem);
        if (presentCount > 0)
            return hasProblem ? 21 : 0;
        if (ProbeControlNode(0, out hasProblem) > 0)
            return 21;
        return 10;
    }

    private static bool IsInstalledDllMatching(string expectedSha256)
    {
        if (String.IsNullOrEmpty(expectedSha256))
            return false;
        try
        {
            string sysDir = Environment.GetFolderPath(Environment.SpecialFolder.System);
            if (String.IsNullOrEmpty(sysDir))
                return false;
            string installedDll = Path.Combine(sysDir, "drivers", "UMDF", DllFileName);
            if (!File.Exists(installedDll))
                return false;
            string actual = ComputeSha256Hex(installedDll);
            return String.Equals(actual, expectedSha256, StringComparison.OrdinalIgnoreCase);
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

    private static bool IsExclusiveSideLanternHidWudfHost(Process process)
    {
        bool hasSideLanternHid = false;
        try
        {
            foreach (ProcessModule module in process.Modules)
            {
                string fileName = module.FileName;
                if (String.IsNullOrEmpty(fileName))
                    continue;
                if (fileName.IndexOf(@"\drivers\umdf\", StringComparison.OrdinalIgnoreCase) < 0)
                    continue;
                string moduleName = Path.GetFileName(fileName);
                if (String.Equals(moduleName, DllFileName, StringComparison.OrdinalIgnoreCase))
                {
                    hasSideLanternHid = true;
                }
                else
                {
                    return false;
                }
            }
        }
        catch (Win32Exception)
        {
            return false;
        }
        catch (InvalidOperationException)
        {
            return false;
        }
        return hasSideLanternHid;
    }

    private static bool HasStaleWudfHostOlderThanInstalledDll()
    {
        string sysDir = Environment.GetFolderPath(Environment.SpecialFolder.System);
        if (String.IsNullOrEmpty(sysDir))
            return false;
        string installedDll = Path.Combine(sysDir, "drivers", "UMDF", DllFileName);
        if (!File.Exists(installedDll))
            return false;

        DateTime dllWriteUtc;
        try
        {
            dllWriteUtc = File.GetLastWriteTimeUtc(installedDll);
        }
        catch (IOException)
        {
            return false;
        }
        catch (UnauthorizedAccessException)
        {
            return false;
        }

        Process[] hosts = Process.GetProcessesByName("WUDFHost");
        try
        {
            foreach (Process host in hosts)
            {
                try
                {
                    if (!IsExclusiveSideLanternHidWudfHost(host))
                        continue;
                    if (host.StartTime.ToUniversalTime() < dllWriteUtc)
                        return true;
                }
                catch (Win32Exception) { }
                catch (InvalidOperationException) { }
            }
        }
        finally
        {
            foreach (Process host in hosts)
            {
                host.Dispose();
            }
        }
        return false;
    }

    private static void RecycleStaleWudfHostProcesses()
    {
        // Give UMDF up to 2.5s to tear down its host process cleanly after device removal.
        for (int attempt = 0; attempt < 10; attempt++)
        {
            bool anyRunning = false;
            Process[] hosts = Process.GetProcessesByName("WUDFHost");
            try
            {
                foreach (Process host in hosts)
                {
                    if (IsExclusiveSideLanternHidWudfHost(host))
                    {
                        anyRunning = true;
                        break;
                    }
                }
            }
            finally
            {
                foreach (Process host in hosts)
                {
                    host.Dispose();
                }
            }
            if (!anyRunning)
                return;
            Thread.Sleep(250);
        }

        // Legacy pooled SideLanternHID INF builds omit ProcessSharingDisabled, leaving an idle
        // WUDFHost.exe alive with the old DLL mapped in memory. Only terminate hosts that are
        // strictly dedicated to SideLanternHID.dll with zero other UMDF drivers loaded.
        Process[] lingering = Process.GetProcessesByName("WUDFHost");
        try
        {
            foreach (Process host in lingering)
            {
                if (!IsExclusiveSideLanternHidWudfHost(host))
                    continue;
                try
                {
                    host.Kill();
                    host.WaitForExit(5000);
                }
                catch (Win32Exception error)
                {
                    Console.Error.WriteLine("Could not recycle stale SideLanternHID WUDFHost (PID " + host.Id + "): " + error.Message);
                }
                catch (InvalidOperationException) { }
            }
        }
        finally
        {
            foreach (Process host in lingering)
            {
                host.Dispose();
            }
        }
    }

    internal static int Install(string package)
    {
        if (String.IsNullOrWhiteSpace(package) || !Directory.Exists(package))
            throw new DirectoryNotFoundException("SideLanternHID package directory is missing: " + package);
        if ((File.GetAttributes(package) & FileAttributes.ReparsePoint) != 0)
            throw new InvalidOperationException("SideLanternHID package directory cannot be a reparse point: " + package);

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

            bool deviceAlreadyExists = AnyDeviceMatchingHardwareIds(ControlHardwareIds, 0);
            bool hasProblem;
            ProbeControlNode(DigcfPresent, out hasProblem);
            string expectedDllSha;
            manifest.Sha256.TryGetValue(DllFileName, out expectedDllSha);
            bool needsCleanReimport = hasProblem || !IsInstalledDllMatching(expectedDllSha) || HasStaleWudfHostOlderThanInstalledDll();
            string[] existingOemInfs = FindMatchingOemInfFiles(
                AllHidHardwareIds,
                new[] { SideLanternHardwareId, DllFileName, CatFileName },
                null);
            bool hadExistingInstall = deviceAlreadyExists || existingOemInfs.Length > 0;
            bool rebootRequired = false;

            if (needsCleanReimport && hadExistingInstall)
            {
                int purgeFailures = 0;
                RemoveDevicesMatchingHardwareIds(SlotHardwareIds, ref rebootRequired, ref purgeFailures);
                RemoveDevicesMatchingHardwareIds(ControlHardwareIds, ref rebootRequired, ref purgeFailures);
                RecycleStaleWudfHostProcesses();
                UninstallOemInfPackages(existingOemInfs, ref purgeFailures);
                if (purgeFailures > 0)
                    Console.Error.WriteLine("Clean DriverStore purge completed with " + purgeFailures + " warning(s); proceeding with forced driver install.");
                deviceAlreadyExists = AnyDeviceMatchingHardwareIds(ControlHardwareIds, 0);
            }

            IntPtr createdDevices = InvalidHandle;
            var createdDevice = new DeviceInfo { Size = (uint)Marshal.SizeOf(typeof(DeviceInfo)) };
            bool registeredNew = false;

            try
            {
                if (!deviceAlreadyExists)
                {
                    Guid hidClass = HidClassGuid;
                    createdDevices = SetupDiCreateDeviceInfoList(ref hidClass, IntPtr.Zero);
                    if (createdDevices == InvalidHandle)
                        throw new Win32Exception(Marshal.GetLastWin32Error());

                    byte[] ids = Encoding.Unicode.GetBytes(SideLanternHardwareId + "\0\0");
                    if (!SetupDiCreateDeviceInfo(createdDevices, SideLanternDeviceName, ref hidClass,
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
                if (reboot)
                    rebootRequired = true;
                registeredNew = false;

                string[] infPaths = CollectDeviceDriverInfPaths(ControlHardwareIds);
                string installedInf = infPaths.Length > 0 ? infPaths[0] : null;
                RecordInstalledMetadata(manifest, installedInf);
                CleanupStaleOemInfs(installedInf);
                return rebootRequired ? 3010 : 0;
            }
            catch
            {
                if (registeredNew && createdDevices != InvalidHandle)
                {
                    if (!SetupDiCallClassInstaller(RemoveDevice, createdDevices, ref createdDevice))
                        Console.Error.WriteLine("Could not remove the newly created SideLanternHID device after install failed.");
                }
                if (!hadExistingInstall)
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

        bool hasDevice = AnyDeviceMatchingHardwareIds(AllHidHardwareIds, 0);
        if (!managed && !hasDevice)
            return 0;

        string[] oemInfs = FindMatchingOemInfFiles(
            AllHidHardwareIds,
            new[] { SideLanternHardwareId, DllFileName, CatFileName },
            installedInf);

        bool rebootRequired = false;
        int failures = 0;

        // Remove active dynamic slot nodes before removing the control node and driver package.
        RemoveDevicesMatchingHardwareIds(SlotHardwareIds, ref rebootRequired, ref failures);
        RemoveDevicesMatchingHardwareIds(ControlHardwareIds, ref rebootRequired, ref failures);
        string[] failedInfs = UninstallOemInfPackages(oemInfs, ref failures);

        HashSet<string> vddThumbprints = ReadVddManagedCertThumbprints();
        var remainingThumbprints = new List<string>();
        foreach (string thumbprint in thumbprints)
        {
            if (vddThumbprints.Contains(thumbprint))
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
            // Retain HKLM\SOFTWARE\SideLantern\HID on partial failure so a retry can clean up remaining artifacts.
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
}
