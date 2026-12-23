# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
#
# Installs an MSIX package the way a user's computer does, starts its program
# and removes it. For CI machines: needs an administrator, and makes Windows
# trust a certificate for the time of the test.
#
# Usage: install_msix.ps1 <package.msix> <identity name> <publisher> <program>
param([string]$Package, [string]$Name, [string]$Publisher, [string]$Program)
$ErrorActionPreference = "Stop"

$signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\signtool.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1
if (-not $signtool) { throw "no signtool" }
$cert = New-SelfSignedCertificate -Type Custom -Subject $Publisher -KeyUsage DigitalSignature `
    -CertStoreLocation "Cert:\CurrentUser\My" `
    -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3", "2.5.29.19={text}")
$file = Join-Path ([IO.Path]::GetTempPath()) "miyov-test.cer"
try {
    Export-Certificate -Cert $cert -FilePath $file | Out-Null
    Import-Certificate -FilePath $file -CertStoreLocation "Cert:\LocalMachine\TrustedPeople" | Out-Null
    & $signtool.FullName sign /q /fd SHA256 /sha1 $cert.Thumbprint $Package
    if ($LASTEXITCODE -ne 0) { throw "signtool failed" }
    Add-AppxPackage -Path $Package
    $installed = Get-AppxPackage -Name $Name
    if (-not $installed) { throw "the package is not installed" }
    # Not in AppData: Windows gives an MSIX app a private copy of that.
    $answer = Join-Path $env:PUBLIC "miyov-msix-answer.json"
    Remove-Item $answer -ErrorAction SilentlyContinue
    $process = Start-Process (Join-Path $installed.InstallLocation $Program) -ArgumentList "`"$answer`"" -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "the app failed: $($process.ExitCode)" }
    if (-not (Test-Path $answer)) { throw "the app did not run" }
    Get-Content $answer
    Remove-Item $answer
    Remove-AppxPackage $installed.PackageFullName
    Write-Host "MSIX: installed, started, removed"
} finally {
    Get-ChildItem "Cert:\LocalMachine\TrustedPeople" | Where-Object Thumbprint -eq $cert.Thumbprint | Remove-Item
    Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)"
    Remove-Item $file -ErrorAction SilentlyContinue
}
