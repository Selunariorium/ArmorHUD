param(
    [ValidateSet("arm64-v8a")]
    [string]$Abi = "arm64-v8a",
    [string]$BuildRoot = "build",
    [string]$AndroidPlatform = "android-28",
    [string]$NdkHome = "",
    [string]$Generator = "Ninja"
)

$ErrorActionPreference = "Stop"

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Resolve-Path (Join-Path $scriptDir "..")

function Resolve-NdkHome {
    if (-not [string]::IsNullOrWhiteSpace($NdkHome) -and (Test-Path $NdkHome)) {
        return (Resolve-Path $NdkHome).Path
    }

    if (-not [string]::IsNullOrWhiteSpace($env:ANDROID_HOME)) {
        $preferredNdk = Join-Path $env:ANDROID_HOME "ndk/28.2.13676358"
        if (Test-Path $preferredNdk) {
            return (Resolve-Path $preferredNdk).Path
        }

        $ndkRoot = Join-Path $env:ANDROID_HOME "ndk"
        if (Test-Path $ndkRoot) {
            $candidate = Get-ChildItem -Path $ndkRoot -Directory |
                Sort-Object Name -Descending |
                Select-Object -First 1
            if ($candidate) {
                return $candidate.FullName
            }
        }
    }

    if (-not [string]::IsNullOrWhiteSpace($env:ANDROID_NDK_HOME) -and (Test-Path $env:ANDROID_NDK_HOME)) {
        return (Resolve-Path $env:ANDROID_NDK_HOME).Path
    }

    throw "Android NDK not found. Set ANDROID_NDK_HOME or ANDROID_HOME."
}

function Invoke-ModBuild {
    param([string]$TargetAbi)

    $ndkHome = Resolve-NdkHome
    $toolchain = Join-Path $ndkHome "build/cmake/android.toolchain.cmake"
    $buildDir = Join-Path $repoRoot "$BuildRoot-$TargetAbi"

    cmake -S $repoRoot -B $buildDir -G $Generator `
        -DCMAKE_TOOLCHAIN_FILE="$toolchain" `
        -DANDROID_ABI="$TargetAbi" `
        -DANDROID_PLATFORM="$AndroidPlatform" `
        -DANDROID_STL="c++_shared" `
        -DCMAKE_BUILD_TYPE=Release

    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }

    cmake --build $buildDir --target levi_package
    if ($LASTEXITCODE -ne 0) { throw "Build failed" }
}

Invoke-ModBuild $Abi
