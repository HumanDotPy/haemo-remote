param(
    [string]$Version = '0.2.0-alpha.2',
    [uint32]$Sequence = 2,
    [string]$Channel = 'haemo-stable',
    [string]$OutDir = '',
    [string]$CngKeyName = 'HaemoRemote-Installer-v1',
    [string]$AuthenticodeThumbprint = '',
    [string]$SignTool = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.19041.0\x64\signtool.exe',
    [string]$BloodBin = 'F:\blood26-tool\bin'
)
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutDir)) {
    $OutDir = Join-Path $repoRoot 'dist\installer'
}
New-Item -ItemType Directory -Force $OutDir | Out-Null

$env:PATH = "$BloodBin;$env:PATH"
$bloodExe = Join-Path $BloodBin 'blood.exe'
if (-not (Test-Path $bloodExe)) { throw "Pinned Blood compiler not found at $bloodExe" }
$verOut = (& $bloodExe --version | Out-String).Trim()
if ($verOut -notlike 'blood 0.0.26*') { throw "Refusing unpinned Blood compiler: expected 0.0.26, got '$verOut'" }
Write-Output "COMPILER=$verOut"

Push-Location (Join-Path $repoRoot 'native')
try {
    blood load .
    if ($LASTEXITCODE) { throw 'blood load native failed' }
    blood build -o (Join-Path $OutDir 'haemo.exe')
    if ($LASTEXITCODE) { throw 'blood build native failed' }
} finally { Pop-Location }

Push-Location (Join-Path $repoRoot 'installer')
try {
    blood load .
    if ($LASTEXITCODE) { throw 'blood load installer failed' }
    blood check
    if ($LASTEXITCODE) { throw 'blood check installer failed' }
    blood lint
    if ($LASTEXITCODE) { throw 'blood lint installer failed' }
    blood test
    if ($LASTEXITCODE) { throw 'blood test installer failed' }
    blood build -o (Join-Path $OutDir 'haemo-setup-stub.exe')
    if ($LASTEXITCODE) { throw 'blood build installer failed' }
} finally { Pop-Location }

$haemoExe = Join-Path $OutDir 'haemo.exe'
$stubExe = Join-Path $OutDir 'haemo-setup-stub.exe'
$setupExe = Join-Path $OutDir "HaemoRemote-Setup-$Version-x64.exe"

if (-not [string]::IsNullOrWhiteSpace($AuthenticodeThumbprint) -and (Test-Path $SignTool)) {
    & $SignTool sign /fd SHA256 /sha1 $AuthenticodeThumbprint $haemoExe
    if ($LASTEXITCODE) { throw 'Authenticode signing of haemo.exe failed' }
}

# Open existing per-user CNG ECDSA-P256 publisher signing key (zero cost, zero elevation).
# Refuse silently generating a brand-new untrusted key; the key MUST match the compiled-in trust anchor.
if (-not [Security.Cryptography.CngKey]::Exists($CngKeyName)) {
    throw "Publisher CNG key '$CngKeyName' does not exist. Create/provision the trusted publisher key and pin its SHA-256 in installer/src/main.blood before building release installers."
}
$cngKey = [Security.Cryptography.CngKey]::Open($CngKeyName)
try {
    $pubBlob = $cngKey.Export([Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob)
    if ($pubBlob.Length -ne 72) { throw "Unexpected ECCPUBLICBLOB length: $($pubBlob.Length)" }
    $sha256 = [Security.Cryptography.SHA256]::Create()
    try {
        $pubFp = ([BitConverter]::ToString($sha256.ComputeHash($pubBlob)) -replace '-', '').ToLowerInvariant()
        $payloadBytes = [IO.File]::ReadAllBytes($haemoExe)
        $payloadSha = ([BitConverter]::ToString($sha256.ComputeHash($payloadBytes)) -replace '-', '').ToLowerInvariant()
    } finally { $sha256.Dispose() }

    $instSrc = Get-Content -Raw -LiteralPath (Join-Path $repoRoot 'installer\src\main.blood')
    if (-not $instSrc.Contains($pubFp)) {
        throw "Signing key fingerprint '$pubFp' is not anchored in installer/src/main.blood (TRUSTED_PUBLISHER_FP_V1). Refusing to build an installer that cannot pass independent trust verification."
    }

    $pubBlobHex = ([BitConverter]::ToString($pubBlob) -replace '-', '').ToLowerInvariant()
    $manifestObj = [ordered]@{
        app_id         = 'HumanDotPy.HaemoRemote'
        product        = 'Haemo Remote'
        publisher      = 'HumanDotPy'
        version        = $Version
        channel        = $Channel
        sequence       = [uint64]$Sequence
        payload_size   = [uint64]$payloadBytes.Length
        payload_sha256 = $payloadSha
        pub_blob_hex   = $pubBlobHex
        publisher_fp   = $pubFp
    }
    $manifestJson = ($manifestObj | ConvertTo-Json -Compress)
    $manifestBytes = [Text.Encoding]::UTF8.GetBytes($manifestJson)

    $signedRegion = [IO.MemoryStream]::new()
    $bw = [IO.BinaryWriter]::new($signedRegion)
    $bw.Write($payloadBytes)
    $bw.Write($manifestBytes)
    $bw.Write([uint32]$manifestBytes.Length)
    $bw.Flush()
    $signedBytes = $signedRegion.ToArray()
    $bw.Dispose()
    $signedRegion.Dispose()

    $signer = [Security.Cryptography.ECDsaCng]::new($cngKey)
    try {
        $sig = $signer.SignData($signedBytes, [Security.Cryptography.HashAlgorithmName]::SHA256)
        if ($sig.Length -ne 64) { throw "Unexpected ECDSA signature size: $($sig.Length)" }
    } finally { $signer.Dispose() }

    $stubBytes = [IO.File]::ReadAllBytes($stubExe)
    $outStream = [IO.File]::Open($setupExe, [IO.FileMode]::Create)
    $outWriter = [IO.BinaryWriter]::new($outStream)
    try {
        $outWriter.Write($stubBytes)
        $outWriter.Write($signedBytes)
        $outWriter.Write($sig)
        $outWriter.Write([uint32]0x49535248) # MAGIC_HRSI
    } finally {
        $outWriter.Dispose()
        $outStream.Dispose()
    }
} finally {
    $cngKey.Dispose()
}

if (-not [string]::IsNullOrWhiteSpace($AuthenticodeThumbprint) -and (Test-Path $SignTool)) {
    & $SignTool sign /fd SHA256 /sha1 $AuthenticodeThumbprint $setupExe
    if ($LASTEXITCODE) { throw 'Authenticode signing of setup executable failed' }
}

# Self-verify using BOTH default independent trust anchor (no --pin-publisher) AND explicit narrowing pin.
$pDef = Start-Process -FilePath $setupExe -ArgumentList '--verify --quiet' -NoNewWindow -Wait -PassThru
if ($pDef.ExitCode -ne 0) { throw "Built installer default independent trust verification failed (exit $($pDef.ExitCode))" }
$pPin = Start-Process -FilePath $setupExe -ArgumentList "--verify --quiet --pin-publisher $pubFp" -NoNewWindow -Wait -PassThru
if ($pPin.ExitCode -ne 0) { throw "Built installer pinned verification failed (exit $($pPin.ExitCode))" }

$setupHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $setupExe).Hash.ToLowerInvariant()
$haemoHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $haemoExe).Hash.ToLowerInvariant()
Set-Content -Encoding ascii -LiteralPath (Join-Path $OutDir 'SHA256SUMS.txt') -Value @(
    "$setupHash *$(Split-Path -Leaf $setupExe)"
    "$haemoHash *haemo.exe"
)

# Emit MSIX-ready AppxManifest.xml populated with release version
$msixTemplate = Join-Path $PSScriptRoot 'AppxManifest.xml.template'
if (Test-Path $msixTemplate) {
    $msixVer = ($Version -replace '-.*$', '') + '.0'
    $xml = (Get-Content -Raw -LiteralPath $msixTemplate).Replace('__VERSION__', $msixVer)
    Set-Content -Encoding utf8 -LiteralPath (Join-Path $OutDir 'AppxManifest.xml') -Value $xml
}

Write-Output "BUILT_INSTALLER=$setupExe"
Write-Output "PUBLISHER_FP=$pubFp"
Write-Output "SETUP_SHA256=$setupHash"
Write-Output "HAEMO_SHA256=$haemoHash"
