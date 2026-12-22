# Builds the plugin and packs release\obs-nestrisltm-<version>-windows-x64.zip
# (layout: obs-nestrisltm\bin\64bit, obs-nestrisltm\data; unpack into
# C:\ProgramData\obs-studio\plugins).
param([string]$Preset = "windows-x64")
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
$version = (Get-Content buildspec.json -Raw | ConvertFrom-Json).version
cmake --preset $Preset
if ($LASTEXITCODE) { throw "configure failed" }
cmake --build --preset $Preset
if ($LASTEXITCODE) { throw "build failed" }
$stage = "release\stage"
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
cmake --install build_x64 --config RelWithDebInfo --prefix $stage
if ($LASTEXITCODE) { throw "install failed" }
Get-ChildItem $stage -Recurse -Filter *.pdb | Remove-Item
Copy-Item LICENSE "$stage\obs-nestrisltm\"
$zip = "release\obs-nestrisltm-$version-windows-x64.zip"
Compress-Archive "$stage\obs-nestrisltm" $zip -Force
$hash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
"$hash  $(Split-Path $zip -Leaf)" | Set-Content -Encoding ascii release\SHA256SUMS.txt
Write-Host "$zip`nSHA-256 $hash"
