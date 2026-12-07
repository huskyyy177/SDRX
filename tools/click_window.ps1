param(
    [string]$ProcessName = "sdrx",
    [int]$X = 0,
    [int]$Y = 0
)

Add-Type @"
using System;
using System.Runtime.InteropServices;
public class SdrxClick {
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr value);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hWnd, IntPtr insertAfter,
        int x, int y, int width, int height, uint flags);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy,
        uint data, UIntPtr extraInfo);
}
"@

try { [void][SdrxClick]::SetProcessDpiAwarenessContext([IntPtr](-4)) } catch {}

$process = Get-Process -Name $ProcessName -ErrorAction Stop |
    Where-Object { $_.MainWindowHandle -ne 0 } |
    Select-Object -First 1
if (-not $process) { throw "No visible window for $ProcessName" }

$handle = $process.MainWindowHandle
[void][SdrxClick]::ShowWindow($handle, 9)
$topmost = [IntPtr](-1)
$notTopmost = [IntPtr](-2)
$flags = 0x0002 -bor 0x0001 -bor 0x0040
[void][SdrxClick]::SetWindowPos($handle, $topmost, 0, 0, 0, 0, $flags)
[void][SdrxClick]::BringWindowToTop($handle)
[void][SdrxClick]::SetForegroundWindow($handle)
Start-Sleep -Milliseconds 400

$rect = New-Object SdrxClick+RECT
[void][SdrxClick]::GetWindowRect($handle, [ref]$rect)
$screenX = $rect.Left + $X
$screenY = $rect.Top + $Y
[void][SdrxClick]::SetCursorPos($screenX, $screenY)
Start-Sleep -Milliseconds 120
[SdrxClick]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 60
[SdrxClick]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 500
[void][SdrxClick]::SetWindowPos($handle, $notTopmost, 0, 0, 0, 0, $flags)

Write-Output "clicked window-relative ($X,$Y) at screen ($screenX,$screenY)"
