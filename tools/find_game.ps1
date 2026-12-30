# find_game.ps1 - where Civilization IV with Beyond the Sword is on this computer.
# Prints the folder that contains "Beyond the Sword", or nothing. play.cmd calls it.
#
# Looked for, in this order:
#   1. the folder the player named before ("GameFolder" in cv4_settings.json)
#   2. the Steam libraries
#   3. what an installer wrote into the registry (the disc and download editions, GOG)
#   4. the player is asked for the folder, in a window
# -Ask goes straight to 4, for a game that was found in the wrong place.
param([switch]$Ask, [switch]$NoAsk)
$ErrorActionPreference = 'SilentlyContinue'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

# The folder that contains "Beyond the Sword", from any folder of the game the player
# may point at: that one, "Beyond the Sword" itself, or one that holds the game's folder.
function Get-GameRoot([string]$p) {
    if (-not $p) { return $null }
    $p = $p.Trim().Trim('"').TrimEnd('\', '/')
    if (-not (Test-Path -LiteralPath $p -PathType Container)) { return $null }
    $tries = @($p, (Split-Path -Parent $p))
    foreach ($sub in 'Civ4', 'Civilization 4', "Sid Meier's Civilization IV Beyond the Sword", "Sid Meier's Civilization 4") { $tries += (Join-Path $p $sub) }
    foreach ($t in $tries) {
        if ($t -and (Test-Path -LiteralPath (Join-Path $t 'Beyond the Sword\Assets') -PathType Container) -and
            (Test-Path -LiteralPath (Join-Path $t 'Beyond the Sword\msvcr71.dll'))) { return $t }
    }
    return $null
}

function Find-Saved {
    $f = Join-Path $here 'cv4_settings.json'
    if (-not (Test-Path -LiteralPath $f)) { return $null }
    $j = Get-Content -LiteralPath $f -Raw | ConvertFrom-Json
    if ($j -and $j.default -and $j.default.GameFolder) { return Get-GameRoot ([string]$j.default.GameFolder) }
    return $null
}

function Find-Steam {
    $name = "Sid Meier's Civilization IV Beyond the Sword"
    $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam').SteamPath
    if (-not $steam) { $steam = (Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam').InstallPath }
    if (-not $steam) { return $null }
    $libs = @($steam)
    $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
    if (Test-Path -LiteralPath $vdf) {
        foreach ($l in Get-Content -LiteralPath $vdf) {
            if ($l -match '"path"\s+"([^"]+)"') { $libs += ($Matches[1] -replace '\\\\', '\') }
        }
    }
    foreach ($l in $libs) {
        $r = Get-GameRoot (Join-Path $l "steamapps\common\$name")
        if ($r) { return $r }
    }
    return $null
}

function Find-Registry {
    $paths = @()
    foreach ($hive in 'HKLM:\SOFTWARE\WOW6432Node', 'HKLM:\SOFTWARE', 'HKCU:\Software') {
        foreach ($k in "Firaxis Games\Sid Meier's Civilization 4 - Beyond the Sword", "Firaxis Games\Sid Meier's Civilization 4",
                       "Firaxis Games\Sid Meier's Civilization 4 Complete", "Firaxis Games\Sid Meier's Civilization 4 Gold") {
            $v = Get-ItemProperty (Join-Path $hive $k)
            if ($v) { $paths += $v.INSTALLDIR; $paths += $v.InstallDir }
        }
        foreach ($g in Get-ChildItem (Join-Path $hive 'GOG.com\Games')) {
            $v = Get-ItemProperty $g.PSPath
            if ($v -and ("$($v.gameName) $($v.GAMENAME)" -match 'Civilization')) { $paths += $v.path; $paths += $v.PATH }
        }
    }
    foreach ($p in $paths) { $r = Get-GameRoot $p; if ($r) { return $r } }
    return $null
}

function Ask-Player {
    Add-Type -AssemblyName System.Windows.Forms
    [System.Windows.Forms.Application]::EnableVisualStyles()
    while ($true) {
        $d = New-Object System.Windows.Forms.FolderBrowserDialog
        $d.Description = "Civilization IV: Beyond the Sword was not found. Choose the folder it is installed in: the game's folder, or its `"Beyond the Sword`" folder."
        $d.ShowNewFolderButton = $false
        if ($d.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { return $null }
        $r = Get-GameRoot $d.SelectedPath
        if ($r) { return $r }
        $again = [System.Windows.Forms.MessageBox]::Show(
            "There is no `"Beyond the Sword`" with its files in`n$($d.SelectedPath)`n`nChoose another folder?",
            'cv4engine', [System.Windows.Forms.MessageBoxButtons]::OKCancel, [System.Windows.Forms.MessageBoxIcon]::Warning)
        if ($again -ne [System.Windows.Forms.DialogResult]::OK) { return $null }
    }
}

$found = $null
if (-not $Ask) {
    $found = Find-Saved
    if (-not $found) { $found = Find-Steam }
    if (-not $found) { $found = Find-Registry }
}
if (-not $found -and -not $NoAsk) {
    $found = Ask-Player
    if ($found) { Write-Output "ASKED" }          # play.cmd: remember it
}
if ($found) { Write-Output $found }
