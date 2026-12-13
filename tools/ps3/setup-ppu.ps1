# Install an isolated, per-user WSL toolchain for the C++17 build.
[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
$workspace=Join-Path $env:LOCALAPPDATA 'BaronyPS3'
$distro='BaronyPS3-Noble'
$install=Join-Path $workspace 'Noble'
New-Item -ItemType Directory -Force $workspace | Out-Null
function Get-PinnedArchive($url,$hash) {
    $path=Join-Path $workspace (Split-Path -Leaf $url)
    if(!(Test-Path -LiteralPath $path)){
        curl.exe --fail --location --retry 2 --silent --show-error --output "$path.part" $url
        if($LASTEXITCODE -ne 0){throw "Download failed for $url"}
        Move-Item -LiteralPath "$path.part" -Destination $path
    }
    if((Get-FileHash -LiteralPath $path).Hash -ne $hash){throw "Invalid digest for $path"}
    return $path
}
$base=Get-PinnedArchive 'https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release/ubuntu-base-24.04.5-base-amd64.tar.gz' 'e77b6f10c2590cef872b33ee9f635a0e3fd1f57fb074c0e52b5c7f56147a0c86'
if(!(Test-Path "$workspace\registered")){
    if(Test-Path -LiteralPath $install){throw "Existing path $install. Will not overwrite it."}
    wsl.exe --import $distro $install $base --version 2
    if($LASTEXITCODE){throw 'WSL import failed'}
    Set-Content -Path "$workspace\registered" -Value $distro
}
$archive=Get-PinnedArchive 'https://github.com/ps3dev/ps3dev/releases/download/nightly-2026-11-16/ps3dev-linux-X64.tar.gz' '1d4a518cd0afc05dd75246d71ca016d8f8aa918ba3ec452ba92b865137afe054'
Push-Location $workspace
try {
    wsl.exe -d $distro --exec bash -ec 'if ! command -v cmake || ! test -e /usr/lib/x86_64-linux-gnu/libelf.so.1; then apt-get update -q; DEBIAN_FRONTEND=noninteractive apt-get install -qy --no-install-recommends libelf1t64 libssl3t64 cmake ninja-build make ca-certificates pkg-config git gcc g++ python3; fi'
    if($LASTEXITCODE){throw 'Missing WSL build dependencies'}
    wsl.exe -d $distro --exec bash -ec 'if ! test -e /opt/ps3dev; then mkdir -p /opt/barony-extract; tar xzf ps3dev-linux-X64.tar.gz -C /opt/barony-extract; mv /opt/barony-extract/ps3dev /opt/ps3dev; fi; /opt/ps3dev/ppu/bin/ppu-g++ --version'
    if($LASTEXITCODE){throw 'Check archive layout and runtime dependencies in BaronyPS3-Noble'}
} finally {Pop-Location}

# The two small PSL1GHT import generator sources are separate from the
# binary release. Service-imports.sh also checks their normalized bytes.
$src=[IO.Path]::GetFullPath("$PSScriptRoot/../../out/ps3/psl1ght")
$revision='dd4e8c9be744e3273d665c393fa6d97a87402e2e'
if(!(Test-Path -LiteralPath $src)){
    git clone --no-checkout https://github.com/ps3dev/PSL1GHT.git $src
    if($LASTEXITCODE){throw 'PSL1GHT clone failed'}
    git -C $src checkout --detach $revision
    if($LASTEXITCODE){throw 'Pinned PSL1GHT source unavailable'}
}
if((git -C $src rev-parse HEAD) -cne $revision){throw "Expected PSL1GHT $revision in $src"}
