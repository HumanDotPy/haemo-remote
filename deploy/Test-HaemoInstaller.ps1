param(
    [Parameter(Mandatory)][string]$InstallerPath,
    [string]$UpgradeInstallerPath = '',
    [Parameter(Mandatory)][string]$PublisherFp,
    [string]$WrongChannelInstallerPath = '',
    [string]$StubExePath = '',
    [string]$PayloadBinPath = ''
)
$ErrorActionPreference = 'Stop'
$singleBundle = !$UpgradeInstallerPath
if ($singleBundle) { $UpgradeInstallerPath = $InstallerPath }
foreach ($item in $InstallerPath, $UpgradeInstallerPath, $WrongChannelInstallerPath, $StubExePath, $PayloadBinPath) {
    if ($item -and !(Test-Path -LiteralPath $item -PathType Leaf)) { throw "Missing test input $item" }
}
$id = [Guid]::NewGuid().ToString('N').Substring(0, 12)
$sandbox = Join-Path $env:TEMP "haemo-clean-test-$id"
$localDir = Join-Path $sandbox 'LocalAppData'
$roamDir = Join-Path $sandbox 'RoamingAppData'
$installDir = Join-Path $localDir 'HaemoRemote'
$shortcutDir = Join-Path $roamDir 'Microsoft\Windows\Start Menu\Programs'
$regBase = "Software\HumanDotPy\HaemoInstallerTest_$id"
New-Item -ItemType Directory -Force $localDir, $roamDir, $shortcutDir | Out-Null

function Invoke-GuiWait([string]$Exe, [string[]]$ArgList) {
    $quoted = $ArgList | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }
    $p = Start-Process -FilePath $Exe -ArgumentList ($quoted -join ' ') -NoNewWindow -Wait -PassThru
    return $p.ExitCode
}

$origLocal = $env:LOCALAPPDATA
$origAppData = $env:APPDATA
$origPath = $env:PATH
$attackerKeyName = "HaemoAttackerTest-$id"
try {
    # Simulate a clean standard-user PC: strip developer tooling, Tailscale, and RemoteVeins from PATH
    $env:LOCALAPPDATA = $localDir
    $env:APPDATA = $roamDir
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0"

    # 1. Default independent verification (WITHOUT passing --pin-publisher) AND pinned narrowing
    $rcDef = Invoke-GuiWait $InstallerPath @('--verify', '--quiet')
    if ($rcDef -ne 0) { throw "Default independent --verify failed (exit $rcDef)" }
    $rcPin = Invoke-GuiWait $InstallerPath @('--verify', '--quiet', '--pin-publisher', $PublisherFp)
    if ($rcPin -ne 0) { throw "Pinned --verify failed (exit $rcPin)" }

    # 2. Adversarial attacker-key re-sign test: validly sign a payload with an untrusted CNG ECDSA-P256 key!
    if (-not [string]::IsNullOrWhiteSpace($StubExePath) -and (Test-Path $StubExePath) -and -not [string]::IsNullOrWhiteSpace($PayloadBinPath) -and (Test-Path $PayloadBinPath)) {
        $kp = [Security.Cryptography.CngKeyCreationParameters]::new()
        $kp.ExportPolicy = [Security.Cryptography.CngExportPolicies]::None
        $atkKey = [Security.Cryptography.CngKey]::Create([Security.Cryptography.CngAlgorithm]::ECDsaP256, $attackerKeyName, $kp)
        try {
            $atkPub = $atkKey.Export([Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob)
            $sha = [Security.Cryptography.SHA256]::Create()
            try {
                $atkFp = ([BitConverter]::ToString($sha.ComputeHash($atkPub)) -replace '-', '').ToLowerInvariant()
                $pBytes = [IO.File]::ReadAllBytes($PayloadBinPath)
                $pSha = ([BitConverter]::ToString($sha.ComputeHash($pBytes)) -replace '-', '').ToLowerInvariant()
            } finally { $sha.Dispose() }
            $atkManifestObj = [ordered]@{
                app_id         = 'HumanDotPy.HaemoRemote'
                product        = 'Haemo Remote'
                publisher      = 'HumanDotPy'
                version        = '9.9.9-attacker'
                channel        = 'haemo-stable'
                sequence       = [uint64]99
                payload_size   = [uint64]$pBytes.Length
                payload_sha256 = $pSha
                pub_blob_hex   = ([BitConverter]::ToString($atkPub) -replace '-', '').ToLowerInvariant()
                publisher_fp   = $atkFp
            }
            $mBytes = [Text.Encoding]::UTF8.GetBytes(($atkManifestObj | ConvertTo-Json -Compress))
            $ms = [IO.MemoryStream]::new()
            $bw = [IO.BinaryWriter]::new($ms)
            $bw.Write($pBytes); $bw.Write($mBytes); $bw.Write([uint32]$mBytes.Length); $bw.Flush()
            $signedBytes = $ms.ToArray()
            $bw.Dispose(); $ms.Dispose()
            $signer = [Security.Cryptography.ECDsaCng]::new($atkKey)
            try { $atkSig = $signer.SignData($signedBytes, [Security.Cryptography.HashAlgorithmName]::SHA256) } finally { $signer.Dispose() }

            $atkSetup = Join-Path $sandbox 'attacker-resigned-setup.exe'
            $stubBytes = [IO.File]::ReadAllBytes($StubExePath)
            $os = [IO.File]::Open($atkSetup, [IO.FileMode]::Create)
            $ow = [IO.BinaryWriter]::new($os)
            try { $ow.Write($stubBytes); $ow.Write($signedBytes); $ow.Write($atkSig); $ow.Write([uint32]0x49535248) } finally { $ow.Dispose(); $os.Dispose() }

            # Must FAIL default --verify, default --install, AND --install --pin-publisher <attacker_fp>!
            if ((Invoke-GuiWait $atkSetup @('--verify', '--quiet')) -eq 0) { throw 'Attacker re-signed bundle passed default --verify!' }
            if ((Invoke-GuiWait $atkSetup @('--install', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)) -eq 0) {
                throw 'Attacker re-signed bundle passed default --install!'
            }
            if ((Invoke-GuiWait $atkSetup @('--install', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase, '--pin-publisher', $atkFp)) -eq 0) {
                throw 'Attacker re-signed bundle passed --install with --pin-publisher override!'
            }
            if (Test-Path (Join-Path $installDir 'bin\haemo.exe')) { throw 'Attacker bundle mutated install dir!' }
        } finally {
            $atkKey.Delete()
            $atkKey.Dispose()
        }
    }

    # 3. Unsigned --payload bypass MUST be refused with zero disk/registry mutation
    if (-not [string]::IsNullOrWhiteSpace($PayloadBinPath) -and (Test-Path $PayloadBinPath)) {
        $rcPay = Invoke-GuiWait $InstallerPath @('--install', '--quiet', '--payload', $PayloadBinPath, '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)
        if ($rcPay -eq 0) { throw 'Unsigned --payload bypass unexpectedly succeeded!' }
        if (Test-Path (Join-Path $installDir 'bin\haemo.exe')) { throw '--payload bypass mutated install dir!' }
        if (Test-Path "HKCU:\$regBase") { throw '--payload bypass mutated registry!' }
    }

    # 4. Tamper rejection test (flip 1 byte inside embedded payload) using DEFAULT invocation
    $tampered = Join-Path $sandbox 'tampered-setup.exe'
    $bytes = [IO.File]::ReadAllBytes($InstallerPath)
    $mid = [int]($bytes.Length / 2)
    $bytes[$mid] = $bytes[$mid] -bxor 0xFF
    [IO.File]::WriteAllBytes($tampered, $bytes)
    $rcTamper = Invoke-GuiWait $tampered @('--install', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)
    if ($rcTamper -eq 0) { throw 'Tampered installer unexpectedly succeeded!' }

    # 5. Clean install under isolated standard-user profile using DEFAULT independent anchor (no --pin-publisher)
    $rcInst = Invoke-GuiWait $InstallerPath @('--install', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)
    if ($rcInst -ne 0) { throw "Clean install failed with exit $rcInst" }

    $installedBin = Join-Path $installDir 'bin\haemo.exe'
    $uninstExe = Join-Path $installDir 'Uninstall-HaemoRemote.exe'
    $shortcut = Join-Path $shortcutDir 'Haemo Remote.lnk'
    $manifestFile = Join-Path $installDir 'install-manifest.json'
    if (-not (Test-Path $installedBin)) { throw 'Missing installed haemo.exe' }
    if (-not (Test-Path $uninstExe)) { throw 'Missing Uninstall-HaemoRemote.exe' }
    if (-not (Test-Path $shortcut)) { throw 'Missing Start Menu shortcut' }
    if (-not (Test-Path $manifestFile)) { throw 'Missing install-manifest.json' }

    # Verify HKCU Uninstall + haemo:// protocol handler registration
    $unReg = Get-ItemProperty "HKCU:\$regBase\Uninstall\HumanDotPy.HaemoRemote"
    if ($unReg.DisplayName -ne 'Haemo Remote' -or $unReg.Publisher -ne 'HumanDotPy') { throw 'Uninstall registry metadata mismatch' }
    $protoCmd = (Get-ItemProperty "HKCU:\$regBase\Classes\haemo\shell\open\command").'(default)'
    if ($protoCmd -notlike '*haemo.exe*--open-url*') { throw "haemo:// handler mismatch: $protoCmd" }

    # Verify standalone default posture (no mesh/fs/agent/compute/admin grants, no Tailscale/RemoteVeins required)
    $contract = (& $installedBin mesh-contract | Out-String).Trim()
    if ($LASTEXITCODE -ne 0 -or (-not $contract.Contains('"defaultMode":"attended_support"')) -or (-not $contract.Contains('"grants":[]'))) {
        throw "Standalone posture check failed: $contract"
    }

    # 6. Same-sequence REPLAY rejection test
    $origManifestRaw = Get-Content -Raw -LiteralPath $manifestFile
    $rcReplay = Invoke-GuiWait $InstallerPath @('--upgrade', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)
    if ($rcReplay -eq 0) { throw 'Same-sequence replay unexpectedly succeeded!' }
    if ((Get-Content -Raw -LiteralPath $manifestFile) -ne $origManifestRaw) { throw 'Replay attempt mutated install-manifest.json!' }

    # 7. Verify upgrade and config preservation preserves every byte
    $peersFile = Join-Path $installDir 'peers.json'
    $trustFile = Join-Path $installDir 'trust.json'
    $settingsFile = Join-Path $installDir 'settings.json'
    $peersContent = '{"peers":[{"name":"saved-pc","ip":"192.168.1.50","port":7443,"pin":"' + ('a' * 64) + '","codec":"auto","allow_input":false}]}'
    $trustContent = '{"peers":[]}'
    $settingsContent = '{"transport_mode":"direct_first","remote_veins_opt_in":false}'
    Set-Content -Encoding utf8 -NoNewline -LiteralPath $peersFile -Value $peersContent
    Set-Content -Encoding utf8 -NoNewline -LiteralPath $trustFile -Value $trustContent
    Set-Content -Encoding utf8 -NoNewline -LiteralPath $settingsFile -Value $settingsContent

    # For a single release, vary only the disposable profile's installed record.
    # The setup binary, signed manifest and embedded application remain untouched.
    $baseline = $origManifestRaw | ConvertFrom-Json
    if ($singleBundle) {
        if ($baseline.sequence -lt 2) { throw 'Upgrade fixture requires sequence >= 2' }
        $baseline.sequence--
        $baseline | ConvertTo-Json -Compress | Set-Content -NoNewline -LiteralPath $manifestFile
        Write-Output 'Testing signed release against synthetic prior and later install records'
    }
    $rcUpg = Invoke-GuiWait $UpgradeInstallerPath @('--upgrade', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)
    if ($rcUpg -ne 0) { throw "Upgrade failed with exit $rcUpg" }
    if ((Get-Content -Raw -LiteralPath $peersFile) -ne $peersContent) { throw 'peers.json was modified during upgrade!' }
    if ((Get-Content -Raw -LiteralPath $trustFile) -ne $trustContent) { throw 'trust.json was modified during upgrade!' }
    if ((Get-Content -Raw -LiteralPath $settingsFile) -ne $settingsContent) { throw 'settings.json was modified during upgrade!' }
    if (-not (Test-Path (Join-Path $installDir 'releases\last-good.exe'))) { throw 'Upgrade did not preserve last-good.exe!' }
    $upgManifestRaw = Get-Content -Raw -LiteralPath $manifestFile
    $upgManifest = $upgManifestRaw | ConvertFrom-Json
    if ($upgManifest.sequence -le $baseline.sequence) { throw 'Upgrade failed to advance sequence' }
    if ($singleBundle -and $upgManifest.sequence -ne ($baseline.sequence + 1)) { throw 'Incorrect release sequence' }
    $upgBinHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $installedBin).Hash

    if ($upgBinHash -ne $upgManifest.payload_sha256) { throw 'Installed executable hash mismatch' }
    $link = (New-Object -ComObject WScript.Shell).CreateShortcut($shortcut)
    if ($link.TargetPath -ne $installedBin) { throw 'Incorrect Start Menu launch path' }
    if ($singleBundle) {
        $later = $upgManifestRaw | ConvertFrom-Json
        $later.sequence++
        $later | ConvertTo-Json -Compress | Set-Content -NoNewline -LiteralPath $manifestFile
        $upgManifestRaw = Get-Content -Raw -LiteralPath $manifestFile
    }
    # 8. Reject downgrade without changing user state
    $rcDown = Invoke-GuiWait $InstallerPath @('--upgrade', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)
    if ($rcDown -eq 0) { throw 'Downgrade unexpectedly succeeded!' }
    if ((Get-Content -Raw -LiteralPath $manifestFile) -ne $upgManifestRaw) { throw 'Downgrade attempt mutated install-manifest.json!' }
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $installedBin).Hash -ne $upgBinHash) { throw 'Downgrade attempt mutated haemo.exe!' }
    if ((Get-Content -Raw -LiteralPath $peersFile) -ne $peersContent) { throw 'Downgrade attempt mutated peers.json!' }

    # 9. WRONG-CHANNEL rejection test (higher seq on different channel MUST fail with zero mutation)
    if ($singleBundle -and $WrongChannelInstallerPath) {
        $upgManifest | ConvertTo-Json -Compress | Set-Content -NoNewline -LiteralPath $manifestFile
        $upgManifestRaw = Get-Content -Raw -LiteralPath $manifestFile
    }
    if ($singleBundle -and !$WrongChannelInstallerPath) {
        $baseline.channel = 'isolated-test-channel'
        $baseline | ConvertTo-Json -Compress | Set-Content -NoNewline -LiteralPath $manifestFile
        $upgManifestRaw = Get-Content -Raw -LiteralPath $manifestFile
        $WrongChannelInstallerPath = $InstallerPath
    }
    if ($WrongChannelInstallerPath) {
        $rcChan = Invoke-GuiWait $WrongChannelInstallerPath @('--upgrade', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)
        if ($rcChan -eq 0) { throw 'Wrong-channel install unexpectedly succeeded!' }
        if ((Get-Content -Raw -LiteralPath $manifestFile) -ne $upgManifestRaw) { throw 'Wrong-channel attempt mutated install-manifest.json!' }
        if ((Get-FileHash -Algorithm SHA256 -LiteralPath $installedBin).Hash -ne $upgBinHash) { throw 'Wrong-channel attempt mutated haemo.exe!' }
    }

    if ($singleBundle) { $upgManifest | ConvertTo-Json -Compress | Set-Content -NoNewline -LiteralPath $manifestFile }

    # 10. Default uninstall removes binaries, shortcut, and registry keys while PRESERVING user config
    $rcUn = Invoke-GuiWait $uninstExe @('--uninstall', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)
    if ($rcUn -ne 0) { throw "Uninstall failed with exit $rcUn" }
    if (Test-Path $installedBin) { throw 'haemo.exe still present after uninstall' }
    if (Test-Path $shortcut) { throw 'Start Menu shortcut still present after uninstall' }
    if (Test-Path "HKCU:\$regBase\Uninstall\HumanDotPy.HaemoRemote") { throw 'Uninstall registry key still present' }
    if (Test-Path "HKCU:\$regBase\Classes\haemo") { throw 'haemo:// protocol key still present' }
    if ((Get-Content -Raw -LiteralPath $peersFile) -ne $peersContent) { throw 'User peers.json lost during default uninstall!' }

    # 11. Purge uninstall removes config when explicitly requested
    $rcPurge = Invoke-GuiWait $uninstExe @('--uninstall', '--quiet', '--purge-config', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)
    if ($rcPurge -ne 0) { throw "Purge uninstall failed with exit $rcPurge" }
    if (Test-Path $peersFile) { throw 'peers.json still present after --purge-config' }

    Write-Output 'PASS installer lifecycle, signature and monotonicity checks'
} finally {
    $env:LOCALAPPDATA = $origLocal
    $env:APPDATA = $origAppData
    $env:PATH = $origPath
    if ([Security.Cryptography.CngKey]::Exists($attackerKeyName)) {
        try { $k = [Security.Cryptography.CngKey]::Open($attackerKeyName); $k.Delete(); $k.Dispose() } catch {}
    }
    if (Test-Path "HKCU:\$regBase") { Remove-Item -Recurse -Force "HKCU:\$regBase" -ErrorAction SilentlyContinue }
    if (Test-Path $sandbox) { Remove-Item -Recurse -Force $sandbox -ErrorAction SilentlyContinue }
}
