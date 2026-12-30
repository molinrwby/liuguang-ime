param(
    [switch]$NoStart
)

$ErrorActionPreference = "Stop"

# Auto-elevate to Administrator for regsvr32 + AppContainer ACL (wait so caller sets HKCU autostart & starts daemon unelevated)
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Start-Process powershell -Verb RunAs -Wait -ArgumentList "-ExecutionPolicy Bypass -File `"$PSCommandPath`" -NoStart"
    $OutDir  = Join-Path (Split-Path -Parent $PSScriptRoot) "build\Release"
    $ExePath = Join-Path $OutDir "liuguang_server.exe"
    if (Test-Path $ExePath) {
        # Register silent Windows logon auto-start for current user (just like Sogou / WeChat IME)
        Set-ItemProperty -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -Name "LiuguangIME" -Value "`"$ExePath`"" -Force
        if (-not $NoStart) {
            Start-Process -FilePath $ExePath -WorkingDirectory $OutDir
        }
    }
    exit 0
}

$ProjectRoot = Split-Path -Parent $PSScriptRoot
$OutDir      = Join-Path $ProjectRoot "build\Release"
$DllPath     = Join-Path $OutDir "liuguang_tsf.dll"
$ExePath     = Join-Path $OutDir "liuguang_server.exe"

if (-not (Test-Path $DllPath) -or -not (Test-Path $ExePath)) {
    throw "Build outputs missing in $OutDir. Please run scripts\build.ps1 first."
}

Write-Host "1/4 Stopping old LiuguangIME daemon ..." -ForegroundColor Cyan
Get-Process -Name liuguang_server -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 300

Write-Host "2/4 Granting AppContainer read+execute access (for Notepad / Edge / UWP) ..." -ForegroundColor Cyan
& icacls $OutDir /grant "*S-1-15-2-1:(OI)(CI)(RX)" /T /Q | Out-Null

Write-Host "3/4 Registering liuguang_tsf.dll into Windows TSF (Win+Space) ..." -ForegroundColor Cyan
$proc = Start-Process -FilePath "regsvr32.exe" -ArgumentList "/s `"$DllPath`"" -Wait -PassThru
if ($proc.ExitCode -ne 0) {
    throw "regsvr32 failed with exit code $($proc.ExitCode)."
}

Write-Host "4/4 Enabling Windows logon auto-start ..." -ForegroundColor Cyan
Set-ItemProperty -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -Name "LiuguangIME" -Value "`"$ExePath`"" -Force

if (-not $NoStart) {
    Start-Process -FilePath $ExePath -WorkingDirectory $OutDir
}

Write-Host ""
Write-Host "Install complete! (Auto-start enabled)" -ForegroundColor Green
Write-Host "Press Win + Space to switch to [流光蓝紫] in any Windows app." -ForegroundColor Yellow
Start-Sleep -Seconds 2
