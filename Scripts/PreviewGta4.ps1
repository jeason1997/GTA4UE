param(
    [string]$GameRoot = 'D:/SteamLibrary/steamapps/common/Grand Theft Auto IV/GTAIV',
    [string]$EngineRoot = 'F:/Epic Games/UE_5.8',
    [string]$Archive = 'pc/data/maps/manhat/manhat08.img',
    [ValidatePattern('^[a-zA-Z0-9_-]+\.wdr$')]
    [string]$Model = 'dinerbit_mh8.wdr',
    [string[]]$Dictionaries = @('mh8_14.wtd')
)
$ErrorActionPreference = 'Stop'
$project = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$output = Join-Path $project 'Saved/Gta4Source'
New-Item -ItemType Directory -Force $output | Out-Null
$previousCache = $env:PYTHONPYCACHEPREFIX
try {
    $env:PYTHONPYCACHEPREFIX = Join-Path $output 'PythonCache'
    $name = [IO.Path]::GetFileNameWithoutExtension($Model)
    $decoded = Join-Path $output "$name.json"
    $glb = Join-Path $output "$name.glb"
    python (Join-Path $PSScriptRoot 'Gta4/DecodeRsc.py') $GameRoot $Archive $Model $decoded @Dictionaries
    if ($LASTEXITCODE -ne 0) { throw 'GTA IV resource decoding failed' }
    python (Join-Path $PSScriptRoot 'Gta4/MakeGlb.py') $decoded $glb
    if ($LASTEXITCODE -ne 0) { throw 'GLB creation failed' }
    & (Join-Path $PSScriptRoot 'ImportMap.ps1') -EngineRoot $EngineRoot -ArtSource $glb
} finally {
    $env:PYTHONPYCACHEPREFIX = $previousCache
}
