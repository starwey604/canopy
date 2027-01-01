param(
    [Parameter(Mandatory = $true)][string]$BuildDir,
    [Parameter(Mandatory = $true)][string]$SourceDir,
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][string]$OutputDir,
    [string]$VcpkgInstalledDir = "",
    [string]$Triplet = "x64-windows-canopy",
    [switch]$SkipInstaller
)

$ErrorActionPreference = 'Stop'

$BuildDir = (Resolve-Path $BuildDir).Path
$SourceDir = (Resolve-Path $SourceDir).Path
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$OutputDir = (Resolve-Path $OutputDir).Path

if (-not $VcpkgInstalledDir) {
    $candidates = @(
        (Join-Path $BuildDir "vcpkg_installed\$Triplet"),
        (Join-Path $SourceDir "vcpkg_installed\$Triplet")
    )
    if ($env:VCPKG_ROOT) {
        $candidates += (Join-Path $env:VCPKG_ROOT "installed\$Triplet")
    }
    foreach ($c in $candidates) {
        if (Test-Path $c) {
            $VcpkgInstalledDir = (Resolve-Path $c).Path
            break
        }
    }
}
if (-not $VcpkgInstalledDir -or -not (Test-Path $VcpkgInstalledDir)) {
    throw "Could not locate vcpkg installed directory for triplet '$Triplet'."
}

$exeDir = $BuildDir
if (Test-Path (Join-Path $BuildDir "Release\Canopy.exe")) {
    $exeDir = Join-Path $BuildDir "Release"
}
$exePath = Join-Path $exeDir "Canopy.exe"
if (-not (Test-Path $exePath)) {
    throw "Canopy.exe not found in '$exeDir'."
}

$stageDir = Join-Path $BuildDir "package-stage"
if (Test-Path $stageDir) {
    Remove-Item -Recurse -Force $stageDir
}
New-Item -ItemType Directory -Force -Path $stageDir | Out-Null

# 1. Copy executable and runtime DLLs from build output
Copy-Item $exePath $stageDir
Get-ChildItem $exeDir -Filter "*.dll" | ForEach-Object { Copy-Item $_.FullName $stageDir }
foreach ($wispCandidate in @(
    (Join-Path $BuildDir "wispcan_sdk\wispcan.dll"),
    (Join-Path $BuildDir "wispcan_sdk\Release\wispcan.dll")
)) {
    if (Test-Path $wispCandidate) {
        Copy-Item $wispCandidate $stageDir -Force
        break
    }
}

# Ensure ANGLE DLLs are present even if not yet copied
foreach ($angleDll in @("libEGL.dll", "libGLESv2.dll")) {
    $src = Join-Path $VcpkgInstalledDir "bin\$angleDll"
    if ((Test-Path $src) -and -not (Test-Path (Join-Path $stageDir $angleDll))) {
        Copy-Item $src $stageDir
    }
}

# 2. Bundle MSVC C++ runtime DLLs so clean Windows machines can launch Canopy directly
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (Test-Path $vswhere) {
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($vsPath) {
        $crtDir = Get-ChildItem "$vsPath\VC\Redist\MSVC" -Recurse -Filter "vcruntime140.dll" -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -match '\\x64\\Microsoft\.VC\d+\.CRT\\' -and $_.FullName -notmatch '\\onecore\\' } |
            Select-Object -First 1 -ExpandProperty DirectoryName
        if ($crtDir) {
            Get-ChildItem $crtDir -Filter "*.dll" | ForEach-Object {
                Copy-Item $_.FullName $stageDir -Force
            }
        }
    }
}

# 3. Bundle GTK4 / GLib runtime schemas and gdk-pixbuf cache
$schemasSrc = Join-Path $VcpkgInstalledDir "share\glib-2.0\schemas"
if (Test-Path $schemasSrc) {
    $schemasDst = Join-Path $stageDir "share\glib-2.0\schemas"
    New-Item -ItemType Directory -Force -Path $schemasDst | Out-Null
    Copy-Item "$schemasSrc\*" $schemasDst -Force
    if (-not (Test-Path (Join-Path $schemasDst "gschemas.compiled"))) {
        $compiler = Join-Path $VcpkgInstalledDir "tools\glib\glib-compile-schemas.exe"
        if (-not (Test-Path $compiler)) {
            $compiler = (Get-Command glib-compile-schemas.exe -ErrorAction SilentlyContinue).Source
        }
        if ($compiler -and (Test-Path $compiler)) {
            & $compiler $schemasDst
            if ($LASTEXITCODE -ne 0) {
                throw "glib-compile-schemas failed with exit code $LASTEXITCODE"
            }
        }
    }
}

$pixbufSrc = Join-Path $VcpkgInstalledDir "lib\gdk-pixbuf-2.0"
if (Test-Path $pixbufSrc) {
    Copy-Item $pixbufSrc (Join-Path $stageDir "lib\gdk-pixbuf-2.0") -Recurse -Force
}

foreach ($doc in @("LICENSE", "README.md", "README.zh-CN.md")) {
    $docPath = Join-Path $SourceDir $doc
    if (Test-Path $docPath) {
        Copy-Item $docPath $stageDir
    }
}

# 4. Portable ZIP archive
$portableName = "Canopy-$Version-windows-x64-portable"
$zipPath = Join-Path $OutputDir "$portableName.zip"
if (Test-Path $zipPath) { Remove-Item -Force $zipPath }
$zipParent = Join-Path $BuildDir "package-zip-root"
if (Test-Path $zipParent) { Remove-Item -Recurse -Force $zipParent }
New-Item -ItemType Directory -Force -Path (Join-Path $zipParent $portableName) | Out-Null
Copy-Item "$stageDir\*" (Join-Path $zipParent $portableName) -Recurse -Force
Compress-Archive -Path (Join-Path $zipParent $portableName) -DestinationPath $zipPath -CompressionLevel Optimal
Remove-Item -Recurse -Force $zipParent
Write-Host "Created portable archive: $zipPath"

# 5. Inno Setup installer
if (-not $SkipInstaller) {
    $iscc = (Get-Command iscc.exe -ErrorAction SilentlyContinue).Source
    if (-not $iscc) {
        foreach ($p in @(
            "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
            "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
            "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
        )) {
            if (Test-Path $p) { $iscc = $p; break }
        }
    }
    if (-not $iscc) {
        throw "Inno Setup compiler (ISCC.exe) not found."
    }
    $iss = Join-Path $SourceDir "packaging\windows\canopy.iss"
    $setupBase = "Canopy-$Version-windows-x64-setup"
    & $iscc "/DAppVersion=$Version" "/DSourceDir=$SourceDir" "/DStageDir=$stageDir" "/DOutputDir=$OutputDir" "/DOutputBaseFilename=$setupBase" $iss
    if ($LASTEXITCODE -ne 0) {
        throw "ISCC failed with exit code $LASTEXITCODE"
    }
    Write-Host "Created installer: $(Join-Path $OutputDir "$setupBase.exe")"
}

Get-ChildItem $OutputDir -Filter "Canopy-$Version-windows-*" | Select-Object Name, @{N='MB';E={[math]::Round($_.Length/1MB,2)}}
