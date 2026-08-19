Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$stagingScript = Join-Path $projectRoot 'tools\Stage-WalkableSeeds.ps1'
$temporaryPath = Join-Path ([IO.Path]::GetTempPath()) "hammer-nav-seed-test-$([guid]::NewGuid().ToString('N')).vmap"
$vmap = @'
<!-- dmx encoding keyvalues2 4 format vmap 40 -->
"CMapRootElement"
{
	"world" "CMapWorld"
	{
		"children" "element_array"
		[
			"CMapEntity"
			{
				"entity_properties" "EditGameClassProps"
				{
					"classname" "string" "info_player_terrorist"
				}
				"origin" "vector3" "1 2 3"
				"nodeID" "int" "10"
			},
			"CMapEntity"
			{
				"entity_properties" "EditGameClassProps"
				{
					"classname" "string" "info_player_counterterrorist"
				}
				"origin" "vector3" "4 5 6"
				"nodeID" "int" "11"
			}
		]
	}
}
'@

try {
    [IO.File]::WriteAllText($temporaryPath, $vmap, [Text.UTF8Encoding]::new($false))
    $result = & $stagingScript -VMapPath $temporaryPath -DmxConvertPath (Get-Process -Id $PID).Path `
        -WalkableSeed '7 8 9'
    if ($result.converted_from_binary -or $result.player_spawn_count -ne 2 -or
        $result.auto_seed_count -ne 2 -or $result.explicit_seed_count -ne 1 -or
        $result.total_seed_count -ne 3) {
        throw "Unexpected staging result: $($result | ConvertTo-Json -Compress)"
    }
    $output = [IO.File]::ReadAllText($temporaryPath)
    $seedCount = [regex]::Matches($output,
        '"classname"\s+"string"\s+"point_nav_walkable"').Count
    if ($seedCount -ne 3 -or $output -notmatch '"origin"\s+"vector3"\s+"7 8 9"') {
        throw "Expected three staged point_nav_walkable entities, got $seedCount."
    }
    Write-Host 'walkable seed staging test passed'
} finally {
    if (Test-Path -LiteralPath $temporaryPath) { Remove-Item -LiteralPath $temporaryPath -Force }
}
