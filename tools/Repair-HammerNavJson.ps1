param(
    [Parameter(Mandatory = $true)]
    [string]$InputPath,

    [Parameter(Mandatory = $true)]
    [string]$OutputPath
)

$ErrorActionPreference = 'Stop'
$culture = [System.Globalization.CultureInfo]::InvariantCulture
$document = Get-Content -LiteralPath $InputPath -Raw | ConvertFrom-Json
$areas = @($document.areas)

function Format-Coordinate([double]$value) {
    return $value.ToString('R', $culture)
}

function Get-VertexKey($vertex) {
    return '{0},{1},{2}' -f (Format-Coordinate ([double]$vertex[0])),
        (Format-Coordinate ([double]$vertex[1])),
        (Format-Coordinate ([double]$vertex[2]))
}

$edgeOwners = @{}
foreach ($area in $areas) {
    $vertices = @($area.vertices)
    if ($vertices.Count -lt 3) {
        throw "Area $($area.id) has fewer than three vertices."
    }

    $sumX = 0.0
    $sumY = 0.0
    $sumZ = 0.0
    foreach ($vertex in $vertices) {
        $sumX += [double]$vertex[0]
        $sumY += [double]$vertex[1]
        $sumZ += [double]$vertex[2]
    }
    $area.center = @(
        ($sumX / $vertices.Count)
        ($sumY / $vertices.Count)
        ($sumZ / $vertices.Count)
    )
    $area.connections = @()

    for ($edge = 0; $edge -lt $vertices.Count; $edge++) {
        $first = Get-VertexKey $vertices[$edge]
        $second = Get-VertexKey $vertices[($edge + 1) % $vertices.Count]
        $key = if ([string]::CompareOrdinal($first, $second) -le 0) {
            "$first|$second"
        } else {
            "$second|$first"
        }
        if (-not $edgeOwners.ContainsKey($key)) {
            $edgeOwners[$key] = [System.Collections.ArrayList]::new()
        }
        [void]$edgeOwners[$key].Add([pscustomobject]@{
            Area = [int]$area.id
            Edge = [int]$edge
        })
    }
}

$areaById = @{}
foreach ($area in $areas) {
    $areaById[[int]$area.id] = $area
}

$sharedEdgeCount = 0
$boundaryEdgeCount = 0
$nonManifoldEdgeCount = 0
foreach ($entry in $edgeOwners.GetEnumerator()) {
    $owners = @($entry.Value)
    if ($owners.Count -eq 1) {
        $boundaryEdgeCount++
        continue
    }
    if ($owners.Count -ne 2) {
        $nonManifoldEdgeCount++
        continue
    }

    $sharedEdgeCount++
    $left = $owners[0]
    $right = $owners[1]
    $areaById[$left.Area].connections += [pscustomobject]@{
        from_edge = $left.Edge
        to = $right.Area
        to_edge = $right.Edge
    }
    $areaById[$right.Area].connections += [pscustomobject]@{
        from_edge = $right.Edge
        to = $left.Area
        to_edge = $left.Edge
    }
}

foreach ($area in $areas) {
    $area.connections = @($area.connections | Sort-Object from_edge, to, to_edge)
}

$document.format = 'hammer-nav-preview-v1-geometric-adjacency'
$document | Add-Member -NotePropertyName connection_method -NotePropertyValue 'exact shared polygon edges' -Force
$document | Add-Member -NotePropertyName shared_edge_count -NotePropertyValue $sharedEdgeCount -Force
$document | Add-Member -NotePropertyName directed_connection_count -NotePropertyValue ($sharedEdgeCount * 2) -Force
$document | Add-Member -NotePropertyName boundary_edge_count -NotePropertyValue $boundaryEdgeCount -Force
$document | Add-Member -NotePropertyName non_manifold_edge_count -NotePropertyValue $nonManifoldEdgeCount -Force

$json = $document | ConvertTo-Json -Depth 10
$outputDirectory = Split-Path -Parent $OutputPath
if ($outputDirectory) {
    [System.IO.Directory]::CreateDirectory($outputDirectory) | Out-Null
}
[System.IO.File]::WriteAllText($OutputPath, $json + [Environment]::NewLine,
    [System.Text.UTF8Encoding]::new($false))

[pscustomobject]@{
    Areas = $areas.Count
    SharedEdges = $sharedEdgeCount
    DirectedConnections = $sharedEdgeCount * 2
    BoundaryEdges = $boundaryEdgeCount
    NonManifoldEdges = $nonManifoldEdgeCount
    OutputPath = $OutputPath
}
