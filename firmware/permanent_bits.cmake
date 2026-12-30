# Some settings make the firmware itself write permanent bits into the chip, which can ruin the board.
# This stops the build, before anything is compiled, when one of them is on. BOARD.md has the reasons.
#
# Security settings are blocked unless they are known to be harmless, so a new one is caught too.
# Test: tools\test_permanent_bits.ps1
function(stop_on_permanent_bits settings_file)
    if(NOT EXISTS "${settings_file}")
        message(FATAL_ERROR "Cannot check for settings that write permanent bits: no file '${settings_file}'.")
    endif()
    file(STRINGS "${settings_file}" found REGEX
        "^CONFIG_(SECURE_|NVS_ENCRYPTION|NVS_SEC_|BOOTLOADER_APP_ANTI_|BOOTLOADER_ANTI_|ESP_CRYPTO_FORCE_|BOOT_ROM_LOG_)[A-Z0-9_]*=")
    list(FILTER found EXCLUDE REGEX
        "^CONFIG_(SECURE_BOOT_V2_(RSA_SUPPORTED|ECC_SUPPORTED|ECDSA_INSECURE|PREFERRED)|SECURE_ROM_DL_MODE_ENABLED|BOOT_ROM_LOG_ALWAYS_ON)=y$")
    if(found)
        list(JOIN found "\n  " found)
        message(FATAL_ERROR "These settings can write permanent bits into the chip. Turn them off:\n  ${found}\n")
    endif()

    # An ESP-IDF update can rename a setting, and the list above would then miss it without a word.
    foreach(name SECURE_BOOT SECURE_FLASH_ENC_ENABLED NVS_ENCRYPTION BOOTLOADER_APP_ROLLBACK_ENABLE
            ESP_CRYPTO_FORCE_ECC_CONSTANT_TIME_POINT_MUL BOOT_ROM_LOG_ALWAYS_OFF)
        file(STRINGS "${settings_file}" line REGEX "^(# )?CONFIG_${name}( is not set|=)")
        if(NOT line)
            message(FATAL_ERROR "CONFIG_${name} does not exist any more. Look for its new name before you build.")
        endif()
    endforeach()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE) # cmake -D SETTINGS=<sdkconfig> -P permanent_bits.cmake
    stop_on_permanent_bits("${SETTINGS}")
endif()
