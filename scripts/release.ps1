# One command for a release, run on your own PC from an up-to-date `main`:
#   powershell -ExecutionPolicy Bypass -File scripts\release.ps1 -Version 1.2.3 [-NotesFile notes.md]
# It tags the current main, pushes the tag and waits for CI to build, test and upload a draft
# release. Then it checks SHA256SUMS.txt against the draft's files, signs it with the release key
# (scripts\sign-release.ps1), checks the signature against the keys built into the app, uploads
# SHA256SUMS.txt.sig and, with -NotesFile, the release notes, publishes the draft
# (scripts\release-github.ps1) and reads it back the way the app does, without signing in.
# Installed copies never see the draft, so they never meet an unsigned release. The key never
# leaves this PC.
#
# The key password comes from the password saved by scripts\save-release-password.ps1 when there
# is one, or -PasswordFile (legacy plaintext), or it is asked for. It is never saved here.
#
# A failed run is safe to repeat: a tag already on this commit is kept, a finished CI draft is not
# built again, and the draft is signed and published. A published release is never changed.
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$NotesFile,
    [string]$KeyFile = (Join-Path $env:USERPROFILE '.wirelessbattery\release-key.wbk'),
    [string]$PasswordFile = (Join-Path $env:USERPROFILE '.wirelessbattery\release-key.pass')
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$repo = 'ahizechi/Battery'
$tag = "v$Version"
Import-Module (Join-Path $PSScriptRoot 'release-key.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'release-password.psm1') -Force
. (Join-Path $PSScriptRoot 'release-github.ps1')

function Step([string]$text) { Write-Host ''; Write-Host "== $text" }
# Named Invoke-*, not Git / Gh: PowerShell finds functions before programs, so `& git` inside a function
# named "Git" would call that function again.
function Invoke-Git { & git.exe -C $root @args; if ($LASTEXITCODE -ne 0) { throw "git $($args -join ' ') failed" } }
function Invoke-Gh { $out = & gh.exe @args; if ($LASTEXITCODE -ne 0) { throw "gh $($args -join ' ') failed" }; $out }

if ($Version -notmatch '^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$') { throw 'Version must be MAJOR.MINOR.PATCH, for example 1.2.3.' }
if (-not (Test-Path -LiteralPath $KeyFile)) { throw "No release key at $KeyFile (create one with scripts\new-release-key.ps1)." }
if ($NotesFile -and -not (Test-Path -LiteralPath $NotesFile)) { throw "Notes file not found: $NotesFile" }
if (-not (Get-Command gh -ErrorAction SilentlyContinue)) { throw 'The GitHub CLI (gh) is needed and signed in.' }

# Unlock signing before a tag, upload or long build.
$signingPassword = Get-ReleaseKeyPassword -KeyFile $KeyFile -PasswordFile $PasswordFile

Step "Checking that main is clean and current"
if ((Invoke-Git branch --show-current) -ne 'main') { throw 'Switch to main first.' }
if (Invoke-Git status --porcelain) { throw 'Uncommitted changes: commit or stash them first.' }
Invoke-Git fetch -q origin --tags
$head = Invoke-Git rev-parse HEAD
if ($head -ne (Invoke-Git rev-parse origin/main)) { throw 'Local main differs from GitHub main: pull or push first.' }
$release = Get-GitHubRelease $repo $tag
if ($release -and -not $release.IsDraft) {
    if (@($release.Assets | Where-Object Name -eq 'SHA256SUMS.txt.sig').Count -eq 1) {
        Write-Host "$tag is already published and signed. Nothing to do: https://github.com/$repo/releases/tag/$tag"
        return
    }
    throw "$tag is published without its signature, so installed copies refuse it. Published releases are never changed: release a new version."
}
Write-Host "main $($head.Substring(0,7)) is clean and pushed. The release-tag build will run the tests."

Step "Tagging $tag"
if ((Publish-ReleaseTag $root $tag $head "Battery $Version") -eq 'existing') { Write-Host "  $tag was already on this commit: finishing that release." }

if ($release -and @($release.Assets | Where-Object Name -eq 'SHA256SUMS.txt').Count -eq 1) {
    Step 'CI already uploaded the draft'
} else {
    Step "Waiting for CI to build, test and upload the draft (about 10 minutes)"
    $run = $null
    for ($i = 0; $i -lt 40 -and -not $run; $i++) {
        Start-Sleep -Seconds 5
        $run = (Invoke-Gh run list -R $repo -b $tag -w build -L 1 --json databaseId | ConvertFrom-Json) | Select-Object -First 1
    }
    if (-not $run) { throw "No CI run started for $tag." }
    & gh run watch $run.databaseId -R $repo -i 30 --exit-status | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "The release build failed: https://github.com/$repo/actions/runs/$($run.databaseId). Nothing is public. Fix it in a new version, or re-run that build and then this script."
    }
}

Step "Checking SHA256SUMS.txt against the draft's files"
$work = Join-Path $env:TEMP "battery-release-$Version"
if (Test-Path $work) { Remove-Item -LiteralPath $work -Recurse -Force }
New-Item -ItemType Directory -Path $work | Out-Null
Invoke-Gh release download $tag -R $repo -D $work | Out-Null
$sig = Join-Path $work 'SHA256SUMS.txt.sig'
if (Test-Path -LiteralPath $sig) { Remove-Item -LiteralPath $sig }  # an earlier run's; signed again below
$sums = Join-Path $work 'SHA256SUMS.txt'
if (-not (Test-Path -LiteralPath $sums)) { throw "The draft has no SHA256SUMS.txt." }
$listed = @()
foreach ($line in (Get-Content -LiteralPath $sums)) {
    if ($line -notmatch '^([0-9a-fA-F]{64}) [ *](.+?)\s*$') { continue }
    $file = Join-Path $work $Matches[2]
    if (-not (Test-Path -LiteralPath $file) -or (Get-ReleaseFileHash $file) -ne $Matches[1].ToLower()) { throw "$($Matches[2]) does not match the checksum list." }
    Write-Host "  OK  $($Matches[2])"
    $listed += $Matches[2]
}
if ($listed.Count -lt 2) { throw 'SHA256SUMS.txt lists fewer files than expected.' }
$unlisted = @(Get-ChildItem -LiteralPath $work | Where-Object { $_.Name -ne 'SHA256SUMS.txt' -and $listed -notcontains $_.Name })
if ($unlisted) { throw "The draft holds files that are not in SHA256SUMS.txt: $($unlisted.Name -join ', '). Nothing was signed or published." }

Step "Signing the checksum list"
$signArgs = @{ Version = $Version; KeyFile = $KeyFile; SumsFile = $sums; OutFile = $sig; Yes = $true; Password = $signingPassword }
& (Join-Path $PSScriptRoot 'sign-release.ps1') @signArgs
# The app accepts any key in the header: while the key changes, the old and the new one are both there.
$keys = [regex]::Matches([IO.File]::ReadAllText((Join-Path $root 'src\update_public_key.h')), '"([A-Za-z0-9+/=]{40,})"') | ForEach-Object { $_.Groups[1].Value }
$signature = [Convert]::FromBase64String((Get-Content -LiteralPath $sig -Raw).Trim())
$data = [IO.File]::ReadAllBytes($sums)
if (-not ($keys | Where-Object { Test-ReleaseSignature $data $signature $_ })) { throw 'The signature does not match a key built into the app.' }

Step "Uploading the signature$(if ($NotesFile) { ' and the release notes' }), checking the draft and publishing it"
$files = @(Get-ChildItem -LiteralPath $work -File | ForEach-Object FullName)
$publishArgs = @{ Repo = $repo; Tag = $tag; Title = "Battery $Version"; Files = $files; Upload = @($sig); VerifyTag = $true }
if ($NotesFile) { $publishArgs.NotesFile = $NotesFile }
Publish-GitHubRelease @publishArgs

Step 'Reading the release back as the app does (no sign-in)'
Test-PublicRelease -Repo $repo -Tag $tag -Files $files
Remove-Item -LiteralPath $work -Recurse -Force

Write-Host ''
Write-Host "Released and signed: https://github.com/$repo/releases/tag/$tag"
Write-Host 'Installed copies offer it at their next daily update check.'
