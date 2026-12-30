# Build the Blood build of Planck from this checkout and install it.
#
#   powershell -ExecutionPolicy Bypass -File scripts\install-blood-windows.ps1 [options]
#
# The options, the service or task and the shortcut are those of
# scripts\install-windows.ps1, which does the work with the programs that
# scripts\bundle-blood-windows.ps1 builds. It installs the same names in the
# same places, so one build replaces the other. -Uninstall builds nothing.
$ErrorActionPreference = 'Stop'
$install = Join-Path $PSScriptRoot 'install-windows.ps1'
# Forward native -Name value pairs without reinterpreting switches.
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $install @args
exit $LASTEXITCODE
