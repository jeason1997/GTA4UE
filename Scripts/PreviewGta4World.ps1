param(
    [string]$GameRoot = 'D:/SteamLibrary/steamapps/common/Grand Theft Auto IV/GTAIV',
    [string]$EngineRoot = 'F:/Epic Games/UE_5.8',
    [string]$WorldRoot = 'Saved/Gta4WorldV3',
    [string]$AutoPbrAssociations,
    [ValidateSet('Overview','Detail','Both','Render')]
    [string]$Stage = 'Both'
)
$ErrorActionPreference = 'Stop'
$detailOptions = @('--detail')
if ($AutoPbrAssociations) {
    if ($Stage -notin 'Both','Detail') {
        throw '-AutoPbrAssociations requires -Stage Both or -Stage Detail.'
    }
    $detailOptions += @('--autopbr-associations', (Resolve-Path -LiteralPath $AutoPbrAssociations).Path)
}
$project = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$sourceIndex = Join-Path $project 'Saved/Gta4Source/WorldIndex.json'
$world = if ([IO.Path]::IsPathRooted($WorldRoot)) { $WorldRoot } else { Join-Path $project $WorldRoot }
$gtaScripts = Join-Path $PSScriptRoot 'Gta4'
$previousCache = $env:PYTHONPYCACHEPREFIX
try {
    $env:PYTHONPYCACHEPREFIX = Join-Path $project 'Saved/PythonCache'
    if ($Stage -ne 'Render') {
        python (Join-Path $gtaScripts 'IndexWorld.py') $GameRoot $sourceIndex
        if ($LASTEXITCODE -ne 0) { throw 'World indexing failed' }
        python (Join-Path $gtaScripts 'BuildWorldLodDependencies.py') $sourceIndex (Join-Path $world 'WorldSurfaceLod.json')
        if ($LASTEXITCODE -ne 0) { throw 'Surface LOD indexing failed' }
        python (Join-Path $gtaScripts 'BuildWater.py') (Join-Path $GameRoot 'common/data/water.dat') (Join-Path $world 'WaterSurface_v3.glb')
        if ($LASTEXITCODE -ne 0) { throw 'Water resource conversion failed' }
        if ($Stage -ne 'Detail') {
            python (Join-Path $gtaScripts 'BuildWorldTiles.py') $GameRoot $sourceIndex (Join-Path $world 'overview')
            if ($LASTEXITCODE -ne 0) { throw 'Overview tile conversion failed' }
        }
        if ($Stage -ne 'Overview') {
            python (Join-Path $gtaScripts 'BuildWorldTiles.py') $GameRoot $sourceIndex (Join-Path $world 'detail') @detailOptions
            if ($LASTEXITCODE -ne 0) { throw 'Detail tile conversion failed' }
        }
    }
    if ($Stage -ne 'Overview' -and (Test-Path (Join-Path $world 'detail/detail.json'))) {
        python (Join-Path $gtaScripts 'ReuseWorldTextures.py') $world
        if ($LASTEXITCODE -ne 0) { throw 'Detail texture indexing failed' }
        & (Join-Path $PSScriptRoot 'PrepareGta4WorldIncrementally.ps1') -EngineRoot $EngineRoot -WorldRoot $world
        return
    }
    & (Join-Path $PSScriptRoot 'ImportMap.ps1') -EngineRoot $EngineRoot -WorldRoot $world -WorldView overview
} finally {
    $env:PYTHONPYCACHEPREFIX = $previousCache
}
