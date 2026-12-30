param(
    [Parameter(Mandatory)][string]$InstallerPath,
    [Parameter(Mandatory)][string]$UpgradeInstallerPath,
    [Parameter(Mandatory)][string]$PublisherFp
)
$ErrorActionPreference = 'Stop'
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
try {
    # Simulate a clean standard-user PC: strip developer tooling, Tailscale, and RemoteVeins from PATH
    $env:LOCALAPPDATA = $localDir
    $env:APPDATA = $roamDir
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0"

    # 1. Verify signature before install
    $rc = Invoke-GuiWait $InstallerPath @('--verify', '--pin-publisher', $PublisherFp)
    if ($rc -ne 0) { throw "Installer verify failed (exit $rc)" }

    # 2. Tamper rejection test (flip 1 byte inside embedded payload)
    $tampered = Join-Path $sandbox 'tampered-setup.exe'
    $bytes = [IO.File]::ReadAllBytes($InstallerPath)
    $mid = [int]($bytes.Length / 2)
    $bytes[$mid] = $bytes[$mid] -bxor 0xFF
    [IO.File]::WriteAllBytes($tampered, $bytes)
    $rcTamper = Invoke-GuiWait $tampered @('--install', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase, '--pin-publisher', $PublisherFp)
    if ($rcTamper -eq 0) { throw 'Tampered installer unexpectedly succeeded!' }

    # 3. Clean install under isolated standard-user profile
    $rcInst = Invoke-GuiWait $InstallerPath @('--install', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase, '--pin-publisher', $PublisherFp)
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

    # 4. Create existing user configuration and verify UPGRADE preserves every byte
    $peersFile = Join-Path $installDir 'peers.json'
    $trustFile = Join-Path $installDir 'trust.json'
    $settingsFile = Join-Path $installDir 'settings.json'
    $peersContent = '{"peers":[{"name":"saved-pc","ip":"192.168.1.50","port":7443,"pin":"' + ('a' * 64) + '","codec":"auto","allow_input":false}]}'
    $trustContent = '{"peers":[]}'
    $settingsContent = '{"transport_mode":"direct_first","remote_veins_opt_in":false}'
    Set-Content -Encoding utf8 -NoNewline -LiteralPath $peersFile -Value $peersContent
    Set-Content -Encoding utf8 -NoNewline -LiteralPath $trustFile -Value $trustContent
    Set-Content -Encoding utf8 -NoNewline -LiteralPath $settingsFile -Value $settingsContent

    $rcUpg = Invoke-GuiWait $UpgradeInstallerPath @('--upgrade', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase, '--pin-publisher', $PublisherFp)
    if ($rcUpg -ne 0) { throw "Upgrade failed with exit $rcUpg" }
    if ((Get-Content -Raw -LiteralPath $peersFile) -ne $peersContent) { throw 'peers.json was modified during upgrade!' }
    if ((Get-Content -Raw -LiteralPath $trustFile) -ne $trustContent) { throw 'trust.json was modified during upgrade!' }
    if ((Get-Content -Raw -LiteralPath $settingsFile) -ne $settingsContent) { throw 'settings.json was modified during upgrade!' }
    if (-not (Test-Path (Join-Path $installDir 'releases\last-good.exe'))) { throw 'Upgrade did not preserve last-good.exe!' }
    $upgManifest = Get-Content -Raw -LiteralPath $manifestFile | ConvertFrom-Json
    if ($upgManifest.sequence -ne 3) { throw "Expected upgraded sequence 3, got $($upgManifest.sequence)" }

    # 5. Default uninstall removes binaries, shortcut, and registry keys while PRESERVING user config
    $rcUn = Invoke-GuiWait $uninstExe @('--uninstall', '--quiet', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)
    if ($rcUn -ne 0) { throw "Uninstall failed with exit $rcUn" }
    if (Test-Path $installedBin) { throw 'haemo.exe still present after uninstall' }
    if (Test-Path $shortcut) { throw 'Start Menu shortcut still present after uninstall' }
    if (Test-Path "HKCU:\$regBase\Uninstall\HumanDotPy.HaemoRemote") { throw 'Uninstall registry key still present' }
    if (Test-Path "HKCU:\$regBase\Classes\haemo") { throw 'haemo:// protocol key still present' }
    if ((Get-Content -Raw -LiteralPath $peersFile) -ne $peersContent) { throw 'User peers.json lost during default uninstall!' }

    # 6. Purge uninstall removes config when explicitly requested
    $rcPurge = Invoke-GuiWait $uninstExe @('--uninstall', '--quiet', '--purge-config', '--install-dir', $installDir, '--shortcut-dir', $shortcutDir, '--reg-base', $regBase)
    if ($rcPurge -ne 0) { throw "Purge uninstall failed with exit $rcPurge" }
    if (Test-Path $peersFile) { throw 'peers.json still present after --purge-config' }

    Write-Output 'PASS clean-device install, tamper rejection, standalone posture, config-preserving upgrade, HKCU uninstall + haemo:// registration, and purge uninstall'
} finally {
    $env:LOCALAPPDATA = $origLocal
    $env:APPDATA = $origAppData
    $env:PATH = $origPath
    if (Test-Path "HKCU:\$regBase") { Remove-Item -Recurse -Force "HKCU:\$regBase" -ErrorAction SilentlyContinue }
    if (Test-Path $sandbox) { Remove-Item -Recurse -Force $sandbox -ErrorAction SilentlyContinue }
}
