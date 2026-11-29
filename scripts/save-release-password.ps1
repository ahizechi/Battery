# Run once to remember the existing key password for this Windows account.
# Interactive input uses PowerShell's built-in masked prompt.
param(
    [string]$KeyFile = (Join-Path $env:USERPROFILE '.wirelessbattery\release-key.wbk'),
    [Security.SecureString]$Password,
    [switch]$Replace
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'release-password.psm1') -Force

if (-not (Test-Path -LiteralPath $KeyFile -PathType Leaf)) { throw 'The existing Battery release key was not found.' }
if (-not $Replace -and -not $Password -and (Test-Path -LiteralPath ($KeyFile + '.dpapi'))) {
    $saved = Get-ReleaseKeyPassword -KeyFile $KeyFile -NonInteractive
    try { $null = Save-ReleaseKeyPassword -KeyFile $KeyFile -Password $saved }
    finally { $saved.Dispose() }
    Write-Host 'Battery signing is already configured for this Windows account.'
    return
}

if ($null -ne $Password) {
    $null = Save-ReleaseKeyPassword -KeyFile $KeyFile -Password $Password
} else {
    $savedSuccessfully = $false
    while (-not $savedSuccessfully) {
        $entered = Read-Host 'Existing Battery release-key password (Ctrl+C to cancel)' -AsSecureString
        try {
            $null = Save-ReleaseKeyPassword -KeyFile $KeyFile -Password $entered
            $savedSuccessfully = $true
        } catch {
            if ($_.Exception.Message -ne 'Wrong password, or the key file is damaged.') { throw }
            Write-Warning 'That password did not unlock the existing key. Try again, or press Ctrl+C to cancel.'
        } finally {
            $entered.Dispose()
        }
    }
}
Write-Host 'Battery signing password saved for this Windows account. Future releases will not ask again.'
