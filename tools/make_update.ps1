# Makes the file for the panel's settings page from the last commit, and signs it. Choose the file there, on any computer or phone.
#   tools\make_update.ps1           update\TokenTanks-<time of the commit, in UTC>.tokentanks
#   tools\make_update.ps1 -Debug    update\debug.tokentanks, for tools\test_update.py. This may have changes that are not committed
#   -NoTests leaves out the tests of the reporter
param([switch]$Debug, [switch]$NoTests)
$ErrorActionPreference = 'Stop'
if (-not $Debug -and (git -C (Split-Path $PSScriptRoot) status --porcelain)) { throw 'Commit first: the version is the time of the last commit.' }
& "$PSScriptRoot\build_reporter.ps1" -NoTests:$NoTests
if ($LASTEXITCODE) { exit $LASTEXITCODE }
if ($Debug) { & "$PSScriptRoot\idf.ps1" build } else { & "$PSScriptRoot\idf.ps1" -Release reconfigure build } # the version is read only when CMake runs
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& "$env:IDF_PYTHON_ENV_PATH\Scripts\python.exe" -X utf8 "$PSScriptRoot\make_update.py" $(if ($Debug) { 'debug' } else { 'release' })
exit $LASTEXITCODE
