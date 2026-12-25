# Runs tools/cobalt_android.py for Cobalt Shift Android builds:
#   tools/android.ps1 doctor
#   tools/android.ps1 build --jobs 16
#   tools/android.ps1 --serial <device> install
#   tools/android.ps1 --serial <device> push-data

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$env:PYTHONUNBUFFERED = '1'
$env:PYTHONIOENCODING = 'utf-8'
& python -E -s (Join-Path $PSScriptRoot 'cobalt_android.py') @args
exit $LASTEXITCODE
