# Developer kit releases

VERSION contains the SemVer value. Use matching vMAJOR.MINOR.PATCH-alpha.N tags and keep the protocol version independent. The read-only workflow builds with pinned Blood on Windows and Linux. It checks the license, contract, upgrade path and reproducibility of packing the same native inputs. Cross-builder binary reproducibility remains a separate release gate.

After the README build, run the following on Windows. Replace the digest placeholders with independently authenticated SHA-256 values. A checksum stored alongside an untrusted bundle cannot authenticate it. Installation executes the verified binary to test its catalogue.

```powershell
./haemo-kit.exe pack
./haemo-kit.exe install PROFILE dist/kit.json SHA256
./haemo-kit.exe update PROFILE NEW_BUNDLE NEW_SHA256
./haemo-kit.exe rollback PROFILE
./haemo-kit.exe current PROFILE
```

The pack command includes the platform executable, VERSION, LICENSE and catalogue in dist/kit.json and writes dist/SHA256SUMS. Each installation stages a separate digest directory inside a private profile. The manager verifies its contents before atomically switching the active record. The current command prints the verified executable path. This is manual developer distribution only.

## Native release gates

Before desktop distribution, pin compiler, SDK, dependency hashes and flags. Compare unsigned payloads on isolated builders. Review SBOM, provenance, notices, vulnerability findings, consent tests, benchmark report and migration recovery. Sign Windows MSIX packages with a protected publisher identity. Verify signatures on clean standard-user VMs and test install, upgrade, interrupted staging, uninstall and recovery.

Use [App Installer](https://learn.microsoft.com/en-us/windows/msix/app-installer/update-settings) with separate channels and downgrade disabled. Require authenticated expiring release metadata binding publisher, channel, increasing sequence and package digest. Reject expired metadata or revoked keys. Roll back using a newly signed higher-version package from the last approved source with tested data recovery. Preserve revocations across restoration. Halt rollout on health failures. Require independent approval before enabling publication. No native signing or update feed is configured.

## Private Windows preview

The optional MSIX preview offers **Trust, Updates & Audit → Check for updates**. It has its own Start entry and leaves the standalone installer and `haemo://` handler alone. The existing EXE cannot switch itself to this channel. The first installation requires Windows App Installer and a trusted signing identity. A private test certificate can be used after the device owner verifies it and grants trust once per device. See [Microsoft's signing guide](https://learn.microsoft.com/en-us/windows/msix/package/sign-msix-package-guide).

The packaged companion matches the installed identity and registered App Installer URI against build-time values. It asks [Windows to check availability](https://learn.microsoft.com/en-us/uwp/api/windows.applicationmodel.package.checkupdateavailabilityasync) and requests deployment only for an available or required update. Windows handles the download, signature checks and any prompts. The descriptor requests no scheduled checks or downgrade override. Haemo blocks the button while that window is hosting, and blocks starting a host there during the check. Other windows and separately running hosts are outside that guard. The companion never requests forced shutdown.

### Offline verification

With the pinned native x64 build, PowerShell 7.4+, MSVC x64 build tools and Windows SDK 10.0.26100.0, run `./deploy/Test-HaemoPreview.ps1 -Application ./haemo.exe`. This packs two increasing revisions on a reserved .invalid URL, checks each extracted payload and descriptor, then signs both with the same temporary, untrusted key and verifies each CMS signature. Both fixtures are deleted. CI never installs a certificate or package.

### Private trial prerequisites

`deploy/Build-HaemoPreview.ps1` takes the verified native `-Application`, a stable HTTPS directory `-FeedBase` without trailing slash, a new `-OutDir` and an existing code signing certificate `-Thumbprint` in the current user's personal store with subject `CN=HumanDotPy`. The build machine must trust the signer for SignTool verification. The package version adds one to the major and uses ten times the alpha sequence plus a packaging revision (0–9) in the last field. With 0.2.0-alpha.5 the first package is 1.2.0.50 and rebuilding with `-Revision 1` gives 1.2.0.51. Each increment must stay within the Windows 16-bit component limit. Keep the same feed, signer and package identity across the trial.

Before any rollout, use an isolated standard-user Windows VM and an approved private HTTPS endpoint. Serve the versioned MSIX and stable HaemoPreview.appinstaller with the proper MIME types. Install through the descriptor to register the feed. Verify no-update, a higher signed build, offline and canceled checks, in-use handling, rejected foreign signatures, downgrade refusal and recovery after closing and reopening the app. Check data isolation and host enrollment separately. The preview does not migrate the existing host or configure startup.

This prototype has no publication workflow. A pinned URI and MSIX signature alone do not implement the expiring release metadata, key revocation and recovery requirements above. Keep public distribution disabled pending that work and independent review.
