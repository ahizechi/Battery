# Releasing

The app updates itself from GitHub releases, but it only installs a setup whose SHA-256 is listed in
a `SHA256SUMS.txt` signed with the release key. That key lives on the maintainer's PC, never on
GitHub: a hacked account, token or workflow can publish files, but not a signature the app accepts.
The signature covers whatever files GitHub built. It does not prove that the build was clean.

## Once: create the release key

```
powershell -ExecutionPolicy Bypass -File scripts\new-release-key.ps1
```

- Asks for a password (12+ characters) and writes the encrypted private key to
  `%USERPROFILE%\.wirelessbattery\release-key.wbk`.
- Puts the public key into `src\update_public_key.h`. Commit that file. Official builds refuse
  to compile without a key in it.
- **Back up the key file and keep the password** (a password manager is a good place for both).
  If either is lost, the installed apps can no longer update themselves: you would create a new
  key and every user would have to install one release by hand.

## Every release: one command

From an up-to-date, clean `main`:

```
powershell -ExecutionPolicy Bypass -File scripts\release.ps1 -Version 1.2.3 [-NotesFile notes.md]
```

1. It unlocks the key first: with the password saved for this Windows account if there is one
   (`release-key.wbk.dpapi`), otherwise it asks for it. It never saves the password.
2. It tags `main` and pushes the tag. CI builds, tests and uploads the setup, the portable zip and
   `SHA256SUMS.txt` to a **draft** release (about 10 minutes). The app never sees drafts.
3. It downloads the draft, checks every file against `SHA256SUMS.txt`, stops if the draft holds a
   file the list does not name, signs the list, checks the signature against the keys in
   `src\update_public_key.h` and uploads `SHA256SUMS.txt.sig` (and,
   with `-NotesFile`, the notes).
4. It checks the draft holds exactly those files, that no newer release came out meanwhile, then
   publishes it and reads it back the way the app does, without signing in.

So users never see a release without its signature. If anything fails the release stays a draft:
run the same command again. A tag already on this commit is kept and a finished CI draft is not
built again. A published release is never changed; a broken one is fixed by the next version. The
version comes from the tag; no file needs a version bump.

Standard release builds run on GitHub when a version tag is pushed. They can remain
hosted because this source repository is public. An extra build on every ordinary
push or pull request is unnecessary for this release command.

Optional: to skip typing the password on this Windows account, save it once with
`scripts\save-release-password.ps1` (encrypted by Windows for this account; any program running
as you can then use it to sign). Delete `release-key.wbk.dpapi` to go back to being asked. Keep the
password in a password manager either way. `-PasswordFile` still accepts an old plaintext file.

## Every release: by hand

The same steps, if the script cannot be used:

1. Push a version tag (`git tag -a v1.2.3 -m "Battery 1.2.3" && git push origin v1.2.3`). CI
   builds the setup, the portable zip and `SHA256SUMS.txt` into a draft release.
2. Download `SHA256SUMS.txt` from the draft (`gh release download v1.2.3 -p SHA256SUMS.txt`) and
   sign it:

   ```
   powershell -ExecutionPolicy Bypass -File scripts\sign-release.ps1 -Version 1.2.3 -SumsFile SHA256SUMS.txt
   ```

   It shows the list, asks you to confirm and writes `SHA256SUMS.txt.sig`.
3. Upload `SHA256SUMS.txt.sig` to the draft, then publish it.

Only sign the list of a release you started yourself, from a tag you pushed. The signature says
"these exact files are the release". The checksum list comes from the same build as the files, so
neither signing nor the checksum check would notice a build that was tampered with on GitHub. If
you suspect one, build the tag on your own PC and do not sign GitHub's files.

## Changing the key

Run `new-release-key.ps1` with a new `-KeyFile`: it adds the new public key next to the old one in
`src\update_public_key.h`. Release a version signed with the old key that contains both, then sign
with the new key from the next release on and remove the old key later. A lost or leaked key
cannot be retired this way: remove it from the header, and users of older versions have to install
the next release by hand.

## What the app checks before running a setup

- The release is the repository's latest, not a draft or prerelease, and newer than the app.
- `SHA256SUMS.txt.sig` is a valid ECDSA P-256 signature of `SHA256SUMS.txt` by a key in
  `src\update_public_key.h` (Windows BCrypt, no third-party code).
- The signed list names `BatteryHub-Setup-<version>.exe` exactly once, with the same SHA-256
  that GitHub reports for the file.
- The downloaded setup has exactly that size and SHA-256. A copy of the app then checks it again
  right before starting it, and keeps the file locked so it cannot be swapped in between.
- Downloads only use HTTPS to `github.com`, `objects.githubusercontent.com` and
  `release-assets.githubusercontent.com`, with each redirect checked.
