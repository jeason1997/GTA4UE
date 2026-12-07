param([int]$ConverterPid = 0,
      [string]$WorldRoot = 'Saved/Gta4World',
      [string]$EngineRoot = 'F:/Epic Games/UE_5.8',
      [switch]$BeforeManifest,
      [switch]$CheckOnly)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path $WorldRoot).Path
$detail = Join-Path $root 'detail'
$manifest = Join-Path $detail 'detail.json'
$completed = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
$converter = if ($ConverterPid -gt 0) { Get-Process -Id $ConverterPid -ErrorAction SilentlyContinue }
$project = Split-Path $PSScriptRoot
$env:PYTHONPYCACHEPREFIX = Join-Path $project 'Saved/PythonCache'
$verified = Join-Path $root 'Prepared'

foreach ($receipt in Get-ChildItem -LiteralPath $verified -Filter 'detail_*_v?.json' -ErrorAction SilentlyContinue) {
    try {
        $result = Get-Content -LiteralPath $receipt.FullName -Raw | ConvertFrom-Json
        $name = $receipt.BaseName
        if ($result.name -ne $name -or $name -notmatch '^detail_[n\d]+_[n\d]+_v[23]$') { continue }
        $source = Get-Item -LiteralPath (Join-Path $detail "$name.glb")
        $package = Get-Item -LiteralPath (Join-Path $project "Content/Gta4World/$name/StaticMeshes/$name.uasset")
        $recordedSourceTime = ([datetime]$result.sourceWriteUtc).ToUniversalTime()
        if ($source.Length -eq $result.sourceBytes -and $source.LastWriteTimeUtc -eq $recordedSourceTime -and
            $package.Length -eq $result.packageBytes -and $package.Length -gt 0) {
            $null = $completed.Add($name)
        }
    } catch {
        Write-Verbose "Ignoring an unusable preparation receipt at $($receipt.FullName)"
    }
}
Write-Host "Reused $($completed.Count) verified detail tiles"
if ($CheckOnly) { return }

while ($true) {
    if ($BeforeManifest -and (Test-Path -LiteralPath $manifest)) { return }
    $ready = @(
        foreach ($receipt in Get-ChildItem -LiteralPath $detail -Filter 'detail_*_v?.json') {
            try {
                $tile = (Get-Content -LiteralPath $receipt.FullName -Raw | ConvertFrom-Json).tile
            } catch {
                continue
            }
            if ($tile.file -and !$completed.Contains($tile.name) -and
                (Test-Path -LiteralPath (Join-Path $detail $tile.file))) {
                $tile
            }
        }
    )
    if ($ready.Count) {
        $batch = @($ready | Select-Object -First 1)
        foreach ($tile in $batch) {
            python (Join-Path $PSScriptRoot 'Gta4/ValidateWorldTiles.py') (Join-Path $detail $tile.file)
            if ($LASTEXITCODE -ne 0) { throw "Tile validation failed for $($tile.name)" }
        }
        $names = $batch.name -join ','
        Write-Host "Preparing $names"
        & (Join-Path $PSScriptRoot 'ImportMap.ps1') -EngineRoot $EngineRoot -WorldRoot $root -WorldPrepareNames $names
        foreach ($tile in $batch) { $null = $completed.Add($tile.name) }
        Write-Host "Prepared detail tiles $($completed.Count)"
        continue
    }
    if ($converter -and !$converter.HasExited) {
        Start-Sleep -Seconds 3
        continue
    }
    if (!(Test-Path -LiteralPath $manifest)) { throw 'Converter exited before publishing the detail manifest' }
    $final = (Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json).tiles
    $missing = @($final | Where-Object { $_.file -and !$completed.Contains($_.name) })
    if ($missing.Count) { throw "Detail manifests missing receipts for $($missing.name -join ', ')" }
    break
}

foreach ($view in 'overview','street','east','jersey','traverse') {
    & (Join-Path $PSScriptRoot 'ImportMap.ps1') -EngineRoot $EngineRoot -WorldRoot $root -WorldView $view
}
$sha = [Security.Cryptography.SHA256]::Create()
try {
    $frames = 'WorldOverview.png','ManhattanStreet.png','EastStreet.png','JerseyStreet.png'
    $hashes = foreach ($frame in $frames) {
        $stream = [IO.File]::OpenRead((Join-Path $root $frame))
        try { [Convert]::ToBase64String($sha.ComputeHash($stream)) }
        finally { $stream.Dispose() }
    }
    if (@($hashes | Sort-Object -Unique).Count -ne $frames.Count) {
        throw 'UE reused the same frame for multiple views'
    }
} finally {
    $sha.Dispose()
}
Write-Host "World detail preparation complete with $($completed.Count) tiles"
