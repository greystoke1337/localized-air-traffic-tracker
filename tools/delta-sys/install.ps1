# Installs Delta PC Stats (sends this PC's stats to the Delta desk display over USB) and
# starts it with Windows from a Startup folder shortcut. It shows a tray icon.
# Usage: powershell -ExecutionPolicy Bypass -File tools\delta-sys\install.ps1 [-Uninstall]
param(
    [string]$Python = "",
    [switch]$Uninstall
)
$ErrorActionPreference = "Stop"
$script   = Join-Path $PSScriptRoot "delta_sys.py"
$startup  = [Environment]::GetFolderPath("Startup")
$shortcut = Join-Path $startup "Delta PC Stats.lnk"
$oldLink  = Join-Path $startup "Delta SYS.lnk"
$icon     = Join-Path $env:LOCALAPPDATA "delta-sys\delta-pc-stats.ico"

if ($Uninstall) {
    Remove-Item $shortcut, $oldLink -ErrorAction SilentlyContinue
    Get-CimInstance Win32_Process -Filter "Name='pythonw.exe'" |
        Where-Object { $_.CommandLine -like "*delta_sys.py*" } |
        ForEach-Object { Stop-Process -Id $_.ProcessId }
    Write-Host "Delta PC Stats removed from startup and stopped."
    exit 0
}

if (-not $Python) { $Python = (Get-Command python -ErrorAction Stop).Source }
$pythonw = Join-Path (Split-Path $Python) "pythonw.exe"
& $Python -m pip install --user -r (Join-Path $PSScriptRoot "requirements.txt")
New-Item -ItemType Directory -Force (Split-Path $icon) | Out-Null
& $Python $script --write-icon $icon

# Restart any copy already running so the new version (and tray icon) loads
Get-CimInstance Win32_Process -Filter "Name='pythonw.exe'" |
    Where-Object { $_.CommandLine -like "*delta_sys.py*" } |
    ForEach-Object { Stop-Process -Id $_.ProcessId }
Remove-Item $oldLink -ErrorAction SilentlyContinue

$shell = New-Object -ComObject WScript.Shell
$lnk = $shell.CreateShortcut($shortcut)
$lnk.TargetPath       = $pythonw
$lnk.Arguments        = "`"$script`""
$lnk.WorkingDirectory = $PSScriptRoot
$lnk.Description      = "Sends CPU, GPU, RAM, fan and network stats to the Delta desk display over USB"
$lnk.IconLocation     = "$icon,0"
$lnk.Save()
Start-Process $pythonw -ArgumentList "`"$script`"" -WorkingDirectory $PSScriptRoot
Write-Host "Delta PC Stats installed: $shortcut (look for the triangle in the tray)"
Write-Host "Logs: $env:LOCALAPPDATA\delta-sys"
