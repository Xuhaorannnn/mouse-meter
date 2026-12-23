[CmdletBinding()]
param(
    [string]$SourceExe = ""
)

$ErrorActionPreference = "Stop"
$appName = "MouseMeter"
$installDir = Join-Path ([Environment]::GetFolderPath("LocalApplicationData")) ("Programs\" + $appName)
$exe = Join-Path $installDir ($appName + ".exe")
$runKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"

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

# Per-user startup: a quoted absolute path is required because it contains spaces.
New-Item -Path $runKey -Force | Out-Null
Set-ItemProperty -LiteralPath $runKey -Name $appName -Value ('"' + $exe + '"') -Type String

# A Start Menu shortcut gives a convenient way to reopen the badge after choosing Exit.
$shortcutPath = Join-Path ([Environment]::GetFolderPath("Programs")) "MouseMeter.lnk"
$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut($shortcutPath)
$shortcut.TargetPath = $exe
$shortcut.WorkingDirectory = $installDir
$shortcut.Description = "MouseMeter - one-slot mouse battery badge for the taskbar"
$shortcut.IconLocation = $exe + ",0"
$shortcut.Save()
[void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($shell)

# Start the installed copy. The one-slot badge appears by itself.
$final = Start-Process -FilePath $exe -PassThru
Start-Sleep -Milliseconds 1000
$final.Refresh()
if ($final.HasExited) {
    throw "MouseMeter was installed but its first launch exited unexpectedly."
}

# Windows 11 remembers tray visibility per executable. Promote the real
# notification icon so it sits beside the system glyphs instead of overflow.
$notifyRoot = "HKCU:\Control Panel\NotifyIconSettings"
if (Test-Path -LiteralPath $notifyRoot) {
    Get-ChildItem -LiteralPath $notifyRoot -ErrorAction SilentlyContinue |
        Where-Object { (Get-ItemProperty -LiteralPath $_.PSPath -ErrorAction SilentlyContinue).ExecutablePath -ieq $exe } |
        ForEach-Object { Set-ItemProperty -LiteralPath $_.PSPath -Name IsPromoted -Value 1 -Type DWord }
}

$registered = (Get-ItemProperty -LiteralPath $runKey -Name $appName).$appName
if ($registered -ne ('"' + $exe + '"')) {
    throw "The startup registration could not be verified."
}

Write-Output ("Installed:   " + $exe)
Write-Output ("Autostart:   enabled for current user")
Write-Output ("Shortcut:    " + $shortcutPath)
Write-Output ("Process ID:  " + $final.Id)
