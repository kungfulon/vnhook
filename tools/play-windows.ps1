<#
Starts a game with vnhook (or attaches to it), opens the vnlearn study page in
the browser, then runs the translator in this window. Closing the game stops
the translator and vnlearn; Ctrl-C stops them and leaves the game running.

  tools\play-windows.cmd                     Re:LieF, started through Steam if it isn't running
  tools\play-windows.cmd -Game anemoi        anemoi (start it first, or pass -Exe PATH)
  tools\play-windows.cmd -Game aokana        Aokana through Steam: its official English in the
                                             overlay, so no translator
  tools\play-windows.cmd -Game senren        Senren*Banka through Steam: the game shows its own
                                             English, so no translator and no overlay
  tools\play-windows.cmd -Game riddlejoker   Riddle Joker through Steam, the same way
  tools\play-windows.cmd -Game oppai         OPPAI Academy through Steam, the same way
  tools\play-windows.cmd -Game sprb          Summer Pockets REFLECTION BLUE through Steam: like
                                             Aokana, from the 64-bit build (build64)
  tools\play-windows.cmd -Game koikake -Exe D:\Games\koikake\koikake.exe
                                             Koi x Shin Ai Kanojo (not on Steam: pass -Exe, or
                                             start it first)
  tools\play-windows.cmd -Game spss          Summer Pockets Sunnyside Stories (not on Steam: start
                                             it first, or pass -Exe)
  tools\play-windows.cmd -Exe D:\Games\x\SiglusEngine.exe -Game anemoi
  tools\play-windows.cmd -Model gpt-5.4-mini -Config D:\vnhook-openai.ini
  tools\play-windows.cmd -NoTranslator       game, hook and vnlearn only
  tools\play-windows.cmd -NoLearn            no vnlearn

The translator uses vnhook-translate.ini next to it (LM Studio by default)
with the game's profile from profiles\. Logs and transcripts go to
%LOCALAPPDATA%\vnhook\logs; the hook writes vnhook.log next to vnhook.dll.
#>
param(
    [ValidateSet('relief', 'anemoi', 'aokana', 'senren', 'riddlejoker', 'oppai', 'sprb', 'spss', 'koikake')] [string] $Game = 'relief',
    [string] $Exe,           # launch this program through the injector (not for Steam games)
    [string] $Model,         # translator --model
    [string] $Config,        # translator --config (another vnhook-translate.ini)
    [switch] $NoTranslator,
    [switch] $NoLearn,
    [string] $Bin,           # build output (default: build\bin\Release, build64\bin\Release for 64-bit games)
    [int] $LearnPort = 8765
)

$games = @{
    relief = @{ Process = 'ReLieF'; SteamApp = 1518770; Profile = 'relief.ini' }
    anemoi = @{ Process = 'SiglusEngine'; SteamApp = 0; Profile = 'anemoi.ini' }
    spss = @{ Process = 'SiglusEngine'; SteamApp = 0; Profile = 'spss.ini' }
    koikake = @{ Process = 'koikake'; SteamApp = 0; Profile = 'koikake.ini' }
    # These ship the Japanese script with an official English translation.
    aokana = @{ Process = 'Aokana'; SteamApp = 1044620; Profile = $null }
    senren = @{ Process = 'SenrenBanka'; SteamApp = 1144400; Profile = $null }
    riddlejoker = @{ Process = 'RiddleJoker'; SteamApp = 1277930; Profile = $null }
    oppai = @{ Process = 'hmaho'; SteamApp = 1590600; Profile = $null }
    sprb = @{ Process = 'SummerPocketsRB'; SteamApp = 3418570; Profile = $null; Bits = 64 }
}
$preset = $games[$Game]
$repo = Split-Path -Parent $PSScriptRoot
if (-not $Bin) { $Bin = Join-Path $repo $(if ($preset.Bits -eq 64) { 'build64\bin\Release' } else { 'build\bin\Release' }) }
$inject = Join-Path $Bin 'vnhook-inject.exe'
$translate = Join-Path $Bin 'vnhook-translate.exe'
$learnDir = Join-Path $repo 'learn'
$logDir = Join-Path $env:LOCALAPPDATA 'vnhook\logs'

function Say([string] $msg) { Write-Host "play: $msg" }
function Die([string] $msg) { Write-Host "play: $msg" -ForegroundColor Red; exit 1 }
function Quote([string] $s) { '"' + $s + '"' }

if (-not $preset.Profile -and -not $NoTranslator) {
    Say 'this game ships an official translation: no translator needed'
    $NoTranslator = $true
}

# Runs a program, appending its output to $log; true if it exits with 0.
function Invoke-Logged([string] $log, [string] $file, [string[]] $arguments) {
    & $file @arguments 2>&1 | ForEach-Object { "$_" } | Add-Content -LiteralPath $log -Encoding UTF8
    return $LASTEXITCODE -eq 0
}

function Test-Port([int] $port) {
    $client = New-Object Net.Sockets.TcpClient
    try { return $client.ConnectAsync('127.0.0.1', $port).Wait(300) } catch { return $false } finally { $client.Dispose() }
}

if (-not (Test-Path $inject) -or -not (Test-Path (Join-Path $Bin 'vnhook.dll'))) {
    if ($preset.Bits -eq 64) { Die "hook not built in $Bin (cmake -S . -B build64 -A x64; cmake --build build64 --config Release)" }
    Die "hook not built in $Bin"
}
if (-not $NoTranslator -and -not (Test-Path $translate)) { Die "translator not built in $Bin" }
New-Item -ItemType Directory -Force -Path $logDir | Out-Null

# --- the game and the hook ---------------------------------------------------
$processName = if ($Exe) { [IO.Path]::GetFileNameWithoutExtension($Exe) } else { $preset.Process }
function Get-Game { Get-Process -Name $processName -ErrorAction SilentlyContinue | Select-Object -First 1 }

$gameProc = Get-Game
if ($gameProc) {
    Say "the game is already running (pid $($gameProc.Id))"
    & $inject --pid $gameProc.Id
    if ($LASTEXITCODE -ne 0) { Die 'injection failed' }
} elseif ($Exe) {
    if (-not (Test-Path $Exe)) { Die "not found: $Exe" }
    Say "starting $Exe"
    & $inject --launch $Exe
    if ($LASTEXITCODE -ne 0) { Die 'launch or injection failed' }
    $gameProc = Get-Game
} elseif ($preset.SteamApp) {
    Say 'starting the game through Steam'
    Start-Process "steam://rungameid/$($preset.SteamApp)"
    # Inject once the game shows its window: Steam's DRM has unpacked it by then.
    for ($i = 0; $i -lt 240; $i++) {
        Start-Sleep -Milliseconds 500
        $gameProc = Get-Game
        if ($gameProc -and $gameProc.MainWindowHandle -ne 0) { break }
    }
    if (-not $gameProc -or $gameProc.MainWindowHandle -eq 0) { Die 'the game did not start within 2 minutes' }
    & $inject --pid $gameProc.Id
    if ($LASTEXITCODE -ne 0) { Die 'injection failed' }
} else {
    Die "$processName.exe is not running: start the game first, or pass -Exe PATH"
}
if (-not $gameProc) { Die "$processName.exe exited right after starting" }

# --- vnlearn -----------------------------------------------------------------
$learn = $null
if (-not $NoLearn) {
    $py = Join-Path $learnDir '.venv\Scripts\python.exe'
    $env:PYTHONUTF8 = '1'
    if (-not (Test-Path $py) -or -not (Test-Path (Join-Path $learnDir 'data\jmdict.db'))) {
        Say 'setting up vnlearn (first run: packages and ~13 MB of dictionaries)'
        $log = Join-Path $logDir 'vnlearn-setup.log'
        Push-Location $learnDir
        $ok = $true
        if (Get-Command uv -ErrorAction SilentlyContinue) {
            if (-not (Test-Path $py)) { $ok = Invoke-Logged $log 'uv' @('venv', '-q', '.venv') }
            if ($ok) { $ok = Invoke-Logged $log 'uv' @('pip', 'install', '-q', '--python', $py, '-r', 'requirements.txt') }
        } else {
            if (-not (Test-Path $py)) { $ok = Invoke-Logged $log 'python' @('-m', 'venv', '.venv') }
            if ($ok) { $ok = Invoke-Logged $log $py @('-m', 'pip', 'install', '-q', '-r', 'requirements.txt') }
        }
        if ($ok) { $ok = Invoke-Logged $log $py @('-m', 'vnlearn', 'setup') }
        Pop-Location
        if (-not $ok) { Die "vnlearn setup failed; see $log" }
    }
    if (Test-Port $LearnPort) {
        Say "vnlearn is already running at http://127.0.0.1:$LearnPort"
    } else {
        $learn = Start-Process -FilePath $py -ArgumentList '-m', 'vnlearn', '--port', $LearnPort, '--open' `
            -WorkingDirectory $learnDir -WindowStyle Hidden -PassThru `
            -RedirectStandardOutput (Join-Path $logDir 'vnlearn.log') `
            -RedirectStandardError (Join-Path $logDir 'vnlearn-errors.log')
        for ($i = 0; $i -lt 20 -and -not $learn.HasExited -and -not (Test-Port $LearnPort); $i++) {
            Start-Sleep -Milliseconds 500
        }
        if (Test-Port $LearnPort) {
            Say "vnlearn at http://127.0.0.1:$LearnPort"
        } else {
            Say "vnlearn did not start; see $logDir\vnlearn-errors.log"
        }
    }
}

# --- the translator, until the game closes -------------------------------------
$translator = $null
try {
    if (-not $NoTranslator) {
        $transcript = Join-Path $logDir ("transcript-{0:yyyyMMdd-HHmmss}.txt" -f (Get-Date))
        $arguments = @('--profile', (Quote (Join-Path $repo "profiles\$($preset.Profile)")), '--out', (Quote $transcript))
        if ($Model) { $arguments += '--model', (Quote $Model) }
        if ($Config) { $arguments += '--config', (Quote $Config) }
        Say 'translator starting (Ctrl-C stops it and vnlearn; closing the game stops both too)'
        $translator = Start-Process -FilePath $translate -ArgumentList $arguments -NoNewWindow -PassThru
    } elseif ($learn) {
        Say 'vnlearn runs until the game closes (Ctrl-C stops it now)'
    } else {
        exit 0
    }
    while ($true) {
        if ($translator -and $translator.HasExited) {
            Say 'translator stopped'
            break
        }
        if (-not (Get-Process -Id $gameProc.Id -ErrorAction SilentlyContinue)) {
            Say 'the game closed'
            break
        }
        Start-Sleep -Seconds 1
    }
} finally {
    if ($translator -and -not $translator.HasExited) { Stop-Process -Id $translator.Id -Force }
    if ($learn -and -not $learn.HasExited) { Stop-Process -Id $learn.Id -Force }
}
