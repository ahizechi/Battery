# unit: release key modules with disposable keys; release.ps1 needs Zek's real key.
# Real Windows DPAPI/CNG checks against disposable keys and local checksum lists.
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'release-key.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'release-password.psm1') -Force

function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
}
function Assert-Fails([scriptblock]$Action, [string]$Message) {
    $failed = $false
    try { & $Action | Out-Null } catch { $failed = $true }
    Assert-True $failed $Message
}

$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
$fixture = Join-Path $tempRoot ('battery-signing-test-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $fixture | Out-Null
$password = ConvertTo-SecureString 'fixture-only-password-17!' -AsPlainText -Force
$wrong = ConvertTo-SecureString 'different-fixture-password' -AsPlainText -Force
$key = $null
$private = $null
$restored = $null
try {
    $parameters = New-Object Security.Cryptography.CngKeyCreationParameters
    $parameters.ExportPolicy = [Security.Cryptography.CngExportPolicies]::AllowPlaintextExport
    $key = [Security.Cryptography.CngKey]::Create([Security.Cryptography.CngAlgorithm]::ECDsaP256, [NullString]::Value, $parameters)
    $public = Get-PublicKeyText $key
    $keyFile = Join-Path $fixture 'release-key.wbk'
    $private = $key.Export([Security.Cryptography.CngKeyBlobFormat]::EccPrivateBlob)
    [IO.File]::WriteAllBytes($keyFile, (Protect-ReleaseKey $private $password))
    [Array]::Clear($private, 0, $private.Length)
    $private = $null
    $keyHash = (Get-FileHash -LiteralPath $keyFile -Algorithm SHA256).Hash
    $store = $keyFile + '.dpapi'

    Assert-Fails { Get-ReleaseKeyPassword -KeyFile $keyFile -NonInteractive } 'Missing credentials must fail without a prompt.'
    $preflight = Join-Path $fixture 'check-release-preflight.ps1'
    @'
param([string]$ScriptsRoot, [string]$KeyFile, [string]$Marker)
$ErrorActionPreference = 'Stop'
function gh { }
function git.exe { [IO.File]::WriteAllText($Marker, 'git called'); throw 'Git must not run before signing is configured.' }
function gh.exe { [IO.File]::WriteAllText($Marker, 'gh called'); throw 'GitHub must not run before signing is configured.' }
# No saved password: release.ps1 must ask for it, masked, before anything else.
function global:Read-Host {
    param([string]$Prompt, [switch]$AsSecureString)
    if (-not $AsSecureString) { throw 'Release asked for the password unmasked.' }
    throw 'fixture: asked for the password'
}
try {
    & (Join-Path $ScriptsRoot 'release.ps1') -Version 9.8.7 -KeyFile $KeyFile -PasswordFile ($KeyFile + '.missing-pass')
    throw 'Release went on without a signing password.'
} catch {
    if ($_.Exception.Message -notlike '*fixture: asked for the password*') { throw }
}
if (Test-Path -LiteralPath $Marker) { throw 'Release touched Git or GitHub before checking signing.' }
'@ | Set-Content -LiteralPath $preflight -Encoding UTF8
    & powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $preflight -ScriptsRoot $PSScriptRoot -KeyFile $keyFile -Marker (Join-Path $fixture 'external-call.txt')
    Assert-True ($LASTEXITCODE -eq 0) 'Release preflight did not fail before Git/GitHub activity.'

    # Run the real setup script with only its external input boundary replaced.
    # A wrong entry followed by the correct one must work without any GUI.
    $promptKey = Join-Path $fixture 'prompt-key.wbk'
    Copy-Item -LiteralPath $keyFile -Destination $promptKey
    $promptHarness = Join-Path $fixture 'check-masked-prompt.ps1'
    @'
param([string]$ScriptsRoot, [string]$KeyFile)
$ErrorActionPreference = 'Stop'
$global:BatteryFixtureInputAttempts = 0
function global:Read-Host {
    param([string]$Prompt, [switch]$AsSecureString)
    $global:BatteryFixtureInputAttempts++
    if ($global:BatteryFixtureInputAttempts -gt 2) { throw 'Setup repeatedly rejected the fixture password.' }
    if (-not $AsSecureString) { throw 'Setup requested unmasked password input.' }
    $text = if ($global:BatteryFixtureInputAttempts -eq 1) { 'wrong-fixture-password' } else { 'fixture-only-password-17!' }
    return ConvertTo-SecureString $text -AsPlainText -Force
}
& (Join-Path $ScriptsRoot 'save-release-password.ps1') -KeyFile $KeyFile
if ($global:BatteryFixtureInputAttempts -ne 2) { throw 'Setup did not permit correction of a rejected password.' }
if (-not (Test-Path -LiteralPath ($KeyFile + '.dpapi'))) { throw 'Setup did not save the validated fixture password.' }
'@ | Set-Content -LiteralPath $promptHarness -Encoding UTF8
    $promptOutput = & powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $promptHarness -ScriptsRoot $PSScriptRoot -KeyFile $promptKey
    Assert-True ($LASTEXITCODE -eq 0) 'Masked-prompt setup or password correction failed.'
    $promptPassword = Get-ReleaseKeyPassword -KeyFile $promptKey -NonInteractive
    try {
        $private = Unprotect-ReleaseKey ([IO.File]::ReadAllBytes($promptKey)) $promptPassword
        [Array]::Clear($private, 0, $private.Length)
        $private = $null
    } finally { $promptPassword.Dispose() }

    Assert-Fails { Save-ReleaseKeyPassword -KeyFile $keyFile -Password $wrong } 'A wrong password must not be saved.'
    Assert-True (-not (Test-Path -LiteralPath $store)) 'A wrong password created a credential file.'
    Assert-True (Save-ReleaseKeyPassword -KeyFile $keyFile -Password $password) 'Initial credential enrollment did not write the cache.'
    Assert-True (-not [IO.File]::ReadAllText($store).Contains('fixture-only-password-17!')) 'The password was written as plaintext.'
    $acl = Get-Acl -LiteralPath $store
    Assert-True $acl.AreAccessRulesProtected 'The credential file must not inherit broad permissions.'
    $allowedSids = @([Security.Principal.WindowsIdentity]::GetCurrent().User.Value, 'S-1-5-18')
    foreach ($rule in $acl.GetAccessRules($true, $true, [Security.Principal.SecurityIdentifier])) {
        Assert-True ($rule.IdentityReference.Value -in $allowedSids) 'An unrelated account can access the saved credential.'
    }
    $cacheHash = (Get-FileHash -LiteralPath $store -Algorithm SHA256).Hash
    Assert-True (-not (Save-ReleaseKeyPassword -KeyFile $keyFile -Password $password)) 'A repeated enrollment must report unchanged.'
    Assert-True ((Get-FileHash -LiteralPath $store -Algorithm SHA256).Hash -eq $cacheHash) 'Repeated enrollment rewrote the cache.'
    $restored = Get-ReleaseKeyPassword -KeyFile $keyFile -NonInteractive
    $private = Unprotect-ReleaseKey ([IO.File]::ReadAllBytes($keyFile)) $restored
    Assert-True ($private.Length -gt 0) 'The saved password did not unlock the key.'
    [Array]::Clear($private, 0, $private.Length)
    $private = $null
    $restored.Dispose()
    $restored = $null

    # A fresh, noninteractive Windows PowerShell process must sign using only the
    # saved DPAPI file. This catches a getter that still prompts or depends on memory.
    $sums = Join-Path $fixture 'SHA256SUMS.txt'
    $signatureFile = Join-Path $fixture 'SHA256SUMS.txt.sig'
    [IO.File]::WriteAllText($sums, (('a' * 64) + "  BatteryHub-Setup-9.8.7.exe`n"), (New-Object Text.UTF8Encoding($false)))
    $output = & powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'sign-release.ps1') -Version 9.8.7 -KeyFile $keyFile -SumsFile $sums -OutFile $signatureFile -Yes -NonInteractive
    Assert-True ($LASTEXITCODE -eq 0) 'Fresh-process signing failed or tried to prompt.'
    Assert-True (Test-Path -LiteralPath $signatureFile -PathType Leaf) 'Fresh-process signing wrote no signature.'
    $signature = [Convert]::FromBase64String([IO.File]::ReadAllText($signatureFile).Trim())
    Assert-True (Test-ReleaseSignature ([IO.File]::ReadAllBytes($sums)) $signature $public) 'The unattended signature did not verify.'
    Assert-True (-not (Test-ReleaseSignature ([Text.Encoding]::ASCII.GetBytes('changed release')) $signature $public)) 'Modified release content accepted the signature.'
    Assert-True ((Get-FileHash -LiteralPath $store -Algorithm SHA256).Hash -eq $cacheHash) 'Signing rewrote the valid cache.'

    Assert-Fails { Save-ReleaseKeyPassword -KeyFile $keyFile -Password $wrong } 'Wrong credentials replaced a working cache.'
    Assert-True ((Get-FileHash -LiteralPath $store -Algorithm SHA256).Hash -eq $cacheHash) 'A failed enrollment damaged the working cache.'
    [IO.File]::WriteAllText($store, 'invalid encrypted credential')
    $legacy = Join-Path $fixture 'legacy.pass'
    [IO.File]::WriteAllText($legacy, 'fixture-only-password-17!')
    Assert-Fails { Get-ReleaseKeyPassword -KeyFile $keyFile -PasswordFile $legacy -NonInteractive } 'A corrupt cache silently fell back to another password source.'
    Assert-True (Save-ReleaseKeyPassword -KeyFile $keyFile -Password $password) 'A validated password could not repair a corrupt cache.'
    & (Join-Path $PSScriptRoot 'save-release-password.ps1') -KeyFile $keyFile
    Assert-True ((Get-FileHash -LiteralPath $keyFile -Algorithm SHA256).Hash -eq $keyHash) 'Credential enrollment changed the portable release key.'
    $blockedPath = Join-Path (Split-Path $PSScriptRoot -Parent) 'fixture-key-that-must-not-exist.wbk'
    Assert-Fails { Save-ReleaseKeyPassword -KeyFile $blockedPath -Password $password } 'A credential path inside the repository was accepted.'
    Write-Host 'PASS: masked-prompt setup and retry without a GUI; saved-password signing in a fresh noninteractive process; release preflight before Git/GitHub; signature integrity; wrong/corrupt credential handling; private ACL; idempotence; original key preserved.'
} finally {
    if ($null -ne $private) { [Array]::Clear($private, 0, $private.Length) }
    if ($null -ne $restored) { $restored.Dispose() }
    if ($null -ne $key) { $key.Dispose() }
    $password.Dispose()
    $wrong.Dispose()
    $resolvedFixture = [IO.Path]::GetFullPath($fixture)
    if (-not $resolvedFixture.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -or $resolvedFixture -eq $tempRoot.TrimEnd('\')) {
        throw 'Refusing to clean a fixture outside the temporary root.'
    }
    Remove-Item -LiteralPath $resolvedFixture -Recurse -Force
}
