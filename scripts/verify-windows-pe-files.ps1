param(
    [Parameter(Mandatory = $true)]
    [string[]]$Files,

    [Parameter(Mandatory = $true)]
    [ValidateSet("x64", "arm64")]
    [string]$Architecture,

    [Parameter(Mandatory = $true)]
    [string]$DynlexCommand
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if ($Files.Count -eq 0) {
    throw "No Windows PE files were provided for verification."
}

$temporary = Join-Path ([System.IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString())
New-Item -ItemType Directory -Path $temporary | Out-Null
try {
    $architectureVerifier = Join-Path $temporary "architecture.exe"
    & $DynlexCommand (Join-Path $PSScriptRoot "verify-executable-architecture.dl") -o $architectureVerifier
    if ($LASTEXITCODE -ne 0) { throw "Could not compile the architecture verifier." }

    $dependencyVerifier = Join-Path $temporary "dependencies.exe"
    & $DynlexCommand (Join-Path $PSScriptRoot "verify-windows-runtime-dependencies.dl") -o $dependencyVerifier
    if ($LASTEXITCODE -ne 0) { throw "Could not compile the dependency verifier." }

    foreach ($file in $Files) {
        & $architectureVerifier $file $Architecture
        if ($LASTEXITCODE -ne 0) { throw "Windows PE architecture verification failed for $file" }
        & $dependencyVerifier $file
        if ($LASTEXITCODE -ne 0) { throw "Windows PE dependency verification failed for $file" }
    }
} finally {
    Remove-Item -LiteralPath $temporary -Recurse -Force
}

Write-Host "Verified $($Files.Count) Windows PE file(s) for $Architecture."
