using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text;

internal sealed class UnexpectedWriteAclException : UnauthorizedAccessException
{
    internal UnexpectedWriteAclException(string message) : base(message)
    {
    }
}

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

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern uint GetFinalPathNameByHandleW(IntPtr fileHandle, StringBuilder filePath,
        uint filePathLength, uint flags);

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

    private static FileSecurity BuildFileSecurity(SecurityIdentifier readOnlyUser)
    {
        var security = new FileSecurity();
        security.SetAccessRuleProtection(true, false);
        security.SetOwner(Administrators);
        security.AddAccessRule(new FileSystemAccessRule(SystemAccount, FileSystemRights.FullControl, AccessControlType.Allow));
        security.AddAccessRule(new FileSystemAccessRule(Administrators, FileSystemRights.FullControl, AccessControlType.Allow));
        if (readOnlyUser != null)
        {
            security.AddAccessRule(new FileSystemAccessRule(readOnlyUser,
                FileSystemRights.ReadAndExecute | FileSystemRights.Synchronize, AccessControlType.Allow));
        }
        return security;
    }

    private static bool TryApplySecurityNoFollow(string path, ObjectSecurity security, bool expectDirectory)
    {
        IntPtr handle = CreateFileW(path, ReadControl | WriteDac | WriteOwner,
            FileShareRead | FileShareWrite | FileShareDelete, IntPtr.Zero, OpenExisting,
            (expectDirectory ? FileFlagBackupSemantics : 0u) | FileFlagOpenReparsePoint, IntPtr.Zero);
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
            if ((info.FileAttributes & FileAttributeReparsePoint) != 0)
                throw new IOException("Data path cannot be a junction, symlink, or mount point.");
            bool isDir = (info.FileAttributes & FileAttributeDirectory) != 0;
            if (isDir != expectDirectory)
                throw new IOException(expectDirectory ? "Expected directory in protected data path." : "Expected file in protected data path.");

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

    private static void CheckAccessRules(AuthorizationRuleCollection rules, SecurityIdentifier owner, string label)
    {
        if (!Trusted(owner))
            throw new IOException(label + " must be owned by an administrator or SYSTEM.");
        uint forbidden = unchecked((uint)ForbiddenWriteRights) | GenericWriteOrAll;
        foreach (FileSystemAccessRule rule in rules)
        {
            // Check ALL non-trusted Allow rules including InheritOnly so an attacker cannot
            // pre-plant an inheritable write ACE on a directory.
            if (rule.AccessControlType == AccessControlType.Allow &&
                !Trusted((SecurityIdentifier)rule.IdentityReference) &&
                (unchecked((uint)rule.FileSystemRights) & forbidden) != 0)
                throw new UnexpectedWriteAclException("A non-admin account has write or inheritable write access to " + label + ".");
        }
    }

    private static void CheckDirectoryAcl(string path)
    {
        FileAttributes attrs = File.GetAttributes(path);
        if ((attrs & (FileAttributes.Directory | FileAttributes.ReparsePoint)) != FileAttributes.Directory)
            throw new IOException("Data directory cannot use junctions, links, or mount points.");
        var security = Directory.GetAccessControl(path, AccessControlSections.Access | AccessControlSections.Owner);
        CheckAccessRules(
            security.GetAccessRules(true, true, typeof(SecurityIdentifier)),
            (SecurityIdentifier)security.GetOwner(typeof(SecurityIdentifier)),
            path);
    }

    private static void CheckFileAcl(string path)
    {
        FileAttributes attrs = File.GetAttributes(path);
        if ((attrs & (FileAttributes.Directory | FileAttributes.ReparsePoint)) != 0)
            throw new IOException("Protected data file cannot be a directory or reparse point.");
        var security = File.GetAccessControl(path, AccessControlSections.Access | AccessControlSections.Owner);
        CheckAccessRules(
            security.GetAccessRules(true, true, typeof(SecurityIdentifier)),
            (SecurityIdentifier)security.GetOwner(typeof(SecurityIdentifier)),
            path);
    }

    internal static void HardenTreeNoFollow(string rootDir, SecurityIdentifier readOnlyUser)
    {
        FileAttributes rootAttrs = File.GetAttributes(rootDir);
        if ((rootAttrs & (FileAttributes.Directory | FileAttributes.ReparsePoint)) != FileAttributes.Directory)
            throw new IOException("Refusing to traverse non-directory or reparse point: " + rootDir);
        DirectorySecurity dirSec = BuildSecurity(readOnlyUser);
        FileSecurity fileSec = BuildFileSecurity(readOnlyUser);
        TryApplySecurityNoFollow(rootDir, dirSec, true);

        string[] files = Directory.GetFiles(rootDir);
        for (int i = 0; i < files.Length; i++)
        {
            TryApplySecurityNoFollow(files[i], fileSec, false);
        }
        string[] subdirs = Directory.GetDirectories(rootDir);
        for (int i = 0; i < subdirs.Length; i++)
        {
            HardenTreeNoFollow(subdirs[i], readOnlyUser);
        }
    }

    internal static void VerifyTree(string rootDir)
    {
        CheckDirectoryAcl(rootDir);
        string[] files = Directory.GetFiles(rootDir);
        for (int i = 0; i < files.Length; i++)
            CheckFileAcl(files[i]);
        string[] subdirs = Directory.GetDirectories(rootDir);
        for (int i = 0; i < subdirs.Length; i++)
            VerifyTree(subdirs[i]);
    }

    private static void CheckOwnerAndNoReparse(string path, bool expectDirectory)
    {
        FileAttributes attrs = File.GetAttributes(path);
        if ((attrs & FileAttributes.ReparsePoint) != 0)
            throw new IOException("Refusing pre-existing reparse point in protected data path: " + path);
        bool isDir = (attrs & FileAttributes.Directory) != 0;
        if (isDir != expectDirectory)
            throw new IOException("Unexpected entry type in protected data path: " + path);
        FileSystemSecurity security = expectDirectory
            ? (FileSystemSecurity)Directory.GetAccessControl(path, AccessControlSections.Owner)
            : (FileSystemSecurity)File.GetAccessControl(path, AccessControlSections.Owner);
        var owner = (SecurityIdentifier)security.GetOwner(typeof(SecurityIdentifier));
        if (!Trusted(owner))
            throw new IOException("Refusing untrusted pre-existing data owned by non-admin account (" + owner.Value + "): " + path);
    }

    /// Fails closed before any ACL rewrite if a pre-existing tree contains a reparse point or
    /// any directory/file owned by a non-SYSTEM, non-Administrators, non-TrustedInstaller account.
    internal static void AssertExistingTreeTrusted(string rootDir)
    {
        CheckOwnerAndNoReparse(rootDir, true);
        string[] files = Directory.GetFiles(rootDir);
        for (int i = 0; i < files.Length; i++)
            CheckOwnerAndNoReparse(files[i], false);
        string[] subdirs = Directory.GetDirectories(rootDir);
        for (int i = 0; i < subdirs.Length; i++)
            AssertExistingTreeTrusted(subdirs[i]);
    }

    internal static string EnsureDirectory(string path, SecurityIdentifier readOnlyUser)
    {
        string full = ValidateLocalPath(path);
        string parent = Path.GetDirectoryName(full);
        if (!String.IsNullOrEmpty(parent))
            CheckNoReparsePointsToRoot(parent, false);
        DirectorySecurity security = BuildSecurity(readOnlyUser);
        if (Directory.Exists(full) || File.Exists(full))
        {
            AssertExistingTreeTrusted(full);
            TryApplySecurityNoFollow(full, security, true);
        }
        else
        {
            if (!String.IsNullOrEmpty(parent) && !Directory.Exists(parent))
                Directory.CreateDirectory(parent);
            Directory.CreateDirectory(full, security);
        }
        HardenTreeNoFollow(full, readOnlyUser);
        VerifyTree(full);
        return full;
    }

    internal static void EnsureLayout(string dataRoot, SecurityIdentifier owner)
    {
        string full = ValidateLocalPath(dataRoot);
        string parent = Path.GetDirectoryName(full);
        if (!String.IsNullOrEmpty(parent))
            CheckNoReparsePointsToRoot(parent, false);
        if (Directory.Exists(full) || File.Exists(full))
        {
            // Never launder ownership of attacker-planted pre-existing directories or files.
            AssertExistingTreeTrusted(full);
            TryApplySecurityNoFollow(full, BuildSecurity(null), true);
        }
        else
        {
            if (!String.IsNullOrEmpty(parent) && !Directory.Exists(parent))
                Directory.CreateDirectory(parent);
            Directory.CreateDirectory(full, BuildSecurity(null));
        }
        string[] privateDirs = new[] {
            Path.Combine(full, "host"),
            Path.Combine(full, "host", "config"),
            Path.Combine(full, "host", "config", "credentials"),
            Path.Combine(full, "host", "logs"),
            Path.Combine(full, "tailscale"),
            Path.Combine(full, "easytier")
        };
        for (int i = 0; i < privateDirs.Length; i++)
            EnsureDirectory(privateDirs[i], null);
        EnsureDirectory(Path.Combine(full, "logs"), owner);
        // Re-verify root and any direct files (such as service-config.json).
        string[] rootFiles = Directory.GetFiles(full);
        FileSecurity privateFileSec = BuildFileSecurity(null);
        for (int i = 0; i < rootFiles.Length; i++)
        {
            CheckOwnerAndNoReparse(rootFiles[i], false);
            TryApplySecurityNoFollow(rootFiles[i], privateFileSec, false);
        }
        CheckDirectoryAcl(full);
        for (int i = 0; i < rootFiles.Length; i++)
            CheckFileAcl(rootFiles[i]);
    }

    internal static void Verify(string path)
    {
        string full = ValidateLocalPath(path);
        CheckNoReparsePointsToRoot(full, true);
        VerifyTree(full);
    }

    /// Verifies the protected data tree. If and only if an unexpected non-trusted write ACE is
    /// found (never for reparse points or untrusted owners), asserts the whole existing tree is
    /// owned by SYSTEM/Administrators/TrustedInstaller with no reparse points, re-hardens the
    /// DACLs to the strict layout (owner RX on logs only), runs optional defense-in-depth config
    /// sanitization, and re-verifies the entire tree.
    internal static void VerifyOrRepairTree(string root, SecurityIdentifier ownerSid,
        Action sanitizeAfterRepair, out bool repaired, out string repairDetail)
    {
        repaired = false;
        repairDetail = "";
        try
        {
            Verify(root);
            return;
        }
        catch (UnexpectedWriteAclException error)
        {
            string full = ValidateLocalPath(root);
            CheckNoReparsePointsToRoot(full, true);
            AssertExistingTreeTrusted(full);
            EnsureLayout(full, ownerSid);
            if (sanitizeAfterRepair != null)
                sanitizeAfterRepair();
            Verify(full);
            repaired = true;
            repairDetail = error.Message;
        }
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

    private static string StripExtendedPrefix(string path)
    {
        if (path != null && path.StartsWith(@"\\?\", StringComparison.Ordinal))
            return path.Substring(4);
        return path ?? "";
    }

    private static string GetFinalPath(IntPtr handle)
    {
        var sb = new StringBuilder(1024);
        uint len = GetFinalPathNameByHandleW(handle, sb, (uint)sb.Capacity, 0);
        if (len == 0)
            throw new Win32Exception(Marshal.GetLastWin32Error());
        if (len >= (uint)sb.Capacity)
        {
            sb = new StringBuilder((int)len + 4);
            len = GetFinalPathNameByHandleW(handle, sb, (uint)sb.Capacity, 0);
            if (len == 0 || len >= (uint)sb.Capacity)
                throw new Win32Exception(Marshal.GetLastWin32Error());
        }
        return StripExtendedPrefix(sb.ToString());
    }

    internal static byte[] ReadFileNoFollowBoundedWithin(string path, string expectedRootDir, int maxBytes)
    {
        string rootFull = Path.GetFullPath(expectedRootDir).TrimEnd('\\');
        string fileFull = Path.GetFullPath(path);
        if (!fileFull.StartsWith(rootFull + "\\", StringComparison.OrdinalIgnoreCase))
            throw new IOException("Refusing to read file outside expected root directory.");

        // Pin and check intermediate directories from expectedRootDir to parent to prevent reparse races.
        var pinnedDirs = new System.Collections.Generic.List<IntPtr>();
        try
        {
            for (string dir = Path.GetDirectoryName(fileFull);
                 !String.IsNullOrEmpty(dir) && dir.Length >= rootFull.Length;
                 dir = Path.GetDirectoryName(dir))
            {
                IntPtr dirHandle = CreateFileW(dir, 0x0080 /* FILE_READ_ATTRIBUTES */,
                    FileShareRead | FileShareWrite, IntPtr.Zero, OpenExisting,
                    FileFlagBackupSemantics | FileFlagOpenReparsePoint, IntPtr.Zero);
                if (dirHandle == InvalidHandleValue)
                    throw new Win32Exception(Marshal.GetLastWin32Error());
                pinnedDirs.Add(dirHandle);
                ByHandleFileInformation dirInfo;
                if (!GetFileInformationByHandle(dirHandle, out dirInfo) ||
                    (dirInfo.FileAttributes & (FileAttributeDirectory | FileAttributeReparsePoint)) != FileAttributeDirectory)
                    throw new IOException("Intermediate directory is a reparse point or non-directory.");
                if (String.Equals(dir.TrimEnd('\\'), rootFull, StringComparison.OrdinalIgnoreCase))
                    break;
            }

            IntPtr handle = CreateFileW(fileFull, 0x80000000 /* GENERIC_READ */,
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
                string finalPath = GetFinalPath(handle);
                string finalRoot = rootFull;
                if (pinnedDirs.Count > 0)
                {
                    try { finalRoot = GetFinalPath(pinnedDirs[pinnedDirs.Count - 1]).TrimEnd('\\'); }
                    catch (Win32Exception) { }
                }
                if (!finalPath.StartsWith(finalRoot + "\\", StringComparison.OrdinalIgnoreCase))
                    throw new IOException("Resolved file path escaped the expected root directory.");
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
        finally
        {
            for (int i = 0; i < pinnedDirs.Count; i++)
                CloseHandle(pinnedDirs[i]);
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
