# Runs the reporter's tests for Linux, which tools/build_reporter.ps1 has built, in a folder of Linux's own:
#   wsl.exe -e sh ../tools/test_reporter_linux.sh dist/linux.test
folder=$(mktemp -d) || exit 1
cp "$1" "$folder/linux.test" && cd "$folder" && ./linux.test -test.timeout 10m
result=$?
cd / && rm -r "$folder"
exit $result
