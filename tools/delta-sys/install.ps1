# Installs delta-sys's Python packages and starts it with Windows (Startup folder shortcut).
# Usage: powershell -ExecutionPolicy Bypass -File tools\delta-sys\install.ps1 [-Uninstall]
param(
    [string]$Python = "",
    [switch]$Uninstall
)
$ErrorActionPreference = "Stop"
$script   = Join-Path $PSScriptRoot "delta_sys.py"
$shortcut = Join-Path ([Environment]::GetFolderPath("Startup")) "Delta SYS.lnk"

if ($Uninstall) {
    Remove-Item $shortcut -ErrorAction SilentlyContinue
    Get-CimInstance Win32_Process -Filter "Name='pythonw.exe'" |
        Where-Object { $_.CommandLine -like "*delta_sys.py*" } |
        ForEach-Object { Stop-Process -Id $_.ProcessId }
    Write-Host "Delta SYS removed from startup and stopped."
    exit 0
}

if (-not $Python) { $Python = (Get-Command python -ErrorAction Stop).Source }
$pythonw = Join-Path (Split-Path $Python) "pythonw.exe"
& $Python -m pip install --user -r (Join-Path $PSScriptRoot "requirements.txt")

$shell = New-Object -ComObject WScript.Shell
$lnk = $shell.CreateShortcut($shortcut)
$lnk.TargetPath       = $pythonw
$lnk.Arguments        = "`"$script`""
$lnk.WorkingDirectory = $PSScriptRoot
$lnk.Save()
Start-Process $pythonw -ArgumentList "`"$script`"" -WorkingDirectory $PSScriptRoot
Write-Host "Delta SYS installed: $shortcut"
Write-Host "Logs: $env:LOCALAPPDATA\delta-sys"
