param(
    [Parameter(Mandatory = $true)][ValidateSet('x64', 'arm64')][string]$Architecture,
    [Parameter(Mandatory = $true)][string]$AssetId
)
$ErrorActionPreference = 'Stop'
Get-ChildItem -Path "release-artifacts/windows" -Recurse | Select-Object FullName
$msiName = (bash ./scripts/release-asset.sh name $AssetId).Trim()
if ($LASTEXITCODE -ne 0) {
  throw "Could not resolve the Windows package name from the release manifest."
}
$msi = Get-Item "release-artifacts/windows/$msiName" -ErrorAction SilentlyContinue
if (-not $msi) {
  throw "Expected MSI artifact was not downloaded."
}
./scripts/verify-windows-installer-upgrades.ps1 -Path $msi.FullName
./scripts/verify-windows-signature.ps1 -Path $msi.FullName
$installationRoot = Join-Path $env:ProgramFiles "dynlex installer smoke"
$arguments = "/i `"$($msi.FullName)`" /qn /norestart INSTALL_ROOT=`"$installationRoot`""
$installed = Start-Process msiexec.exe -ArgumentList $arguments -Wait -PassThru -NoNewWindow
if ($installed.ExitCode -ne 0) { throw "Windows installer failed with exit code $($installed.ExitCode)." }
$dynlex = Get-Item (Join-Path $installationRoot 'bin/dynlex.exe')
$registry = Get-Item -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\dynlex.exe'
if ($registry.GetValue('') -ne $dynlex.FullName) {
  throw "The system compiler's App Paths entry does not resolve to the installed executable."
}
$bin = $dynlex.DirectoryName
$machinePath = [Environment]::GetEnvironmentVariable('Path', 'Machine') -split ';'
if (@($machinePath | Where-Object { $_.TrimEnd('\') -eq $bin }).Count -ne 1) {
  throw "The system PATH must contain the installed compiler directory exactly once."
}
$portableName = (bash ./scripts/release-asset.sh name "windows-$Architecture-tar").Trim()
if ($LASTEXITCODE -ne 0) { throw "Could not resolve the Windows portable asset name." }
$portableArchive = Get-Item -LiteralPath "release-artifacts/windows/$portableName"
$portableRoot = Join-Path $env:RUNNER_TEMP 'DynLex portable'
New-Item -ItemType Directory -Path $portableRoot | Out-Null
& "$env:SystemRoot\System32\tar.exe" -xzf $portableArchive.FullName -C $portableRoot --no-same-owner
if ($LASTEXITCODE -ne 0) { throw "Could not extract the portable compiler." }
$portableCompiler = Join-Path $portableRoot 'bin/dynlex.exe'
./scripts/verify-windows-signature.ps1 -Path $portableCompiler
$portableVersion = & $portableCompiler --version
if ($LASTEXITCODE -ne 0 -or $portableVersion -ne (Get-Content 'metadata/VERSION' -Raw).Trim()) {
  throw "The relocated portable compiler did not report the release version."
}
$installedPayloadFiles = @(
  Get-ChildItem `
    -Path $installationRoot `
    -Recurse `
    -File `
    -Include "*.exe", "*.dll"
)
if ($installedPayloadFiles.Count -eq 0) {
  throw "The installed Windows payload contains no executable files."
}
./scripts/verify-windows-pe-files.ps1 `
  -Files $installedPayloadFiles.FullName `
  -Architecture $Architecture `
  -DynlexCommand $dynlex.FullName
./scripts/verify-windows-signature.ps1 -Path $installedPayloadFiles.FullName
$helpStdout = "$env:TEMP\\dynlex-smoke-windows-help.stdout.log"
$helpStderr = "$env:TEMP\\dynlex-smoke-windows-help.stderr.log"
$helpExit = -1
try {
  $helpProc = Start-Process -FilePath $dynlex.FullName -ArgumentList "--help" -Wait -PassThru -NoNewWindow -RedirectStandardOutput $helpStdout -RedirectStandardError $helpStderr
  $helpExit = $helpProc.ExitCode
} catch {
  Write-Host $_
  throw "dynlex --help launch failed"
}
if (Test-Path $helpStdout) { Get-Content $helpStdout | Write-Host }
if (Test-Path $helpStderr) { Get-Content $helpStderr | Write-Host }
if ($helpExit -ne 0) {
  throw "dynlex --help failed with exit code $helpExit"
}
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
if (Get-Command cc.exe -ErrorAction SilentlyContinue) {
  throw "Windows package smoke PATH unexpectedly contains an external C compiler."
}
$smokeRoot = Join-Path $env:RUNNER_TEMP "dynlex-package-smoke"
if (Test-Path $smokeRoot) {
  Remove-Item -Recurse -Force $smokeRoot
}
New-Item -ItemType Directory -Path $smokeRoot | Out-Null
$simpleExecutable = Join-Path $smokeRoot "simple.exe"
& $dynlex.FullName "tests/required/simple/main.dl" -o $simpleExecutable 2>&1 | Tee-Object -FilePath "$env:TEMP\\dynlex-smoke-windows-compile.log"
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $simpleExecutable)) {
  Get-Content "$env:TEMP\\dynlex-smoke-windows-compile.log" | Write-Host
  throw "Installed DynLex could not produce a native executable."
}
./scripts/verify-windows-pe-files.ps1 `
  -Files $simpleExecutable `
  -Architecture $Architecture `
  -DynlexCommand $dynlex.FullName
$simpleOutput = & $simpleExecutable
if (
  $LASTEXITCODE -ne 0 -or
  ($simpleOutput -join "`n") -ne (Get-Content "tests/required/simple/expected.txt" -Raw).TrimEnd()
) {
  throw "The executable produced by installed DynLex returned unexpected output."
}
$portableOutput = Join-Path $smokeRoot "portable-simple.exe"
& $portableCompiler "tests/required/simple/main.dl" -o $portableOutput
if ($LASTEXITCODE -ne 0) { throw "The portable DynLex compiler could not compile a simple program." }
$portableResult = & $portableOutput
if ($LASTEXITCODE -ne 0 -or $portableResult -ne $simpleOutput) {
  throw "The portable compiler output differs from the MSI compiler output."
}
$graphicsExecutable = Join-Path $smokeRoot "graphics.exe"
& $dynlex.FullName `
  "tests/integration/graphics_window_should_close_boolean/main.dl" `
  -o $graphicsExecutable 2>&1 |
  Tee-Object -FilePath "$env:TEMP\\dynlex-smoke-windows-graphics.log"
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $graphicsExecutable)) {
  Get-Content "$env:TEMP\\dynlex-smoke-windows-graphics.log" | Write-Host
  throw "Installed DynLex could not link a graphics executable."
}
if (@(Get-ChildItem -Path $smokeRoot -Filter "*.dll" -File).Count -eq 0) {
  throw "DynLex did not deploy the graphics runtime DLLs beside its output."
}
if (-not (Test-Path (Join-Path $smokeRoot "vulkan-1.dll") -PathType Leaf)) {
  throw "DynLex did not deploy the Vulkan loader beside its output."
}
$deployedRuntimeLibraries = @(
  Get-ChildItem -Path $smokeRoot -Filter "*.dll" -File
)
$graphicsPayloadFiles = @($graphicsExecutable) + @($deployedRuntimeLibraries.FullName)
./scripts/verify-windows-pe-files.ps1 `
  -Files $graphicsPayloadFiles `
  -Architecture $Architecture `
  -DynlexCommand $dynlex.FullName
./scripts/verify-windows-signature.ps1 `
  -Path $deployedRuntimeLibraries.FullName
& $graphicsExecutable
if ($LASTEXITCODE -ne 0) {
  throw "The graphics executable could not load its deployed runtime libraries."
}
$hiddenGraphicsExecutable = Join-Path $smokeRoot "graphics-hidden-window.exe"
& $dynlex.FullName `
  "tests/release/graphics_hidden_window_smoke.dl" `
  -o $hiddenGraphicsExecutable 2>&1 |
  Tee-Object -FilePath "$env:TEMP\\dynlex-smoke-windows-hidden-graphics.log"
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $hiddenGraphicsExecutable)) {
  Get-Content "$env:TEMP\\dynlex-smoke-windows-hidden-graphics.log" | Write-Host
  throw "Installed DynLex could not produce a hidden graphics executable."
}
& $hiddenGraphicsExecutable
if ($LASTEXITCODE -ne 0) {
  throw "The hidden graphics executable could not create an invisible window."
}
$fontExecutable = Join-Path $smokeRoot "font-link.exe"
& $dynlex.FullName `
  "tests/release/font_link_smoke.dl" `
  -o $fontExecutable 2>&1 |
  Tee-Object -FilePath "$env:TEMP\\dynlex-smoke-windows-font.log"
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $fontExecutable)) {
  Get-Content "$env:TEMP\\dynlex-smoke-windows-font.log" | Write-Host
  throw "Installed DynLex could not link a FreeType executable."
}
./scripts/verify-windows-pe-files.ps1 `
  -Files $fontExecutable `
  -Architecture $Architecture `
  -DynlexCommand $dynlex.FullName
& $fontExecutable
if ($LASTEXITCODE -ne 0) {
  throw "The FreeType executable could not load its deployed runtime libraries."
}
