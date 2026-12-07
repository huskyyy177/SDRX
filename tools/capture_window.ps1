param(
    [string]$ProcessName = "sdrx",
    [string]$OutputPath = "build/screenshot.png"
)

Add-Type @"
using System;
using System.Runtime.InteropServices;
public class SdrxDpi {
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr value);
}
"@

try {
    # DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    [void][SdrxDpi]::SetProcessDpiAwarenessContext([IntPtr](-4))
} catch {
    Write-Warning "Could not enable DPI awareness: $_"
}

Add-Type @"
using System;
using System.Runtime.InteropServices;
public class SdrxWin32 {
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hWnd, IntPtr insertAfter,
        int x, int y, int width, int height, uint flags);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
}
"@

Add-Type -AssemblyName System.Drawing

$process = Get-Process -Name $ProcessName -ErrorAction Stop |
    Where-Object { $_.MainWindowHandle -ne 0 } |
    Select-Object -First 1
if (-not $process) {
    throw "No visible window for process $ProcessName"
}

$handle = $process.MainWindowHandle
[void][SdrxWin32]::ShowWindow($handle, 9)
$topmost = [IntPtr](-1)
$notTopmost = [IntPtr](-2)
$swpNoMoveNoSizeShow = 0x0002 -bor 0x0001 -bor 0x0040
[void][SdrxWin32]::SetWindowPos($handle, $topmost, 0, 0, 0, 0, $swpNoMoveNoSizeShow)
[void][SdrxWin32]::BringWindowToTop($handle)
[void][SdrxWin32]::SetForegroundWindow($handle)
Start-Sleep -Milliseconds 900

$rect = New-Object SdrxWin32+RECT
if (-not [SdrxWin32]::GetWindowRect($handle, [ref]$rect)) {
    throw "GetWindowRect failed"
}

$width = $rect.Right - $rect.Left
$height = $rect.Bottom - $rect.Top
if ($width -le 0 -or $height -le 0) {
    throw "Invalid window size ${width}x${height}"
}

$bitmap = New-Object System.Drawing.Bitmap($width, $height)
$graphics = [System.Drawing.Graphics]::FromImage($bitmap)
$graphics.CopyFromScreen($rect.Left, $rect.Top, 0, 0, $bitmap.Size)
$bitmap.Save($OutputPath, [System.Drawing.Imaging.ImageFormat]::Png)
$graphics.Dispose()
$bitmap.Dispose()
[void][SdrxWin32]::SetWindowPos($handle, $notTopmost, 0, 0, 0, 0, $swpNoMoveNoSizeShow)

Write-Output "captured ${width}x${height} to $OutputPath"
