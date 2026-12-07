param(
    [string]$EngineRoot = 'F:/Epic Games/UE_5.8',
    [string]$Manifest = (Join-Path $PSScriptRoot '../Maps/TestMap.json'),
    [string]$ArtSource,
    [string]$WorldRoot,
    [string]$WorldPrepareNames,
    [ValidateSet("overview","street","east","jersey","jerseyground","jerseymove","jerseylevel","jerseystream","jerseyshore","traverse")]
    [string]$WorldView = "overview",
    [ValidateSet("street","east","jersey")]
    [string]$WorldTraversalRegion,
    [ValidateSet('default','lumen','lumenhardware','raytraced','pathtraced')]
    [string]$WorldRenderMode = 'default',
    [switch]$WorldQualityPilot,
    [switch]$WorldCachedOnly,
    [switch]$WorldLodProbe
)
$ErrorActionPreference = 'Stop'
if ($WorldRoot -and $WorldPrepareNames -and (Test-Path -LiteralPath (Join-Path $WorldRoot 'HoldBatchImport'))) {
    throw 'World batch import is on hold pending review of the pilot area.'
}
if ($WorldPrepareNames -and $WorldPrepareNames.Contains(',')) {
    foreach ($name in ($WorldPrepareNames -split ',')) {
        & $PSCommandPath -EngineRoot $EngineRoot -Manifest $Manifest -WorldRoot $WorldRoot -WorldPrepareNames $name
    }
    return
}
if ($WorldRoot -and $WorldView -eq 'traverse' -and !$WorldTraversalRegion) {
    $root = (Resolve-Path $WorldRoot).Path
    $regions = 'street','east','jersey'
    $checks = @(
        foreach ($region in $regions) {
            & $PSCommandPath -EngineRoot $EngineRoot -Manifest $Manifest -WorldRoot $root -WorldView traverse -WorldTraversalRegion $region | Out-Null
            Get-Content -LiteralPath (Join-Path $root "TraversalAudit-$region.json") -Raw | ConvertFrom-Json
        }
    )
    $visits = @($checks | ForEach-Object { $_.visits })
    if ($visits.Count -ne $regions.Count -or @($checks | Where-Object { !$_.unload }).Count) {
        throw 'Regional traversal verification did not complete'
    }
    $result = @{
        preparedPackages = $checks[0].preparedPackages
        verifiedProjectDependencies = $checks[0].verifiedProjectDependencies
        visits = $visits
        unload = $true
    }
    $output = Join-Path $root 'TraversalAudit.json'
    $result | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath "$output.tmp" -Encoding utf8
    Move-Item -LiteralPath "$output.tmp" -Destination $output -Force
    Get-Item -LiteralPath $output
    return
}
$project = (Resolve-Path (Join-Path $PSScriptRoot '../GTA4UE.uproject')).Path
$script = (Resolve-Path (Join-Path $PSScriptRoot $(if ($WorldRoot) { 'Gta4/WorldViewer.py' } else { 'ImportMap.py' }))).Path
$editor = (Resolve-Path (Join-Path $EngineRoot 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe')).Path
$log = Join-Path (Split-Path $project) ("Saved/Logs/MapImport-{0}.log" -f [Guid]::NewGuid().ToString("N"))
$preview = Join-Path (Split-Path $project) $(if ($ArtSource) { 'Saved/Gta4Source/MapPreview.png' } else { 'Saved/MapPreview/MapPreview.png' })
if ($WorldRoot) {
    $views = @{ overview='WorldOverview.png'; street='ManhattanStreet.png'; east='EastStreet.png'; jersey='JerseyStreet.png'; jerseyground='JerseyStreetLevel.png'; jerseymove='JerseyStreetLevel.png'; jerseylevel='JerseyViewerPilot.umap'; jerseystream='JerseyStreamingPilot.umap'; jerseyshore='JerseyShore.png'; traverse="TraversalAudit-$WorldTraversalRegion.json" }
    $previewName = $views[$WorldView]
    if ($WorldRenderMode -ne 'default') { $previewName = [IO.Path]::GetFileNameWithoutExtension($previewName) + "-$WorldRenderMode.png" }
    elseif ($WorldLodProbe) { $previewName = [IO.Path]::GetFileNameWithoutExtension($previewName) + 'LodGuard.png' }
    elseif ($WorldCachedOnly) { $previewName = [IO.Path]::GetFileNameWithoutExtension($previewName) + 'Preview' + [IO.Path]::GetExtension($previewName) }
    if ($WorldQualityPilot) { $previewName = [IO.Path]::GetFileNameWithoutExtension($previewName) + '-quality.png' }
    $preview = Join-Path (Resolve-Path $WorldRoot).Path $previewName
}
if ($WorldRoot -and $WorldView -in 'jerseylevel','jerseystream') {
    $preview = Join-Path (Split-Path $project) ('Content/Maps/' + $views[$WorldView])
}
$marker = if ($WorldView -in 'jerseylevel','jerseystream') { 'GTA4_JERSEY_LEVEL_SAVED' } elseif ($WorldPrepareNames) { 'GTA4_WORLD_PREPARED' } elseif ($WorldView -eq 'traverse') { 'GTA4_WORLD_TRAVERSED' } elseif ($WorldRoot) { 'GTA4_WORLD_RENDERED' } else { 'MAP_IMPORT_COMPLETE' }
$started = [DateTime]::UtcNow
$previousManifest = $env:UE_MAP_MANIFEST
$previousArtSource = $env:UE_ART_SOURCE
$previousWorldRoot = $env:UE_GTA4_WORLD_ROOT
$previousPrepareNames = $env:UE_GTA4_PREPARE_NAMES
$previousWorldView = $env:UE_GTA4_WORLD_VIEW
$previousTraversalRegion = $env:UE_GTA4_TRAVERSAL_REGION
$previousRenderMode = $env:UE_GTA4_RENDER_MODE
$previousQualityPilot = $env:UE_GTA4_QUALITY_PILOT
$previousCachedOnly = $env:UE_GTA4_CACHED_ONLY
$previousLodProbe = $env:UE_GTA4_LOD_PROBE
$previousTemp = $env:TEMP
$previousTmp = $env:TMP
$projectDir = Split-Path $project
$cache = Join-Path $projectDir 'DerivedDataCache'
$temp = Join-Path $projectDir 'Saved/Temp'
New-Item -ItemType Directory -Force $cache, $temp | Out-Null
$lockPath = Join-Path $projectDir 'Saved/MapImport.lock'
$deadline = [DateTime]::UtcNow.AddMinutes(10)
while ($true) {
    try {
        $lock = [IO.File]::Open($lockPath, 'OpenOrCreate', 'ReadWrite', 'None')
        break
    } catch [IO.IOException] {
        $failure = $_.Exception
        while ($failure.InnerException) { $failure = $failure.InnerException }
        $code = $failure.HResult -band 0xffff
        if ($code -notin 32,33 -or [DateTime]::UtcNow -ge $deadline) { throw }
        Start-Sleep -Milliseconds 300
    }
}
try {
    $env:UE_MAP_MANIFEST = (Resolve-Path $Manifest).Path
    $env:UE_ART_SOURCE = if ($ArtSource) { (Resolve-Path $ArtSource).Path }
    $env:UE_GTA4_WORLD_ROOT = if ($WorldRoot) { (Resolve-Path $WorldRoot).Path }
    $env:UE_GTA4_PREPARE_NAMES = $WorldPrepareNames
    $env:UE_GTA4_WORLD_VIEW = $WorldView
    $env:UE_GTA4_TRAVERSAL_REGION = $WorldTraversalRegion
    $env:UE_GTA4_RENDER_MODE = $WorldRenderMode
    $env:UE_GTA4_QUALITY_PILOT = if ($WorldQualityPilot) { '1' }
    $env:UE_GTA4_CACHED_ONLY = if ($WorldCachedOnly) { '1' }
    $env:UE_GTA4_LOD_PROBE = if ($WorldLodProbe) { '1' }
    $env:TEMP = $temp
    $env:TMP = $temp
    $arguments = @(
        ('"{0}"' -f $project), '-run=pythonscript', ('-script="{0}"' -f $script),
        '-unattended', '-nop4', '-nosplash', '-nocrashreports', '-RenderOffscreen',
        '-AllowCommandletRendering', '-ddc=InstalledNoZenLocalFallback', ('-LocalDataCachePath="{0}"' -f $cache), ('-abslog="{0}"' -f $log)
    )
    if ($WorldRenderMode -in 'lumenhardware','raytraced','pathtraced') {
        $arguments += @('-d3d12', '-sm6',
            '-ini:Engine:[/Script/Engine.RendererSettings]:r.RayTracing=True',
            '-ini:Engine:[/Script/Engine.RendererSettings]:r.SkinCache.CompileShaders=True',
            '-ini:Engine:[/Script/Engine.RendererSettings]:r.PathTracing=True',
            '-ini:Engine:[SystemSettings]:r.RayTracing.EnableOnDemand=0',
            '-ini:Engine:[SystemSettings]:r.RayTracing.Enable=1')
    }
    $process = Start-Process -FilePath $editor -ArgumentList $arguments -WorkingDirectory $projectDir -WindowStyle Hidden -PassThru
    if (!$process.HasExited) {
        try { $process.PriorityClass = 'BelowNormal' } catch [InvalidOperationException] { }
    }
    $process.WaitForExit()
} finally {
    $env:UE_MAP_MANIFEST = $previousManifest
    $env:UE_ART_SOURCE = $previousArtSource
    $env:UE_GTA4_WORLD_ROOT = $previousWorldRoot
    $env:UE_GTA4_PREPARE_NAMES = $previousPrepareNames
    $env:UE_GTA4_WORLD_VIEW = $previousWorldView
    $env:UE_GTA4_TRAVERSAL_REGION = $previousTraversalRegion
    $env:UE_GTA4_RENDER_MODE = $previousRenderMode
    $env:UE_GTA4_QUALITY_PILOT = $previousQualityPilot
    $env:UE_GTA4_CACHED_ONLY = $previousCachedOnly
    $env:UE_GTA4_LOD_PROBE = $previousLodProbe
    $env:TEMP = $previousTemp
    $env:TMP = $previousTmp
    $lock.Dispose()
}
if ($process.ExitCode -ne 0 -or !(Test-Path $log) -or
    !(Select-String -LiteralPath $log -SimpleMatch $marker -Quiet) -or
    (!$WorldPrepareNames -and (!(Test-Path $preview) -or (Get-Item $preview).LastWriteTimeUtc -lt $started))) {
    throw "Map import or screenshot failed. See $log"
}
if ($WorldPrepareNames) {
    $world = (Resolve-Path $WorldRoot).Path
    $name = $WorldPrepareNames
    $source = Get-Item -LiteralPath (Join-Path $world "detail/$name.glb")
    $package = Get-Item -LiteralPath (Join-Path $projectDir "Content/Gta4World/$name/StaticMeshes/$name.uasset")
    $receiptDir = Join-Path $world 'Prepared'
    New-Item -ItemType Directory -Force $receiptDir | Out-Null
    $receipt = Join-Path $receiptDir "$name.json"
    @{
        name = $name
        sourceBytes = $source.Length
        sourceWriteUtc = $source.LastWriteTimeUtc.ToString('o')
        packageBytes = $package.Length
        completedUtc = [DateTime]::UtcNow.ToString('o')
        log = $log
    } | ConvertTo-Json -Compress | Set-Content -LiteralPath "$receipt.tmp" -Encoding utf8
    Move-Item -LiteralPath "$receipt.tmp" -Destination $receipt -Force
}
Write-Host "Import log $log"
if (!$WorldPrepareNames) { Get-Item $preview }
