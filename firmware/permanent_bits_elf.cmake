# Second check, after linking: the program must not contain a function that writes permanent bits, whatever the
# settings say. It only reads the list of functions.
#   cmake -DNM=<riscv32-esp-elf-nm.exe> -DELF=<file.elf> -P permanent_bits_elf.cmake
# The chip's built-in functions (type A, fixed addresses) are always in that list and prove nothing.
cmake_policy(VERSION 3.22)
execute_process(COMMAND "${NM}" --defined-only "${ELF}" RESULT_VARIABLE result OUTPUT_VARIABLE symbols ERROR_VARIABLE error)
if(NOT result EQUAL 0 OR NOT symbols MATCHES " T [a-z_]*start")
    message(FATAL_ERROR "Cannot read the functions in '${ELF}': ${error}")
endif()
string(REGEX MATCHALL
    " [TtWw] (esp_efuse_(write|batch_write|utility_burn|utility_apply|set_|disable_|enable_|destroy|update_secure)[a-z0-9_]*|efuse_hal_program[a-z0-9_]*|nvs_sec_provider_register_hmac|esp_flash_encryption_set_release_mode|esp_flash_write_protect_crypt_cnt)"
    found "${symbols}")
if(found)
    list(JOIN found "\n " found)
    message(FATAL_ERROR "'${ELF}' contains code that can write permanent bits:\n ${found}")
endif()
message(STATUS "No code that writes permanent bits in ${ELF}")
