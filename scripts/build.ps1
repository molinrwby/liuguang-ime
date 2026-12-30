param(
    [ValidateSet("Debug", "Release")]
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
$ProjectRoot = Split-Path -Parent $PSScriptRoot

function Find-CMake {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $candidates = @(
        "$env:ProgramFiles\CMake\bin\cmake.exe",
        "${env:ProgramFiles(x86)}\CMake\bin\cmake.exe"
    )
    foreach ($p in $candidates) {
        if (Test-Path $p) { return $p }
    }
    throw "CMake not found. Please install Kitware.CMake first."
}

function Import-MsvcEnv {
    if (Get-Command cl -ErrorAction SilentlyContinue) { return }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) {
        throw "Visual Studio Build Tools not found (vswhere.exe missing)."
    }
    $installPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $installPath) {
        throw "MSVC C++ workload not found. Please install Microsoft.VisualStudio.Workload.VCTools."
    }
    $vcvars = Join-Path $installPath "VC\Auxiliary\Build\vcvars64.bat"
    if (-not (Test-Path $vcvars)) {
        throw "vcvars64.bat not found at: $vcvars"
    }
    Write-Host "Loading MSVC environment from $vcvars ..." -ForegroundColor Cyan
    $lines = cmd /c "`"$vcvars`" >nul && set"
    foreach ($line in $lines) {
        if ($line -match "^([^=]+)=(.*)$") {
            [System.Environment]::SetEnvironmentVariable($matches[1], $matches[2], "Process")
        }
    }
}

$cmake = Find-CMake
Import-MsvcEnv

Push-Location $ProjectRoot
try {
    & $cmake -S . -B build -G "Visual Studio 17 2022" -A x64
    if ($LASTEXITCODE -ne 0) {
        & $cmake -S . -B build -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=$Config
    }
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

    & $cmake --build build --config $Config --parallel
    if ($LASTEXITCODE -ne 0) { throw "CMake build failed." }

    Write-Host "`nBuild succeeded! Output directory: $ProjectRoot\build" -ForegroundColor Green
} finally {
    Pop-Location
}
