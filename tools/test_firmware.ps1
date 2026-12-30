# Runs the firmware's tests that need no board, all at the same time. Needs gcc in the PATH (tried: 15.2 of MinGW-w64), and the folder
# of ESP-IDF in $env:IDF_PATH, for its copies of cJSON and mbedtls.
$ErrorActionPreference = 'Stop'
if (-not (Get-Command gcc -ErrorAction SilentlyContinue)) { throw 'This needs gcc in the PATH, such as that of MinGW-w64.' }
if (-not $env:IDF_PATH) { throw 'Where is ESP-IDF 5.5.5? Put its folder into $env:IDF_PATH.' }
$firmware = Join-Path (Split-Path $PSScriptRoot) 'firmware'
$idf = "$env:IDF_PATH\components"
$out = Join-Path $firmware 'build\host'
New-Item -ItemType Directory -Force $out | Out-Null
$tests = @(Get-ChildItem (Join-Path $firmware 'test') -Filter 'test_*.c')   # line.c needs the SSH library: tools\test_line.py
$running = foreach ($test in $tests) {
    $name = Join-Path $out $test.BaseName
    # The board's compiler treats plain char as unsigned. gcc 15 can lose with modref what a test did before its longjmp
    $build = 'gcc -std=gnu17 -O1 -g -funsigned-char -fno-ipa-modref -Wall -Wextra -Werror -Wconversion -fsanitize=undefined -fsanitize-trap=undefined ' +
        "-I `"$idf\json\cJSON`" -I `"$idf\mbedtls\mbedtls\include`" -I `"$idf\mbedtls\mbedtls\library`" -I `"$(Join-Path $firmware 'test\stub')`" `"$($test.FullName)`" -o `"$name.exe`""
    $process = Start-Process cmd.exe -ArgumentList "/c `"($build && `"$name.exe`") > `"$name.txt`" 2>&1`"" -NoNewWindow -PassThru
    $null = $process.Handle   # without this, Windows PowerShell does not keep the exit code
    $process
}
$bad = 0
for ($i = 0; $i -lt $tests.Count; $i++) {
    $running[$i].WaitForExit()
    Get-Content (Join-Path $out ($tests[$i].BaseName + '.txt')) -Encoding UTF8
    if ($running[$i].ExitCode -ne 0) { $bad++; "$($tests[$i].Name) failed" }
}
exit $bad
