param(
    [string]$Version = "2.0.0",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BuildDir = Join-Path $RepoRoot "build"
$DistDir  = Join-Path $RepoRoot "dist"
$StageDir = Join-Path $DistDir "RobRunAssistant-v$Version-win64"
$ZipPath  = Join-Path $DistDir "RobRunAssistant-v$Version-win64.zip"

if (-not $SkipBuild) {
    $vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    if (-not (Test-Path $vcvars)) {
        $vsInstall = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
        if ($vsInstall) {
            $vcvars = Join-Path $vsInstall "VC\Auxiliary\Build\vcvars64.bat"
        }
    }
    if (-not (Test-Path $vcvars)) {
        throw "Visual Studio 2022 vcvars64.bat not found."
    }

    $batPath = Join-Path $env:TEMP "robrun_package_build.bat"
    @"
@echo off
call "$vcvars" >nul
cmake -S "$RepoRoot" -B "$BuildDir" -G Ninja -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1
cmake --build "$BuildDir" --target RobRunAssistant --parallel
if errorlevel 1 exit /b 1
"@ | Set-Content -Path $batPath -Encoding ASCII

    cmd.exe /c "$batPath"
    if ($LASTEXITCODE -ne 0) {
        throw "Release build failed with exit code $LASTEXITCODE"
    }
}

$ExePath = Join-Path $BuildDir "RobRunAssistant.exe"
if (-not (Test-Path $ExePath)) {
    throw "RobRunAssistant.exe not found at $ExePath"
}

New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
if (Test-Path $StageDir) {
    Remove-Item -Recurse -Force $StageDir
}
if (Test-Path $ZipPath) {
    Remove-Item -Force $ZipPath
}

New-Item -ItemType Directory -Force -Path $StageDir | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $StageDir "assets") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $StageDir "data") | Out-Null

# Copy main portable binary & documentation
Copy-Item -Path $ExePath -Destination (Join-Path $StageDir "RobRunAssistant.exe")
Copy-Item -Path (Join-Path $RepoRoot "README.md") -Destination (Join-Path $StageDir "README.md")
Copy-Item -Path (Join-Path $RepoRoot "LICENSE") -Destination (Join-Path $StageDir "LICENSE")

# Copy assets/
Copy-Item -Path (Join-Path $RepoRoot "assets\*") -Destination (Join-Path $StageDir "assets") -Recurse -Force

# Copy clean seed data/ (excluding any local user companion DB or WAL/SHM files)
Copy-Item -Path (Join-Path $RepoRoot "data\*") -Destination (Join-Path $StageDir "data") -Recurse -Force
Get-ChildItem -Path (Join-Path $StageDir "data") -Recurse -File | Where-Object {
    $_.Name -eq "robrun_companion.db" -or $_.Extension -in @(".db-wal", ".db-shm", ".sqlite-wal", ".sqlite-shm")
} | Remove-Item -Force -ErrorAction SilentlyContinue

# Ensure zero .pdb or test binaries exist in staged package
Get-ChildItem -Path $StageDir -Recurse -File | Where-Object {
    $_.Extension -eq ".pdb" -or $_.Name -like "test_*.exe"
} | Remove-Item -Force -ErrorAction SilentlyContinue

# Create clean portable zip
Compress-Archive -Path (Join-Path $StageDir "*") -DestinationPath $ZipPath -CompressionLevel Optimal -Force

# Clean up staging directory so dist/ stays tidy with the final archive
Remove-Item -Recurse -Force $StageDir

if (-not (Test-Path $ZipPath)) {
    throw "Failed to create archive at $ZipPath"
}

$zipSizeKB = [math]::Round((Get-Item $ZipPath).Length / 1KB, 1)
Write-Host "[OK] Created portable release archive: $ZipPath ($zipSizeKB KB)"
