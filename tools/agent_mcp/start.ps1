param(
    [switch]$Setup,
    [string]$Python = 'python',
    [string]$Config,
    [switch]$ReadOnly,
    [switch]$Check
)

$ErrorActionPreference = 'Stop'
$venvPython = Join-Path $PSScriptRoot '.venv\Scripts\python.exe'
if ($Setup) {
    if (-not (Test-Path -LiteralPath $venvPython)) {
        & $Python -m venv (Join-Path $PSScriptRoot '.venv')
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    & $venvPython -m pip install -r (Join-Path $PSScriptRoot 'requirements.txt') --disable-pip-version-check
    exit $LASTEXITCODE
}
if (-not (Test-Path -LiteralPath $venvPython)) {
    [Console]::Error.WriteLine('Run start.ps1 -Setup first.')
    exit 1
}
$serverArgs = @((Join-Path $PSScriptRoot 'server.py'))
if ($Config) { $serverArgs += @('--config', $Config) }
if ($ReadOnly) { $serverArgs += '--read-only' }
if ($Check) { $serverArgs += '--check' }
& $venvPython @serverArgs
exit $LASTEXITCODE
