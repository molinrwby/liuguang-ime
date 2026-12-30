$ErrorActionPreference = "Stop"
$ProjectRoot = Split-Path -Parent $PSScriptRoot
$ThirdParty  = Join-Path $ProjectRoot "third_party"
$Downloads   = Join-Path $ThirdParty "downloads"
$RimeIceDir  = Join-Path $ThirdParty "rime_ice"
$RimeBinDir  = Join-Path $ThirdParty "librime"
$RimeZip     = Join-Path $Downloads "rime-1.19.1-Windows-msvc-x64.7z"
$RimeUrl     = "https://github.com/rime/librime/releases/download/1.19.1/rime-1.19.1-Windows-msvc-x64.7z"

New-Item -ItemType Directory -Force -Path $ThirdParty, $Downloads, $RimeBinDir | Out-Null

# 1. Download & extract librime 1.19.1 Windows MSVC x64
$hasRimeDll = Get-ChildItem -Path $RimeBinDir -Recurse -Filter "rime.dll" -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $hasRimeDll) {
    if (-not (Test-Path $RimeZip)) {
        Write-Host "Downloading librime 1.19.1 (Windows MSVC x64) ..." -ForegroundColor Cyan
        Invoke-WebRequest -Uri $RimeUrl -OutFile $RimeZip -UseBasicParsing -Headers @{ "User-Agent" = "LiuguangIME" }
    }
    Write-Host "Extracting librime into $RimeBinDir ..." -ForegroundColor Cyan
    & tar -xf $RimeZip -C $RimeBinDir
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to extract $RimeZip with tar."
    }
} else {
    Write-Host "librime already present at $($hasRimeDll.FullName)" -ForegroundColor Yellow
}

# 2. Clone rime-ice (雾凇拼音) dictionary & schema
if (-not (Test-Path (Join-Path $RimeIceDir "rime_ice.schema.yaml"))) {
    Write-Host "Cloning rime-ice (雾凇拼音) ..." -ForegroundColor Cyan
    if (Test-Path $RimeIceDir) { Remove-Item -Recurse -Force $RimeIceDir }
    git clone --depth 1 https://github.com/iDvel/rime-ice.git $RimeIceDir
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to clone rime-ice."
    }
} else {
    Write-Host "rime-ice already exists at $RimeIceDir" -ForegroundColor Yellow
}

# 3. Write clean default.custom.yaml for LiuguangIME (horizontal 5-item menu + rime_ice schema)
$CustomYaml = @"
patch:
  schema_list:
    - schema: rime_ice
  menu:
    page_size: 5
  ascii_composer:
    good_old_caps_lock: true
    switch_key:
      Shift_L: commit_code
      Shift_R: commit_code
      Control_L: noop
      Control_R: noop
      Caps_Lock: clear
      Eisu_toggle: clear
"@
$CustomYamlPath = Join-Path $RimeIceDir "default.custom.yaml"
[System.IO.File]::WriteAllText($CustomYamlPath, $CustomYaml, (New-Object System.Text.UTF8Encoding($false)))

Write-Host "`nDependencies ready!" -ForegroundColor Green
Get-ChildItem -Path $RimeBinDir -Recurse -Include "rime.dll","rime_api.h","*.dll" | ForEach-Object {
    Write-Host "  $($_.FullName)"
}
