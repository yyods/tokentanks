# Runs ESP-IDF 5.5.5 for the firmware. Start this in ESP-IDF's own PowerShell. Or say once where ESP-IDF is, such as
# $env:IDF_PATH = 'C:\Espressif\frameworks\esp-idf-v5.5.5', and this runs its export.ps1.
#   tools\idf.ps1 build                  debug build, in firmware\build\debug
#   tools\idf.ps1 -Release build         release build, in firmware\build\release
#   tools\idf.ps1 flash                  flash over the "USB TO UART" connector, whose port is in $env:ESPPORT. Or -p COM5 flash
#   tools\idf.ps1 -Extra <file> build    add a settings file, in its own folder firmware\build\debug-<name>
#
# ESP-IDF's folder stays as it is: Python keeps no cache files there, and firmware\CMakeLists.txt hides git from ESP-IDF.

# Read by hand, because PowerShell would take "build" or "-p" for one of this script's own parameters.
$Release = $false
$Extra = ''
$IdfArguments = @()
for ($i = 0; $i -lt $args.Count; $i++) {
    if ($args[$i] -eq '-Release') { $Release = $true }
    elseif ($args[$i] -eq '-Extra') { $Extra = $args[++$i] }
    else { $IdfArguments += $args[$i] }
}
$ErrorActionPreference = 'Stop'
$firmware = Join-Path (Split-Path $PSScriptRoot) 'firmware'
$env:PYTHONDONTWRITEBYTECODE = '1'
$env:PYTHONUTF8 = '1'
if (-not $env:ESP_IDF_VERSION) {
    if (-not $env:IDF_PATH) { throw 'Where is ESP-IDF 5.5.5? Start its own PowerShell, or put its folder into $env:IDF_PATH.' }
    $ErrorActionPreference = 'Continue'   # it writes ordinary text to the error output
    . "$env:IDF_PATH\export.ps1"
    $ErrorActionPreference = 'Stop'
    if (-not $env:ESP_IDF_VERSION) { throw "$env:IDF_PATH\export.ps1 did not work. Has install.ps1 run there?" }
}
$python = "$env:IDF_PYTHON_ENV_PATH\Scripts\python.exe"
$env:IDF_CCACHE_ENABLE = '1'   # makes rebuilds after a settings change much faster
$env:ESPBAUD = '2000000'   # flashing takes 13 seconds instead of 20. Every part is checked after it is written
$env:CCACHE_DIR = "$firmware\build\ccache"
$env:IDF_COMPONENT_CACHE_PATH = "$firmware\build\component_cache"   # otherwise in the user's AppData
# The firmware takes only updates that are signed with your own key (tools\make_update.py)
if (-not (Test-Path "$firmware\main\update_key.der")) {
    & $python "$PSScriptRoot\make_update.py" key
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

$flavor = if ($Release) { 'release' } else { 'debug' }
$build = "$firmware\build\$flavor"
$defaults = @("$firmware\sdkconfig.defaults", "$firmware\sdkconfig.$flavor" | Where-Object { Test-Path $_ })
if ($Extra) {
    $build += "-$((Split-Path $Extra -Leaf) -replace '^sdkconfig\.')"
    $defaults += (Resolve-Path $Extra).Path
}
# sdkconfig is generated. ESP-IDF ignores changed defaults while an old one exists, so remove it then.
$config = "$build\sdkconfig"
if ((Test-Path $config) -and ($defaults | Where-Object { (Get-Item $_).LastWriteTime -gt (Get-Item $config).LastWriteTime })) {
    Write-Host "Settings changed: making a new $config"
    Remove-Item $config
}
$ErrorActionPreference = 'Continue'   # text on the error output does not mean that the build failed
& $python "$env:IDF_PATH\tools\idf.py" -C $firmware -B $build `
    -D "SDKCONFIG=$config" -D "SDKCONFIG_DEFAULTS=$($defaults.Replace('\', '/') -join ';')" @IdfArguments
exit $LASTEXITCODE
