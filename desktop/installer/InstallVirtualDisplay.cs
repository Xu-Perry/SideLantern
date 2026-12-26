using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Security;
using System.Security.AccessControl;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Text;
using Microsoft.Win32;

internal static class InstallVirtualDisplay
{
    private const string HardwareId = @"Root\MttVDD";
    private const string VddRegistryKey = @"SOFTWARE\MikeTheTech\VirtualDisplayDriver";
    private const string DefaultConfigDirectory = @"C:\VirtualDisplayDriver";
    private const string SettingsFileName = "vdd_settings.xml";
    private const string LegacyOptionsFileName = "option.txt";
    // Known-broken 156-mode vdd_settings.xml digests shipped in commits 6041ca5c8 and b31c3f985
    // (exceeds MttVDD 25.7.23 / IddCx ~96 target-mode limit, causing IddCxMonitorArrival failure).
    private static readonly string[] KnownBrokenSettingsDigests = new[]
    {
        "1AF13E8DBA2D246DE4FBE5250D73F475AE2393F1C07828BE94C46C7580A3A44A",
        "A04A450AC87E18A4434C9AF509FCFCAD59F8B2EBFCDE2B76DDBB0C21A39CAA58"
    };
    private const uint DigcfPresent = 2;
    private const uint GenerateInstanceId = 1;
    private const uint HardwareIdsProperty = 1;
    private const uint RegisterDevice = 0x19;
    private const uint RemoveDevice = 5;
    private static readonly IntPtr InvalidHandle = new IntPtr(-1);
    private static readonly SecurityIdentifier Administrators = new SecurityIdentifier(WellKnownSidType.BuiltinAdministratorsSid, null);
    private static readonly SecurityIdentifier SystemAccount = new SecurityIdentifier(WellKnownSidType.LocalSystemSid, null);
    private static readonly SecurityIdentifier LocalServiceAccount = new SecurityIdentifier(WellKnownSidType.LocalServiceSid, null);
    private static readonly SecurityIdentifier UsersAccount = new SecurityIdentifier(WellKnownSidType.BuiltinUsersSid, null);

    [StructLayout(LayoutKind.Sequential)]
    private struct DeviceInfo
    {
        public uint Size;
        public Guid ClassGuid;
        public uint DeviceInstance;
        public IntPtr Reserved;
    }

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

    [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool UpdateDriverForPlugAndPlayDevices(IntPtr parent, string hardwareId, string infPath, uint flags,
        [MarshalAs(UnmanagedType.Bool)] out bool reboot);

    private static string ConfiguredConfigDirectory()
    {
        using (var baseKey = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
        using (var key = baseKey.OpenSubKey(VddRegistryKey))
        {
            if (key == null) return null;
            var value = key.GetValue("VDDPATH") as string;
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
        catch (FileNotFoundException)
        {
            return false;
        }
        catch (DirectoryNotFoundException)
        {
            return false;
        }
        catch (ArgumentException)
        {
            return false;
        }
        catch (NotSupportedException)
        {
            return false;
        }
        catch (PathTooLongException)
        {
            return false;
        }
    }

    private static bool HasExistingConfig(string directory)
    {
        if (String.IsNullOrWhiteSpace(directory)) return false;
        try
        {
            return PathExists(Path.Combine(directory, SettingsFileName)) ||
                PathExists(Path.Combine(directory, LegacyOptionsFileName));
        }
        catch (ArgumentException)
        {
            return false;
        }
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
        catch (ArgumentException)
        {
            return null;
        }
        catch (NotSupportedException)
        {
            return null;
        }
        catch (PathTooLongException)
        {
            return null;
        }
        catch (SecurityException)
        {
            return null;
        }
    }

    private static void CreateProtectedConfigDirectory(string path)
    {
        string full = ProtectedInstallPath.ValidateNew(path);
        var security = new DirectorySecurity();
        security.SetAccessRuleProtection(true, false);
        security.SetOwner(Administrators);
        security.AddAccessRule(new FileSystemAccessRule(Administrators, FileSystemRights.FullControl,
            InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
        security.AddAccessRule(new FileSystemAccessRule(SystemAccount, FileSystemRights.FullControl,
            InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
        // UMDF driver hosts (WUDFHost.exe) run under LOCAL SERVICE and need read access to vdd_settings.xml.
        security.AddAccessRule(new FileSystemAccessRule(LocalServiceAccount, FileSystemRights.ReadAndExecute,
            InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
        security.AddAccessRule(new FileSystemAccessRule(UsersAccount, FileSystemRights.ReadAndExecute,
            InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
        Directory.CreateDirectory(full, security);
        ProtectedInstallPath.Verify(full);
    }

    private static string ComputeSha256Hex(string path)
    {
        using (var file = File.OpenRead(path))
        using (var sha = SHA256.Create())
        {
            return BitConverter.ToString(sha.ComputeHash(file)).Replace("-", "");
        }
    }

    private static bool IsKnownBrokenSettingsDigest(string digest)
    {
        foreach (string broken in KnownBrokenSettingsDigests)
        {
            if (String.Equals(digest, broken, StringComparison.OrdinalIgnoreCase))
                return true;
        }
        return false;
    }

    private static bool HasLocalServiceReadAccess(FileSystemSecurity security)
    {
        foreach (FileSystemAccessRule rule in security.GetAccessRules(true, true, typeof(SecurityIdentifier)))
        {
            if (rule.AccessControlType == AccessControlType.Allow &&
                (rule.PropagationFlags & PropagationFlags.InheritOnly) == 0 &&
                LocalServiceAccount.Equals(rule.IdentityReference) &&
                (rule.FileSystemRights & FileSystemRights.ReadAndExecute) == FileSystemRights.ReadAndExecute)
            {
                return true;
            }
        }
        return false;
    }

    private static void EnsureLocalServiceReadAccess(string directoryPath)
    {
        try
        {
            var security = Directory.GetAccessControl(directoryPath, AccessControlSections.Access);
            if (HasLocalServiceReadAccess(security))
                return;
            security.AddAccessRule(new FileSystemAccessRule(LocalServiceAccount, FileSystemRights.ReadAndExecute,
                InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
            Directory.SetAccessControl(directoryPath, security);
        }
        catch (IOException error)
        {
            Console.Error.WriteLine("Could not ensure LOCAL SERVICE read access on virtual display folder: " + error.Message);
        }
        catch (UnauthorizedAccessException error)
        {
            Console.Error.WriteLine("Could not ensure LOCAL SERVICE read access on virtual display folder: " + error.Message);
        }
    }

    private static void EnsureFileLocalServiceReadAccess(string filePath)
    {
        try
        {
            var security = File.GetAccessControl(filePath, AccessControlSections.Access);
            if (HasLocalServiceReadAccess(security))
                return;
            security.AddAccessRule(new FileSystemAccessRule(LocalServiceAccount, FileSystemRights.ReadAndExecute, AccessControlType.Allow));
            File.SetAccessControl(filePath, security);
        }
        catch (IOException error)
        {
            Console.Error.WriteLine("Could not ensure LOCAL SERVICE read access on vdd_settings.xml: " + error.Message);
        }
        catch (UnauthorizedAccessException error)
        {
            Console.Error.WriteLine("Could not ensure LOCAL SERVICE read access on vdd_settings.xml: " + error.Message);
        }
    }

    private static void WriteFileAtomicallyPreservingAcl(string targetPath, byte[] content)
    {
        string tempPath = targetPath + ".tmp." + Guid.NewGuid().ToString("N");
        try
        {
            using (var output = new FileStream(tempPath, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                output.Write(content, 0, content.Length);
                output.Flush(true);
            }
            File.Replace(tempPath, targetPath, null, true);
        }
        catch
        {
            try
            {
                if (File.Exists(tempPath))
                    File.Delete(tempPath);
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
            throw;
        }
        EnsureFileLocalServiceReadAccess(targetPath);
    }

    private static void RestartVirtualDisplayDevice()
    {
        string[] instanceIds;
        try
        {
            instanceIds = ProbeVirtualDisplay.FindMttAdapterInstanceIds(DigcfPresent);
        }
        catch (Win32Exception error)
        {
            Console.Error.WriteLine("Could not enumerate virtual display device to restart: " + error.Message);
            return;
        }

        string pnputil = Path.Combine(Environment.SystemDirectory, "pnputil.exe");
        foreach (string instanceId in instanceIds)
        {
            try
            {
                using (var process = Process.Start(new ProcessStartInfo(pnputil, "/restart-device \"" + instanceId + "\"")
                {
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    WorkingDirectory = Environment.SystemDirectory
                }))
                {
                    if (process == null)
                    {
                        Console.Error.WriteLine("Could not launch pnputil to restart " + instanceId + ".");
                        continue;
                    }
                    if (!process.WaitForExit(15000))
                    {
                        Console.Error.WriteLine("Timed out waiting for pnputil to restart " + instanceId + ".");
                        continue;
                    }
                    if (process.ExitCode != 0)
                    {
                        Console.Error.WriteLine("pnputil /restart-device returned " + process.ExitCode + " for " + instanceId + ".");
                    }
                }
            }
            catch (Win32Exception error)
            {
                Console.Error.WriteLine("Could not restart " + instanceId + ": " + error.Message);
            }
            catch (InvalidOperationException error)
            {
                Console.Error.WriteLine("Could not restart " + instanceId + ": " + error.Message);
            }
        }
    }

    internal static bool TryRepairKnownBrokenConfig(string presetConfigPath, bool restartDriver)
    {
        if (String.IsNullOrWhiteSpace(presetConfigPath) || !File.Exists(presetConfigPath))
            throw new FileNotFoundException("Virtual display preset configuration is missing.", presetConfigPath);
        if ((File.GetAttributes(presetConfigPath) & FileAttributes.ReparsePoint) != 0)
            throw new InvalidOperationException("Virtual display preset configuration cannot be a redirected path.");

        var dirs = new List<string>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        string configuredDir = NormalizeDirectoryPath(ConfiguredConfigDirectory());
        if (!String.IsNullOrWhiteSpace(configuredDir) && seen.Add(configuredDir))
            dirs.Add(configuredDir);
        string defaultDir = NormalizeDirectoryPath(DefaultConfigDirectory);
        if (!String.IsNullOrWhiteSpace(defaultDir) && seen.Add(defaultDir))
            dirs.Add(defaultDir);

        byte[] content = null;
        bool repaired = false;
        foreach (string dir in dirs)
        {
            if (!PathExists(dir))
                continue;
            try
            {
                ProtectedInstallPath.Verify(dir);
            }
            catch (IOException error)
            {
                Console.Error.WriteLine("Skipping virtual display config check because the folder could not be verified: " + error.Message);
                continue;
            }
            catch (UnauthorizedAccessException error)
            {
                Console.Error.WriteLine("Skipping virtual display config check because the folder could not be verified: " + error.Message);
                continue;
            }
            catch (InvalidOperationException error)
            {
                Console.Error.WriteLine("Skipping virtual display config check because the folder could not be verified: " + error.Message);
                continue;
            }

            EnsureLocalServiceReadAccess(dir);

            string targetPath = Path.Combine(dir, SettingsFileName);
            if (!PathExists(targetPath))
                continue;
            try
            {
                if ((File.GetAttributes(targetPath) & FileAttributes.ReparsePoint) != 0)
                {
                    Console.Error.WriteLine("Skipping virtual display config repair because vdd_settings.xml is a redirected path.");
                    continue;
                }
                string digest = ComputeSha256Hex(targetPath);
                if (!IsKnownBrokenSettingsDigest(digest))
                    continue;
                if (content == null)
                    content = File.ReadAllBytes(presetConfigPath);
                WriteFileAtomicallyPreservingAcl(targetPath, content);
                Console.WriteLine("Repaired known-broken vdd_settings.xml at " + targetPath);
                repaired = true;
            }
            catch (IOException error)
            {
                Console.Error.WriteLine("Could not repair vdd_settings.xml at " + targetPath + ": " + error.Message);
            }
            catch (UnauthorizedAccessException error)
            {
                Console.Error.WriteLine("Could not repair vdd_settings.xml at " + targetPath + ": " + error.Message);
            }
        }

        if (repaired && restartDriver)
            RestartVirtualDisplayDevice();
        return repaired;
    }

    private static void ProvisionDefaultConfig(string presetConfigPath)
    {
        if (String.IsNullOrWhiteSpace(presetConfigPath) || !File.Exists(presetConfigPath))
            throw new FileNotFoundException("Virtual display preset configuration is missing.", presetConfigPath);
        if ((File.GetAttributes(presetConfigPath) & FileAttributes.ReparsePoint) != 0)
            throw new InvalidOperationException("Virtual display preset configuration cannot be a redirected path.");

        string configuredDir = ConfiguredConfigDirectory();
        if (HasExistingConfig(configuredDir) || HasExistingConfig(DefaultConfigDirectory))
        {
            TryRepairKnownBrokenConfig(presetConfigPath, false);
            return;
        }

        string targetDir;
        if (!String.IsNullOrWhiteSpace(configuredDir))
        {
            targetDir = NormalizeDirectoryPath(configuredDir);
            if (String.IsNullOrWhiteSpace(targetDir))
            {
                Console.Error.WriteLine("Skipping default virtual display configuration because VDDPATH is invalid.");
                return;
            }
        }
        else
        {
            targetDir = DefaultConfigDirectory;
        }

        try
        {
            if (PathExists(targetDir))
            {
                ProtectedInstallPath.Verify(targetDir);
                EnsureLocalServiceReadAccess(targetDir);
            }
            else
            {
                CreateProtectedConfigDirectory(targetDir);
            }
        }
        catch (IOException error)
        {
            Console.Error.WriteLine("Skipping default virtual display configuration because the target folder could not be verified: " + error.Message);
            return;
        }
        catch (UnauthorizedAccessException error)
        {
            Console.Error.WriteLine("Skipping default virtual display configuration because the target folder could not be verified: " + error.Message);
            return;
        }

        string targetPath = Path.Combine(targetDir, SettingsFileName);
        if (PathExists(targetPath))
            return;

        byte[] content = File.ReadAllBytes(presetConfigPath);
        try
        {
            using (var output = new FileStream(targetPath, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                output.Write(content, 0, content.Length);
                output.Flush(true);
            }
        }
        catch (IOException)
        {
            if (PathExists(targetPath))
                return;
            throw;
        }
    }

    internal static int Status()
    {
        if (ProbeVirtualDisplay.DriverIsPresent(DigcfPresent)) return 0;
        if (ProbeVirtualDisplay.DriverIsPresent(0)) return 21;
        return 10;
    }

    internal static int Install(string package)
    {
        string presetPath = Path.Combine(package, SettingsFileName);
        int status = Status();
        if (status != 10)
        {
            TryRepairKnownBrokenConfig(presetPath, status == 0);
            return status;
        }

        ProvisionDefaultConfig(presetPath);

        var displayClass = new Guid("4d36e968-e325-11ce-bfc1-08002be10318");
        IntPtr devices = SetupDiCreateDeviceInfoList(ref displayClass, IntPtr.Zero);
        if (devices == InvalidHandle) throw new Win32Exception(Marshal.GetLastWin32Error());
        var device = new DeviceInfo { Size = (uint)Marshal.SizeOf(typeof(DeviceInfo)) };
        bool registered = false;
        try
        {
            byte[] ids = Encoding.Unicode.GetBytes(HardwareId + "\0\0");
            if (!SetupDiCreateDeviceInfo(devices, "MttVDD", ref displayClass, "Virtual Display Driver", IntPtr.Zero, GenerateInstanceId, ref device) ||
                !SetupDiSetDeviceRegistryProperty(devices, ref device, HardwareIdsProperty, ids, (uint)ids.Length) ||
                !SetupDiCallClassInstaller(RegisterDevice, devices, ref device))
                throw new Win32Exception(Marshal.GetLastWin32Error());
            registered = true;

            bool reboot;
            // Windows SetupAPI enforces driver trust and can show its normal publisher dialog.
            if (!UpdateDriverForPlugAndPlayDevices(IntPtr.Zero, HardwareId, Path.Combine(package, "MttVDD.inf"), 0, out reboot))
                throw new Win32Exception(Marshal.GetLastWin32Error());
            registered = false;
            return reboot ? 3010 : 0;
        }
        finally
        {
            if (registered && !SetupDiCallClassInstaller(RemoveDevice, devices, ref device))
                Console.Error.WriteLine("Could not remove the new virtual display device after installation failed.");
            SetupDiDestroyDeviceInfoList(devices);
        }
    }
}
