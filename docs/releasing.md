# Releasing

The app updates itself from GitHub releases, but it only installs a setup whose SHA-256 is listed in
a `SHA256SUMS.txt` signed with the release key. That key lives on the maintainer's PC, never on
GitHub: a hacked account, token or workflow can publish files, but not a signature the app accepts.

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

Once on each Windows account used to sign releases, save the existing key password:

```
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\save-release-password.ps1
```

The password is checked against the existing key, then saved beside it as
`release-key.wbk.dpapi`, encrypted by Windows for the current account. Future releases
unlock it automatically. The password is never stored as plaintext by this setup.
Keep the original `.wbk` key and its password for recovery on another Windows account
or PC. Programs running as your account can use the saved credential to sign releases.
Remove the `.dpapi` file to stop remembering the password, or run the setup with
`-Replace` to enter it again. The original key file is preserved.

From an up-to-date, clean `main`:

```
powershell -ExecutionPolicy Bypass -File scripts\release.ps1 -Version 1.2.3 [-NotesFile notes.md]
```

It checks that signing is configured before creating a tag, then tags `main`, pushes
the tag, waits for CI to build, test and publish the release (about 10
minutes), checks `SHA256SUMS.txt` against the SHA-256 GitHub reports for each file, signs it, checks the
signature against the key in `src\update_public_key.h`, uploads `SHA256SUMS.txt.sig` and sets the title
(and, with `-NotesFile`, the notes). The version comes from the tag; no file needs a version bump.

Standard release builds run on GitHub when a version tag is pushed. They can remain
hosted because this source repository is public. An extra build on every ordinary
push or pull request is unnecessary for this release command.

`-PasswordFile` still accepts an existing plaintext password file for compatibility.
New setup should use the Windows-protected store above. An unreadable saved credential
fails before tagging and tells you how to run setup again.

## Every release: by hand

The same steps, if the script cannot be used:

1. Push a version tag (`git tag v1.2.3 && git push origin v1.2.3`). CI builds the setup, the
   portable zip and `SHA256SUMS.txt`, and publishes the release.
2. Sign the checksum list:

   ```
   powershell -ExecutionPolicy Bypass -File scripts\sign-release.ps1 -Version 1.2.3
   ```

   It downloads `SHA256SUMS.txt` from the release, shows it, asks you to confirm, uses the
   saved key password and writes `SHA256SUMS.txt.sig`. On an account without a saved
   password it asks once and remembers it after a successful signature. If you have the same files in `dist\` (a local build of
   that version), it shows whether they match.
3. Upload `SHA256SUMS.txt.sig` to the release (the script opens the edit page). From then on the app
   offers **Download and install**. Before that it shows the update but only links to the release page.

Only sign a list for a release you published yourself. The signature says "these exact files are the
release", so signing is the step where a malicious upload would be caught.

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
