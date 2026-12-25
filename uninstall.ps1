[CmdletBinding(SupportsShouldProcess = $true, ConfirmImpact = "High")]
param()

$ErrorActionPreference = "Stop"
$appName = "MouseMeter"
$installDir = Join-Path ([Environment]::GetFolderPath("LocalApplicationData")) ("Programs\" + $appName)
$exe = Join-Path $installDir ($appName + ".exe")
$runKey = "Software\Microsoft\Windows\CurrentVersion\Run"
$settingsKey = "HKCU:\Software\MouseMeter"
$shortcutPath = Join-Path ([Environment]::GetFolderPath("Programs")) "MouseMeter.lnk"

if (-not $PSCmdlet.ShouldProcess($exe, "Close MouseMeter, remove startup and uninstall this per-user app")) {
    return
}

if (-not ("MouseMeterUninstallNative" -as [type])) {
    Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class MouseMeterUninstallNative {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindow(string className, string windowName);
    [DllImport("user32.dll")]
    public static extern bool PostMessageW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
}
"@
}

# Ask the hidden controller to exit normally so the capsule/badge disappears cleanly.
for ($i = 0; $i -lt 25; $i++) {
    $h = [MouseMeterUninstallNative]::FindWindow("MouseMeter.Tray.v1", $null)
    if ($h -eq [IntPtr]::Zero) { break }
    [void][MouseMeterUninstallNative]::PostMessageW($h, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 100
}
Get-Process -Name $appName -ErrorAction SilentlyContinue | ForEach-Object {
    try {
        if ($_.Path -and [string]::Equals($_.Path, $exe, [StringComparison]::OrdinalIgnoreCase)) {
            Stop-Process -Id $_.Id -Force
        }
    } catch { }
}
Start-Sleep -Milliseconds 300

# Remove only this app's per-user startup value and settings. Use the .NET
# registry API here as well: some Windows PowerShell 5.1 systems have problems
# with registry-provider writes on the existing Run key.
$run = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($runKey, $true)
if ($null -ne $run) {
    try {
        if ($null -ne $run.GetValue($appName)) { $run.DeleteValue($appName, $false) }
    } finally {
        $run.Close()
    }
}
if (Test-Path -LiteralPath $settingsKey) {
    Remove-Item -LiteralPath $settingsKey -Recurse -Force
}
if (Test-Path -LiteralPath $shortcutPath -PathType Leaf) {
    Remove-Item -LiteralPath $shortcutPath -Force
}

# Forget any legacy per-exe notification-area preference for the installed copy only.
$trayRoot = "HKCU:\Control Panel\NotifyIconSettings"
foreach ($key in @(Get-ChildItem -LiteralPath $trayRoot -ErrorAction SilentlyContinue)) {
    $value = Get-ItemProperty -LiteralPath $key.PSPath -ErrorAction SilentlyContinue
    if ($value -and $value.ExecutablePath -and
        [string]::Equals([string]$value.ExecutablePath, $exe, [StringComparison]::OrdinalIgnoreCase)) {
        Remove-Item -LiteralPath $key.PSPath -Force
    }
}

# Delete the install directory only when it is exactly the folder we created.
if (Test-Path -LiteralPath $installDir) {
    $item = Get-Item -LiteralPath $installDir -Force
    if (-not $item.PSIsContainer) { throw "Expected an install folder: $installDir" }
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Refusing to recurse into a reparse point: $installDir" }
    $actual = [IO.Path]::GetFullPath($item.FullName).TrimEnd("\")
    $expected = [IO.Path]::GetFullPath($installDir).TrimEnd("\")
    if (-not [string]::Equals($actual, $expected, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Install path validation failed."
    }
    Remove-Item -LiteralPath $actual -Recurse -Force
}

Write-Output "MouseMeter has been uninstalled. Startup, settings, shortcut and install folder were removed."
