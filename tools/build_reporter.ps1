# Tests the reporter, builds it into reporter\dist, and packs the programs into programs.bin there, for the panel.
#   tools\build_reporter.ps1              all systems
#   tools\build_reporter.ps1 -Only linux  only systems whose name contains "linux", and packs nothing
#   tools\build_reporter.ps1 -NoTests     if a test fails only because of something on this computer
param([string]$Only = '', [switch]$NoTests)
$ErrorActionPreference = 'Stop'
$go = (Get-Command go -ErrorAction SilentlyContinue).Source
if (-not $go) { $go = "$env:ProgramFiles\Go\bin\go.exe" }
$root = Split-Path $PSScriptRoot
$version = '0.1.0+' + (git -C $root log -1 --format=%h -- reporter ':!reporter/cmd' ':!*_test.go')   # the last commit that changed the program
Push-Location "$root\reporter"
try {
    $env:CGO_ENABLED = '0'   # one self-contained file (R-1)
    if (-not $NoTests) {
        & $go vet ./...
        if ($LASTEXITCODE) { throw 'go vet found problems' }
        & $go test ./...
        if ($LASTEXITCODE) { throw 'tests failed' }
        # Some tests need Linux with bash, above all those of a workstation. WSL has one, if a distribution is installed here. Look for that
        # first: Windows has a wsl.exe even without WSL, which offers to install it. And cmd takes the words, because PowerShell would end
        # this script at a mere warning. Docker Desktop's own Linux has no bash
        $linux = Test-Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Lxss\{*}'
        if ($linux) { cmd.exe /c 'wsl.exe -e bash -c true >nul 2>&1' }
        if (-not $linux -or $LASTEXITCODE) { Write-Warning 'No WSL with bash here, so the tests for Linux were left out' }
        else {
            $env:GOOS, $env:GOARCH = 'linux', 'amd64'
            & $go test -c -o dist\linux.test .
            if ($LASTEXITCODE) { throw 'building the tests for Linux failed' }
            wsl.exe -e sh ../tools/test_reporter_linux.sh dist/linux.test
            if ($LASTEXITCODE) { throw 'tests failed on Linux' }
            Remove-Item dist\linux.test
        }
    }
    # Windows and Linux on ARM are left out, because the panel has no room for six programs.
    foreach ($target in 'windows-amd64', 'darwin-arm64', 'darwin-amd64', 'linux-amd64') {
        if ($target -notlike "*$Only*") { continue }
        $env:GOOS, $env:GOARCH = $target -split '-'
        $name = "tokentanks-reporter-$target"
        if ($env:GOOS -eq 'windows') { $name += '.exe' }
        & $go build -trimpath -buildvcs=false -ldflags "-s -w -X main.version=$version" -o "dist\$name" .
        if ($LASTEXITCODE) { throw "building $target failed" }
        $file = Get-Item "dist\$name"
        '{0,-42} {1,5:N1} MB  {2}' -f $name, ($file.Length / 1MB), (Get-FileHash $file).Hash.Substring(0, 16).ToLower()
    }
    if (-not $Only) {
        Remove-Item Env:GOOS, Env:GOARCH   # this program runs here
        & $go run ./cmd/pack -version $version
        if ($LASTEXITCODE) { throw 'packing failed' }
    }
}
finally {
    Remove-Item Env:GOOS, Env:GOARCH, Env:CGO_ENABLED -ErrorAction SilentlyContinue
    Pop-Location
}
