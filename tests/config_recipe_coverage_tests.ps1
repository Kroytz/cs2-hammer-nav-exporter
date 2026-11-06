param(
    [string]$RepositoryRoot = (Split-Path -Parent $PSScriptRoot)
)

$ErrorActionPreference = 'Stop'
$iniPath = Join-Path $RepositoryRoot 'config\cs2-build.ini'
$recipeRoot = Join-Path $RepositoryRoot 'config\recipes'

$iniValues = @{}
$section = $null
$iniText = Get-Content -LiteralPath $iniPath -Raw
if ([string]::IsNullOrWhiteSpace($iniText) -or $iniText.IndexOf([char]0) -ge 0) {
    throw "INI profile is empty or contains NUL bytes: $iniPath"
}
foreach ($line in ($iniText -split '\r?\n')) {
    $trimmed = $line.Trim()
    if ($trimmed -match '^\[([^]]+)\]$') {
        $section = $Matches[1]
        continue
    }
    if (-not $section -or $trimmed.Length -eq 0 -or $trimmed.StartsWith(';')) { continue }
    if ($trimmed -notmatch '^([^=]+)=(.*)$') { throw "Invalid INI line: $line" }
    $qualifiedKey = "$section.$($Matches[1].Trim())"
    if ($iniValues.ContainsKey($qualifiedKey)) { throw "Duplicate INI key: $qualifiedKey" }
    $iniValues[$qualifiedKey] = $Matches[2].Trim()
}
if ($iniValues.Count -eq 0) { throw "INI profile contains no keys: $iniPath" }

$recipeValues = @{}
$recipeFiles = @(Get-ChildItem -LiteralPath $recipeRoot -Filter '*.yaml' -File)
if ($recipeFiles.Count -eq 0) { throw "No recipe files found: $recipeRoot" }
foreach ($file in $recipeFiles) {
    $recipeText = Get-Content -LiteralPath $file.FullName -Raw
    if ([string]::IsNullOrWhiteSpace($recipeText) -or $recipeText.IndexOf([char]0) -ge 0) {
        throw "Recipe file is empty or contains NUL bytes: $($file.FullName)"
    }
    $previousRecipeCount = $recipeValues.Count
    $currentKey = $null
    foreach ($line in ($recipeText -split '\r?\n')) {
        if ($line -match '^  ([A-Za-z0-9_]+\.[A-Za-z0-9_]+):\s*$') {
            $currentKey = $Matches[1]
            if ($recipeValues.ContainsKey($currentKey)) {
                throw "Duplicate recipe key '$currentKey' in $($file.Name)"
            }
            $recipeValues[$currentKey] = $null
            continue
        }
        if ($currentKey -and $line -match '^    ini_value:\s*"([^"]*)"\s*$') {
            $recipeValues[$currentKey] = $Matches[1]
        }
    }
    if ($recipeValues.Count -eq $previousRecipeCount) {
        throw "Recipe file contains no records: $($file.FullName)"
    }
}

$failures = [System.Collections.Generic.List[string]]::new()
foreach ($key in $iniValues.Keys) {
    if (-not $recipeValues.ContainsKey($key)) {
        $failures.Add("missing recipe: $key")
    } elseif ($null -eq $recipeValues[$key]) {
        $failures.Add("recipe has no ini_value: $key")
    } elseif ($recipeValues[$key] -cne $iniValues[$key]) {
        $failures.Add("stale recipe value: $key (INI='$($iniValues[$key])', recipe='$($recipeValues[$key])')")
    }
}
foreach ($key in $recipeValues.Keys) {
    if (-not $iniValues.ContainsKey($key)) { $failures.Add("orphan recipe: $key") }
}

if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Error $_ }
    exit 1
}

Write-Host "Recipe coverage verified: $($iniValues.Count) INI keys, $($recipeValues.Count) recipes."
