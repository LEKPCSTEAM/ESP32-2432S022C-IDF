# Copy flash binaries to build/release/ with address suffix in filename.
# Also generates a portable flash_args + flash.ps1 so the release/ folder
# can be flashed standalone with esptool (no ESP-IDF required).

$ErrorActionPreference = 'Stop'

$buildDir   = Join-Path $PSScriptRoot 'build'
$argsFile   = Join-Path $buildDir 'flash_args'
$releaseDir = Join-Path $buildDir 'release'

if (-not (Test-Path $argsFile)) {
    Write-Error "Not found: $argsFile  (run 'idf.py build' first)"
}

if (-not (Test-Path $releaseDir)) {
    New-Item -ItemType Directory -Path $releaseDir | Out-Null
}

Get-ChildItem $releaseDir -File | Remove-Item -Force

$flagsLine = ''
$entries   = @()  # ordered list of @{ Addr; FileName }

foreach ($line in Get-Content $argsFile) {
    $line = $line.Trim()
    if (-not $line) { continue }

    if ($line.StartsWith('--')) {
        $flagsLine = $line
        continue
    }

    $parts = $line -split '\s+', 2
    if ($parts.Count -ne 2) { continue }

    $addr = $parts[0]
    $rel  = $parts[1]
    $src  = Join-Path $buildDir $rel

    if (-not (Test-Path $src)) {
        Write-Warning "Missing: $src"
        continue
    }

    $base    = [System.IO.Path]::GetFileNameWithoutExtension($src)
    $ext     = [System.IO.Path]::GetExtension($src)
    $newName = "${base}_${addr}${ext}"
    $dst     = Join-Path $releaseDir $newName

    Copy-Item $src $dst -Force
    Write-Host ("{0} -> {1}" -f $addr, $newName)

    $entries += [pscustomobject]@{ Addr = $addr; FileName = $newName }
}

# Write remapped flash_args (with new filenames, addresses sorted)
$sorted = $entries | Sort-Object { [Convert]::ToInt64($_.Addr, 16) }
$out = @()
if ($flagsLine) { $out += $flagsLine }
foreach ($e in $sorted) { $out += "$($e.Addr) $($e.FileName)" }
Set-Content -Path (Join-Path $releaseDir 'flash_args') -Value $out -Encoding ascii

# Write a self-contained flash.ps1 helper
$flashScript = @'
# Flash this release folder. Requires esptool (pip install esptool).
#   .\flash.ps1 -Port COM6              # normal flash
#   .\flash.ps1 -Port COM6 -Erase       # erase whole flash first (use when layout changed)
#   .\flash.ps1 -Port COM6 -Baud 115200 # slow down if cable/USB is flaky
param(
    [Parameter(Mandatory = $true)][string]$Port,
    [string]$Baud = '460800',
    [string]$Chip = 'esp32',
    [switch]$Erase
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
Push-Location $here
try {
    if ($Erase) {
        Write-Host "Erasing entire flash..."
        esptool --chip $Chip --port $Port --baud $Baud erase_flash
    }
    esptool --chip $Chip --port $Port --baud $Baud `
        --before default_reset --after hard_reset `
        write_flash "@flash_args"
} finally {
    Pop-Location
}
'@
Set-Content -Path (Join-Path $releaseDir 'flash.ps1') -Value $flashScript -Encoding ascii

Write-Host ""
Write-Host "Done. Output: $releaseDir"
Write-Host "Flash with:  .\build\release\flash.ps1 -Port COM5"
