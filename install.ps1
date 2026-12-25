[CmdletBinding()]
param(
    [string]$SourceExe = ""
)

$ErrorActionPreference = "Stop"
$appName = "MouseMeter"
$installDir = Join-Path ([Environment]::GetFolderPath("LocalApplicationData")) ("Programs\" + $appName)
$exe = Join-Path $installDir ($appName + ".exe")
$runKey = "Software\Microsoft\Windows\CurrentVersion\Run"

if (-not $SourceExe) {
    $candidates = @(
        (Join-Path $PSScriptRoot "MouseMeter.exe"),
        (Join-Path (Split-Path $PSScriptRoot -Parent) "dist\MouseMeter.exe")
    )
    $SourceExe = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}
if (-not $SourceExe) {
    throw "MouseMeter.exe was not found next to this script or in ..\dist."
}
$source = (Resolve-Path -LiteralPath $SourceExe).Path
if ((Get-Item -LiteralPath $source).Length -lt 30000) {
    throw "The source file is not the expected MouseMeter executable: $source"
}

if (-not ("MouseMeterSetupNative" -as [type])) {
    Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class MouseMeterSetupNative {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindow(string className, string windowName);
    [DllImport("user32.dll")]
    public static extern bool PostMessageW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
}
"@
}

function Close-MouseMeterWindow {
    # Ask the hidden controller to exit cleanly; it also removes the taskbar badge.
    for ($i = 0; $i -lt 25; $i++) {
        $h = [MouseMeterSetupNative]::FindWindow("MouseMeter.Tray.v1", $null)
        if ($h -eq [IntPtr]::Zero) { break }
        [void][MouseMeterSetupNative]::PostMessageW($h, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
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
}

Write-Output "Installing MouseMeter for the current user..."
Close-MouseMeterWindow
try {
    # Files received through a browser, chat app or archive may carry Mark-of-the-Web.
    # Clearing it on this extracted package avoids avoidable SmartScreen prompts.
    Get-ChildItem -LiteralPath $PSScriptRoot -Recurse -File -ErrorAction SilentlyContinue |
        ForEach-Object { Unblock-File -LiteralPath $_.FullName -ErrorAction SilentlyContinue }
} catch { }
New-Item -ItemType Directory -Path $installDir -Force | Out-Null

if (-not [string]::Equals($source, $exe, [StringComparison]::OrdinalIgnoreCase)) {
    $staged = $exe + ".new"
    Copy-Item -LiteralPath $source -Destination $staged -Force
    Move-Item -LiteralPath $staged -Destination $exe -Force
}
if ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne
    (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash) {
    throw "The installed executable did not match the source file."
}
try { Unblock-File -LiteralPath $exe -ErrorAction SilentlyContinue } catch { }

# Per-user startup: a quoted absolute path is required because it contains spaces.
# Write through the .NET registry API. Windows PowerShell 5.1's New-Item -Force
# can fail on an existing Run key with "data area passed to a system call is too small".
$run = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($runKey)
if ($null -eq $run) { throw "Could not open the current user's startup registry key." }
try {
    $run.SetValue($appName, ('"' + $exe + '"'), [Microsoft.Win32.RegistryValueKind]::String)
} finally {
    $run.Close()
}

# A Start Menu shortcut gives a convenient way to reopen the badge after choosing Exit.
$shortcutPath = Join-Path ([Environment]::GetFolderPath("Programs")) "MouseMeter.lnk"
try {
    $shell = New-Object -ComObject WScript.Shell
    $shortcut = $shell.CreateShortcut($shortcutPath)
    $shortcut.TargetPath = $exe
    $shortcut.WorkingDirectory = $installDir
    $shortcut.Description = "MouseMeter - mouse battery beside the system tray"
    $shortcut.IconLocation = $exe + ",0"
    $shortcut.Save()
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($shell)
} catch {
    Write-Warning "The app is installed, but the optional Start Menu shortcut could not be created."
}

# Start the installed copy. The one-slot badge appears by itself.
$final = Start-Process -FilePath $exe -PassThru
Start-Sleep -Milliseconds 1500
$final.Refresh()
if ($final.HasExited) {
    throw ("MouseMeter was installed but its first launch exited unexpectedly (exit code " + $final.ExitCode + "). Try running MouseMeter.exe directly from the extracted folder.")
}

# Remove visibility records left by old beta builds that used a native tray
# icon. Current builds draw their own badge and need no notification-area entry.
$notifyRoot = "HKCU:\Control Panel\NotifyIconSettings"
if (Test-Path -LiteralPath $notifyRoot) {
    Get-ChildItem -LiteralPath $notifyRoot -ErrorAction SilentlyContinue |
        Where-Object { (Get-ItemProperty -LiteralPath $_.PSPath -ErrorAction SilentlyContinue).ExecutablePath -ieq $exe } |
        ForEach-Object { Remove-Item -LiteralPath $_.PSPath -Force -ErrorAction SilentlyContinue }
}

$readRun = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($runKey, $false)
$registered = $null
if ($null -ne $readRun) {
    try { $registered = $readRun.GetValue($appName) } finally { $readRun.Close() }
}
if ($registered -ne ('"' + $exe + '"')) {
    throw "The startup registration could not be verified."
}

Write-Output ("Installed:   " + $exe)
Write-Output ("Autostart:   enabled for current user")
Write-Output ("Shortcut:    " + $shortcutPath)
Write-Output ("Process ID:  " + $final.Id)
Write-Output "Installed successfully. The badge should now appear just left of the system-tray arrow."
