$ErrorActionPreference = "Stop"
$ProjectRoot = Split-Path -Parent $PSScriptRoot
$ExePath = Join-Path $ProjectRoot "build\Release\liuguang_server.exe"

if (-not (Test-Path $ExePath)) {
    Write-Host "Binary not found, building Release first..." -ForegroundColor Cyan
    & (Join-Path $PSScriptRoot "build.ps1") -Config Release
}

Write-Host "Launching 流光蓝紫 M2 interactive sandbox..." -ForegroundColor Green
Start-Process -FilePath $ExePath -ArgumentList "--demo" -WorkingDirectory (Split-Path -Parent $ExePath)
