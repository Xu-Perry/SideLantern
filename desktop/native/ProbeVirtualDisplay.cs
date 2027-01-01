using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;

internal static class ProbeVirtualDisplay
{
    private const uint Active = 1;
    private const uint Primary = 4;
    private const uint GetMonitorInterface = 1;
    private const uint Present = 2;
    private const uint HardwareIdsProperty = 2;
    private const uint CurrentMode = UInt32.MaxValue;
    private const uint DnHasProblem = 0x00000400;
    private const uint CrNoSuchDevnode = 13;
    private const uint CmProbDisabled = 22;
    private const int InsufficientBuffer = 122;
    private const int NoMoreItems = 259;
    private static readonly IntPtr InvalidHandle = new IntPtr(-1);

    internal struct AdapterNodeStatus
    {
        internal bool Found;
        internal uint Status;
        internal uint Problem;
        internal bool Healthy;
        internal bool Disabled;
    }

    internal static readonly string[] SideLanternHardwareIds = new[]
    {
        @"Root\SideLantern\VDD",
        "SideLanternVDD"
    };

    internal static readonly string[] MttHardwareIds = new[]
    {
        @"Root\MttVDD",
        "MttVDD"
    };

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct DisplayDevice
    {
        public uint Size;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Name;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Description;
        public uint Flags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Interface;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Key;
    }

    // Only the DEVMODEW fields required for EnumDisplaySettingsW.
    [StructLayout(LayoutKind.Explicit, Size = 220)]
    private struct DisplayMode
    {
        [FieldOffset(68)] public ushort Size;
        [FieldOffset(172)] public uint Width;
        [FieldOffset(176)] public uint Height;
        [FieldOffset(184)] public uint RefreshRate;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct DeviceInfo
    {
        public uint Size;
        public Guid ClassId;
        public uint Node;
        public IntPtr Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct DeviceInterface
    {
        public uint Size;
        public Guid ClassId;
        public uint Flags;
        public IntPtr Reserved;
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool EnumDisplayDevices(string name, uint index, ref DisplayDevice device, uint flags);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool EnumDisplaySettings(string name, uint index, ref DisplayMode mode);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr SetupDiGetClassDevs(ref Guid classId, string enumerator, IntPtr parent, uint flags);

    [DllImport("setupapi.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiEnumDeviceInfo(IntPtr set, uint index, ref DeviceInfo info);

    [DllImport("setupapi.dll", SetLastError = true)]
    private static extern IntPtr SetupDiCreateDeviceInfoList(IntPtr classId, IntPtr parent);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiOpenDeviceInterface(IntPtr set, string path, uint flags, ref DeviceInterface data);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr set, ref DeviceInterface data,
        IntPtr detail, uint detailBytes, out uint requiredBytes, ref DeviceInfo info);

    [DllImport("setupapi.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);

    [DllImport("cfgmgr32.dll")]
    private static extern uint CM_Get_Parent(out uint parent, uint node, uint flags);

    [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)]
    private static extern uint CM_Get_DevNode_Registry_Property(uint node, uint property,
        out uint propertyType, [Out] byte[] buffer, ref uint length, uint flags);

    [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)]
    private static extern uint CM_Get_Device_ID(uint node, StringBuilder buffer, uint bufferLen, uint flags);

    [DllImport("cfgmgr32.dll")]
    private static extern uint CM_Get_DevNode_Status(out uint status, out uint problemNumber, uint devInst, uint flags);

    private static bool IsAdapterMatchingHardwareIds(uint node, string[] targetIds)
    {
        var ids = new byte[4096];
        uint length = (uint)ids.Length;
        uint type;
        if (CM_Get_DevNode_Registry_Property(node, HardwareIdsProperty, out type, ids, ref length, 0) != 0 ||
            length > ids.Length)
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

    internal static string[] FindAdapterInstanceIds(string[] hardwareIds, uint flags)
    {
        var displayClass = new Guid("4d36e968-e325-11ce-bfc1-08002be10318");
        IntPtr set = SetupDiGetClassDevs(ref displayClass, null, IntPtr.Zero, flags);
        if (set == InvalidHandle)
            throw new Win32Exception(Marshal.GetLastWin32Error());
        var ids = new List<string>();
        try
        {
            for (uint index = 0; ; index++)
            {
                var device = new DeviceInfo { Size = (uint)Marshal.SizeOf(typeof(DeviceInfo)) };
                if (!SetupDiEnumDeviceInfo(set, index, ref device))
                {
                    int error = Marshal.GetLastWin32Error();
                    if (error == NoMoreItems)
                        return ids.ToArray();
                    throw new Win32Exception(error);
                }
                if (!IsAdapterMatchingHardwareIds(device.Node, hardwareIds))
                    continue;
                var buffer = new StringBuilder(512);
                if (CM_Get_Device_ID(device.Node, buffer, (uint)buffer.Capacity, 0) == 0)
                {
                    string instanceId = buffer.ToString();
                    if (!String.IsNullOrEmpty(instanceId))
                        ids.Add(instanceId);
                }
            }
        }
        finally
        {
            SetupDiDestroyDeviceInfoList(set);
        }
    }

    internal static string[] FindSideLanternAdapterInstanceIds(uint flags)
    {
        return FindAdapterInstanceIds(SideLanternHardwareIds, flags);
    }

    internal static string[] FindMttAdapterInstanceIds(uint flags)
    {
        return FindAdapterInstanceIds(MttHardwareIds, flags);
    }

    internal static AdapterNodeStatus QueryAdapterStatus(string[] hardwareIds, uint flags)
    {
        var result = new AdapterNodeStatus();
        var displayClass = new Guid("4d36e968-e325-11ce-bfc1-08002be10318");
        IntPtr set = SetupDiGetClassDevs(ref displayClass, null, IntPtr.Zero, flags);
        if (set == InvalidHandle)
            return result;
        try
        {
            for (uint index = 0; ; index++)
            {
                var device = new DeviceInfo { Size = (uint)Marshal.SizeOf(typeof(DeviceInfo)) };
                if (!SetupDiEnumDeviceInfo(set, index, ref device))
                    break;
                if (!IsAdapterMatchingHardwareIds(device.Node, hardwareIds))
                    continue;
                uint status = 0;
                uint problem = 0;
                uint cr = CM_Get_DevNode_Status(out status, out problem, device.Node, 0);
                // Skip non-present phantom devnodes left behind by uninstalled/superseded installs.
                if (cr == CrNoSuchDevnode)
                    continue;
                bool disabled = (cr == 0 && problem == CmProbDisabled);
                bool hasProblem = (cr == 0 && ((status & DnHasProblem) != 0 && problem != 0));
                bool healthy = (cr == 0 && !disabled && !hasProblem);
                if (!result.Found || healthy)
                {
                    result.Found = true;
                    result.Status = status;
                    result.Problem = problem;
                    result.Disabled = disabled;
                    result.Healthy = healthy;
                }
                if (healthy)
                    return result;
            }
        }
        finally
        {
            SetupDiDestroyDeviceInfoList(set);
        }
        return result;
    }

    internal static AdapterNodeStatus QuerySideLanternStatus(uint flags)
    {
        return QueryAdapterStatus(SideLanternHardwareIds, flags);
    }

    internal static bool SideLanternDriverIsPresent(uint flags)
    {
        return FindSideLanternAdapterInstanceIds(flags).Length > 0;
    }

    internal static bool MttDriverIsPresent(uint flags)
    {
        return FindMttAdapterInstanceIds(flags).Length > 0;
    }

    internal static bool DriverIsPresent(uint flags)
    {
        return SideLanternDriverIsPresent(flags) || MttDriverIsPresent(flags);
    }

    private static bool IsMonitorOfAdapter(IntPtr set, string name, string[] targetHardwareIds)
    {
        var data = new DeviceInterface { Size = (uint)Marshal.SizeOf(typeof(DeviceInterface)) };
        if (String.IsNullOrEmpty(name) || !SetupDiOpenDeviceInterface(set, name, 0, ref data))
            return false;

        var device = new DeviceInfo { Size = (uint)Marshal.SizeOf(typeof(DeviceInfo)) };
        uint requiredBytes;
        // A null detail buffer still fills the device info when the interface exists.
        SetupDiGetDeviceInterfaceDetail(set, ref data, IntPtr.Zero, 0, out requiredBytes, ref device);
        if (Marshal.GetLastWin32Error() != InsufficientBuffer || requiredBytes == 0)
            return false;

        uint parent;
        return CM_Get_Parent(out parent, device.Node, 0) == 0 && IsAdapterMatchingHardwareIds(parent, targetHardwareIds);
    }

    private static bool IsExtendedVirtualOutput(IntPtr interfaces, string source, string[] targetHardwareIds)
    {
        bool found = false;
        for (uint index = 0; ; index++)
        {
            var target = new DisplayDevice { Size = (uint)Marshal.SizeOf(typeof(DisplayDevice)) };
            if (!EnumDisplayDevices(source, index, ref target, GetMonitorInterface))
                return found;
            if ((target.Flags & Active) == 0)
                continue;
            if (found || !IsMonitorOfAdapter(interfaces, target.Interface, targetHardwareIds))
                return false;
            found = true;
        }
    }

    private static bool WriteMode(string tag, string source, uint index)
    {
        var mode = new DisplayMode { Size = (ushort)Marshal.SizeOf(typeof(DisplayMode)) };
        if (!EnumDisplaySettings(source, index, ref mode))
            return false;
        if (mode.Width > 0 && mode.Height > 0 && mode.RefreshRate > 1)
            Console.WriteLine("{0}\t{1}\t{2}\t{3}\t{4}", tag, source, mode.Width, mode.Height, mode.RefreshRate);
        return true;
    }

    private static int Main()
    {
        CultureInfo.CurrentCulture = CultureInfo.InvariantCulture;
        try
        {
            AdapterNodeStatus sideLanternStatus = QuerySideLanternStatus(0);
            if (sideLanternStatus.Found && !sideLanternStatus.Healthy)
            {
                Console.WriteLine("present\t0");
                Console.WriteLine("driver\tsidelantern-vdd");
                Console.WriteLine("installed\t1");
                Console.WriteLine("state\t{0}", sideLanternStatus.Disabled ? "disabled" : "problem");
                Console.WriteLine("problem\t{0}", sideLanternStatus.Problem);
                return 0;
            }

            bool sideLanternPresent = sideLanternStatus.Found && sideLanternStatus.Healthy;
            bool mttPresent = !sideLanternPresent && MttDriverIsPresent(Present);
            bool detected = sideLanternPresent || mttPresent;
            string driverTag = sideLanternPresent ? "sidelantern-vdd" : (mttPresent ? "mttvdd" : "none");
            string[] targetHardwareIds = sideLanternPresent ? SideLanternHardwareIds : MttHardwareIds;

            Console.WriteLine("present\t{0}", detected ? "1" : "0");
            Console.WriteLine("driver\t{0}", driverTag);
            if (sideLanternPresent)
            {
                Console.WriteLine("installed\t1");
                Console.WriteLine("state\tready");
                Console.WriteLine("problem\t0");
            }
            if (!detected)
                return 0;

            IntPtr interfaces = SetupDiCreateDeviceInfoList(IntPtr.Zero, IntPtr.Zero);
            if (interfaces == InvalidHandle)
                throw new Win32Exception(Marshal.GetLastWin32Error());
            try
            {
                for (uint index = 0; ; index++)
                {
                    var source = new DisplayDevice { Size = (uint)Marshal.SizeOf(typeof(DisplayDevice)) };
                    if (!EnumDisplayDevices(null, index, ref source, 0))
                        return 0;
                    if ((source.Flags & (Active | Primary)) != Active || !IsExtendedVirtualOutput(interfaces, source.Name, targetHardwareIds))
                        continue;
                    Console.WriteLine("display\t{0}", source.Name);
                    WriteMode("current", source.Name, CurrentMode);
                    for (uint mode = 0; WriteMode("mode", source.Name, mode); mode++) { }
                }
            }
            finally
            {
                SetupDiDestroyDeviceInfoList(interfaces);
            }
        }
        catch (Win32Exception error)
        {
            Console.Error.WriteLine(error.Message);
            return 1;
        }
    }
}
