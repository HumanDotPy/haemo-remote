#requires -Version 7.4
using namespace System.Security.Cryptography
using namespace System.Security.Cryptography.X509Certificates
param([Parameter(Mandatory)][string]$Application)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
. "$PSScriptRoot/PreviewVersion.ps1"

foreach ($bad in 'v0.2.0-alpha.5', '0.2.0', '0.2.0-alpha.0', '0.2.0-alpha.05', '0.2.0-alpha.65536', '0.2.0-alpha.6554', '65535.1.0-alpha.1') {
    try { $null = ConvertTo-HaemoPreviewVersion $bad } catch { continue }
    throw "Unexpectedly accepted version $bad"
}
if ((ConvertTo-HaemoPreviewVersion '0.2.0-alpha.5') -cne '1.2.0.50' -or
    (ConvertTo-HaemoPreviewVersion '0.2.0-alpha.5' -Revision 1) -cne '1.2.0.51' -or
    [version](ConvertTo-HaemoPreviewVersion '0.2.0-alpha.5' -Revision 9) -ge [version](ConvertTo-HaemoPreviewVersion '0.2.0-alpha.6') -or
    [version](ConvertTo-HaemoPreviewVersion '0.2.0-alpha.10') -le [version](ConvertTo-HaemoPreviewVersion '0.2.0-alpha.9')) {
    throw 'Alpha version mapping or ordering changed.'
}

$tmp = [IO.Directory]::CreateTempSubdirectory('haemo-preview-test-').FullName
$rsa = $cert = $null
try {
    $build = "$PSScriptRoot/Build-HaemoPreview.ps1"
    $base = 'https://example.invalid/preview'
    foreach ($bad in 'http://example.invalid', 'https://host.example', "$base/", "$base/../other", "$base#x", "$base%22", "${base}?q", 'https://a@b.invalid') {
        try { & $build -Application $Application -OutDir "$tmp/out" -FeedBase $bad -OfflineTest }
        catch {
            if ($_.Exception.Message -notmatch 'canonical HTTPS|reserved .invalid') { throw }
            continue
        }
        throw "Unexpectedly accepted feed $bad"
    }
    # Exercise MSIX signing with a five-minute throwaway key. Never register or trust it.
    $rsa = [RSA]::Create(2048)
    $req = [CertificateRequest]::new('CN=HumanDotPy', $rsa, [HashAlgorithmName]::SHA256, [RSASignaturePadding]::Pkcs1)
    $oids = [OidCollection]::new()
    $null = $oids.Add([Oid]::new('1.3.6.1.5.5.7.3.3'))
    $req.CertificateExtensions.Add([X509EnhancedKeyUsageExtension]::new($oids, $true))
    $req.CertificateExtensions.Add([X509BasicConstraintsExtension]::new($false, $false, 0, $true))
    $req.CertificateExtensions.Add([X509KeyUsageExtension]::new([X509KeyUsageFlags]::DigitalSignature, $true))
    $cert = $req.CreateSelfSigned([DateTimeOffset]::Now.AddMinutes(-1), [DateTimeOffset]::Now.AddMinutes(5))
    [IO.File]::WriteAllBytes("$tmp/fixture.pfx", $cert.Export([X509ContentType]::Pfx))
    $prior = [version]"0.0.0.0"
    foreach ($revision in 0,1) {
        & $build -Application $Application -OutDir "$tmp/out-$revision" -FeedBase $base -OfflineTest -Revision $revision
        [xml]$doc = Get-Content -Raw -LiteralPath "$tmp/out-$revision/HaemoPreview.appinstaller"
        $feed = $doc.AppInstaller
        $main = $feed.MainPackage
        $expected = ConvertTo-HaemoPreviewVersion (Get-Content -Raw "$PSScriptRoot/../VERSION").Trim() -Revision $revision
        if ([version]$expected -le $prior) { throw 'Trial upgrade did not increase the version.' }
        $prior = [version]$expected
        $name = "HaemoPreview-$expected.msix"
        if ($feed.NamespaceURI -cne 'http://schemas.microsoft.com/appx/appinstaller/2018' -or
            $feed.Uri -cne "$base/HaemoPreview.appinstaller" -or $feed.Version -cne $expected -or
            $feed.ChildNodes.Count -ne 1 -or $main.Uri -cne "$base/$name") {
            throw 'Invalid descriptor or unexpected update policy.'
        }
        $tools = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin/10.0.26100.0/x64'
        & "$tools/makeappx.exe" unpack /p "$tmp/out-$revision/$name" /d "$tmp/unpacked-$revision"
        [xml]$manifest = Get-Content -Raw -LiteralPath "$tmp/unpacked-$revision/AppxManifest.xml"
        $identity = $manifest.Package.Identity
        foreach ($key in 'Name', 'Publisher', 'ProcessorArchitecture', 'Version') {
            if ($main.$key -cne $identity.$key) { throw "Mismatched package $key" }
        }
        if ($identity.Name -cne 'HumanDotPy.HaemoRemote.Preview' -or $identity.Publisher -cne 'CN=HumanDotPy' -or
            $identity.Version -cne $expected -or $identity.ProcessorArchitecture -cne 'x64' -or
            $manifest.Package.Applications.Application.Extensions -or $manifest.Package.Capabilities.ChildNodes.Count -ne 1 -or
            $manifest.Package.Capabilities.Capability.Name -cne 'runFullTrust') {
            throw 'Unexpected preview identity, protocol registration or capabilities.'
        }
        if ((Get-FileHash -LiteralPath $Application).Hash -ne (Get-FileHash "$tmp/unpacked-$revision/bin/haemo.exe").Hash) {
            throw 'Packaged application changed.'
        }
        $helper = [IO.File]::ReadAllBytes("$tmp/unpacked-$revision/bin/HaemoUpdate.exe")
        if (![Text.Encoding]::Unicode.GetString($helper).Contains($feed.Uri)) { throw 'Missing feed pin in companion.' }
        Write-Host "PASS offline MSIX $expected, feed pin, identity, payload and invalid inputs"

        & "$tools/signtool.exe" sign /fd SHA256 /f "$tmp/fixture.pfx" "$tmp/out-$revision/$name"
        $archive = [IO.Compression.ZipFile]::OpenRead("$tmp/out-$revision/$name")
        try {
            $ms = [IO.MemoryStream]::new()
            $archive.GetEntry('AppxSignature.p7x').Open().CopyTo($ms)
            $bytes = $ms.ToArray()
            $cms = [Pkcs.SignedCms]::new()
            $cms.Decode([byte[]]$bytes[4..($bytes.Length - 1)])
            if ($cms.SignerInfos[0].Certificate.Thumbprint -ne $cert.Thumbprint) { throw 'Wrong test signer' }
            $cms.CheckSignature($true)
            Write-Host 'PASS disposable test signer, MSIX signature present and CMS signature valid'
        } finally { $archive.Dispose() }
    }
} finally {
    if ($cert) { $cert.Dispose() }
    if ($rsa) { $rsa.Dispose() }
    Remove-Item -LiteralPath $tmp -Recurse -Force
}
