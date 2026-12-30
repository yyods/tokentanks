# Checks that the build stops on every setting that writes permanent bits into the chip, and on nothing else.
#   tools\test_permanent_bits.ps1           quick: made-up settings files (seconds)
#   tools\test_permanent_bits.ps1 -Build    also asks ESP-IDF for a build with one of them on (about a minute)
param([switch]$Build)
$firmware = Join-Path (Split-Path $PSScriptRoot) 'firmware'
$cmake = (Get-Command cmake).Source   # ESP-IDF's PowerShell has one
$work = New-Item -ItemType Directory -Force "$firmware\build\guard"
$safe = 'CONFIG_SECURE_BOOT_V2_RSA_SUPPORTED=y', 'CONFIG_SECURE_BOOT_V2_ECC_SUPPORTED=y', 'CONFIG_SECURE_BOOT_V2_ECDSA_INSECURE=y',
    'CONFIG_SECURE_BOOT_V2_PREFERRED=y', 'CONFIG_SECURE_ROM_DL_MODE_ENABLED=y', 'CONFIG_BOOT_ROM_LOG_ALWAYS_ON=y',
    'CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y', '# CONFIG_SECURE_BOOT is not set', '# CONFIG_NVS_ENCRYPTION is not set',
    '# CONFIG_SECURE_FLASH_ENC_ENABLED is not set', '# CONFIG_ESP_CRYPTO_FORCE_ECC_CONSTANT_TIME_POINT_MUL is not set',
    '# CONFIG_BOOT_ROM_LOG_ALWAYS_OFF is not set'
$unsafe = 'SECURE_BOOT', 'SECURE_BOOT_V2_ENABLED', 'SECURE_FLASH_ENC_ENABLED', 'SECURE_FLASH_ENCRYPTION_MODE_DEVELOPMENT',
    'SECURE_DISABLE_ROM_DL_MODE', 'SECURE_ENABLE_SECURE_ROM_DL_MODE', 'SECURE_SIGNED_APPS_NO_SECURE_BOOT', 'SECURE_SOMETHING_NEW',
    'NVS_ENCRYPTION', 'NVS_SEC_KEY_PROTECT_USING_HMAC', 'NVS_SEC_KEY_PROTECT_USING_FLASH_ENC', 'BOOTLOADER_APP_ANTI_ROLLBACK',
    'BOOTLOADER_ANTI_ROLLBACK_ENABLE', 'ESP_CRYPTO_FORCE_ECC_CONSTANT_TIME_POINT_MUL', 'BOOT_ROM_LOG_ALWAYS_OFF',
    'BOOT_ROM_LOG_ON_GPIO_HIGH', 'BOOT_ROM_LOG_ON_GPIO_LOW'
$script:failed = 0
function Test-Settings([string]$Name, [string[]]$Lines, [bool]$Stops) {
    $file = "$work\$Name"
    [IO.File]::WriteAllLines($file, $Lines)
    $process = Start-Process $cmake -ArgumentList '-D', "SETTINGS=$file", '-P', "$firmware\permanent_bits.cmake" -NoNewWindow -Wait -PassThru `
        -RedirectStandardError "$work\error.txt" -RedirectStandardOutput "$work\output.txt"
    $stopped = $process.ExitCode -ne 0
    $named = -not $Stops -or ((Get-Content "$work\error.txt" -Raw) -match [regex]::Escape($Lines[-1]))
    if ($stopped -ne $Stops -or -not $named) { $script:failed++; Write-Host "FAILED: $($Lines[-1])" }
}
Test-Settings 'safe' $safe $false
foreach ($name in $unsafe) { Test-Settings 'unsafe' ($safe + "CONFIG_$name=y") $true }
foreach ($file in Get-ChildItem "$firmware\build\debug\sdkconfig", "$firmware\build\release\sdkconfig" -ErrorAction SilentlyContinue) { Test-Settings 'real' (Get-Content $file.FullName) $false }
Test-Settings 'renamed' (($safe -notmatch 'NVS_ENCRYPTION') + 'CONFIG_NVS_ENCRYPTION') $true
"Settings files: $($unsafe.Count + 1) unsafe ones checked, $script:failed wrong answers"

if ($Build) {
    # Rollback protection is the simplest one to switch on by itself.
    [IO.File]::WriteAllLines("$work\defaults", [string[]]('CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y', 'CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK=y'))
    & "$PSScriptRoot\idf.ps1" -Extra "$work\defaults" reconfigure *> "$work\build.txt"
    $stopped = $LASTEXITCODE -ne 0 -and (Select-String -Quiet 'can write permanent bits' "$work\build.txt") -and
        (Select-String -Quiet 'CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK=y' "$work\build.txt")
    if (-not $stopped) { $script:failed++ }
    "Real build with an unsafe setting: $(if ($stopped) { 'stopped, as it should' } else { "NOT STOPPED, see $work\build.txt" })"
}
exit $script:failed
