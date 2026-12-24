[CmdletBinding()]
param(
    [string]$Executable = '',
    # RenderMesh-dev.exe built from the same sources with -DevTools. It runs the
    # embedded self-test and the UI regression suite; the shipped exe runs every
    # functional test.
    [string]$DevExecutable = '',
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$nativeRoot = $PSScriptRoot
$repoRoot = [IO.Path]::GetFullPath((Split-Path -Parent $nativeRoot))
$distRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'dist'))
if (-not $distRoot.StartsWith($repoRoot + [IO.Path]::DirectorySeparatorChar,
        [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Distribution path escaped the repository.'
}

if (-not $SkipBuild) {
    & (Join-Path $nativeRoot 'build.ps1') -Configuration Release | Out-Null
    & (Join-Path $nativeRoot 'build.ps1') -Configuration Release -DevTools | Out-Null
}
$exe = if ($Executable) { [IO.Path]::GetFullPath($Executable) } else {
    Join-Path $nativeRoot 'build\Release\RenderMesh.exe'
}
$devExe = if ($DevExecutable) { [IO.Path]::GetFullPath($DevExecutable) } else {
    Join-Path $nativeRoot 'build\Release\RenderMesh-dev.exe'
}
if (-not $exe.StartsWith($repoRoot + [IO.Path]::DirectorySeparatorChar,
        [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Package executable must stay inside the repository.'
}
foreach ($required in $exe, $devExe) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Release executable was not produced: $required"
    }
}
if ((Get-Item -LiteralPath $devExe).VersionInfo.ProductVersion -ne
        (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion) {
    throw 'RenderMesh.exe and RenderMesh-dev.exe must come from the same version.'
}
$productVersion = (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion
if ($productVersion -notmatch '^\d+\.\d+\.\d+$') {
    throw "Release executable has an invalid product version: $productVersion"
}
# The published file is always RenderMesh.exe, so that an update replaces the
# same file; the firewall and the auto-start entry remember its path.
$releaseExe = Join-Path $distRoot "$productVersion\RenderMesh.exe"
$sourceExeHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $exe).Hash
if (Test-Path -LiteralPath $releaseExe -PathType Leaf) {
    $publishedExeHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $releaseExe).Hash
    if ($publishedExeHash -ne $sourceExeHash) {
        throw "Version $productVersion already has a different published EXE. Bump the version before packaging another build."
    }
}

New-Item -ItemType Directory -Force -Path $distRoot | Out-Null
$stage = [IO.Path]::GetFullPath((Join-Path $distRoot ('stage-' + [guid]::NewGuid().ToString('N'))))
if (-not $stage.StartsWith($distRoot + [IO.Path]::DirectorySeparatorChar,
        [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Staging path escaped dist.'
}
New-Item -ItemType Directory -Path $stage | Out-Null

try {
    $selfTestReport = Join-Path $stage 'self-test.txt'
    $selfTest = Start-Process -FilePath $devExe `
        -ArgumentList '--self-test', '--no-dialog', '--report', $selfTestReport `
        -WindowStyle Hidden -PassThru -Wait
    if ($selfTest.ExitCode -ne 0) {
        $details = if (Test-Path -LiteralPath $selfTestReport) {
            Get-Content -Raw -Encoding UTF8 -LiteralPath $selfTestReport
        } else {
            'self-test report was not produced'
        }
        throw "Refusing to package a failing executable (exit $($selfTest.ExitCode)): $details"
    }
    Remove-Item -LiteralPath $selfTestReport -Force

    & (Join-Path $nativeRoot 'verify-ui.ps1') -SkipBuild -Executable $devExe
    & (Join-Path $nativeRoot 'test-large-project-transfer.ps1')
    & (Join-Path $nativeRoot 'test-lan-update-package.ps1') -ExePath $exe
    & (Join-Path $nativeRoot 'test-update-apply.ps1') -ExePath $exe
    & (Join-Path $nativeRoot 'test-single-instance.ps1') -ExePath $exe
    & (Join-Path $nativeRoot 'test-auto-pairing.ps1') -ExePath $exe -RunSeconds 8
    & (Join-Path $nativeRoot 'test-peer-exchange.ps1') -ExePath $exe -RunSeconds 7
    & (Join-Path $nativeRoot 'test-peer-state-refresh.ps1') -ExePath $exe
    & (Join-Path $nativeRoot 'test-decentralized-discovery.ps1') -ExePath $exe
    & (Join-Path $nativeRoot 'test-peer-idle-readiness.ps1') -ExePath $exe
    $python = Get-Command python -ErrorAction SilentlyContinue
    if ($python) {
        & $python.Source (Join-Path $nativeRoot 'test-legacy-job-import.py') $exe
        if ($LASTEXITCODE -ne 0) { throw 'Legacy job history import test failed.' }
    } else {
        Write-Warning 'Python was not found; the legacy job history import test did not run.'
    }

    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $releaseExe) | Out-Null
    Copy-Item -LiteralPath $exe -Destination $releaseExe -Force
    [pscustomobject]@{
        FullName = $releaseExe
        Version = $productVersion
        Length = (Get-Item -LiteralPath $releaseExe).Length
        SHA256 = $sourceExeHash
    }
} finally {
    if (Test-Path -LiteralPath $stage) {
        $verifiedStage = [IO.Path]::GetFullPath($stage)
        if (-not $verifiedStage.StartsWith($distRoot + [IO.Path]::DirectorySeparatorChar,
                [StringComparison]::OrdinalIgnoreCase)) {
            throw 'Refusing to remove an unverified staging path.'
        }
        Remove-Item -LiteralPath $verifiedStage -Recurse -Force
    }
}
