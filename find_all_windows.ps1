Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;

public class WinList2 {
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern bool EnumWindows(EnumWindowsProc enumProc, IntPtr lParam);

    [DllImport("user32.dll", CharSet = CharSet.Auto, SetLastError = true)]
    public static extern int GetWindowText(IntPtr hWnd, StringBuilder lpString, int nMaxCount);

    [DllImport("user32.dll", SetLastError = true, CharSet = CharSet.Auto)]
    public static extern int GetClassName(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);

    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr hWnd);
}
"@

[WinList2]::EnumWindows({
    param($hwnd, $lParam)
    if ([WinList2]::IsWindowVisible($hwnd)) {
        $sbTitle = New-Object System.Text.StringBuilder 256
        [WinList2]::GetWindowText($hwnd, $sbTitle, 256) | Out-Null
        $title = $sbTitle.ToString()

        $sbClass = New-Object System.Text.StringBuilder 256
        [WinList2]::GetClassName($hwnd, $sbClass, 256) | Out-Null
        $class = $sbClass.ToString()

        if ($title.Length -gt 0) {
            Write-Host "HWND: $hwnd | Class: $class | Title: $title"
        }
    }
    return $true
}, [IntPtr]::Zero) | Out-Null
