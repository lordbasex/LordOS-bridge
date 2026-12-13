# APEX shipped once: verification design (for approval, not built)

Status: **design only, waiting for the maintainer's approval.** Nothing here is built or merged. Round 15,
2026-12-08. Background: [ANDROID-IMAGE.md](../ANDROID-IMAGE.md) §3.5 (why APEXes are flattened) and §4.1 (sizes).

## 1. The problem

lord-droid runs Android in an unprivileged user namespace, which cannot use loop or device-mapper devices. So the
build unpacks every pre-installed APEX payload next to its `.apex` (`flatten-apex.py`). Our apexd patch then
bind-mounts that directory instead of loop-mounting the payload image. The `.apex` stays because apexd opens it
(`ApexFile::Open` needs `apex_payload.img`) and PackageManager scans it as a package. Every payload is
therefore shipped twice: 437 MB of `.apex` files plus 431 MB of unpacked payloads in a 2.56 GB system image.

## 2. What the `.apex` is used for today (Android 16 tree)

| Reader | What it reads from the `.apex` | Needs the payload image? |
|---|---|---|
| apexd `ApexFile::Open` | `apex_manifest.pb`, `apex_pubkey`, the `apex_payload.img` entry's offset, size and fs type | yes (fails without the entry) |
| apexd `VerifyMountedImage` (our bind path) | the manifest, compared with the payload directory's `apex_manifest.pb` | no |
| apexd loop path (`VerifyApexVerity`: AVB hashtree footer against `apex_pubkey`) | the payload image | yes, but our flattened path never runs it |
| apexd `apex-info-list.xml`, `getAllPackages` | the `.apex` path (`modulePath`), the manifest version | no |
| PackageManager `scanApexPackages` | `AndroidManifest.xml` and the APK signing block of the `.apex` (package name, version, certificates) | no |
| `sign.sh` (release, `sign_target_files_apks`) | the whole `.apex`: it re-signs the payload (avbtool) and the container | yes, before images are made |

**Integrity today.** apexd mounts pre-installed APEXes without dm-verity: they sit on the verified system
partition. With flattening, it also skips the payload's AVB check, so the bind mount relies only on the
integrity of `system.img`. lord-droid checks that by SHA-256 against the signed release list, and the image is
mounted read-only. The second copy adds no security at run time. All it gives is a way to check, at build time,
that the unpacked directory came from the signed payload.

## 3. Proposal: a stub `.apex` and a payload directory checked at build time

1. **Build/sign time, in this order.** Sign normally (`sign.sh` re-signs payload and container with our keys).
   Then, as the last step before the images are packed:
   - verify each signed payload's AVB hashtree signature with `avbtool verify_image` against the `apex_pubkey`
     inside the `.apex`, and fail the build on any mismatch;
   - unpack the payload into `<partition>/apex/<name>/` (as today);
   - write `<name>/lordos-apex-tree.sha256`, the SHA-256 of every file in the payload directory, sorted;
   - replace the `.apex` with a **stub**: the same zip with `apex_payload.img` removed (`AndroidManifest.xml`,
     `apex_manifest.pb`, `apex_pubkey`, `META-INF`). Then re-sign the stub container with the same APEX
     container key, so PackageManager's certificates stay those of the signed APEX.
   - The stub keeps the original payload's AVB root digest in a new zip entry, `lordos_payload_digest`, for
     the audit in step 3.
2. **apexd patch (extends 0001-apexd-flattened-payloads).**
   - `ApexFile::Open` accepts a `.apex` without `apex_payload.img` only when all of these hold:
     `ro.lordos.apex.flattened` is true, the file is under a pre-installed directory, and
     `<dir>/<name>/apex_manifest.pb` exists.
   - The image offset and size stay empty, so any loop/verity path fails closed ("Cannot create mount point
     without image offset and size"). It cannot fall back to a mount that does not exist.
   - `VerifyMountedImage` still compares the stub's manifest with the directory's.
   - Unchanged: updatable APEXes (`/data/apex`) still need a full `.apex` with a payload, and the loop path
     still refuses them inside lord-droid (as today).
3. **Audit tool (host side, CI and release).** `tools/apex-audit.py <system.img>`, run on the final image:
   - read the stubs and payload directories with `debugfs`;
   - recompute every file's SHA-256 and compare it with `lordos-apex-tree.sha256`;
   - check each stub's container signature and that its `lordos_payload_digest` matches the digest recorded
     at sign time.

   The release refuses to publish on any difference. This replaces the build-time evidence the second copy
   gave us.

## 4. Gaps this design also closes

- **The release path does not flatten today.** `build-host.sh build` flattens the TEST images in `$OUT`, but
  `build.sh` (target-files), `sign.sh` and `img_from_target_files` have no flatten step. A signed release image
  would hold only `.apex` files and fail to boot in lord-droid, as the first 23.2 boot did (§3.5). Step 1 puts
  flattening after signing, which a release needs either way.
- **The unpacked tree has no record today.** Step 3 adds one, on TEST and release images alike.

## 5. Verification plan (before merging, on the local test VM)

| Check | Expected |
|---|---|
| boot-check fresh and warm (all checks) | PASS, same as round 15 |
| `logcat -b all` apexd | one "Bind-mounted flattened payload" per APEX, no "Failed to open package", no loop/dm attempts |
| `cmd apexservice getActivePackages` / `/apex/apex-info-list.xml` | same names, versions and `modulePath` as before |
| `pm list packages --apex-only --show-versioncode`, `dumpsys package <apex>` signatures | identical to the two-copy image |
| ART: `odrefresh --check`, a cold start of a few apps | no recompilation loop, apps start |
| tampering, on a TEST copy: change one file in a payload directory | `apex-audit.py` fails |
| tampering: stub manifest version different from the directory's | apexd refuses that APEX, boot fails closed |
| tampering: remove a payload directory, keep its stub | apexd refuses (no fallback to the missing payload) |
| sizes | system image about 430 MB smaller (expected 2.1 GB after round 15) |

## 6. Costs and risks

- One more apexd change to carry on every base (24.0 too) and to re-check at each monthly merge (§8). It is
  small: one `if` in `ApexFile::Open`, behind the property.
- `sign.sh` gains a post-signing step (stub + re-sign + audit). It runs in the signing sandbox with the APEX
  container keys already used there. No new key, nothing new on the host side, no change to lord-droid or
  LordOS.
- Mainline module updates from Google Play are not supported either way (no Play, and lord-droid cannot loop
  mount). LordOS updates the image as a whole.
- Estimate at agent pace: about 3–4 h of work plus 2 incremental builds and the checks above.

## 7. Decision needed

Approve (a) the apexd change in §3.2 and (b) the post-signing step in `sign.sh` (§3.1, §3.3). Or keep both copies
and accept the 430 MB. The release-path flatten gap (§4) needs fixing before the first signed release anyway.
