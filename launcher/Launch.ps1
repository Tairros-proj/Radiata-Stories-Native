[CmdletBinding()]
param(
    [switch]$CheckOnly,
    [switch]$Hidden,
    [switch]$Mute,
    [string]$Disc,
    [ValidateSet('Remastered', 'Custom', 'Original', 'Remaster')][string]$Profile,
    [ValidateRange(0, 900)][int]$RunSeconds = 0
)
$ErrorActionPreference = 'Stop'
$packageRoot = [IO.Path]::GetFullPath($PSScriptRoot).TrimEnd('\')
# First play is a separate, low-priority worker. Ordinary launches never
# need the extractor, disc or install log once all assets are verified.
function Read-FirstPlay([string]$Folder) {
    $path = [IO.Path]::Combine($Folder, 'status.txt')
    if (![IO.File]::Exists($path)) { return '' }
    try {
        $stream = [IO.File]::Open($path, 'Open', 'Read', [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete)
        try {
            if ($stream.Length -gt 512) { throw 'Invalid setup status' }
            $reader = New-Object IO.StreamReader($stream)
            $reader.ReadToEnd().Trim()
        } finally { $stream.Dispose() }
    } catch [IO.IOException] { return '' }
}

function Test-AssetReceipt([string]$Catalog) {
    $file = [IO.FileInfo]::new((Join-Path $packageRoot '.radiata.assets'))
    if (!$file.Exists) { return $false }
    if (($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -or $file.Length -gt 64MB) {
        throw 'Unsafe installation receipt. Move .radiata.assets aside and retry.'
    }
    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        $identity = [BitConverter]::ToString($hash.ComputeHash([Text.Encoding]::UTF8.GetBytes($Catalog))).Replace('-','').ToLowerInvariant()
        return [IO.File]::ReadAllText($file.FullName) -ceq ("Radiata assets v1 " + $identity + "`n" + $Catalog)
    } finally { $hash.Dispose() }
}

function Show-SetupProgress([string]$Caption, [string]$Detail) {
    Add-Type -AssemblyName PresentationFramework
    Add-Type -AssemblyName System.Windows.Forms
    [xml]$layout = @'
<Window xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" Title="Radiata Stories" Width="520" Height="232" ResizeMode="NoResize" WindowStartupLocation="CenterScreen" Background="#332634" FontFamily="Georgia">
  <Border Margin="8" BorderBrush="#CCA565" BorderThickness="1" Padding="3">
    <Border BorderBrush="#82624B" BorderThickness="1" Background="#40303B" Padding="22,12">
      <StackPanel VerticalAlignment="Center">
        <TextBlock HorizontalAlignment="Center" FontSize="28" Foreground="#FFE7AC">Radiata Stories</TextBlock>
        <TextBlock Name="Caption" HorizontalAlignment="Center" FontSize="15" Margin="0,18,0,10" Foreground="#FFFAE2" />
        <ProgressBar Height="5" IsIndeterminate="True" Background="#241A23" Foreground="#DFB972" BorderThickness="0" />
        <TextBlock Name="Detail" HorizontalAlignment="Center" FontSize="13" Margin="0,14,0,0" Foreground="#F2DAB5" />
      </StackPanel>
    </Border>
  </Border>
</Window>
'@
    $window = [Windows.Markup.XamlReader]::Load((New-Object Xml.XmlNodeReader $layout))
    $window.FindName('Caption').Text = $Caption
    $window.FindName('Detail').Text = $Detail
    $window.Show()
    return $window
}

function Start-FirstPlay {
    $tool = Join-Path $packageRoot 'Extract Native Assets.exe'
    if (!(Test-Path -LiteralPath $tool -PathType Leaf)) {
        throw 'Missing startup data. Restore the complete application ZIP, including Extract Native Assets.exe.'
    }
    $state = Join-Path $packageRoot '.radiata-play'
    $worker = $null
    if (Test-Path -LiteralPath $state) {
        if ((Get-Item -LiteralPath $state -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Invalid setup folder.' }
        # A player may quit and reopen during the same install. Rejoin
        # only a matching live worker, never trust a stale status file.
        foreach ($dir in Get-ChildItem -LiteralPath $state -Directory -Force) {
            if ($dir.Name -cnotmatch '^[0-9a-f]{32}$' -or ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint)) { continue }
            $owner = Join-Path $dir.FullName 'worker.txt'
            if (![IO.File]::Exists($owner)) { continue }
            $info = [IO.File]::ReadAllText($owner)
            if ($info -notmatch '^(\d+) ([a-f0-9]{64})$') { continue }
            $candidate = Get-Process -Id ([int]$Matches[1]) -ErrorAction SilentlyContinue
            if (!$candidate -or $candidate.Path -ine $tool -or
                (Get-FileHash -LiteralPath (Join-Path $packageRoot 'package.json')).Hash -ine $Matches[2]) { continue }
            $token = $dir.Name
            $folder = $dir.FullName
            $worker = $candidate
            break
        }
    }
    if (!$worker) {
        $image = $Disc
        if (!$image) {
            if ($Hidden) { throw 'Missing startup data. Supply -Disc or run Extract Native Assets.cmd first.' }
            Add-Type -AssemblyName PresentationFramework
            $choose = New-Object Microsoft.Win32.OpenFileDialog
            $choose.Title = 'Radiata Stories  |  Choose your US disc to install or update missing game data'
            $choose.Filter = 'Disc image (*.chd;*.iso)|*.chd;*.iso'
            $choose.CheckFileExists = $true
            if (!$choose.ShowDialog()) { return }
            $image = $choose.FileName
        }
        $image = (Get-Item -LiteralPath $image -ErrorAction Stop).FullName
        if ([IO.Path]::GetExtension($image) -notin @('.chd','.iso')) { throw 'Select a US CHD or ISO file.' }
        $token = [guid]::NewGuid().ToString('N')
        $folder = Join-Path $state $token
        $params = '--progressive ' + $token + ' "' + $image + '"'
        $worker = Start-Process -FilePath $tool -WorkingDirectory $packageRoot -WindowStyle Hidden -ArgumentList $params -PassThru
        try { $worker.PriorityClass = 'BelowNormal' } catch {}
    }
    $splash = $null
    if (!$Hidden) {
        $splash = Show-SetupProgress 'Preparing the opening...' 'Keep the disc image available while setup finishes in the background.'
    }
    try {
        $watch = [Diagnostics.Stopwatch]::StartNew()
        while ($true) {
            if ($splash) {
                [Windows.Forms.Application]::DoEvents()
                if (!$splash.IsVisible) { return }
            }
            $status = Read-FirstPlay $folder
            if ($status -match '^failed ' -or ($worker.HasExited -and $worker.ExitCode -ne 0)) {
                throw 'Disc setup stopped. Check the latest file in Extraction Logs, then relaunch to resume.'
            }
            if ($status -match '^complete ' -or $status -match '^running .*\bboot\b') {
                Write-Host ('Opening ready: {0:N1}s' -f $watch.Elapsed.TotalSeconds)
                return [pscustomobject]@{Worker=$worker; Token=$token; Folder=$folder}
            }
            if ($worker.HasExited -and (Read-FirstPlay $folder) -notmatch '^complete ') { throw 'Setup ended before the opening was ready. See Extraction Logs.' }
            if ($watch.Elapsed.TotalMinutes -gt 10) { throw 'Setup has not prepared the opening yet. Check Extraction Logs.' }
            Start-Sleep -Milliseconds 80
        }
    } finally { if ($splash) { $splash.Close() } }
}
$setup = $null
try {
    $manifest = [IO.File]::ReadAllText([IO.Path]::Combine($packageRoot, 'package.json')) | ConvertFrom-Json
    if ($manifest.format -ne 'radiata-native-frontend-v2') { throw 'Wrong native package format.' }
    $seen = @{}
    # Full media validation belongs to installation, updates and -CheckOnly.
    # Always verify the program, shipped dependencies and boot assets. Do
    # not open every individual animation, voice and texture before play.
    $original = $packageRoot + '\data\Original\'
    $boot = @{}
    foreach ($name in @('Scenes\Intro\intro.rscene','Scripts\Title\title.rscript',
            'Config\textures.txt','Config\startup-card.txt','Config\title-menu.txt',
            'Config\media.txt','Config\menu-font.txt','Config\newgame-menu.txt',
            'Config\newgame-textures.txt','Config\newgame-flow.txt','Config\story-routes.txt')) {
        $boot[$original + $name] = $true
    }
    $needsSetup = [IO.File]::Exists((Join-Path $packageRoot '.radiata-play\unfinished'))
    $catalog = [Text.StringBuilder]::new()
    $changedBoot = $null
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        foreach ($entry in $manifest.files) {
            $relative = $entry.path.Replace('/', '\')
            $path = [IO.Path]::GetFullPath([IO.Path]::Combine($packageRoot, $relative))
            if ($path -ine ($packageRoot + '\' + $relative) -or $relative.Contains(':') -or $seen.ContainsKey($path)) {
                throw "Invalid package path: $relative"
            }
            $seen[$path] = $true
            if (-not $CheckOnly -and $path.StartsWith($original, [StringComparison]::OrdinalIgnoreCase)) {
                $key = $entry.path.Substring('data/Original/'.Length)
                [void]$catalog.Append($entry.sha256).Append(' ').Append([long]$entry.bytes).Append(' ').Append($key).Append("`n")
                if (-not $boot.ContainsKey($path)) { continue }
            }
            $file = [IO.FileInfo]::new($path)
            if (-not $file.Exists -and $boot.ContainsKey($path)) {
                if ($CheckOnly) { throw "Missing startup data: $relative. Run Extract Native Assets.cmd with your CHD or ISO." }
                $needsSetup = $true
                continue
            }
            if (-not $file.Exists -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Package file changed or missing: $relative"
            }
            $stream = $file.OpenRead()
            try { $digest = [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','') }
            finally { $stream.Dispose() }
            if ($file.Length -ne $entry.bytes -or $digest -ne $entry.sha256) {
                if (!$CheckOnly -and $boot.ContainsKey($path)) {
                    $changedBoot = $relative
                    continue
                }
                throw "Package file changed or missing: $relative"
            }
        }
    } finally { $sha.Dispose() }
    if ($CheckOnly) {
        [pscustomobject]@{ Format = $manifest.format; Files = $manifest.files.Count; Root = $packageRoot;
            ISO = $false; GuestExecution = $false; Renderer = 'native Direct3D 11'; Audio = 'native WAV/CSI' } | ConvertTo-Json
        exit 0
    }
    # A copied update replaces package.json but not the receipt written by
    # the last completed install. Check the entire Original set once, before
    # launching, even if the title still works. Never prompt for a code-only
    # change. An interrupted installation must rejoin its live worker first.
    if (!$needsSetup -and $catalog.Length -and ($changedBoot -or !(Test-AssetReceipt $catalog.ToString()))) {
        $extractor = Join-Path $packageRoot 'Extract Native Assets.exe'
        if (![IO.File]::Exists($extractor)) {
            if ($changedBoot) { throw "Package file changed or missing: $changedBoot" }
            throw 'Missing startup data or installer. Restore the complete update ZIP, including Extract Native Assets.exe.'
        }
        $splash = $null
        $check = [Diagnostics.Process]::new()
        $check.StartInfo.FileName = $extractor
        $check.StartInfo.WorkingDirectory = $packageRoot
        $check.StartInfo.Arguments = '--assess'
        $check.StartInfo.UseShellExecute = $false
        $check.StartInfo.CreateNoWindow = $true
        $check.StartInfo.RedirectStandardOutput = $true
        $check.StartInfo.RedirectStandardError = $true
        try {
            if (!$Hidden) {
                $splash = Show-SetupProgress 'Checking installed game data...' 'Only new or outdated files will need your disc.'
            }
            [void]$check.Start()
            $outText = $check.StandardOutput.ReadToEndAsync()
            $errText = $check.StandardError.ReadToEndAsync()
            while (!$check.WaitForExit(80)) {
                if ($splash) {
                    [Windows.Forms.Application]::DoEvents()
                    if (!$splash.IsVisible) { return }
                }
            }
            $assessment = $outText.Result + $errText.Result
            $result = $check.ExitCode
        } finally {
            if ($splash) { $splash.Close() }
            $check.Dispose()
        }
        if ($result -eq 10) {
            $needsSetup = $true
        } elseif ($result -ne 0 -or !(Test-AssetReceipt $catalog.ToString())) {
            throw ("Cannot verify installed game data. Restore the current installer or check these files:`n" + ($assessment -join "`n"))
        }
    }
    if ($needsSetup) {
        $setup = Start-FirstPlay
        if (!$setup) { exit 0 }
    }
    $logs = Join-Path $packageRoot 'logs'
    $null = New-Item -ItemType Directory -Path $logs -Force
    $runLog = Join-Path $logs ((Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '-' + [guid]::NewGuid().ToString('N') + '.log')
    $arguments = '--root "' + $packageRoot + '" --log "' + $runLog + '"'
    if ($setup) { $arguments += ' --progressive ' + $setup.Token }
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
