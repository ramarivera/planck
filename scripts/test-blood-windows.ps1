# Use the same native libraries as bundle-blood-windows.ps1.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
. (Join-Path $PSScriptRoot 'blood-windows-env.ps1')
$blood = (Resolve-BloodToolchain $root).Exe
$deps = & (Join-Path $PSScriptRoot 'build-blood-deps-windows.ps1') | Select-Object -Last 1
Import-VisualStudio
$env:Path = "$(Split-Path -Parent $blood);$env:Path"
$env:INCLUDE = "$deps\include;$deps\include\opus;$env:INCLUDE"
$env:CPATH = "$deps\include;$deps\include\opus"
$env:LIB = "$deps\lib;$env:LIB"
$env:_LINK_ = "crypt32.lib advapi32.lib user32.lib $env:_LINK_"
& $blood pkg fetch
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$targets = Get-ChildItem blood\pkg, blood\cmd -Directory | ForEach-Object { "blood/$($_.Parent.Name)/$($_.Name)" }
# This one case compares four formats against the CPU decoder on every GPU.
# A dual-GPU laptop can exceed the runner's 30 s default.
$comparison = 'planck.pyrowave_d3d11.every GPU decodes what the reference decoder does, lost chunks included'
& $blood test --release @targets "--timeout=${comparison}=120"
exit $LASTEXITCODE
