[CmdletBinding()]
param(
    [switch]$CheckOnly,
    [switch]$Hidden,
    [switch]$Mute,
    [ValidateSet('Remastered', 'Custom', 'Original', 'Remaster')][string]$Profile,
    [ValidateRange(0, 900)][int]$RunSeconds = 0
)
$ErrorActionPreference = 'Stop'
function Get-FileDigest([string]$FileName) {
    $algorithm = [System.Security.Cryptography.SHA256]::Create()
    try {
        $stream = [System.IO.File]::OpenRead($FileName)
        try { return [System.BitConverter]::ToString($algorithm.ComputeHash($stream)).Replace('-', '') }
        finally { $stream.Dispose() }
    } finally { $algorithm.Dispose() }
}
$packageRoot = [IO.Path]::GetFullPath($PSScriptRoot).TrimEnd('\')
try {
    $manifest = Get-Content -LiteralPath (Join-Path $packageRoot 'package.json') -Raw | ConvertFrom-Json
    if ($manifest.format -ne 'radiata-native-frontend-v2') { throw 'Wrong native package format.' }
    $seen = @{}
    foreach ($entry in $manifest.files) {
        $relative = $entry.path.Replace('/', '\')
        $path = [IO.Path]::GetFullPath((Join-Path $packageRoot $relative))
        if (-not $path.StartsWith($packageRoot + '\', [StringComparison]::OrdinalIgnoreCase) -or $seen.ContainsKey($path)) {
            throw "Invalid package path: $relative"
        }
        $seen[$path] = $true
        $file = Get-Item -LiteralPath $path
        if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -or $file.Length -ne $entry.bytes -or
            (Get-FileDigest $path) -ne $entry.sha256) {
            throw "Package file changed or missing: $relative"
        }
    }
    if ($CheckOnly) {
        [pscustomobject]@{ Format = $manifest.format; Files = $manifest.files.Count; Root = $packageRoot;
            ISO = $false; GuestExecution = $false; Renderer = 'native Direct3D 11'; Audio = 'native WAV/CSI' } | ConvertTo-Json
        exit 0
    }
    $logs = Join-Path $packageRoot 'logs'
    $null = New-Item -ItemType Directory -Path $logs -Force
    $runLog = Join-Path $logs ((Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '-' + [guid]::NewGuid().ToString('N') + '.log')
    $arguments = '--root "' + $packageRoot + '" --log "' + $runLog + '"'
    if ($Profile) { $arguments += ' --profile ' + $Profile }
    if ($Hidden) { $arguments += ' --hidden' }
    if ($Mute) { $arguments += ' --mute' }
    if ($RunSeconds) { $arguments += ' --seconds ' + $RunSeconds }
    # Hide only the PowerShell helper on normal launches. STARTF_USESHOWWINDOW
    # overrides the game's first ShowWindow call if the child is also Hidden.
    $gameWindowStyle = if ($Hidden) { 'Hidden' } else { 'Normal' }
    $game = Start-Process -FilePath (Join-Path $packageRoot 'bin/RadiataStories.exe') -ArgumentList $arguments -WorkingDirectory $packageRoot -WindowStyle $gameWindowStyle -PassThru
    if ($RunSeconds) {
        if (-not $game.WaitForExit(($RunSeconds + 60) * 1000)) {
            # Only this launch's child is eligible for bounded-test cleanup.
            Stop-Process -Id $game.Id -ErrorAction SilentlyContinue
            throw "Bounded native test did not exit. See $runLog"
        }
    } else { $game.WaitForExit() }
    if ($game.ExitCode -ne 0) { throw "Native game exited with code $($game.ExitCode). See $runLog" }
} catch {
    if (-not $Hidden -and -not $CheckOnly) {
        Add-Type -AssemblyName PresentationFramework
        [System.Windows.MessageBox]::Show($_.Exception.Message, 'Radiata Stories') | Out-Null
    }
    Write-Error $_
    exit 1
}
