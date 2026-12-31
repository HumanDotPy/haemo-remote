param([Parameter(Mandatory)][string]$HostExe)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$exe = (Resolve-Path -LiteralPath $HostExe).Path
$root = Join-Path ([IO.Path]::GetTempPath()) ("haemo-consent-" + [guid]::NewGuid().ToString("N"))
$null = New-Item -ItemType Directory -Path $root
$proc = $null
try {
    clang "$PSScriptRoot/test-banner.c" -o "$root/banner.exe" -luser32 -lgdi32 -lws2_32 -lcomdlg32 -lshell32 -ladvapi32 -ldwmapi
    & "$root/banner.exe"
    clang "$PSScriptRoot/test-consent-client.c" "$PSScriptRoot/../native/platform/win32/win_schannel.c" -o "$root/client.exe" -lws2_32 -lsecur32 -lcrypt32 -lncrypt -lbcrypt -luser32 -ladvapi32
    $psi = [Diagnostics.ProcessStartInfo]::new($exe)
    $psi.WorkingDirectory = $root
    $psi.Environment['LOCALAPPDATA'] = $root
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.Arguments = 'host --bind 127.0.0.1 --port 0 --auto-approve --trust trust.json --mesh-policy policy.json --audit audit.jsonl'
    $proc = [Diagnostics.Process]::Start($psi)
    $line = $proc.StandardOutput.ReadLineAsync().WaitAsync([TimeSpan]::FromSeconds(15)).GetAwaiter().GetResult()
    if ($line -notmatch 'listening on 127\.0\.0\.1:(\d+)') { throw "Unexpected test host response $line" }
    $port = $Matches[1]
    $line = $proc.StandardOutput.ReadLineAsync().WaitAsync([TimeSpan]::FromSeconds(5)).GetAwaiter().GetResult()
    if ($line -notmatch '^host_fingerprint=([a-f0-9]{64})$') { throw "Missing test host pin" }
    & "$root/client.exe" $port $Matches[1] $proc.Id
    if (!$proc.WaitForExit(5000) -or $proc.ExitCode) { throw 'Host failed to close' }
    if (!(Select-String -LiteralPath "$root/audit.jsonl" -SimpleMatch 'host_banner_unavailable' -Quiet)) { throw 'Missing revocation audit' }
    Write-Host 'PASS audited consent loss'
} finally {
    if ($null -ne $proc) {
        if (!$proc.HasExited) { $proc.Kill(); $proc.WaitForExit() }
        $proc.Dispose()
    }
    if ((Resolve-Path -LiteralPath $root).Path -eq $root -and (Split-Path $root -Leaf) -match '^haemo-consent-[a-f0-9]{32}$') {
        Remove-Item -LiteralPath $root -Recurse -Force
    }
}
