# Shared by the Blood release scripts for Windows; dot-source it.

# Takes over the environment of Visual Studio's x64 C++ tools, unless this
# shell already has it.
function Import-VisualStudio {
    if ($env:VSCMD_ARG_TGT_ARCH -eq 'x64' -and (Get-Command cl.exe -ErrorAction SilentlyContinue)) { return }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw 'Visual Studio with the C++ tools was not found' }
    $vs = & $vswhere -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Visual Studio has no x64 C++ tools' }
    # vcvars64 expands PATH in cmd.exe, where a line can be at most 8191
    # characters. Keep the caller's tools (including mise's) out of that
    # expansion and put them back after the Visual Studio tools.
    $callerPath = $env:Path
    try {
        $env:Path = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0"
        $vars = cmd.exe /d /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set"
        if ($LASTEXITCODE) { throw "vcvars64.bat in $vs failed (exit $LASTEXITCODE)" }
    } finally {
        $env:Path = $callerPath
    }
    foreach ($line in $vars) {
        if ($line -match '^Path=(.*)$') { $env:Path = "$($matches[1]);$callerPath"; continue }
        if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process') }
    }
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) { throw "vcvars64.bat in $vs did not work" }
}
