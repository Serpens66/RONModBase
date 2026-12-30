[CmdletBinding()]
param(
    [string]$Game,
    [string]$Profile = "RONModBase.ini",
    [switch]$CheckOnly,
    [switch]$NoWorkshop,
    [switch]$WorkshopStatus,
    [string]$WorkshopApprove,
    [string]$WorkshopRevoke,
    [switch]$DirectStart,
    [string]$ConnectLobby,
    [ValidateSet("en","de")][string]$Language
)

$ErrorActionPreference = 'Stop'
$preferredLanguage = if ($Language) { $Language } else { $env:RONMODBASE_LANG }
$german = if ($preferredLanguage -in 'en','de') {
    $preferredLanguage -eq 'de'
} else {
    [Globalization.CultureInfo]::CurrentUICulture.TwoLetterISOLanguageName -eq 'de'
}
$appId = '287450'
$buildId = '14787288'
$gameHash = '30478A44B577CB11EBCBBBF53D3E93BA02FD2AACF3BDEFA6552C9B6449625079'

function Get-GameHash {
    param([string]$Path)

    $hasher = [Security.Cryptography.SHA256]::Create()
    try {
        $stream = [IO.File]::OpenRead($Path)
        try {
            return [BitConverter]::ToString($hasher.ComputeHash($stream)).Replace('-', '')
        } finally {
            $stream.Dispose()
        }
    } finally {
        $hasher.Dispose()
    }
}

function Test-PortableManifest {
    param([string]$Path, [string[]]$RequiredFiles)

    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { return }
    $manifest = Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json
    # CMake install directories may have a development inventory instead of a portable manifest.
    if (!$manifest.game_sha256) { return }
    if ($manifest.game_sha256 -ne $gameHash) { throw 'The portable manifest targets a different game build.' }
    $records = @{}
    foreach ($entry in $manifest.files) {
        $name = [string]$entry.name
        if ($name -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*(/[A-Za-z0-9][A-Za-z0-9._-]*)*$' -or $records.ContainsKey($name)) {
            throw 'Invalid or duplicate filename in portable manifest.'
        }
        $records[$name] = $entry
        $file = Get-Item -LiteralPath (Join-Path $PSScriptRoot $name)
        if ($file -isnot [IO.FileInfo] -or $file.Length -ne $entry.bytes -or (Get-GameHash -Path $file.FullName) -ne $entry.sha256) {
            throw "Portable payload differs from its manifest: $name"
        }
    }
    foreach ($path in $RequiredFiles) {
        $name = Split-Path -Leaf $path
        if (!$records.ContainsKey($name)) { throw "Portable manifest entry missing: $name" }
    }
}

function Read-SteamVdfBlock {
    param([string[]]$Tokens, [ref]$Index, [switch]$Nested)

    $values = @{}
    while ($Index.Value -lt $Tokens.Count) {
        $key = $Tokens[$Index.Value]
        $Index.Value += 1
        if ($key -eq '}' -and $Nested) { return $values }
        if (!$key.StartsWith('"') -or $Index.Value -ge $Tokens.Count) { throw 'Invalid Steam VDF key.' }
        $key = $key.Substring(1, $key.Length - 2)
        $value = $Tokens[$Index.Value]
        $Index.Value += 1
        if ($value -eq '{') {
            $values[$key] = Read-SteamVdfBlock -Tokens $Tokens -Index $Index -Nested
        } elseif ($value.StartsWith('"')) {
            $values[$key] = $value.Substring(1, $value.Length - 2) -replace '\\(["\\])', '$1'
        } else {
            throw 'Invalid Steam VDF value.'
        }
    }
    if ($Nested) { throw 'Unclosed Steam VDF block.' }
    return $values
}

function Read-SteamVdf {
    param([string]$Path)

    $index = 0
    $tokens = @([regex]::Matches([IO.File]::ReadAllText($Path), '"(?:\\.|[^"\\])*"|//[^\r\n]*|[{}]') |
        Where-Object { !$_.Value.StartsWith('//') } | ForEach-Object { $_.Value })
    return Read-SteamVdfBlock -Tokens $tokens -Index ([ref]$index)
}

function Find-SteamGame {
    param([string[]]$SteamRoots)

    $libraries = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($root in $SteamRoots) {
        if (!$root -or !(Test-Path -LiteralPath $root -PathType Container)) { continue }
        [void]$libraries.Add($root)
        $foldersFile = Join-Path $root 'steamapps\libraryfolders.vdf'
        if (!(Test-Path -LiteralPath $foldersFile -PathType Leaf)) { continue }
        try {
            $folders = (Read-SteamVdf -Path $foldersFile)['libraryfolders']
            foreach ($key in $folders.Keys) {
                if ($key -notmatch '^\d+$') { continue }
                $entry = $folders[$key]
                $library = if ($entry -is [string]) { $entry } else { $entry['path'] }
                if ($library -and [IO.Path]::IsPathRooted($library)) { [void]$libraries.Add($library) }
            }
        } catch {
            if (!$DirectStart) { Write-Warning "Could not read the Steam library list." }
        }
    }

    $found = @()
    foreach ($library in $libraries) {
        if (!(Test-Path -LiteralPath $library -PathType Container)) { continue }
        $appsDirectory = Join-Path $library 'steamapps'
        $manifestPath = Join-Path $appsDirectory "appmanifest_$appId.acf"
        if (!(Test-Path -LiteralPath $manifestPath -PathType Leaf)) { continue }
        try {
            $app = (Read-SteamVdf -Path $manifestPath)['AppState']
            if ($app['appid'] -ne $appId) { continue }
            $found += $app['buildid']
            if ($app['buildid'] -ne $buildId) { continue }
            $installDir = [string]$app['installdir']
            if (!$installDir -or $installDir -in @('.', '..') -or
                $installDir.IndexOfAny([IO.Path]::GetInvalidFileNameChars()) -ge 0) { continue }
            $exe = Join-Path (Join-Path (Join-Path $appsDirectory 'common') $installDir) 'riseofnations.exe'
            if ((Test-Path -LiteralPath $exe -PathType Leaf) -and
                (Get-GameHash -Path $exe) -eq $gameHash) {
                return $exe
            }
        } catch {
            if (!$DirectStart) { Write-Warning "Could not verify a Steam installation." }
        }
    }

    $builds = @($found | Where-Object { $_ -match '^[0-9]+$' } | Sort-Object -Unique) -join ', '
    if (!$builds) { $builds = if ($german) { 'keine' } else { 'none' } }
    $message = if ($german) {
        "Keine kompatible Installation gefunden.`n`nRONModBase unterst$([char]0xfc)tzt Rise of Nations: Extended Edition vom Juni 2024 (Steam-Build $buildId).`nErkannte Steam-Builds: $builds."
    } else {
        "No compatible installation found.`n`nRONModBase supports Rise of Nations: Extended Edition from June 2024 (Steam build $buildId).`nDetected Steam builds: $builds."
    }
    if ($DirectStart -and !$CheckOnly) {
        Add-Type -AssemblyName System.Windows.Forms
        [void][Windows.Forms.MessageBox]::Show($message, 'RONModBase', 'OK', 'Warning')
        exit 11 # rf::Status::unsupported_build. Avoid a second, generic startup error.
    }
    throw $message
}

try {
    $workshopModes = 0
    $workshopArguments = @()
    $workshopManagement = $false
    if ($NoWorkshop) {
        $workshopModes += 1
        $workshopArguments += '--no-workshop'
    }
    if ($WorkshopStatus) {
        $workshopModes += 1
        $workshopManagement = $true
        $workshopArguments += '--workshop-status'
    }
    if ($PSBoundParameters.ContainsKey('WorkshopApprove')) {
        if ($WorkshopApprove -cnotmatch '^[1-9][0-9]{0,19}=[0-9a-f]{64}$') {
            throw 'Pass -WorkshopApprove ITEM=SHA256 using the item and digest from -WorkshopStatus.'
        }
        $workshopModes += 1
        $workshopManagement = $true
        $workshopArguments += @('--workshop-approve', $WorkshopApprove)
    }
    if ($PSBoundParameters.ContainsKey('WorkshopRevoke')) {
        if ($WorkshopRevoke -notmatch '^[1-9][0-9]{0,19}$') { throw 'Pass -WorkshopRevoke ITEM with a numeric Workshop ID.' }
        $workshopModes += 1
        $workshopManagement = $true
        $workshopArguments += @('--workshop-revoke', $WorkshopRevoke)
    }
    if ($workshopModes -gt 1 -or ($CheckOnly -and $workshopModes)) {
        throw 'Choose one Workshop mode and run it separately from -CheckOnly.'
    }

    $launcher = Join-Path $PSScriptRoot 'RONModBaseLauncher.exe'
    $dll = Join-Path $PSScriptRoot 'RONModBase.dll'
    if ($Profile -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*\.ini$') {
        throw 'Pass an INI filename from the RONModBase installation directory.'
    }
    $config = Join-Path $PSScriptRoot $Profile
    foreach ($path in @($launcher, $dll, $config)) {
        if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "Release file missing: $path. Extract the complete release into one folder." }
    }

    Test-PortableManifest -Path (Join-Path $PSScriptRoot 'manifest.json') -RequiredFiles @($launcher, $dll)

    $sessionId = (Get-Process -Id $PID).SessionId
    $steam = @(Get-Process -Name 'steam' -ErrorAction SilentlyContinue | Where-Object { $_.SessionId -eq $sessionId })
    if (!$CheckOnly -and !$WorkshopRevoke -and !$steam.Count) { throw 'Start Steam and sign in before starting RONModBase.' }

    if ($Game) {
        $exe = Get-Item -LiteralPath $Game
        if ($exe -isnot [IO.FileInfo] -or (Get-GameHash -Path $exe.FullName) -ne $gameHash) {
            throw "The selected game EXE does not match Steam build $buildId."
        }
        $gamePath = $exe.FullName
    } else {
        $roots = @(foreach ($process in $steam) { if ($process.Path) { Split-Path -Parent $process.Path } })
        $roots += (Get-ItemProperty -LiteralPath 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
        $roots += (Get-ItemProperty -LiteralPath 'HKLM:\Software\WOW6432Node\Valve\Steam' -ErrorAction SilentlyContinue).InstallPath
        $roots += (Get-ItemProperty -LiteralPath 'HKLM:\Software\Valve\Steam' -ErrorAction SilentlyContinue).InstallPath
        $programFilesX86 = [Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
        if ($programFilesX86) { $roots += Join-Path $programFilesX86 'Steam' }
        $gamePath = Find-SteamGame -SteamRoots $roots
    }

    Write-Host "Verified Rise of Nations Steam build $buildId at $gamePath"
    if ($CheckOnly) { exit 0 }

    if (!$workshopManagement -and (Get-Process -Name 'rise','riseofnations','patriots' -ErrorAction SilentlyContinue |
            Where-Object { $_.SessionId -eq $sessionId })) {
        throw 'Close Rise of Nations before starting RONModBase.'
    }

    if (!$workshopManagement -and !$PSBoundParameters.ContainsKey('Profile')) {
        $workshopArguments += '--manage-mods'
        [void][IO.Directory]::CreateDirectory((Join-Path $PSScriptRoot 'patch-mods'))
    }

    if ($PSBoundParameters.ContainsKey('ConnectLobby')) {
        if ($workshopManagement -or $ConnectLobby -cnotmatch '\A[1-9][0-9]{0,19}\z' -or
            ![uint64]::TryParse($ConnectLobby,[ref]$null)) { throw 'Invalid Steam lobby request.' }
        $workshopArguments += @('--', '+connect_lobby', $ConnectLobby)
    }

    $logDirectory = Join-Path $PSScriptRoot 'logs'
    [void][IO.Directory]::CreateDirectory($logDirectory)
    $logPath = Join-Path $logDirectory ("RONModBase-{0}.log" -f (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
    Write-Host "RONModBase log: $logPath"
    # Steam's App ID context is inherited by the launcher and game.
    $previousLanguage = $env:RONMODBASE_LANG
    $previousAppId = $env:SteamAppId
    $previousGameId = $env:SteamGameId
    try {
        if ($Language) { $env:RONMODBASE_LANG = $Language }
        $env:SteamAppId = $appId
        $env:SteamGameId = $appId
        & $launcher --game $gamePath --dll $dll --config $config --log $logPath @workshopArguments
        $code = $LASTEXITCODE
    } finally {
        if ($Language) { $env:RONMODBASE_LANG = $previousLanguage }
        $env:SteamAppId = $previousAppId
        $env:SteamGameId = $previousGameId
    }
    # The game uses 8008 for process shutdown, including a normal quit.
    if (!$workshopManagement -and $code -eq 8008) { exit 0 }
    exit $code
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
}
