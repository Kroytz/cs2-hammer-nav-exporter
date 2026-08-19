[CmdletBinding()]
param(
    [Parameter(Mandatory = $true, Position = 0)]
    [string]$VpkPath,
    [string]$MapPattern,
    [string]$ExtractionDirectory,
    [string]$OutputDirectory,
    [string]$Source2ViewerCliPath,
    [string]$Cs2Root = 'D:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive',
    [string]$GameInfoPath,
    [string]$ConfigPath,
    [ValidatePattern('^[A-Za-z0-9_-]+$')]
    [string]$AddonName = 'navgen_probe',
    [string[]]$WalkableSeed = @(),
    [switch]$NoAutoWalkableSeeds,
    [switch]$KeepAllIslands,
    [ValidateRange(1, 256)]
    [int]$Threads = [Environment]::ProcessorCount,
    [switch]$FullVpkDecompile,
    [switch]$ExtractOnly,
    [switch]$KeepHammerOpen,
    [bool]$ForceClose = $true,
    [switch]$AllowUnverifiedBuild,
    [switch]$AllowInjection,
    [switch]$ExportJson,
    [switch]$SkipSource2ViewerDownload,
    [switch]$PlanOnly
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($KeepAllIslands -and $WalkableSeed.Count -gt 0) {
    throw '-KeepAllIslands cannot be combined with -WalkableSeed.'
}

function Resolve-FullPath {
    param([Parameter(Mandatory = $true)][string]$Path, [switch]$MustExist)
    $expanded = [Environment]::ExpandEnvironmentVariables($Path)
    if ($MustExist) { return (Resolve-Path -LiteralPath $expanded).Path }
    return [IO.Path]::GetFullPath($expanded)
}

function Find-Source2ViewerCli {
    param([string]$RequestedPath)
    $candidates = [Collections.Generic.List[string]]::new()
    if (-not [string]::IsNullOrWhiteSpace($RequestedPath)) { $candidates.Add($RequestedPath) }
    $candidates.Add((Join-Path $script:ProjectRoot 's2v-cli\Source2Viewer-CLI.exe'))
    $candidates.Add((Join-Path $PSScriptRoot 'bin\Source2Viewer-CLI.exe'))
    $candidates.Add('D:\Source2Viewer-CLI.exe')
    $fromPath = Get-Command 'Source2Viewer-CLI.exe' -ErrorAction SilentlyContinue
    if ($null -ne $fromPath) { $candidates.Add($fromPath.Source) }
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            return (Resolve-FullPath -Path $candidate -MustExist)
        }
    }
    return $null
}

function Install-Source2ViewerCli {
    $releaseApi = 'https://api.github.com/repos/ValveResourceFormat/ValveResourceFormat/releases/latest'
    $installRoot = Join-Path $script:ProjectRoot 's2v-cli'
    $temporaryZip = Join-Path ([IO.Path]::GetTempPath()) ("s2v-cli-$([Guid]::NewGuid().ToString('N')).zip")
    $temporaryExtract = Join-Path ([IO.Path]::GetTempPath()) ("s2v-cli-$([Guid]::NewGuid().ToString('N'))")
    try {
        Write-Host 'Source2Viewer CLI was not found; querying the latest official VRF release...'
        $headers = @{
            Accept = 'application/vnd.github+json'
            'User-Agent' = 'cs2-hammer-nav-exporter'
            'X-GitHub-Api-Version' = '2022-11-28'
        }
        $releaseTag = 'latest'
        $assetName = 'cli-windows-x64.zip'
        $downloadUrl = 'https://github.com/ValveResourceFormat/ValveResourceFormat/releases/latest/download/cli-windows-x64.zip'
        $releaseDigest = $null
        try {
            $release = Invoke-RestMethod -Uri $releaseApi -Headers $headers
            $assets = @($release.assets | Where-Object {
                $_.name -match '(?i)^cli-windows-x64(?:[-.].*)?\.zip$' -or
                $_.name -ieq 'cli-windows-x64.zip'
            })
            if ($assets.Count -ne 1) {
                $names = (@($release.assets | ForEach-Object name) -join ', ')
                throw "Expected one Windows x64 CLI ZIP in release $($release.tag_name); assets: $names"
            }
            $asset = $assets[0]
            $releaseTag = $release.tag_name
            $assetName = $asset.name
            $downloadUrl = $asset.browser_download_url
            if ($asset.PSObject.Properties.Name -contains 'digest') { $releaseDigest = $asset.digest }
        } catch {
            Write-Warning "GitHub release API was unavailable ($($_.Exception.Message)); using the official latest-release asset URL."
        }
        Write-Host "Downloading VRF ${releaseTag}: $assetName"
        Invoke-WebRequest -Uri $downloadUrl -Headers $headers -OutFile $temporaryZip
        $downloadHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $temporaryZip).Hash
        if (-not [string]::IsNullOrWhiteSpace($releaseDigest) -and
            $releaseDigest -match '^sha256:(?<hash>[0-9a-fA-F]{64})$' -and
            $downloadHash -ine $Matches.hash) {
            throw "Downloaded archive hash does not match the GitHub release digest."
        }
        [IO.Directory]::CreateDirectory($temporaryExtract) | Out-Null
        Expand-Archive -LiteralPath $temporaryZip -DestinationPath $temporaryExtract -Force
        $cliFiles = @(Get-ChildItem -LiteralPath $temporaryExtract -Recurse -File -Filter 'Source2Viewer-CLI.exe')
        if ($cliFiles.Count -ne 1) {
            throw "The downloaded archive contains $($cliFiles.Count) Source2Viewer-CLI.exe files."
        }
        [IO.Directory]::CreateDirectory($installRoot) | Out-Null
        Copy-Item -Path (Join-Path $cliFiles[0].DirectoryName '*') -Destination $installRoot -Recurse -Force
        $notice = Join-Path $script:ProjectRoot 'THIRD_PARTY_NOTICES.md'
        if (Test-Path -LiteralPath $notice -PathType Leaf) {
            Copy-Item -LiteralPath $notice -Destination (Join-Path $installRoot 'THIRD_PARTY_NOTICES.md') -Force
        }
        $metadata = [ordered]@{
            repository = 'https://github.com/ValveResourceFormat/ValveResourceFormat'
            release = $releaseTag
            asset = $assetName
            asset_sha256 = $downloadHash
            installed_at = [DateTime]::UtcNow.ToString('o')
        } | ConvertTo-Json
        [IO.File]::WriteAllText((Join-Path $installRoot 'install-metadata.json'),
            $metadata + [Environment]::NewLine, [Text.UTF8Encoding]::new($false))
        $installedCli = Join-Path $installRoot 'Source2Viewer-CLI.exe'
        if (-not (Test-Path -LiteralPath $installedCli -PathType Leaf)) {
            throw "Source2Viewer CLI installation did not produce $installedCli"
        }
        Write-Host "Installed Source2Viewer CLI: $installedCli"
        return (Resolve-FullPath -Path $installedCli -MustExist)
    } finally {
        if (Test-Path -LiteralPath $temporaryZip -PathType Leaf) {
            [IO.File]::Delete($temporaryZip)
        }
        if (Test-Path -LiteralPath $temporaryExtract -PathType Container) {
            $resolvedTemporaryRoot = (Resolve-Path -LiteralPath $temporaryExtract).Path
            $systemTemporaryRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
            if ($resolvedTemporaryRoot.StartsWith($systemTemporaryRoot, [StringComparison]::OrdinalIgnoreCase) -and
                [IO.Path]::GetFileName($resolvedTemporaryRoot).StartsWith('s2v-cli-', [StringComparison]::OrdinalIgnoreCase)) {
                [IO.Directory]::Delete($resolvedTemporaryRoot, $true)
            }
        }
    }
}

function Get-VpkEntries {
    param([Parameter(Mandatory = $true)][string]$PackagePath)
    $lines = @(& $script:CliPath --input $PackagePath --vpk_list 2>&1)
    if ($LASTEXITCODE -ne 0) {
        throw "Source2Viewer CLI could not list VPK contents: $PackagePath"
    }
    $entries = foreach ($lineObject in $lines) {
        $line = $lineObject.ToString()
        if ($line -match '^(?<path>.+?)\s+CRC:[0-9a-fA-F]+\s+size:(?<size>\d+)\s*$') {
            [pscustomobject]@{
                Path = $Matches.path.Replace('\', '/')
                Size = [long]$Matches.size
            }
        }
    }
    return @($entries)
}

function Select-Entry {
    param(
        [Parameter(Mandatory = $true)][AllowEmptyCollection()][object[]]$Entries,
        [Parameter(Mandatory = $true)][string]$Kind,
        [switch]$PreferLargest
    )
    $selected = @($Entries)
    if (-not [string]::IsNullOrWhiteSpace($MapPattern)) {
        $pattern = $MapPattern
        if ($pattern -notmatch '[*?\[]') { $pattern = "*$pattern*" }
        $selected = @($selected | Where-Object {
            $_.Path -like $pattern -or [IO.Path]::GetFileName($_.Path) -like $pattern
        })
    }
    if ($selected.Count -eq 0) {
        throw "No $Kind matched MapPattern '$MapPattern'."
    }
    if ($selected.Count -gt 1 -and -not $PreferLargest) {
        $list = ($selected.Path | Sort-Object) -join [Environment]::NewLine
        throw "Multiple $Kind entries were found. Pass -MapPattern to select one:$([Environment]::NewLine)$list"
    }
    if ($selected.Count -gt 1) {
        $choice = $selected | Sort-Object Size -Descending | Select-Object -First 1
        Write-Warning "Multiple $Kind entries matched; selecting the largest: $($choice.Path)"
        return $choice
    }
    return $selected[0]
}

function Invoke-Vrf {
    param(
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [Parameter(Mandatory = $true)][string]$LogPath,
        [Parameter(Mandatory = $true)][string]$Description
    )
    Write-Host $Description
    & $script:CliPath @Arguments *> $LogPath
    if ($LASTEXITCODE -ne 0) {
        $tail = (Get-Content -LiteralPath $LogPath -Tail 30 -ErrorAction SilentlyContinue) -join [Environment]::NewLine
        throw "Source2Viewer CLI failed with exit code $LASTEXITCODE. Log: $LogPath$([Environment]::NewLine)$tail"
    }
}

function Normalize-VrfMapOutput {
    param(
        [Parameter(Mandatory = $true)][IO.FileInfo]$VMapFile,
        [Parameter(Mandatory = $true)][string]$MapResourcePath,
        [Parameter(Mandatory = $true)][string]$Root
    )
    $resourceName = [IO.Path]::GetFileName($MapResourcePath)
    $familyName = $resourceName -replace '\.vmap_c$', '' -replace '_d$', ''
    $mapsRoot = Join-Path $Root 'maps'
    $familyRoot = Join-Path $mapsRoot $familyName
    $worldnodesRoot = Join-Path $familyRoot 'worldnodes'
    $physicsRoot = Join-Path $familyRoot '_vrf\physics_surfaces'
    [IO.Directory]::CreateDirectory($worldnodesRoot) | Out-Null
    [IO.Directory]::CreateDirectory($physicsRoot) | Out-Null

    $flatDirectory = $VMapFile.DirectoryName
    $worldnodeFiles = @(Get-ChildItem -LiteralPath $flatDirectory -File | Where-Object {
        $_.Extension -in @('.vmdl', '.dmx')
    })
    $physicsFiles = @(Get-ChildItem -LiteralPath $flatDirectory -File | Where-Object {
        $_.Extension -in @('.vmat', '.png')
    })
    foreach ($file in $worldnodeFiles) {
        Move-Item -LiteralPath $file.FullName -Destination (Join-Path $worldnodesRoot $file.Name) -Force
    }
    foreach ($file in $physicsFiles) {
        Move-Item -LiteralPath $file.FullName -Destination (Join-Path $physicsRoot $file.Name) -Force
    }

    $normalizedVMap = Join-Path $Root $VMapFile.Name
    if ($VMapFile.FullName -ine $normalizedVMap) {
        Move-Item -LiteralPath $VMapFile.FullName -Destination $normalizedVMap -Force
    }
    $normalizedVMap = Get-Item -LiteralPath $normalizedVMap
    $worldnodeCount = @(Get-ChildItem -LiteralPath $worldnodesRoot -File -ErrorAction SilentlyContinue).Count
    if ($worldnodeFiles.Count -gt 0 -and $worldnodeCount -lt $worldnodeFiles.Count) {
        throw "VMap dependency normalization was incomplete: expected at least $($worldnodeFiles.Count) worldnode files, found $worldnodeCount."
    }
    Write-Host "Normalized VMap layout: $($normalizedVMap.FullName)"
    Write-Host "Worldnode files: $worldnodeCount; physics-surface files: $(@(Get-ChildItem -LiteralPath $physicsRoot -File -ErrorAction SilentlyContinue).Count)"
    return $normalizedVMap
}

$VpkPath = Resolve-FullPath -Path $VpkPath -MustExist
if ([IO.Path]::GetExtension($VpkPath) -ine '.vpk') { throw "Input must be a .vpk file: $VpkPath" }
$Cs2Root = Resolve-FullPath -Path $Cs2Root -MustExist
if ([string]::IsNullOrWhiteSpace($GameInfoPath)) {
    $GameInfoPath = Join-Path $Cs2Root 'game\csgo\gameinfo.gi'
}
$GameInfoPath = Resolve-FullPath -Path $GameInfoPath -MustExist
$VpkBaseName = [IO.Path]::GetFileNameWithoutExtension($VpkPath) -replace '_dir$', ''
$VpkDirectory = [IO.Path]::GetDirectoryName($VpkPath)
if ([string]::IsNullOrWhiteSpace($ExtractionDirectory)) {
    $ExtractionDirectory = Join-Path $VpkDirectory "$VpkBaseName-decompiled"
}
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $OutputDirectory = Join-Path $VpkDirectory 'nav-output'
}
$ExtractionDirectory = Resolve-FullPath -Path $ExtractionDirectory
$OutputDirectory = Resolve-FullPath -Path $OutputDirectory
$script:ProjectRoot = Resolve-FullPath -Path (Join-Path $PSScriptRoot '..') -MustExist
if ([string]::IsNullOrWhiteSpace($ConfigPath)) {
    $ConfigPath = Join-Path $script:ProjectRoot 'config\cs2-build.ini'
}
$ConfigPath = Resolve-FullPath -Path $ConfigPath -MustExist
$script:CliPath = Find-Source2ViewerCli -RequestedPath $Source2ViewerCliPath
$VMapPipeline = Join-Path $PSScriptRoot 'Invoke-HammerNavPipeline.ps1'
if (-not (Test-Path -LiteralPath $VMapPipeline -PathType Leaf)) {
    throw "VMap pipeline is missing: $VMapPipeline"
}

if ($PlanOnly) {
    [pscustomobject][ordered]@{
        input_vpk = $VpkPath
        input_sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $VpkPath).Hash
        source2viewer_cli = $script:CliPath
        cli_available = $null -ne $script:CliPath
        cli_auto_download = -not [bool]$SkipSource2ViewerDownload
        cli_install_directory = Join-Path $script:ProjectRoot 's2v-cli'
        gameinfo = $GameInfoPath
        runtime_config = $ConfigPath
        extraction_directory = $ExtractionDirectory
        map_pattern = $MapPattern
        full_vpk_decompile = [bool]$FullVpkDecompile
        extract_only = [bool]$ExtractOnly
        export_json = [bool]$ExportJson
        seed_policy = if ($KeepAllIslands) { 'keep_all_islands' }
            elseif ($NoAutoWalkableSeeds) { 'existing_or_explicit' }
            else { 'existing_or_player_spawns_plus_explicit' }
        requested_walkable_seeds = @($WalkableSeed)
        threads = $Threads
        output_directory = $OutputDirectory
        supports_nested_vpk = $true
        normalizes_vrf_map_layout = $true
    } | Format-List
    return
}

if (-not $ExtractOnly -and -not $AllowInjection) {
    throw 'Pass -AllowInjection to acknowledge the later Hammer injection stage.'
}
if ($null -eq $script:CliPath) {
    if ($SkipSource2ViewerDownload) {
        throw 'Source2Viewer-CLI.exe was not found and -SkipSource2ViewerDownload was supplied.'
    }
    $script:CliPath = Install-Source2ViewerCli
}

$helpOutput = (& $script:CliPath --help 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $helpOutput -notmatch '--vpk_decompile' -or
    $helpOutput -notmatch '--vpk_filepath' -or $helpOutput -notmatch '--vpk_list' -or
    $helpOutput -notmatch '--threads' -or $helpOutput -notmatch '--game') {
    throw "The selected Source2Viewer CLI does not expose the required current options: $script:CliPath"
}
$versionOutput = (& $script:CliPath --version 2>&1 | Out-String).Trim()
Write-Host "Using Source2Viewer CLI: $script:CliPath"
Write-Host "CLI version: $versionOutput"

[IO.Directory]::CreateDirectory($ExtractionDirectory) | Out-Null
$outerEntries = Get-VpkEntries -PackagePath $VpkPath
$mapEntries = @($outerEntries | Where-Object { $_.Path -match '(?i)\.vmap_c$' -and $_.Path -notmatch '(?i)(^|/)skybox/' })
$packageToDecompile = $VpkPath
$nestedVpk = $null
$temporaryNestedVpk = $null
if ($mapEntries.Count -eq 0) {
    $nestedEntries = @($outerEntries | Where-Object {
        $_.Path -match '(?i)\.vpk$' -and $_.Path -notmatch '(?i)(^|/)skybox/'
    })
    $nestedVpk = Select-Entry -Entries $nestedEntries -Kind 'nested map VPK' -PreferLargest
    $nestedLog = Join-Path $ExtractionDirectory 'source2viewer-nested-extract.log'
    $temporaryNestedVpk = Join-Path ([IO.Path]::GetTempPath()) ("HammerNavPipeline-$([Guid]::NewGuid().ToString('N')).vpk")
    Invoke-Vrf -Arguments @(
        '--input', $VpkPath,
        '--output', $temporaryNestedVpk,
        '--vpk_filepath', $nestedVpk.Path
    ) -LogPath $nestedLog -Description "Extracting nested map VPK: $($nestedVpk.Path)"
    if (-not (Test-Path -LiteralPath $temporaryNestedVpk -PathType Leaf)) {
        throw "The nested VPK was not extracted to the expected temporary file. See $nestedLog"
    }
    $packageToDecompile = $temporaryNestedVpk
}

$decompileLog = Join-Path $ExtractionDirectory 'source2viewer-cli.log'
try {
    if ($null -ne $temporaryNestedVpk) {
        $mapEntries = @(Get-VpkEntries -PackagePath $packageToDecompile | Where-Object {
            $_.Path -match '(?i)\.vmap_c$' -and $_.Path -notmatch '(?i)(^|/)skybox/'
        })
    }
    $selectedMapEntry = Select-Entry -Entries $mapEntries -Kind 'VMap' -PreferLargest
    $decompileArguments = [Collections.Generic.List[string]]::new()
    $decompileArguments.Add('--input')
    $decompileArguments.Add($packageToDecompile)
    $decompileArguments.Add('--output')
    $decompileArguments.Add($ExtractionDirectory)
    $decompileArguments.Add('--vpk_decompile')
    if (-not $FullVpkDecompile) {
        $decompileArguments.Add('--vpk_filepath')
        $decompileArguments.Add($selectedMapEntry.Path)
    }
    $decompileArguments.Add('--threads')
    $decompileArguments.Add("$Threads")
    $decompileArguments.Add('--game')
    $decompileArguments.Add($GameInfoPath)
    Invoke-Vrf -Arguments @($decompileArguments) -LogPath $decompileLog -Description "Decompiling map resource: $($selectedMapEntry.Path)"
} finally {
    if ($null -ne $temporaryNestedVpk -and (Test-Path -LiteralPath $temporaryNestedVpk -PathType Leaf)) {
        [IO.File]::Delete($temporaryNestedVpk)
    }
}

$expectedVMapName = ([IO.Path]::GetFileName($selectedMapEntry.Path) -replace '_c$', '')
$expectedRelativeVMap = ($selectedMapEntry.Path -replace '_c$', '').Replace('/', [IO.Path]::DirectorySeparatorChar)
$expectedVMapPath = Join-Path $ExtractionDirectory $expectedRelativeVMap
if (Test-Path -LiteralPath $expectedVMapPath -PathType Leaf) {
    $producedVMap = Get-Item -LiteralPath $expectedVMapPath
} else {
    $vmaps = @(Get-ChildItem -LiteralPath $ExtractionDirectory -Recurse -File -Filter $expectedVMapName)
    if ($vmaps.Count -ne 1) {
        throw "Expected one newly produced $expectedVMapName, found $($vmaps.Count). Inspect $decompileLog"
    }
    $producedVMap = $vmaps[0]
}
if ($null -eq $producedVMap) {
    throw "No expected .vmap was produced for $($selectedMapEntry.Path). Inspect $decompileLog"
}
$selectedVMap = Normalize-VrfMapOutput -VMapFile $producedVMap -MapResourcePath $selectedMapEntry.Path -Root $ExtractionDirectory
Write-Host "Selected VMap: $($selectedVMap.FullName)"
if ($ExtractOnly) {
    [pscustomobject][ordered]@{
        source2viewer_version = $versionOutput
        input_vpk = $VpkPath
        nested_vpk = if ($null -eq $nestedVpk) { $null } else { $nestedVpk.Path }
        gameinfo = $GameInfoPath
        runtime_config = $ConfigPath
        extraction_directory = $ExtractionDirectory
        selected_vmap = $selectedVMap.FullName
        selected_vmap_sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $selectedVMap.FullName).Hash
        extracted_files = @(Get-ChildItem -LiteralPath $ExtractionDirectory -Recurse -File).Count
    } | Format-List
    return
}

$pipelineArguments = @{
    VMapPath = $selectedVMap.FullName
    OutputDirectory = $OutputDirectory
    Cs2Root = $Cs2Root
    AddonName = $AddonName
    ForceClose = $ForceClose
    WalkableSeed = @($WalkableSeed)
    AllowInjection = $true
}
$pipelineArguments.ConfigPath = $ConfigPath
if ($ExportJson) { $pipelineArguments.ExportJson = $true }
if ($NoAutoWalkableSeeds) { $pipelineArguments.NoAutoWalkableSeeds = $true }
if ($KeepAllIslands) { $pipelineArguments.KeepAllIslands = $true }
if ($KeepHammerOpen) { $pipelineArguments.KeepHammerOpen = $true }
if ($AllowUnverifiedBuild) { $pipelineArguments.AllowUnverifiedBuild = $true }
& $VMapPipeline @pipelineArguments
