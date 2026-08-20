[CmdletBinding()]
param(
    [Parameter(Mandatory = $true, Position = 0)]
    [string]$VMapPath,
    [string]$OutputDirectory,
    [string]$Cs2Root = 'D:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive',
    [string]$ConfigPath,
    [ValidatePattern('^[A-Za-z0-9_-]+$')]
    [string]$AddonName = 'navgen_probe',
    [string[]]$DependencyDirectory,
    [string[]]$WalkableSeed = @(),
    [switch]$NoAutoWalkableSeeds,
    [switch]$KeepAllIslands,
    [ValidateRange(30, 3600)]
    [int]$ReadyTimeoutSeconds = 300,
    [ValidateRange(1, 60)]
    [int]$PollSeconds = 2,
    [ValidateRange(0, 120)]
    [int]$ReadyGraceSeconds = 20,
    [ValidateRange(1, 10)]
    [int]$GenerationAttempts = 3,
    [switch]$KeepHammerOpen,
    [bool]$ForceClose = $true,
    [switch]$AllowUnverifiedBuild,
    [switch]$AllowInjection,
    [switch]$ExportJson,
    [switch]$PlanOnly
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Resolve-FullPath {
    param([Parameter(Mandatory = $true)][string]$Path, [switch]$MustExist)
    $expanded = [Environment]::ExpandEnvironmentVariables($Path)
    if ($MustExist) { return (Resolve-Path -LiteralPath $expanded).Path }
    return [IO.Path]::GetFullPath($expanded)
}

function Read-IniFile {
    param([Parameter(Mandatory = $true)][string]$Path)
    $result = @{}
    $section = $null
    foreach ($rawLine in Get-Content -LiteralPath $Path) {
        $line = $rawLine.Trim()
        if ($line.Length -eq 0 -or $line.StartsWith(';') -or $line.StartsWith('#')) { continue }
        if ($line -match '^\[(?<name>[^\]]+)\]$') {
            $section = $Matches.name
            if (-not $result.ContainsKey($section)) { $result[$section] = @{} }
            continue
        }
        if ($null -eq $section -or $line -notmatch '^(?<key>[^=]+)=(?<value>.*)$') {
            throw "Invalid INI line in ${Path}: $rawLine"
        }
        $result[$section][$Matches.key.Trim()] = $Matches.value.Trim()
    }
    return $result
}

function Invoke-Injector {
    param([Parameter(Mandatory = $true)][string[]]$Arguments)
    & $script:InjectorPath @Arguments 2>&1 | ForEach-Object { Write-Host $_ }
    return $LASTEXITCODE
}

function Wait-HammerReady {
    param([Parameter(Mandatory = $true)][Diagnostics.Process]$Process)
    $deadline = [DateTime]::UtcNow.AddSeconds($ReadyTimeoutSeconds)
    $stableSince = $null
    while ([DateTime]::UtcNow -lt $deadline) {
        $current = Get-Process -Id $Process.Id -ErrorAction SilentlyContinue
        if ($null -eq $current) { throw "Hammer process $($Process.Id) exited while loading." }
        $moduleNames = @()
        try { $moduleNames = @($current.Modules | ForEach-Object ModuleName) } catch { $moduleNames = @() }
        $modulesReady = $moduleNames -contains 'hammer.dll' -and
            $moduleNames -contains 'navsystem.dll' -and
            $moduleNames -contains 'resourcecompiler.dll' -and
            $moduleNames -contains 'Qt5Widgets.dll'
        if ($current.Responding -and $modulesReady) {
            if ($null -eq $stableSince) {
                $stableSince = [DateTime]::UtcNow
                Write-Host "Hammer modules loaded; allowing $ReadyGraceSeconds seconds for the map UI."
            }
            if (([DateTime]::UtcNow - $stableSince).TotalSeconds -ge $ReadyGraceSeconds) { return }
        } else {
            $stableSince = $null
        }
        Start-Sleep -Seconds $PollSeconds
    }
    throw "Hammer did not become ready within $ReadyTimeoutSeconds seconds."
}

function Close-HammerProcess {
    param([Diagnostics.Process]$Process)
    if ($null -eq $Process) { return }
    $current = Get-Process -Id $Process.Id -ErrorAction SilentlyContinue
    if ($null -eq $current) { return }
    [void]$current.CloseMainWindow()
    [void]$current.WaitForExit(15000)
    $current = Get-Process -Id $Process.Id -ErrorAction SilentlyContinue
    if ($null -ne $current -and $ForceClose) {
        Stop-Process -Id $Process.Id -Force
        [void]$current.WaitForExit(10000)
    }
}

function Validate-NavJson {
    param([Parameter(Mandatory = $true)][string]$JsonPath,
          [Parameter(Mandatory = $true)][int]$ExpectedAreas)
    $document = Get-Content -LiteralPath $JsonPath -Raw | ConvertFrom-Json
    $areas = @($document.areas)
    $idSet = [Collections.Generic.HashSet[int]]::new()
    $adjacency = @{}
    foreach ($area in $areas) {
        $id = [int]$area.id
        [void]$idSet.Add($id)
        $adjacency[$id] = [Collections.Generic.List[int]]::new()
    }
    $edgeSet = [Collections.Generic.HashSet[string]]::new()
    $directedConnections = 0
    $invalidTargets = 0
    $nonFiniteCoordinates = 0
    $vertexCount = 0
    foreach ($area in $areas) {
        $from = [int]$area.id
        foreach ($vertex in @($area.vertices)) {
            $vertexCount++
            foreach ($coordinate in @($vertex)) {
                $number = [double]$coordinate
                if ([double]::IsNaN($number) -or [double]::IsInfinity($number)) { $nonFiniteCoordinates++ }
            }
        }
        foreach ($connection in @($area.connections)) {
            $directedConnections++
            $to = [int]$connection.to
            [void]$edgeSet.Add("$from>$to")
            if ($idSet.Contains($to)) { $adjacency[$from].Add($to) } else { $invalidTargets++ }
        }
    }
    $missingReverse = 0
    foreach ($edge in $edgeSet) {
        $parts = $edge.Split('>')
        if (-not $edgeSet.Contains("$($parts[1])>$($parts[0])")) { $missingReverse++ }
    }
    $seen = [Collections.Generic.HashSet[int]]::new()
    $components = 0
    foreach ($id in $idSet) {
        if (-not $seen.Add($id)) { continue }
        $components++
        $queue = [Collections.Generic.Queue[int]]::new()
        $queue.Enqueue($id)
        while ($queue.Count -gt 0) {
            $current = $queue.Dequeue()
            foreach ($next in $adjacency[$current]) { if ($seen.Add($next)) { $queue.Enqueue($next) } }
        }
    }
    $isolated = @($areas | Where-Object { @($_.connections).Count -eq 0 }).Count
    if ($areas.Count -ne $ExpectedAreas -or $idSet.Count -ne $ExpectedAreas) {
        throw "Area validation failed: expected $ExpectedAreas, got $($areas.Count) areas and $($idSet.Count) unique IDs."
    }
    if ($invalidTargets -ne 0 -or $missingReverse -ne 0 -or $nonFiniteCoordinates -ne 0) {
        throw "Nav validation failed: invalidTargets=$invalidTargets missingReverse=$missingReverse nonFinite=$nonFiniteCoordinates."
    }
    return [ordered]@{
        areas = $areas.Count
        unique_ids = $idSet.Count
        vertices = $vertexCount
        directed_connections = $directedConnections
        connected_components = $components
        isolated_areas = $isolated
        invalid_targets = $invalidTargets
        missing_reverse_connections = $missingReverse
        non_finite_coordinates = $nonFiniteCoordinates
    }
}

function Read-OfficialNavHeader {
    param([Parameter(Mandatory = $true)][string]$Path)
    $stream = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.BinaryReader]::new($stream)
        $magic = $reader.ReadUInt32()
        $version = $reader.ReadUInt32()
        $subVersion = $reader.ReadUInt32()
        if ($magic.ToString('X8') -ne 'FEEDFACE') {
            throw "Invalid NAV magic in ${Path}: 0x$($magic.ToString('X8'))"
        }
        if ($version -lt 30 -or $version -gt 36) { throw "Unsupported NAV version $version in $Path" }
        return [pscustomobject]@{ magic = '0xFEEDFACE'; version = $version; sub_version = $subVersion }
    } finally {
        $stream.Dispose()
    }
}

$VMapPath = Resolve-FullPath -Path $VMapPath -MustExist
if ([IO.Path]::GetExtension($VMapPath) -ine '.vmap') { throw "Input must be a .vmap file: $VMapPath" }
$Cs2Root = Resolve-FullPath -Path $Cs2Root -MustExist
$script:ProjectRoot = Resolve-FullPath -Path (Join-Path $PSScriptRoot '..') -MustExist
if ([string]::IsNullOrWhiteSpace($ConfigPath)) {
    $ConfigPath = Join-Path $ProjectRoot 'config\cs2-build.ini'
}
$script:ConfigPath = Resolve-FullPath -Path $ConfigPath -MustExist
if ($KeepAllIslands -and $WalkableSeed.Count -gt 0) {
    throw '-KeepAllIslands cannot be combined with -WalkableSeed.'
}
$runtimeProfile = Read-IniFile -Path $script:ConfigPath
foreach ($requiredKey in @('profile_name', 'compatibility_mode', 'hammer_sha256', 'navsystem_sha256', 'resourcecompiler_sha256')) {
    if (-not $runtimeProfile.Build.ContainsKey($requiredKey) -or
        [string]::IsNullOrWhiteSpace($runtimeProfile.Build[$requiredKey])) {
        throw "Runtime configuration is missing [Build] $requiredKey`: $($script:ConfigPath)"
    }
}
$CompatibilityMode = $runtimeProfile.Build.compatibility_mode.ToLowerInvariant()
if ($CompatibilityMode -notin @('strict', 'signatures')) {
    throw "Runtime configuration [Build] compatibility_mode must be strict or signatures: $($script:ConfigPath)"
}
$ExpectedHammerSha256 = $runtimeProfile.Build.hammer_sha256.ToUpperInvariant()
$ExpectedNavSystemSha256 = $runtimeProfile.Build.navsystem_sha256.ToUpperInvariant()
$ExpectedResourceCompilerSha256 = $runtimeProfile.Build.resourcecompiler_sha256.ToUpperInvariant()
$BundledBin = Join-Path $PSScriptRoot 'bin'
$binaryDirectories = @(
    $BundledBin,
    (Join-Path $ProjectRoot 'build\Release'),
    (Join-Path $ProjectRoot 'build'),
    (Join-Path $ProjectRoot 'out\build\Release'),
    (Join-Path $ProjectRoot 'build-ninja')
)
$script:InjectorPath = $null
$AutomationDll = $null
$SignatureVerifier = $null
foreach ($binaryDirectory in $binaryDirectories) {
    $candidateInjector = Join-Path $binaryDirectory 'HammerNavInjector.exe'
    $candidateAutomationDll = Join-Path $binaryDirectory 'HammerNavAutomationV16.dll'
    $candidateSignatureVerifier = Join-Path $binaryDirectory 'HammerNavSignatureVerifier.exe'
    if ((Test-Path -LiteralPath $candidateInjector -PathType Leaf) -and
        (Test-Path -LiteralPath $candidateAutomationDll -PathType Leaf) -and
        (Test-Path -LiteralPath $candidateSignatureVerifier -PathType Leaf)) {
        $script:InjectorPath = $candidateInjector
        $AutomationDll = $candidateAutomationDll
        $SignatureVerifier = $candidateSignatureVerifier
        break
    }
}
if ($null -eq $script:InjectorPath) {
    throw "HammerNavInjector.exe, HammerNavAutomationV16.dll, and HammerNavSignatureVerifier.exe were not found together. Build the project in .\build or place release binaries in tools\bin."
}
$RepairScript = Join-Path $PSScriptRoot 'Repair-HammerNavJson.ps1'
$SeedStagingScript = Join-Path $PSScriptRoot 'Stage-WalkableSeeds.ps1'
$Cs2Exe = Join-Path $Cs2Root 'game\bin\win64\cs2.exe'
$DmxConvertExe = Join-Path $Cs2Root 'game\bin\win64\dmxconvert.exe'
$HammerDll = Join-Path $Cs2Root 'game\bin\win64\tools\hammer.dll'
$NavSystemDll = Join-Path $Cs2Root 'game\bin\win64\navsystem.dll'
$ResourceCompilerDll = Join-Path $Cs2Root 'game\bin\win64\resourcecompiler.dll'
foreach ($required in @($InjectorPath, $AutomationDll, $SignatureVerifier, $RepairScript, $SeedStagingScript,
        $Cs2Exe, $DmxConvertExe, $HammerDll, $NavSystemDll, $ResourceCompilerDll)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) { throw "Required file is missing: $required" }
}

$MapFileName = [IO.Path]::GetFileName($VMapPath)
$MapBaseName = [IO.Path]::GetFileNameWithoutExtension($VMapPath)
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $OutputDirectory = Join-Path ([IO.Path]::GetDirectoryName($VMapPath)) 'nav-output'
}
$OutputDirectory = Resolve-FullPath -Path $OutputDirectory
$ContentAddonRoot = Join-Path $Cs2Root "content\csgo_addons\$AddonName"
$GameAddonRoot = Join-Path $Cs2Root "game\csgo_addons\$AddonName"
$TargetMapsRoot = Join-Path $ContentAddonRoot 'maps'
$TargetVMap = Join-Path $TargetMapsRoot $MapFileName
$AssetPath = "maps/$MapFileName"
$OfficialNav = Join-Path $OutputDirectory "$MapBaseName.nav"
$RawJson = Join-Path $OutputDirectory "$MapBaseName.nav-preview.raw.json"
$UsableJson = Join-Path $OutputDirectory "$MapBaseName.nav.json"
$SummaryJson = Join-Path $OutputDirectory "$MapBaseName.nav.summary.json"
$GenerationLog = Join-Path $OutputDirectory "$MapBaseName.generation.log"
$StatusLog = Join-Path $OutputDirectory "$MapBaseName.status.log"
$ExportLog = Join-Path $OutputDirectory "$MapBaseName.export.log"

$autoDependencies = [Collections.Generic.List[string]]::new()
if ($null -ne $DependencyDirectory -and $DependencyDirectory.Count -gt 0) {
    foreach ($dependency in $DependencyDirectory) { $autoDependencies.Add((Resolve-FullPath $dependency -MustExist)) }
} else {
    $sourceDirectory = [IO.Path]::GetDirectoryName($VMapPath)
    $familyName = $MapBaseName -replace '_d$', ''
    foreach ($candidate in @((Join-Path $sourceDirectory "maps\$familyName"), (Join-Path $sourceDirectory $familyName))) {
        if (Test-Path -LiteralPath $candidate -PathType Container) {
            $autoDependencies.Add((Resolve-FullPath $candidate -MustExist))
        }
    }
}

$HammerHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $HammerDll).Hash
$NavSystemHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $NavSystemDll).Hash
$ResourceCompilerHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $ResourceCompilerDll).Hash
$HashesMatch = $HammerHash -eq $ExpectedHammerSha256 -and
    $NavSystemHash -eq $ExpectedNavSystemSha256 -and
    $ResourceCompilerHash -eq $ExpectedResourceCompilerSha256
$signatureVerification = (& $SignatureVerifier $script:ConfigPath $NavSystemDll $ResourceCompilerDll 2>&1 | Out-String).Trim()
if ($signatureVerification.Length -gt 0) { Write-Host $signatureVerification }
if ($LASTEXITCODE -ne 0) {
    throw "Runtime signature preflight failed with exit code $LASTEXITCODE. Hammer was not started."
}
$plan = [ordered]@{
    input_vmap = $VMapPath
    input_sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $VMapPath).Hash
    addon = $AddonName
    target_vmap = $TargetVMap
    dependencies = @($autoDependencies)
    seed_policy = if ($KeepAllIslands) { 'keep_all_islands' }
        elseif ($NoAutoWalkableSeeds) { 'existing_or_explicit' }
        else { 'existing_or_player_spawns_plus_explicit' }
    requested_walkable_seeds = @($WalkableSeed)
    output_nav = $OfficialNav
    export_json = [bool]$ExportJson
    output_json = if ($ExportJson) { $UsableJson } else { $null }
    runtime_profile = $runtimeProfile.Build.profile_name
    compatibility_mode = $CompatibilityMode
    hashes_match = $HashesMatch
    signature_verifier = $SignatureVerifier
    signature_preflight = 'passed'
    runtime_config = $script:ConfigPath
    hammer_sha256 = $HammerHash
    navsystem_sha256 = $NavSystemHash
    resourcecompiler_sha256 = $ResourceCompilerHash
}
if ($PlanOnly) { [pscustomobject]$plan | Format-List; return }
if (-not $AllowInjection) {
    throw 'Pass -AllowInjection to acknowledge that the pipeline injects the validated automation DLL into Hammer.'
}
if (-not $HashesMatch -and -not $AllowUnverifiedBuild) {
    if ($CompatibilityMode -eq 'signatures') {
        Write-Warning 'CS2 hashes differ from the recorded build; continuing in fail-closed signature compatibility mode. Unique runtime signatures and layout validation must still succeed.'
    } else {
        throw "CS2 binary hashes do not match the strict runtime profile. Re-analyze the build or explicitly pass -AllowUnverifiedBuild. hammer=$HammerHash navsystem=$NavSystemHash resourcecompiler=$ResourceCompilerHash"
    }
}
$existingCs2 = @(Get-Process -Name cs2 -ErrorAction SilentlyContinue)
if ($existingCs2.Count -gt 0) {
    $ids = ($existingCs2 | ForEach-Object Id) -join ', '
    throw "Refusing to start while another cs2.exe exists (PID: $ids). Close it first."
}

$HammerProcess = $null
$Succeeded = $false
try {
    [IO.Directory]::CreateDirectory($OutputDirectory) | Out-Null
    [IO.Directory]::CreateDirectory($TargetMapsRoot) | Out-Null
    [IO.Directory]::CreateDirectory($GameAddonRoot) | Out-Null
    $AddonInfo = Join-Path $GameAddonRoot 'addoninfo.txt'
    if (-not (Test-Path -LiteralPath $AddonInfo)) {
        $addonText = '"AddonInfo"' + [Environment]::NewLine + '{' + [Environment]::NewLine +
            "`t`"IsTemplate`"`t`"1`"" + [Environment]::NewLine +
            "`t`"IsPlayable`"`t`"0`"" + [Environment]::NewLine + '}' + [Environment]::NewLine
        [IO.File]::WriteAllText($AddonInfo, $addonText, [Text.UTF8Encoding]::new($false))
    }
    foreach ($dependency in $autoDependencies) {
        Write-Host "Copying dependency directory: $dependency"
        Copy-Item -LiteralPath $dependency -Destination $TargetMapsRoot -Recurse -Force
    }
    Copy-Item -LiteralPath $VMapPath -Destination $TargetVMap -Force
    Write-Host "Staged VMap: $TargetVMap"
    if ($KeepAllIslands) {
        $seedInfo = [pscustomobject]@{
            policy = 'keep_all_islands'
            converted_from_binary = $false
            existing_seed_count = 0
            player_spawn_count = 0
            auto_seed_count = 0
            explicit_seed_count = 0
            added_seed_count = 0
            total_seed_count = 0
            added_origins = @()
        }
        Write-Warning 'KeepAllIslands is enabled; disconnected walkable islands will not be pruned.'
    } else {
        $seedArguments = @{
            VMapPath = $TargetVMap
            DmxConvertPath = $DmxConvertExe
            WalkableSeed = @($WalkableSeed)
        }
        if ($NoAutoWalkableSeeds) { $seedArguments.NoAutoWalkableSeeds = $true }
        $seedInfo = & $SeedStagingScript @seedArguments
        Write-Host "Walkable seeds: existing=$($seedInfo.existing_seed_count) auto=$($seedInfo.auto_seed_count) explicit=$($seedInfo.explicit_seed_count) total=$($seedInfo.total_seed_count)"
    }
    foreach ($logPath in @($GenerationLog, $StatusLog, $ExportLog)) {
        [IO.File]::WriteAllText($logPath, '', [Text.UTF8Encoding]::new($false))
    }
    $HammerProcess = Start-Process -FilePath $Cs2Exe -ArgumentList @(
        '-tools', '-tool', 'hammer', '-addon', $AddonName, '-asset', $AssetPath
    ) -PassThru
    Write-Host "Started Hammer PID $($HammerProcess.Id)."
    Wait-HammerReady -Process $HammerProcess

    $generated = $false
    for ($attempt = 1; $attempt -le $GenerationAttempts; $attempt++) {
        [IO.File]::WriteAllText($GenerationLog, '', [Text.UTF8Encoding]::new($false))
        Write-Host "Generation attempt $attempt/$GenerationAttempts..."
        $generationArguments = @('--inject', '--allow-injection', '--generate-only',
            '--pid', "$($HammerProcess.Id)", '--dll', $AutomationDll,
            '--config', $script:ConfigPath, '--log', $GenerationLog)
        if ($KeepAllIslands) { $generationArguments += '--keep-all-islands' }
        $exitCode = Invoke-Injector -Arguments $generationArguments
        if ($exitCode -eq 0) { $generated = $true; break }
        if ($attempt -lt $GenerationAttempts) {
            Write-Warning "Generation attempt returned $exitCode; retrying after 10 seconds."
            Start-Sleep -Seconds 10
        }
    }
    if (-not $generated) { throw "Generation failed after $GenerationAttempts attempts. See $GenerationLog" }

    $statusExit = Invoke-Injector @('--inject', '--allow-injection', '--probe-status',
        '--pid', "$($HammerProcess.Id)", '--dll', $AutomationDll,
        '--config', $script:ConfigPath, '--log', $StatusLog)
    if ($statusExit -ne 0) { throw "Status probe failed with exit code $statusExit. See $StatusLog" }
    $statusText = Get-Content -LiteralPath $StatusLog -Raw
    $matches = [regex]::Matches($statusText, 'Generation complete\.\s+(\d+)\s+areas\.')
    if ($matches.Count -eq 0) { throw "Could not read a completed area count. See $StatusLog" }
    $AreaCount = [int]$matches[$matches.Count - 1].Groups[1].Value
    if ($AreaCount -le 0) { throw "Hammer generated $AreaCount areas; refusing to export an empty preview." }
    Write-Host "Hammer generated $AreaCount areas."

    $exportArguments = @('--inject', '--allow-injection', '--pid', "$($HammerProcess.Id)",
        '--dll', $AutomationDll, '--config', $script:ConfigPath,
        '--out', $OfficialNav, '--log', $ExportLog, '--expected-areas', "$AreaCount")
    if ($ExportJson) { $exportArguments += @('--json', $RawJson) }
    $exportExit = Invoke-Injector -Arguments $exportArguments
    if ($exportExit -ne 0) { throw "Export failed with exit code $exportExit. See $ExportLog" }
    $navHeader = Read-OfficialNavHeader -Path $OfficialNav
    $validation = $null
    if ($ExportJson) {
        & $RepairScript -InputPath $RawJson -OutputPath $UsableJson | Out-Host
        $validation = Validate-NavJson -JsonPath $UsableJson -ExpectedAreas $AreaCount
    }
    $summary = [ordered]@{
        format = 'hammer-nav-pipeline-summary-v2'
        generated_at = [DateTime]::UtcNow.ToString('o')
        input_vmap = $VMapPath
        input_sha256 = $plan.input_sha256
        addon = $AddonName
        seed_policy = $plan.seed_policy
        walkable_seeds = $seedInfo
        runtime_profile = $runtimeProfile.Build.profile_name
        compatibility_mode = $CompatibilityMode
        hashes_match = $HashesMatch
        signature_preflight = 'passed'
        runtime_config = $script:ConfigPath
        hammer_sha256 = $HammerHash
        navsystem_sha256 = $NavSystemHash
        resourcecompiler_sha256 = $ResourceCompilerHash
        official_nav = $OfficialNav
        official_nav_sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $OfficialNav).Hash
        official_nav_header = $navHeader
        raw_json = if ($ExportJson) { $RawJson } else { $null }
        usable_json = if ($ExportJson) { $UsableJson } else { $null }
        usable_json_sha256 = if ($ExportJson) {
            (Get-FileHash -Algorithm SHA256 -LiteralPath $UsableJson).Hash
        } else { $null }
        json_validation = $validation
    }
    $summaryText = $summary | ConvertTo-Json -Depth 6
    [IO.File]::WriteAllText($SummaryJson, $summaryText + [Environment]::NewLine,
        [Text.UTF8Encoding]::new($false))
    $Succeeded = $true
    Write-Host ''
    Write-Host 'Hammer Nav pipeline completed successfully.' -ForegroundColor Green
    Write-Host "Official NAV: $OfficialNav"
    if ($ExportJson) { Write-Host "Optional JSON: $UsableJson" }
    Write-Host "Summary:     $SummaryJson"
    $navHeader | Format-List
    if ($ExportJson) { [pscustomobject]$validation | Format-List }
} finally {
    if (-not $KeepHammerOpen) { Close-HammerProcess -Process $HammerProcess }
    if (-not $Succeeded) {
        Write-Warning 'Pipeline did not complete. Review the generation/status/export logs in the output directory.'
    }
}
