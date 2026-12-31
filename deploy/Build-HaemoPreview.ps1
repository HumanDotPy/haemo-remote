#requires -Version 7.4
# Private test channel only. Supply the x64 haemo.exe produced by the pinned native build.
[CmdletBinding(DefaultParameterSetName='Signed')]
param(
    [Parameter(Mandatory)][string]$Application,
    [Parameter(Mandatory)][string]$FeedBase,
    [Parameter(Mandatory)][string]$OutDir,
    [ValidateRange(0,9)][int]$Revision = 0,
    [Parameter(Mandatory, ParameterSetName='Signed')][ValidatePattern('^[0-9A-Fa-f]{40}$')][string]$Thumbprint,
    [Parameter(Mandatory, ParameterSetName='Offline')][switch]$OfflineTest
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$root = Split-Path $PSScriptRoot
$version = (Get-Content -Raw -LiteralPath "$root/VERSION").Trim()
# Reject non-canonical URLs before interpolating into either XML or a C++ string.
if ($FeedBase -cnotmatch '\Ahttps://[a-z0-9-]+(?:\.[a-z0-9-]+)+(?:/[A-Za-z0-9_-][A-Za-z0-9._-]*)*\z' -or
    ([uri]$FeedBase).HostNameType -ne 'Dns' -or ([uri]$FeedBase).AbsoluteUri.TrimEnd('/') -cne $FeedBase) {
    throw 'Use a canonical HTTPS DNS feed base without credentials, port, query or trailing slash.'
}
if ($PSCmdlet.ParameterSetName -eq 'Offline' -and (!$OfflineTest -or !([uri]$FeedBase).Host.EndsWith('.invalid'))) {
    throw 'Offline fixtures require a reserved .invalid host.'
}
. "$PSScriptRoot/PreviewVersion.ps1"
$msixVersion = ConvertTo-HaemoPreviewVersion $version -Revision $Revision
$feed = "$FeedBase/HaemoPreview.appinstaller"
$name = "HaemoPreview-$msixVersion.msix"
$applicationPath = (Get-Item -LiteralPath $Application).FullName
$pe = [System.Reflection.PortableExecutable.PEReader]::new([IO.File]::OpenRead($applicationPath))
try {
    if ($pe.PEHeaders.CoffHeader.Machine -ne 'Amd64' -or !$pe.PEHeaders.PEHeader -or $pe.PEHeaders.IsDll) {
        throw 'Expected an x64 application.'
    }
} finally { $pe.Dispose() }

$sdk = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10'
$tools = "$sdk/bin/10.0.26100.0/x64"
# Use the compiler paired with the installed STL, independent of the runner's LLVM.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'MSVC x64 build tools are required.' }
$vcVersion = (Get-Content -Raw -LiteralPath "$vs/VC/Auxiliary/Build/Microsoft.VCToolsVersion.default.txt").Trim()
$vc = "$vs/VC/Tools/MSVC/$vcVersion"
$inc = "$sdk/Include/10.0.26100.0"
$lib = "$sdk/Lib/10.0.26100.0"
$includes = @("$vc/include", "$inc/ucrt", "$inc/shared", "$inc/um", "$inc/winrt", "$inc/cppwinrt") |
    ForEach-Object { "/external:I$_" }
$out = (New-Item -ItemType Directory -Path $OutDir).FullName
$tmp = [IO.Directory]::CreateTempSubdirectory('haemo-msix-').FullName
try {
    $layout = "$tmp/package"
    $null = New-Item -ItemType Directory -Path "$layout/bin", "$layout/assets"
    Copy-Item -LiteralPath $applicationPath -Destination "$layout/bin/haemo.exe"
    Copy-Item -LiteralPath "$root/native/assets/haemo-512.png" -Destination "$layout/assets"
    $template = Get-Content -Raw -LiteralPath "$PSScriptRoot/AppxManifest.xml.template"
    [xml]$manifest = $template.Replace('__VERSION__', $msixVersion)
    $manifest.Package.Identity.Name = 'HumanDotPy.HaemoRemote.Preview'
    $manifest.Package.Properties.DisplayName = 'Haemo Remote Preview'
    $app = $manifest.Package.Applications.Application
    $app.VisualElements.DisplayName = 'Haemo Remote Preview'
    # Keep the existing standalone haemo:// registration for the entire trial.
    $null = $app.RemoveChild($app.Extensions)
    $manifest.Save("$layout/AppxManifest.xml")

    Set-Content -LiteralPath "$tmp/HaemoFeed.h" -Encoding ascii -Value ('constexpr wchar_t previewFeed[] = L"' + $feed + '";')
    Push-Location $tmp
    try {
        & "$vc/bin/Hostx64/x64/cl.exe" /nologo /std:c++20 /EHsc /permissive- /MT /O1 /W4 /WX /external:W0 @includes `
            "/I$tmp" "/Fe:$layout/bin/HaemoUpdate.exe" "$PSScriptRoot/HaemoUpdate.cpp" /link /subsystem:windows `
            "/libpath:$vc/lib/x64" "/libpath:$lib/ucrt/x64" "/libpath:$lib/um/x64" windowsapp.lib user32.lib
    } finally { Pop-Location }
    & "$tools/makeappx.exe" pack /d $layout /p "$tmp/$name" /h SHA256
    if (!$OfflineTest) {
        # SignTool selects an existing code signing certificate. No trust store changes.
        & "$tools/signtool.exe" sign /sha1 $Thumbprint /fd SHA256 "$tmp/$name"
        & "$tools/signtool.exe" verify /pa "$tmp/$name"
    }
    $identity = $manifest.Package.Identity
    @"
<?xml version="1.0" encoding="utf-8"?>
<AppInstaller xmlns="http://schemas.microsoft.com/appx/appinstaller/2018" Version="$msixVersion" Uri="$feed">
  <MainPackage Name="$($identity.Name)" Publisher="$($identity.Publisher)" Version="$msixVersion" ProcessorArchitecture="x64" Uri="$FeedBase/$name" />
</AppInstaller>
"@ | Set-Content -Encoding utf8NoBOM -LiteralPath "$tmp/HaemoPreview.appinstaller"
    Copy-Item -LiteralPath "$tmp/$name", "$tmp/HaemoPreview.appinstaller" -Destination $out
} finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force
}
