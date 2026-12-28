using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text;

internal static class ProtectedDataPath
{
    private static readonly SecurityIdentifier Administrators = new SecurityIdentifier(WellKnownSidType.BuiltinAdministratorsSid, null);
    private static readonly SecurityIdentifier SystemAccount = new SecurityIdentifier(WellKnownSidType.LocalSystemSid, null);
    private static readonly SecurityIdentifier TrustedInstaller = new SecurityIdentifier("S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464");
    private const uint GenericWriteOrAll = 0x50000000;
    private const uint ReadControl = 0x00020000;
    private const uint WriteDac = 0x00040000;
    private const uint WriteOwner = 0x00080000;
    private const uint FileShareRead = 0x00000001;
    private const uint FileShareWrite = 0x00000002;
    private const uint FileShareDelete = 0x00000004;
    private const uint OpenExisting = 3;
    private const uint FileFlagBackupSemantics = 0x02000000;
    private const uint FileFlagOpenReparsePoint = 0x00200000;
    private const uint FileAttributeDirectory = 0x00000010;
    private const uint FileAttributeReparsePoint = 0x00000400;
    private const int ErrorFileNotFound = 2;
    private const int ErrorPathNotFound = 3;
    private const int SeFileObject = 1;
    private const uint OwnerSecurityInformation = 0x00000001;
    private const uint DaclSecurityInformation = 0x00000004;
    private const uint ProtectedDaclSecurityInformation = 0x80000000;
    private const uint SddlRevision1 = 1;
    private static readonly IntPtr InvalidHandleValue = new IntPtr(-1);
    private const FileSystemRights ForbiddenWriteRights = FileSystemRights.Write |
        FileSystemRights.Delete | FileSystemRights.DeleteSubdirectoriesAndFiles |
        FileSystemRights.ChangePermissions | FileSystemRights.TakeOwnership |
        FileSystemRights.WriteAttributes | FileSystemRights.WriteExtendedAttributes;

    [StructLayout(LayoutKind.Sequential)]
    private struct FileTime
    {
        public uint LowDateTime;
        public uint HighDateTime;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct ByHandleFileInformation
    {
        public uint FileAttributes;
        public FileTime CreationTime;
        public FileTime LastAccessTime;
        public FileTime LastWriteTime;
        public uint VolumeSerialNumber;
        public uint FileSizeHigh;
        public uint FileSizeLow;
        public uint NumberOfLinks;
        public uint FileIndexHigh;
        public uint FileIndexLow;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern uint QueryDosDevice(string device, StringBuilder path, int size);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr CreateFileW(string fileName, uint desiredAccess, uint shareMode,
        IntPtr securityAttributes, uint creationDisposition, uint flagsAndAttributes, IntPtr templateFile);

    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetFileInformationByHandle(IntPtr fileHandle, out ByHandleFileInformation fileInformation);

    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CloseHandle(IntPtr handle);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool ConvertStringSecurityDescriptorToSecurityDescriptor(string stringSecurityDescriptor,
        uint stringSDRevision, out IntPtr securityDescriptor, out uint securityDescriptorSize);

    [DllImport("advapi32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetSecurityDescriptorOwner(IntPtr securityDescriptor, out IntPtr owner,
        [MarshalAs(UnmanagedType.Bool)] out bool ownerDefaulted);

    [DllImport("advapi32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetSecurityDescriptorDacl(IntPtr securityDescriptor,
        [MarshalAs(UnmanagedType.Bool)] out bool daclPresent, out IntPtr dacl,
        [MarshalAs(UnmanagedType.Bool)] out bool daclDefaulted);

    [DllImport("advapi32.dll", SetLastError = false)]
    private static extern uint SetSecurityInfo(IntPtr handle, int objectType, uint securityInfo,
        IntPtr owner, IntPtr group, IntPtr dacl, IntPtr sacl);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr LocalFree(IntPtr memory);

    internal static string DefaultDataDirectory()
    {
        string programData = Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData);
        if (String.IsNullOrWhiteSpace(programData))
            throw new IOException("Unable to resolve CommonApplicationData directory.");
        return Path.Combine(programData, "SideLantern");
    }

    private static bool Trusted(SecurityIdentifier sid)
    {
        return sid.Equals(Administrators) || sid.Equals(SystemAccount) || sid.Equals(TrustedInstaller);
    }

    private static string ValidateLocalPath(string path)
    {
        if (String.IsNullOrWhiteSpace(path) || path.Length < 4 || path[1] != ':' || path[2] != '\\' ||
            path.IndexOf(':', 2) >= 0 || path.IndexOf('/') >= 0)
            throw new IOException("Data directory must be on a fixed local NTFS volume.");
        string full = Path.GetFullPath(path);
        if (!String.Equals(full, path, StringComparison.OrdinalIgnoreCase) || full.EndsWith("\\", StringComparison.Ordinal) ||
            full.Length < 4 || full.Length > 160)
            throw new IOException("Data directory path is malformed or too long.");
        string[] parts = full.Substring(3).Split('\\');
        for (int i = 0; i < parts.Length; i++)
        {
            string component = parts[i];
            if (component.Length == 0 || component.TrimEnd(' ', '.') != component)
                throw new IOException("Data directory path contains invalid segment.");
        }
        string root = Path.GetPathRoot(full);
        var device = new StringBuilder(2048);
        var drive = new DriveInfo(root);
        if (drive.DriveType != DriveType.Fixed || !String.Equals(drive.DriveFormat, "NTFS", StringComparison.OrdinalIgnoreCase) ||
            QueryDosDevice(root.Substring(0, 2), device, device.Capacity) == 0 ||
            !device.ToString().StartsWith(@"\Device\HarddiskVolume", StringComparison.OrdinalIgnoreCase))
            throw new IOException("Data directory must be on a fixed local NTFS volume.");
        string windows = Environment.GetFolderPath(Environment.SpecialFolder.Windows);
        if (String.Equals(full, windows, StringComparison.OrdinalIgnoreCase) ||
            full.StartsWith(windows + "\\", StringComparison.OrdinalIgnoreCase))
            throw new IOException("Data directory must be outside the Windows directory.");
        return full;
    }

    internal static void CheckNoReparsePointsToRoot(string path, bool requireExisting)
    {
        for (string current = path; !String.IsNullOrEmpty(current); current = Path.GetDirectoryName(current))
        {
            FileAttributes attrs;
            try
            {
                attrs = File.GetAttributes(current);
            }
            catch (FileNotFoundException)
            {
                if (requireExisting) throw;
                continue;
            }
            catch (DirectoryNotFoundException)
            {
                if (requireExisting) throw;
                continue;
            }
            if ((attrs & FileAttributes.ReparsePoint) != 0)
                throw new IOException("Path cannot contain junctions, symlinks, or mount points.");
        }
    }

    private static DirectorySecurity BuildSecurity(SecurityIdentifier readOnlyUser)
    {
        var security = new DirectorySecurity();
        security.SetAccessRuleProtection(true, false);
        security.SetOwner(Administrators);
        security.AddAccessRule(new FileSystemAccessRule(SystemAccount, FileSystemRights.FullControl,
            InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
        security.AddAccessRule(new FileSystemAccessRule(Administrators, FileSystemRights.FullControl,
            InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
        if (readOnlyUser != null)
        {
            security.AddAccessRule(new FileSystemAccessRule(readOnlyUser,
                FileSystemRights.ReadAndExecute | FileSystemRights.Synchronize,
                InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit, PropagationFlags.None, AccessControlType.Allow));
        }
        return security;
    }

    private static bool TryApplySecurityNoFollow(string path, DirectorySecurity security)
    {
        IntPtr handle = CreateFileW(path, ReadControl | WriteDac | WriteOwner,
            FileShareRead | FileShareWrite | FileShareDelete, IntPtr.Zero, OpenExisting,
            FileFlagBackupSemantics | FileFlagOpenReparsePoint, IntPtr.Zero);
        if (handle == InvalidHandleValue)
        {
            int error = Marshal.GetLastWin32Error();
            if (error == ErrorFileNotFound || error == ErrorPathNotFound)
                return false;
            throw new Win32Exception(error);
        }

        IntPtr securityDescriptor = IntPtr.Zero;
        try
        {
            ByHandleFileInformation info;
            if (!GetFileInformationByHandle(handle, out info))
                throw new Win32Exception(Marshal.GetLastWin32Error());
            if ((info.FileAttributes & (FileAttributeDirectory | FileAttributeReparsePoint)) != FileAttributeDirectory)
                throw new IOException("Data directory cannot be a junction, symlink, or file.");

            string sddl = security.GetSecurityDescriptorSddlForm(AccessControlSections.Owner | AccessControlSections.Access);
            uint sdSize;
            if (!ConvertStringSecurityDescriptorToSecurityDescriptor(sddl, SddlRevision1, out securityDescriptor, out sdSize))
                throw new Win32Exception(Marshal.GetLastWin32Error());

            IntPtr owner;
            bool ownerDefaulted;
            if (!GetSecurityDescriptorOwner(securityDescriptor, out owner, out ownerDefaulted) || owner == IntPtr.Zero)
                throw new Win32Exception(Marshal.GetLastWin32Error());

            bool daclPresent;
            IntPtr dacl;
            bool daclDefaulted;
            if (!GetSecurityDescriptorDacl(securityDescriptor, out daclPresent, out dacl, out daclDefaulted) ||
                !daclPresent || dacl == IntPtr.Zero)
                throw new Win32Exception(Marshal.GetLastWin32Error());

            uint status = SetSecurityInfo(handle, SeFileObject,
                OwnerSecurityInformation | DaclSecurityInformation | ProtectedDaclSecurityInformation,
                owner, IntPtr.Zero, dacl, IntPtr.Zero);
            if (status != 0)
                throw new Win32Exception(unchecked((int)status));
            return true;
        }
        finally
        {
            if (securityDescriptor != IntPtr.Zero) LocalFree(securityDescriptor);
            CloseHandle(handle);
        }
    }

    private static void CheckDirectoryAcl(string path)
    {
        FileAttributes attrs = File.GetAttributes(path);
        if ((attrs & (FileAttributes.Directory | FileAttributes.ReparsePoint)) != FileAttributes.Directory)
            throw new IOException("Data directory cannot use junctions, links, or mount points.");
        var security = Directory.GetAccessControl(path, AccessControlSections.Access | AccessControlSections.Owner);
        var owner = (SecurityIdentifier)security.GetOwner(typeof(SecurityIdentifier));
        if (!Trusted(owner))
            throw new IOException("Data directory must be owned by an administrator or SYSTEM.");
        uint forbidden = unchecked((uint)ForbiddenWriteRights) | GenericWriteOrAll;
        foreach (FileSystemAccessRule rule in security.GetAccessRules(true, true, typeof(SecurityIdentifier)))
        {
            if (rule.AccessControlType == AccessControlType.Allow &&
                (rule.PropagationFlags & PropagationFlags.InheritOnly) == 0 &&
                !Trusted((SecurityIdentifier)rule.IdentityReference) &&
                (unchecked((uint)rule.FileSystemRights) & forbidden) != 0)
                throw new IOException("A non-admin account can modify the protected data directory.");
        }
    }

    internal static string EnsureDirectory(string path, SecurityIdentifier readOnlyUser)
    {
        string full = ValidateLocalPath(path);
        string parent = Path.GetDirectoryName(full);
        if (!String.IsNullOrEmpty(parent))
            CheckNoReparsePointsToRoot(parent, false);
        DirectorySecurity security = BuildSecurity(readOnlyUser);
        if (!TryApplySecurityNoFollow(full, security))
        {
            if (!String.IsNullOrEmpty(parent) && !Directory.Exists(parent))
                Directory.CreateDirectory(parent);
            Directory.CreateDirectory(full, security);
        }
        Verify(full);
        return full;
    }

    internal static void EnsureLayout(string dataRoot, SecurityIdentifier owner)
    {
        EnsureDirectory(dataRoot, null);
        string[] privateDirs = new[] {
            Path.Combine(dataRoot, "host"),
            Path.Combine(dataRoot, "host", "config"),
            Path.Combine(dataRoot, "host", "config", "credentials"),
            Path.Combine(dataRoot, "host", "logs"),
            Path.Combine(dataRoot, "tailscale"),
            Path.Combine(dataRoot, "easytier")
        };
        for (int i = 0; i < privateDirs.Length; i++)
            EnsureDirectory(privateDirs[i], null);
        EnsureDirectory(Path.Combine(dataRoot, "logs"), owner);
    }

    internal static void Verify(string path)
    {
        string full = ValidateLocalPath(path);
        CheckNoReparsePointsToRoot(full, true);
        CheckDirectoryAcl(full);
    }

    internal static bool IsSafeLeafFile(string path, out long length)
    {
        length = 0;
        IntPtr handle = CreateFileW(path, 0x80000000 /* GENERIC_READ */,
            FileShareRead | FileShareWrite | FileShareDelete, IntPtr.Zero, OpenExisting,
            FileFlagOpenReparsePoint, IntPtr.Zero);
        if (handle == InvalidHandleValue)
            return false;
        try
        {
            ByHandleFileInformation info;
            if (!GetFileInformationByHandle(handle, out info))
                return false;
            if ((info.FileAttributes & (FileAttributeDirectory | FileAttributeReparsePoint)) != 0)
                return false;
            long size = (((long)info.FileSizeHigh) << 32) | (long)info.FileSizeLow;
            length = size;
            return true;
        }
        finally
        {
            CloseHandle(handle);
        }
    }

    internal static byte[] ReadFileNoFollowBounded(string path, int maxBytes)
    {
        IntPtr handle = CreateFileW(path, 0x80000000 /* GENERIC_READ */,
            FileShareRead, IntPtr.Zero, OpenExisting,
            FileFlagOpenReparsePoint, IntPtr.Zero);
        if (handle == InvalidHandleValue)
            throw new Win32Exception(Marshal.GetLastWin32Error());
        try
        {
            ByHandleFileInformation info;
            if (!GetFileInformationByHandle(handle, out info))
                throw new Win32Exception(Marshal.GetLastWin32Error());
            if ((info.FileAttributes & (FileAttributeDirectory | FileAttributeReparsePoint)) != 0)
                throw new IOException("Refusing to read directory or reparse point.");
            long size = (((long)info.FileSizeHigh) << 32) | (long)info.FileSizeLow;
            if (size < 0 || size > maxBytes)
                throw new IOException("Source file exceeds maximum allowed size.");
            using (var stream = new FileStream(new Microsoft.Win32.SafeHandles.SafeFileHandle(handle, false), FileAccess.Read, 4096, false))
            {
                var buffer = new byte[size];
                int offset = 0;
                while (offset < buffer.Length)
                {
                    int read = stream.Read(buffer, offset, buffer.Length - offset);
                    if (read == 0) break;
                    offset += read;
                }
                if (offset != buffer.Length)
                {
                    var trimmed = new byte[offset];
                    Buffer.BlockCopy(buffer, 0, trimmed, 0, offset);
                    return trimmed;
                }
                return buffer;
            }
        }
        finally
        {
            CloseHandle(handle);
        }
    }

    internal static void WriteFileAtomic(string path, byte[] contents)
    {
        string directory = Path.GetDirectoryName(path);
        if (!String.IsNullOrEmpty(directory))
            CheckNoReparsePointsToRoot(directory, true);
        string temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            using (var stream = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                stream.Write(contents, 0, contents.Length);
                stream.Flush(true);
            }
            if (File.Exists(path))
            {
                try
                {
                    File.Replace(temp, path, null, true);
                    return;
                }
                catch (IOException)
                {
                    File.Delete(path);
                }
            }
            File.Move(temp, path);
        }
        finally
        {
            try
            {
                if (File.Exists(temp))
                    File.Delete(temp);
            }
            catch (IOException) { }
        }
    }
}
