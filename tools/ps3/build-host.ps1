[CmdletBinding()]
param(
    [ValidateSet('Release', 'RelWithDebInfo', 'Debug')]
    [string] $Configuration = 'Release',
    [string] $VcpkgRoot = $env:VCPKG_ROOT,
    [switch] $Scenario,
    [ValidateRange(1, 64)]
    [int] $Jobs = [Math]::Min(12, [Environment]::ProcessorCount)
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$repo = (Resolve-Path "$PSScriptRoot/../..").Path
$source = "$PSScriptRoot/host"
$base = "$repo/out/ps3/host"
$build = "$base/build"
$bin = "$build/$Configuration"
$exe = "$bin/barony.exe"
if (!$VcpkgRoot -or !(Test-Path -LiteralPath "$VcpkgRoot/vcpkg.exe")) {
    throw 'Set VCPKG_ROOT to a bootstrapped vcpkg checkout (see docs/BUILD.md).'
}
if (Test-Path -LiteralPath "$repo/src/Config.hpp") {
    throw 'src/Config.hpp would shadow the generated reference header. Use a clean checkout.'
}
New-Item -ItemType Directory -Force -Path $base | Out-Null
$vcpkg = "$VcpkgRoot/vcpkg.exe"
$previousJobs = $env:VCPKG_MAX_CONCURRENCY
try {
    $env:VCPKG_MAX_CONCURRENCY = "$Jobs"
    & $vcpkg install --triplet x64-windows "--x-manifest-root=$source" "--x-install-root=$base/deps" `
        "--x-buildtrees-root=$base/bt" "--x-packages-root=$base/pkgs" "--downloads-root=$base/dl" `
        --disable-metrics --binarysource=clear --clean-after-build
    if ($LASTEXITCODE) { throw "vcpkg install failed with exit code $LASTEXITCODE" }
} finally {
    $env:VCPKG_MAX_CONCURRENCY = $previousJobs
}

& cmake -S $source -B $build -G 'Visual Studio 17 2022' -A x64 `
    "-DCMAKE_TOOLCHAIN_FILE=$VcpkgRoot/scripts/buildsystems/vcpkg.cmake" `
    '-DVCPKG_MANIFEST_MODE=OFF' "-DVCPKG_INSTALLED_DIR=$base/deps" `
    '-DVCPKG_TARGET_TRIPLET=x64-windows' "-DBARONY_JOBS=$Jobs"
if ($LASTEXITCODE) { throw "Host configure failed with exit code $LASTEXITCODE" }
& cmake --build $build --config $Configuration --target barony
if ($LASTEXITCODE) { throw "Host build failed with exit code $LASTEXITCODE" }
if ($Scenario) {
    & cmake --build $build --config $Configuration --target barony_scenario
    if ($LASTEXITCODE) { throw "Host scenario build failed with exit code $LASTEXITCODE" }
}

# Check the actual executable and every imported, locally supplied DLL.
# Never search PATH for unpinned libraries or run the game during a build.
$dumpbin = (Get-Content -Raw -LiteralPath "$build/dumpbin.path").Trim()
$depRoot = "$base/deps/x64-windows"
if ($Configuration -eq 'Debug') { $depRoot += '/debug' }
$pending = [Collections.Generic.Queue[string]]::new()
$pending.Enqueue('barony.exe')
if ($Scenario) { $pending.Enqueue('barony_scenario.exe') }
$files = [ordered]@{}
while ($pending.Count) {
    $file = $pending.Dequeue()
    if ($files.Contains($file)) { continue }
    $path = "$bin/$file"
    if ($file -like '*.exe') {
        $symbols = & $dumpbin /nologo /imports $path
        if ($LASTEXITCODE -or ($symbols -match '\bSDLNet_(UDP_|Resolve|TCP_Open|GetLocalAddresses)')) {
            throw "Direct LAN transport audit failed for $file"
        }
    }
    $hash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
    if ($file -like '*.dll' -and (Get-FileHash -LiteralPath "$depRoot/bin/$file").Hash -ne $hash) {
        throw "Unexpected runtime library $file"
    }
    $imports = & $dumpbin /nologo /dependents $path
    if ($LASTEXITCODE) { throw "Unable to inspect $path" }
    $dependencies = @(foreach ($line in $imports) {
        if ($line -match '^\s+([^\s]+\.dll)\s*$') {
            $name = $Matches[1]
            if ($name -match 'steam_api|EOSSDK|playfab|fmod|openal|theoraplayer|libcurl|opus') {
                throw "$file unexpectedly depends on $name"
            }
            if ((Test-Path -LiteralPath "$depRoot/bin/$name") -or (Test-Path -LiteralPath "$bin/$name")) {
                $pending.Enqueue($name)
            }
            $name
        }
    })
    $files[$file] = [ordered]@{ sha256 = $hash; imports = $dependencies }
}
if ($files.Count -lt 2) { throw 'No local dependencies detected by dumpbin' }
$revision = git -C $repo rev-parse HEAD
if ($LASTEXITCODE) { throw 'Unable to identify source revision' }
$changes = @(git -C $repo status --porcelain -- src tools/ps3/host tools/ps3/build-host.ps1)
if ($LASTEXITCODE) { throw 'Unable to inspect source status' }
[ordered]@{
    revision = $revision
    changes = $changes
    configuration = $Configuration
    manifest = (Get-FileHash -LiteralPath "$source/vcpkg.json").Hash
    header = (Get-FileHash -LiteralPath "$build/generated/Config.hpp").Hash
    files = $files
} | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath "$bin/reference.json" -Encoding utf8
Write-Host "Verified $exe  SHA256 $($files['barony.exe'].sha256)"
