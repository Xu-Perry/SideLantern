---
name: dualsense-adaptive-trigger-test
description: Run and validate the 14-second DualSense adaptive-trigger haptic demo against the SideLanternHID virtual DualSense (VID_054C&PID_0CE6) on Windows, including preflight checks, report-write verification, guaranteed 0x05 reset, and failure handling.
---

# DualSense Adaptive Trigger Demo Test

Use this skill when the owner or SideLantern Lead asks to send the standard DualSense adaptive-trigger test sequence on a Windows host (for example FUXI during manual feel testing or "发测试板机"). It is a live HID output test for the SideLanternHID virtual DualSense, not an automated functional assertion of tactile feel.

Related protocol background: [`docs/superpowers/specs/2027-01-01-dualsense-adaptive-triggers.md`](../../../docs/superpowers/specs/2027-01-01-dualsense-adaptive-triggers.md).

## Safety & Boundaries

- Run ONLY when the owner/Lead explicitly asks to send the trigger test sequence or test the triggers.
- The default sequence writes 48-byte USB DualSense Output Report `0x02` packets to every currently enumerated `VID_054C&PID_0CE6` HID interface. On FUXI with only the SideLanternHID virtual DualSense active, `FOUND_DEVICES=1`. If a physical DualSense is also plugged in, it is enumerated too; stop and confirm with the owner if that is not intended.
- Do NOT modify files or configs, do NOT restart `SideLanternService` or Sunshine, and do NOT reboot the PC for this test.
- Always end with both triggers Off (`0x05`). The script sends `STAGE4_RESET_OFF` in a `finally` block; do not edit it to skip the reset. If the process is force-killed mid-sequence, ask before restarting the stream/service, or use the script's `-ResetOnly` switch to send `0x05` Off to both triggers.
- Requires an elevated Windows PowerShell (the HID interface is opened read/write). If the shell is sandboxed or non-elevated, rerun the same powered command elevated.
- "只发测试序列，不用抓日志" means do not collect `sunshine.log`/service logs for that request; the script's stdout is the only expected output.

## Preflight (read-only)

Verify an active SideLanternHID DualSense slot and host state:

```powershell
sc.exe query SideLanternService
Invoke-WebRequest -UseBasicParsing -Uri 'http://127.0.0.1:47989/serverinfo' -TimeoutSec 5 | Select-Object StatusCode
Get-PnpDevice -Status OK -ErrorAction SilentlyContinue | Where-Object {
  $_.InstanceId -like '*SIDELANTERNHID*' -or $_.InstanceId -like '*VID_054C&PID_0CE6*'
} | Select-Object Status,Class,FriendlyName,InstanceId | Format-Table -AutoSize -Wrap
Get-Content 'C:\ProgramData\SideLantern\host\config\sunshine.conf' | Select-String '^gamepad'
```

Expected host config/state:

- `sunshine.conf`: `gamepad_driver = sidelantern_hid` and `gamepad = ds5` or `auto` (a PS client connected reports `LI_CTYPE_PS` so `auto` allocates a DualSense profile).
- PnP Status=OK: `ROOT\SIDELANTERNHID\0000` (control), a `SWD\SIDELANTERNHID\SLOT_*` virtual gamepad, and a `VHF\VID_054C&PID_0CE6` VHF HID device.
- Optional read-only sanity check (only when troubleshooting; skip when told not to collect logs): `C:\ProgramData\SideLantern\host\config\sunshine.log` contains `Allocated SideLanternHID slot N (profile=3)` and `first output report (profile=3, reportId=0x2, len=48, ...)`.

## Run

From the repository root on the Windows host:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .agents/skills/dualsense-adaptive-trigger-test/scripts/dualsense-adaptive-trigger-demo.ps1
```

Useful safe switches for preflight / recovery:

```powershell
# Enumerate target HID interfaces without writing anything
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .agents/skills/dualsense-adaptive-trigger-test/scripts/dualsense-adaptive-trigger-demo.ps1 -ListOnly

# Send only the Off (0x05) release report to both triggers
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .agents/skills/dualsense-adaptive-trigger-test/scripts/dualsense-adaptive-trigger-demo.ps1 -ResetOnly
```

Elevated invocation from an automation shell (Orca/agent sandbox constrained):

```powershell
Start-Process -FilePath 'powershell.exe' -Verb RunAs -Wait -ArgumentList '-NoProfile','-ExecutionPolicy','Bypass','-File','E:\sunshinecustom\side-lantern\.agents\skills\dualsense-adaptive-trigger-test\scripts\dualsense-adaptive-trigger-demo.ps1'
```

## Sequence Written

The script sends four 48-byte USB Output Report `0x02` frames (`buf[0]=0x02`, `buf[1]=0x0C`; right trigger mode at `buf[11]` + params `buf[12..21]`, left trigger mode at `buf[22]` + params `buf[23..32]`; **right first, left second**):

| Stage | Right trigger (R2) | Left trigger (L2) | Hold |
| --- | --- | --- | --- |
| 1 | `0x25` Semi-auto Weapon, zones 2 & 6, raw force 7 | `0x21` Feedback 10-zone, start zone 2, raw strength 7 | 5 s |
| 2 | `0x26` Vibration 10-zone, start zone 2, raw amplitude 7, 35 Hz | `0x25` Semi-auto Weapon, zones 2 & 6, raw force 7 | 5 s |
| 3 | `0x01` Continuous heavy resistance (`start=0x20`, `force=0xFF`) | `0x01` Continuous heavy resistance (`start=0x20`, `force=0xFF`) | 4 s |
| 4 | `0x05` Off reset | `0x05` Off reset | immediate (always sent) |

Total sequence duration is about 14 seconds plus process/Add-Type startup (observed elapsed wall time on FUXI ~16.2 s).

## Expected Output

Example from a successful FUXI run:

```text
TARGET_HID=\\?\hid#vid_054c&pid_0ce6#2&af9c7dc&0&0000#{4d1e55b2-f16f-11cf-88cb-001111000030}
20:26:15.250 STAGE1_L2_FEEDBACK_R2_WEAPON OK=True WRITTEN=48 ERR=0
20:26:20.256 STAGE2_L2_WEAPON_R2_VIBRATION OK=True WRITTEN=48 ERR=0
20:26:25.271 STAGE3_BOTH_CONTINUOUS_HEAVY OK=True WRITTEN=48 ERR=0
20:26:29.286 STAGE4_RESET_OFF OK=True WRITTEN=48 ERR=0
FOUND_DEVICES=1
```

Success criteria:

- `FOUND_DEVICES` equals the intended number of virtual DualSense interfaces (normally `1` on FUXI with a single active SideLanternHID slot).
- All four stage lines report `OK=True`, `WRITTEN=48`, `ERR=0`, with `STAGE4_RESET_OFF` last.
- Return the script's stdout verbatim to the requester. Do not claim tactile feel was verified from script output alone: the script proves the HID output reports were written; owner/remote player confirmation proves the triggers physically felt correct.

## Failure Handling

- `FOUND_DEVICES=0`: no active `VID_054C&PID_0CE6` HID interface. Check that a stream is connected, `gamepad_driver=sidelantern_hid`, and a `SWD\SIDELANTERNHID\SLOT_*` + `VHF\VID_054C&PID_0CE6` pair is Status=OK. Do not substitute another VID/PID.
- `OPEN_ERR=5` (Access Denied): rerun the same script elevated.
- `OPEN_ERR=2` / `OPEN_ERR=1167`: device is not present or not started; inspect SideLanternHID PnP state read-only.
- `OK=False` or `WRITTEN!=48` on a stage: record the Win32 `ERR` value and stop; do not report success. Because the reset runs in `finally`, check whether `STAGE4_RESET_OFF` was still emitted; if not, use `-ResetOnly` or ask the owner before restarting anything.
- `TARGET_HID` instance hash changing between runs (for example `2&af9c7dc` → `2&387d0963`) is normal when a stream reconnects and SideLanternHID creates a new virtual slot; it is not itself a failure.
- If multiple devices appear, a physical DualSense may also be attached; verify with the owner before sending again, since the script writes to every matching `VID_054C&PID_0CE6` interface.