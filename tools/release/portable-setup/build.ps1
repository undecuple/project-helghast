# SPDX-License-Identifier: MIT

param([Parameter(Mandatory = $true)][string]$PortableRoot)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $PortableRoot).Path
$compiler = Join-Path $env:WINDIR 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
$script = Join-Path $root 'kz3-setup/release/firstrun.py'
if (!(Test-Path -LiteralPath $script)) {
    throw 'PortableRoot must point to an extracted Project Helghast portable ZIP.'
}

$data = Join-Path $root 'helghast-setup'
$locales = Join-Path $data 'locales'
New-Item -ItemType Directory -Force -Path $locales | Out-Null
$destination = Join-Path $root 'Helghast Setup.exe'
$stage = Join-Path $data ('setup-' + [Guid]::NewGuid().ToString('N') + '.exe')
$response = $stage + '.rsp'

Push-Location -LiteralPath $PSScriptRoot
try {
    Set-Content -LiteralPath $response -Encoding Unicode -Value @(
        ('/out:"' + $stage + '"'),
        '/win32manifest:window.manifest',
        '/resource:header.png,Helghast.Setup.Header.png',
        '/win32icon:setup.ico'
    )
    & $compiler /nologo /codepage:65001 /target:winexe /platform:x64 /optimize+ /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:System.Web.Extensions.dll "@$response" SetupWindow.cs FolderPicker.cs InputsValidation.cs LanguageCatalog.cs LogScrollBar.cs
    if ($LASTEXITCODE -ne 0) { throw "C# compiler exited with code $LASTEXITCODE" }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'locales/es.po') -Destination $locales
    if (Test-Path -LiteralPath $destination) {
        [IO.File]::Replace($stage, $destination, [NullString]::Value)
    } else {
        [IO.File]::Move($stage, $destination)
    }
} finally {
    foreach ($file in @($response, $stage)) {
        if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file }
    }
    Pop-Location
}
