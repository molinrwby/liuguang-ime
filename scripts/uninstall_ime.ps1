$ErrorActionPreference = "Stop"

# Auto-elevate to Administrator for regsvr32 unregister
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Start-Process powershell -Verb RunAs -Wait -ArgumentList "-ExecutionPolicy Bypass -File `"$PSCommandPath`""
    Remove-ItemProperty -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -Name "LiuguangIME" -ErrorAction SilentlyContinue
    exit 0
}

$ProjectRoot = Split-Path -Parent $PSScriptRoot
$DllPath     = Join-Path $ProjectRoot "build\Release\liuguang_tsf.dll"

Write-Host "1/3 Stopping LiuguangIME background daemon ..." -ForegroundColor Cyan
Get-Process -Name liuguang_server -ErrorAction SilentlyContinue | Stop-Process -Force

Write-Host "2/3 Removing Windows logon auto-start ..." -ForegroundColor Cyan
Remove-ItemProperty -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -Name "LiuguangIME" -ErrorAction SilentlyContinue

if (Test-Path $DllPath) {
    Write-Host "3/3 Unregistering liuguang_tsf.dll from Windows TSF ..." -ForegroundColor Cyan
    Start-Process -FilePath "regsvr32.exe" -ArgumentList "/u /s `"$DllPath`"" -Wait | Out-Null
}

Write-Host ""
Write-Host "Uninstalled cleanly!" -ForegroundColor Green
Start-Sleep -Seconds 2
