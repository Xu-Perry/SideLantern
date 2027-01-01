[CmdletBinding()]
param(
  [switch]$ListOnly,
  [switch]$ResetOnly
)

$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using System.Threading;
using Microsoft.Win32.SafeHandles;

public static class DualSenseTriggerDemo {
  [StructLayout(LayoutKind.Sequential)] struct SP_DEVICE_INTERFACE_DATA { public int cbSize; public Guid InterfaceClassGuid; public int Flags; public IntPtr Reserved; }
  [DllImport("hid.dll")] static extern void HidD_GetHidGuid(out Guid g);
  [DllImport("setupapi.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern IntPtr SetupDiGetClassDevs(ref Guid g, IntPtr e, IntPtr hw, uint f);
  [DllImport("setupapi.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetupDiEnumDeviceInterfaces(IntPtr s, IntPtr d, ref Guid g, uint i, ref SP_DEVICE_INTERFACE_DATA data);
  [DllImport("setupapi.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr s, ref SP_DEVICE_INTERFACE_DATA data, IntPtr detail, uint size, out uint req, IntPtr dev);
  [DllImport("setupapi.dll")] static extern bool SetupDiDestroyDeviceInfoList(IntPtr s);
  [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string p, uint acc, uint sh, IntPtr sa, uint cd, uint fl, IntPtr t);
  [DllImport("kernel32.dll", SetLastError=true)] static extern bool WriteFile(SafeFileHandle h, byte[] buf, uint len, out uint written, IntPtr ov);

  static byte[] MakeReport(byte rightMode, byte[] rightParams, byte leftMode, byte[] leftParams) {
    byte[] buf = new byte[48];
    buf[0] = 0x02;
    buf[1] = 0x0C; // 0x04 Right + 0x08 Left
    buf[11] = rightMode;
    if (rightParams != null) Array.Copy(rightParams, 0, buf, 12, Math.Min(10, rightParams.Length));
    buf[22] = leftMode;
    if (leftParams != null) Array.Copy(leftParams, 0, buf, 23, Math.Min(10, leftParams.Length));
    return buf;
  }

  static byte[] MakeTenZoneFeedbackParams(int startZone, int rawStrength0to7) {
    ushort mask = 0;
    uint pack = 0;
    for (int i = startZone; i < 10; i++) {
      mask |= (ushort)(1 << i);
      pack |= ((uint)(rawStrength0to7 & 7) << (3 * i));
    }
    return new byte[] {
      (byte)(mask & 0xFF), (byte)((mask >> 8) & 0x03),
      (byte)(pack & 0xFF), (byte)((pack >> 8) & 0xFF),
      (byte)((pack >> 16) & 0xFF), (byte)((pack >> 24) & 0xFF),
      0, 0, 0, 0
    };
  }

  static byte[] MakeWeaponParams(int startZone, int endZone, int rawStrength0to7) {
    ushort mask = (ushort)((1 << startZone) | (1 << endZone));
    return new byte[] {
      (byte)(mask & 0xFF), (byte)((mask >> 8) & 0x03),
      (byte)(rawStrength0to7 & 7), 0, 0, 0, 0, 0, 0, 0
    };
  }

  static byte[] MakeTenZoneVibrationParams(int startZone, int rawAmp0to7, byte freqHz) {
    ushort mask = 0;
    uint pack = 0;
    for (int i = startZone; i < 10; i++) {
      mask |= (ushort)(1 << i);
      pack |= ((uint)(rawAmp0to7 & 7) << (3 * i));
    }
    return new byte[] {
      (byte)(mask & 0xFF), (byte)((mask >> 8) & 0x03),
      (byte)(pack & 0xFF), (byte)((pack >> 8) & 0xFF),
      (byte)((pack >> 16) & 0xFF), (byte)((pack >> 24) & 0xFF),
      0, 0, freqHz, 0
    };
  }

  static void Send(SafeFileHandle h, string label, byte[] report) {
    uint written = 0;
    bool ok = WriteFile(h, report, (uint)report.Length, out written, IntPtr.Zero);
    Console.WriteLine(DateTime.Now.ToString("HH:mm:ss.fff") + " " + label + " OK=" + ok + " WRITTEN=" + written + " ERR=" + Marshal.GetLastWin32Error());
  }

  public static void Run(bool listOnly, bool resetOnly) {
    Guid g; HidD_GetHidGuid(out g);
    IntPtr set = SetupDiGetClassDevs(ref g, IntPtr.Zero, IntPtr.Zero, 0x12u);
    int found = 0;
    try {
      for (uint i = 0; ; i++) {
        var data = new SP_DEVICE_INTERFACE_DATA { cbSize = Marshal.SizeOf<SP_DEVICE_INTERFACE_DATA>() };
        if (!SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref g, i, ref data)) break;
        uint req = 0;
        SetupDiGetDeviceInterfaceDetail(set, ref data, IntPtr.Zero, 0, out req, IntPtr.Zero);
        IntPtr buf = Marshal.AllocHGlobal((int)req);
        try {
          Marshal.WriteInt32(buf, IntPtr.Size == 8 ? 8 : 6);
          if (!SetupDiGetDeviceInterfaceDetail(set, ref data, buf, req, out req, IntPtr.Zero)) continue;
          string path = Marshal.PtrToStringUni(IntPtr.Add(buf, 4));
          if (path == null || !path.ToLowerInvariant().Contains("vid_054c&pid_0ce6")) continue;
          found++;
          Console.WriteLine("TARGET_HID=" + path);
          if (listOnly) continue;
          using (var h = CreateFileW(path, 0xC0000000u, 3u, IntPtr.Zero, 3u, 0u, IntPtr.Zero)) {
            if (h.IsInvalid) { Console.WriteLine("OPEN_ERR=" + Marshal.GetLastWin32Error()); continue; }
            if (resetOnly) {
              Send(h, "STAGE4_RESET_OFF", MakeReport(0x05, null, 0x05, null));
              continue;
            }
            try {
              Send(h, "STAGE1_L2_FEEDBACK_R2_WEAPON", MakeReport(0x25, MakeWeaponParams(2, 6, 7), 0x21, MakeTenZoneFeedbackParams(2, 7)));
              Thread.Sleep(5000);
              Send(h, "STAGE2_L2_WEAPON_R2_VIBRATION", MakeReport(0x26, MakeTenZoneVibrationParams(2, 7, 35), 0x25, MakeWeaponParams(2, 6, 7)));
              Thread.Sleep(5000);
              Send(h, "STAGE3_BOTH_CONTINUOUS_HEAVY", MakeReport(0x01, new byte[]{0x20, 0xFF}, 0x01, new byte[]{0x20, 0xFF}));
              Thread.Sleep(4000);
            } finally {
              Send(h, "STAGE4_RESET_OFF", MakeReport(0x05, null, 0x05, null));
            }
          }
        } finally { Marshal.FreeHGlobal(buf); }
      }
    } finally { SetupDiDestroyDeviceInfoList(set); }
    Console.WriteLine("FOUND_DEVICES=" + found);
  }
}
"@
[DualSenseTriggerDemo]::Run($ListOnly.IsPresent, $ResetOnly.IsPresent)