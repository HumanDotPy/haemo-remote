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
