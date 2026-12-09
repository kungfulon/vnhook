<#
.SYNOPSIS
Builds vnhook for Windows and assembles the folder (and .zip) to hand out.

.DESCRIPTION
Builds the 32-bit tree (the hook for SiglusEngine, KiriKiri, Unity and PAL
games) and the 64-bit tree (the hook for LUCA System games, the launcher and
the translator), then installs both into one folder:

    vnhook-<version>-windows\
        vnhook-launcher.exe  vnhook-translate.exe  vnhook-client.exe
        vnhook-translate.ini  README.txt  LICENSE
        x86\   vnhook.dll  vnhook-inject.exe  vnhook.ini
        x64\   vnhook.dll  vnhook-inject.exe  vnhook.ini
        profiles\  learn\  licenses\

Configures a build tree that doesn't exist yet. Needs CMake and Visual Studio
(the C++ workload); the CMake that comes with Visual Studio is found too.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File tools\package-windows.ps1
#>
param(
    # The folder to make; default: dist\vnhook-<version>-windows.
    [string]$Out = "",
    # The 32-bit and 64-bit build trees.
    [string]$Build32 = "build",
    [string]$Build64 = "build64",
    [string]$Config = "Release",
    # Only the folder, no .zip.
    [switch]$NoZip
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot

function Find-CMake {
    $onPath = Get-Command cmake -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $found = & $vswhere -latest -products * -find "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" |
            Select-Object -First 1
        if ($found) { return $found }
    }
    throw "CMake wasn't found: install it, or Visual Studio with the C++ workload"
}

function Invoke-CMake {
    & $script:cmake @args
    if ($LASTEXITCODE -ne 0) { throw "cmake $($args -join ' ') failed ($LASTEXITCODE)" }
}

$cmake = Find-CMake
$version = (Select-String -Path (Join-Path $repo "CMakeLists.txt") -Pattern 'project\(vnhook VERSION ([0-9.]+)').Matches[0].Groups[1].Value
$name = "vnhook-$version-windows"
if (-not $Out) { $Out = Join-Path $repo "dist\$name" }
$Out = [System.IO.Path]::GetFullPath($Out)

$trees = @(
    @{ Dir = [System.IO.Path]::GetFullPath((Join-Path $repo $Build32)); Arch = "Win32" },
    @{ Dir = [System.IO.Path]::GetFullPath((Join-Path $repo $Build64)); Arch = "x64" }
)
foreach ($t in $trees) {
    if (-not (Test-Path (Join-Path $t.Dir "CMakeCache.txt"))) {
        Write-Host "== configuring $($t.Dir) ($($t.Arch))"
        Invoke-CMake -S $repo -B $t.Dir -A $t.Arch
    }
    Write-Host "== building $($t.Dir)"
    Invoke-CMake --build $t.Dir --config $Config --parallel
}

# Start from an empty folder; refuse to empty one that isn't an earlier package.
if (Test-Path $Out) {
    $isPackage = Test-Path (Join-Path $Out "vnhook-launcher.exe")
    $isEmpty = -not (Get-ChildItem -Force $Out | Select-Object -First 1)
    if (-not ($isPackage -or $isEmpty)) { throw "$Out exists and isn't a vnhook package: choose another -Out" }
    Remove-Item -Recurse -Force $Out
}

Write-Host "== installing into $Out"
# The 64-bit tree: everything, with its hook in x64\. Then the 32-bit hook into x86\.
Invoke-CMake --install $trees[1].Dir --config $Config --prefix $Out
Invoke-CMake --install $trees[0].Dir --config $Config --prefix $Out --component hook

foreach ($f in "vnhook-launcher.exe", "vnhook-translate.exe", "x86\vnhook.dll", "x86\vnhook-inject.exe",
               "x64\vnhook.dll", "x64\vnhook-inject.exe", "learn\requirements.txt") {
    if (-not (Test-Path (Join-Path $Out $f))) { throw "the package lacks $f" }
}

if (-not $NoZip) {
    # Not Compress-Archive: Windows PowerShell's writes "\" between folder
    # names, which the zip format doesn't allow, and unzip on Linux and macOS
    # then makes files named "vnhook-...\x86\vnhook.dll".
    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $zip = "$Out.zip"
    if (Test-Path $zip) { Remove-Item -Force $zip }
    $top = Split-Path -Leaf $Out
    $archive = [System.IO.Compression.ZipFile]::Open($zip, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($file in Get-ChildItem -Path $Out -Recurse -File | Sort-Object FullName) {
            $entry = "$top/" + $file.FullName.Substring($Out.Length + 1).Replace("\", "/")
            [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $archive, $file.FullName, $entry, [System.IO.Compression.CompressionLevel]::Optimal)
        }
    } finally {
        $archive.Dispose()
    }
    Write-Host "== $zip"
}
Write-Host "== done: $Out"
