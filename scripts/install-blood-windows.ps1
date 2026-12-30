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
$dist = $null
$saved = $env:PLANCK_DIST_DIR
try {
    if ($args -notcontains '-Uninstall') {
        $dist = Join-Path ([IO.Path]::GetTempPath()) ('planck-blood-' + [guid]::NewGuid().ToString('N'))
        $env:PLANCK_DIST_DIR = $dist
        & (Join-Path $PSScriptRoot 'bundle-blood-windows.ps1')
        $env:PLANCK_APP_DIR = Join-Path $dist 'windows-x64\Planck'
    }
    # Another process, so that -Name value pairs reach the script as typed.
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $install @args
    $code = $LASTEXITCODE
} finally {
    $env:PLANCK_DIST_DIR = $saved
    $env:PLANCK_APP_DIR = $null
    if ($dist) { Remove-Item -LiteralPath $dist -Recurse -Force -ErrorAction SilentlyContinue }
}
exit $code
