# Release procedure

SemVer from package.json, matching vMAJOR.MINOR.PATCH tags with -alpha.N during development. Keep protocol versions independent. Review changes through pull requests and require Windows and Linux checks. Maintain a changelog and tag only reviewed commits. CI is read-only and has no publishing credentials.

For the developer kit, use Node 24.22.1 in a clean checkout. Run node --test, node gates.mjs and node build.mjs. Compare dist/SHA256SUMS and the JSON payload from two clean builds. Fixed input order, LF checkout and no timestamps make the payload deterministic. Archive checksums separately with signed release evidence. No runtime downloads.

The developer installer needs an independently authenticated digest. It executes the approved kit during smoke testing. Never trust a checksum supplied only alongside an untrusted download. Run one manager at a time.

```sh
node manage.mjs install FILE SHA256
node manage.mjs run catalog
node manage.mjs update NEW_FILE NEW_SHA256
node manage.mjs rollback
```

Each install stages a separate directory under ~/.haemo-demo, validates the bytes, smoke tests and replaces the active pointer. Rollback rechecks the previous installation. This is manual local tooling with no network updater or signing authority.

## Native release gates

Before desktop distribution, pin compiler, SDK, dependency hashes and flags. Compare unsigned payloads on isolated builders. Review SBOM, provenance, notices, vulnerability findings, consent tests, benchmark report and migration recovery. Sign Windows MSIX packages with a protected publisher identity. Verify signatures on clean standard-user VMs and test install, upgrade, interrupted staging, uninstall and recovery.

Use [App Installer](https://learn.microsoft.com/en-us/windows/msix/app-installer/update-settings) with separate channels and downgrade disabled. Require authenticated expiring release metadata binding publ
isher, channel, increasing sequence and package digest. Reject expired metadata or revoked keys. Roll back using a newly signed higher-version package from the last approved source with tested data recovery. Preserve revocations across restoration. Halt rollout on health failures. Require independent approval before enabling publication. No native signing or update feed is configured.
