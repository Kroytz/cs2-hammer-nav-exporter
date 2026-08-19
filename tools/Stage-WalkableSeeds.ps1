[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$VMapPath,
    [Parameter(Mandatory = $true)]
    [string]$DmxConvertPath,
    [string[]]$WalkableSeed = @(),
    [switch]$NoAutoWalkableSeeds,
    [ValidateRange(1, 4096)]
    [int]$MaxAutoSeeds = 256
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$invariant = [Globalization.CultureInfo]::InvariantCulture

function Find-MatchingCharacter {
    param(
        [Parameter(Mandatory = $true)][string]$Text,
        [Parameter(Mandatory = $true)][int]$OpenIndex,
        [Parameter(Mandatory = $true)][char]$OpenCharacter,
        [Parameter(Mandatory = $true)][char]$CloseCharacter
    )
    $depth = 0
    $inString = $false
    $escaped = $false
    for ($index = $OpenIndex; $index -lt $Text.Length; $index++) {
        $character = $Text[$index]
        if ($inString) {
            if ($escaped) { $escaped = $false; continue }
            if ($character -eq '\') { $escaped = $true; continue }
            if ($character -eq '"') { $inString = $false }
            continue
        }
        if ($character -eq '"') { $inString = $true; continue }
        if ($character -eq $OpenCharacter) { $depth++; continue }
        if ($character -eq $CloseCharacter) {
            $depth--
            if ($depth -eq 0) { return $index }
        }
    }
    throw "Unmatched '$OpenCharacter' at character $OpenIndex."
}

function ConvertTo-WalkableSeed {
    param([Parameter(Mandatory = $true)][string]$Value)
    $parts = @($Value.Trim() -split '[,\s]+' | Where-Object { $_ -ne '' })
    if ($parts.Count -ne 3) {
        throw "Walkable seed must contain exactly three coordinates: '$Value'"
    }
    $coordinates = foreach ($part in $parts) {
        $number = 0.0
        if (-not [double]::TryParse($part, [Globalization.NumberStyles]::Float,
                $invariant, [ref]$number) -or [double]::IsNaN($number) -or
            [double]::IsInfinity($number)) {
            throw "Invalid walkable-seed coordinate '$part' in '$Value'."
        }
        $number
    }
    $text = ($coordinates | ForEach-Object { $_.ToString('R', $invariant) }) -join ' '
    return [pscustomobject]@{ X = $coordinates[0]; Y = $coordinates[1]; Z = $coordinates[2]; Text = $text }
}

function Get-EntityRecords {
    param([Parameter(Mandatory = $true)][string]$Text,
          [Parameter(Mandatory = $true)][int]$ArrayOpen,
          [Parameter(Mandatory = $true)][int]$ArrayClose)
    $records = [Collections.Generic.List[object]]::new()
    $arrayText = $Text.Substring($ArrayOpen + 1, $ArrayClose - $ArrayOpen - 1)
    $markers = [regex]::Matches($arrayText, '"CMapEntity"\s*\{',
        [Text.RegularExpressions.RegexOptions]::IgnoreCase)
    foreach ($marker in $markers) {
        $open = $arrayText.IndexOf('{', $marker.Index)
        $close = Find-MatchingCharacter -Text $arrayText -OpenIndex $open `
            -OpenCharacter '{' -CloseCharacter '}'
        $block = $arrayText.Substring($marker.Index, $close - $marker.Index + 1)
        $classMatch = [regex]::Match($block,
            '"classname"\s+"string"\s+"(?<value>[^"]+)"',
            [Text.RegularExpressions.RegexOptions]::IgnoreCase)
        $originMatch = [regex]::Match($block,
            '"origin"\s+"vector3"\s+"(?<value>[^"]+)"',
            [Text.RegularExpressions.RegexOptions]::IgnoreCase)
        if ($classMatch.Success -and $originMatch.Success) {
            $records.Add([pscustomobject]@{
                ClassName = $classMatch.Groups['value'].Value
                Origin = $originMatch.Groups['value'].Value
            })
        }
    }
    return $records
}

function New-WalkableSeedEntity {
    param([Parameter(Mandatory = $true)][string]$Origin,
          [Parameter(Mandatory = $true)][int]$NodeId)
    $objectId = [guid]::NewGuid().ToString()
    $relayId = [guid]::NewGuid().ToString()
    $propertiesId = [guid]::NewGuid().ToString()
    $lines = @(
        "`t`t`t`"CMapEntity`"",
        "`t`t`t{",
        "`t`t`t`t`"id`" `"elementid`" `"$objectId`"",
        "`t`t`t`t`"hitNormal`" `"vector3`" `"0 0 1`"",
        "`t`t`t`t`"isProceduralEntity`" `"bool`" `"0`"",
        "`t`t`t`t`"relayPlugData`" `"DmePlugList`"",
        "`t`t`t`t{",
        "`t`t`t`t`t`"id`" `"elementid`" `"$relayId`"",
        "`t`t`t`t`t`"names`" `"string_array`"",
        "`t`t`t`t`t[",
        "`t`t`t`t`t]",
        "`t`t`t`t`t`"dataTypes`" `"int_array`"",
        "`t`t`t`t`t[",
        "`t`t`t`t`t]",
        "`t`t`t`t`t`"plugTypes`" `"int_array`"",
        "`t`t`t`t`t[",
        "`t`t`t`t`t]",
        "`t`t`t`t`t`"descriptions`" `"string_array`"",
        "`t`t`t`t`t[",
        "`t`t`t`t`t]",
        "`t`t`t`t}",
        "",
        "`t`t`t`t`"connectionsData`" `"element_array`"",
        "`t`t`t`t[",
        "`t`t`t`t]",
        "`t`t`t`t`"entity_properties`" `"EditGameClassProps`"",
        "`t`t`t`t{",
        "`t`t`t`t`t`"id`" `"elementid`" `"$propertiesId`"",
        "`t`t`t`t`t`"classname`" `"string`" `"point_nav_walkable`"",
        "`t`t`t`t`t`"targetname`" `"string`" `"`"",
        "`t`t`t`t}",
        "",
        "`t`t`t`t`"origin`" `"vector3`" `"$Origin`"",
        "`t`t`t`t`"angles`" `"qangle`" `"0 0 0`"",
        "`t`t`t`t`"scales`" `"vector3`" `"1 1 1`"",
        "`t`t`t`t`"nodeID`" `"int`" `"$NodeId`"",
        "`t`t`t`t`"referenceID`" `"uint64`" `"0x0`"",
        "`t`t`t`t`"children`" `"element_array`"",
        "`t`t`t`t[",
        "`t`t`t`t]",
        "`t`t`t`t`"editorOnly`" `"bool`" `"0`"",
        "`t`t`t`t`"force_hidden`" `"bool`" `"0`"",
        "`t`t`t`t`"transformLocked`" `"bool`" `"0`"",
        "`t`t`t`t`"variableTargetKeys`" `"string_array`"",
        "`t`t`t`t[",
        "`t`t`t`t]",
        "`t`t`t`t`"variableNames`" `"string_array`"",
        "`t`t`t`t[",
        "`t`t`t`t]",
        "`t`t`t}"
    )
    return $lines -join [Environment]::NewLine
}

$VMapPath = (Resolve-Path -LiteralPath $VMapPath).Path
$DmxConvertPath = (Resolve-Path -LiteralPath $DmxConvertPath).Path
$headerBytes = [byte[]]::new(64)
$stream = [IO.File]::OpenRead($VMapPath)
try { $headerLength = $stream.Read($headerBytes, 0, $headerBytes.Length) } finally { $stream.Dispose() }
$header = [Text.Encoding]::ASCII.GetString($headerBytes, 0, $headerLength)
$convertedFromBinary = $header -match 'dmx encoding binary'
$temporaryTextPath = $null
try {
    if ($convertedFromBinary) {
        $temporaryTextPath = "$VMapPath.seed-text-$([guid]::NewGuid().ToString('N')).vmap"
        & $DmxConvertPath -i $VMapPath -o $temporaryTextPath -oe keyvalues2 -of vmap 2>&1 |
            ForEach-Object { Write-Verbose $_ }
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $temporaryTextPath -PathType Leaf)) {
            throw "dmxconvert failed to convert the staged VMap to KeyValues2 (exit $LASTEXITCODE)."
        }
        $text = [IO.File]::ReadAllText($temporaryTextPath)
    } else {
        $text = [IO.File]::ReadAllText($VMapPath)
    }

    $worldMatch = [regex]::Match($text, '"world"\s+"CMapWorld"\s*\{',
        [Text.RegularExpressions.RegexOptions]::IgnoreCase)
    if (-not $worldMatch.Success) { throw 'Could not find the root CMapWorld block.' }
    $worldOpen = $text.IndexOf('{', $worldMatch.Index)
    $worldClose = Find-MatchingCharacter -Text $text -OpenIndex $worldOpen `
        -OpenCharacter '{' -CloseCharacter '}'
    $worldText = $text.Substring($worldOpen, $worldClose - $worldOpen + 1)
    $childrenMatch = [regex]::Match($worldText, '"children"\s+"element_array"\s*\[',
        [Text.RegularExpressions.RegexOptions]::IgnoreCase)
    if (-not $childrenMatch.Success) { throw 'Could not find the root CMapWorld children array.' }
    $arrayOpen = $worldOpen + $worldText.IndexOf('[', $childrenMatch.Index)
    $arrayClose = Find-MatchingCharacter -Text $text -OpenIndex $arrayOpen `
        -OpenCharacter '[' -CloseCharacter ']'

    $entities = Get-EntityRecords -Text $text -ArrayOpen $arrayOpen -ArrayClose $arrayClose
    $existingSeeds = @($entities | Where-Object { $_.ClassName -ieq 'point_nav_walkable' })
    $spawnEntities = @($entities | Where-Object {
        $_.ClassName -ieq 'info_player_terrorist' -or
        $_.ClassName -ieq 'info_player_counterterrorist'
    })

    $keys = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($seed in $existingSeeds) {
        try { [void]$keys.Add((ConvertTo-WalkableSeed $seed.Origin).Text) } catch { }
    }
    $seedsToAdd = [Collections.Generic.List[object]]::new()
    $autoSeedCount = 0
    if (-not $NoAutoWalkableSeeds -and $existingSeeds.Count -eq 0) {
        foreach ($spawn in $spawnEntities) {
            $seed = ConvertTo-WalkableSeed $spawn.Origin
            if ($keys.Add($seed.Text)) { $seedsToAdd.Add($seed); $autoSeedCount++ }
        }
        if ($autoSeedCount -gt $MaxAutoSeeds) {
            throw "Auto-seed discovery found $autoSeedCount player spawns, exceeding MaxAutoSeeds=$MaxAutoSeeds."
        }
    }
    $explicitSeedCount = 0
    foreach ($value in @($WalkableSeed)) {
        $seed = ConvertTo-WalkableSeed $value
        if ($keys.Add($seed.Text)) { $seedsToAdd.Add($seed); $explicitSeedCount++ }
    }
    if ($existingSeeds.Count -eq 0 -and $seedsToAdd.Count -eq 0) {
        throw 'No point_nav_walkable or usable player spawn was found. Supply one or more -WalkableSeed "x y z" values, or use -KeepAllIslands.'
    }

    if ($seedsToAdd.Count -gt 0) {
        $nodeMatches = [regex]::Matches($text, '"nodeID"\s+"int"\s+"(?<value>-?\d+)"')
        $nextNodeId = 1
        foreach ($match in $nodeMatches) {
            $value = [int]$match.Groups['value'].Value
            if ($value -ge $nextNodeId) { $nextNodeId = $value + 1 }
        }
        $blocks = [Collections.Generic.List[string]]::new()
        foreach ($seed in $seedsToAdd) {
            $blocks.Add((New-WalkableSeedEntity -Origin $seed.Text -NodeId $nextNodeId))
            $nextNodeId++
        }
        $insertAt = $arrayClose
        while ($insertAt -gt $arrayOpen + 1 -and [char]::IsWhiteSpace($text[$insertAt - 1])) { $insertAt-- }
        $arrayHasContent = $insertAt -gt $arrayOpen + 1
        $separator = if ($arrayHasContent -and $text[$insertAt - 1] -ne ',') { ',' } else { '' }
        $newText = $separator + [Environment]::NewLine +
            ($blocks -join (',' + [Environment]::NewLine)) + [Environment]::NewLine + "`t`t"
        $text = $text.Remove($insertAt, $arrayClose - $insertAt).Insert($insertAt, $newText)
        [IO.File]::WriteAllText($VMapPath, $text, [Text.UTF8Encoding]::new($false))
    }

    [pscustomobject]@{
        converted_from_binary = [bool]$convertedFromBinary
        existing_seed_count = $existingSeeds.Count
        player_spawn_count = $spawnEntities.Count
        auto_seed_count = $autoSeedCount
        explicit_seed_count = $explicitSeedCount
        added_seed_count = $seedsToAdd.Count
        total_seed_count = $existingSeeds.Count + $seedsToAdd.Count
        added_origins = @($seedsToAdd | ForEach-Object Text)
    }
} finally {
    if ($null -ne $temporaryTextPath -and (Test-Path -LiteralPath $temporaryTextPath)) {
        Remove-Item -LiteralPath $temporaryTextPath -Force
    }
}
