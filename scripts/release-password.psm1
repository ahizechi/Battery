# Windows-account protection for the existing release-key password. The portable
# password-encrypted .wbk key is never changed by these helpers.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
# Load the matching host's security commands before asking for any password.
Import-Module (Join-Path $PSHOME 'Modules\Microsoft.PowerShell.Security\Microsoft.PowerShell.Security.psd1') -ErrorAction Stop
Import-Module (Join-Path $PSScriptRoot 'release-key.psm1')

function Get-ReleasePasswordStore([string]$KeyFile) {
    $keyPath = [IO.Path]::GetFullPath($KeyFile)
    $store = $keyPath + '.dpapi'
    if (Test-Path -LiteralPath $store) {
        $item = Get-Item -LiteralPath $store -Force
        if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'The saved signing-password path must be a regular file.'
        }
    }
    return $store
}

function Get-ReleaseKeyPassword {
    param(
        [Parameter(Mandatory = $true)][string]$KeyFile,
        [Security.SecureString]$Password,
        [string]$PasswordFile,
        [switch]$NonInteractive
    )
    if ($null -ne $Password) {
        if ($Password.Length -eq 0) { throw 'The signing password cannot be empty.' }
        return $Password
    }
    $store = Get-ReleasePasswordStore $KeyFile
    if (Test-Path -LiteralPath $store -PathType Leaf) {
        try {
            $saved = ConvertTo-SecureString ([IO.File]::ReadAllText($store).Trim()) -ErrorAction Stop
            if ($saved.Length -eq 0) { throw 'Empty password.' }
            return $saved
        } catch {
            throw 'Cannot unlock the saved signing password. Run scripts\save-release-password.ps1 -Replace under this Windows account.'
        }
    }
    # Compatibility with an explicitly selected legacy plaintext password file.
    if ($PasswordFile -and (Test-Path -LiteralPath $PasswordFile -PathType Leaf)) {
        $text = [IO.File]::ReadAllText([IO.Path]::GetFullPath($PasswordFile)).Trim()
        if (-not $text) { throw 'The selected signing-password file is empty.' }
        return ConvertTo-SecureString $text -AsPlainText -Force
    }
    if ($NonInteractive) {
        throw 'No saved signing password. Run scripts\save-release-password.ps1 once before releasing.'
    }
    return Read-Host 'Key password (saved for future releases under this Windows account)' -AsSecureString
}

function Save-ReleaseKeyPassword {
    param(
        [Parameter(Mandatory = $true)][string]$KeyFile,
        [Parameter(Mandatory = $true)][Security.SecureString]$Password
    )
    $keyPath = [IO.Path]::GetFullPath($KeyFile)
    $repoPrefix = [IO.Path]::GetFullPath((Split-Path $PSScriptRoot -Parent)).TrimEnd('\') + '\'
    if ($keyPath.StartsWith($repoPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Keep the release key and its saved password outside the repository.'
    }
    if (-not (Test-Path -LiteralPath $keyPath -PathType Leaf)) { throw 'The release key file is missing.' }
    $store = Get-ReleasePasswordStore $keyPath
    $encryptedKey = [IO.File]::ReadAllBytes($keyPath)
    $private = $null
    try {
        # Refuse a mistyped password before creating or replacing any saved credential.
        $private = Unprotect-ReleaseKey $encryptedKey $Password
    } finally {
        if ($null -ne $private) { [Array]::Clear($private, 0, $private.Length) }
    }
    if (Test-Path -LiteralPath $store -PathType Leaf) {
        $saved = $null
        $private = $null
        try {
            $saved = Get-ReleaseKeyPassword -KeyFile $keyPath -NonInteractive
            $private = Unprotect-ReleaseKey $encryptedKey $saved
            return $false
        } catch {
            # The supplied password was validated above. Replace an unusable cache.
        } finally {
            if ($null -ne $private) { [Array]::Clear($private, 0, $private.Length) }
            if ($null -ne $saved) { $saved.Dispose() }
        }
    }
    # Omitting -Key uses Windows DPAPI with CurrentUser scope, not a portable AES key.
    $protected = ConvertFrom-SecureString $Password -ErrorAction Stop
    $pending = $store + '.' + [guid]::NewGuid().ToString('N') + '.tmp'
    $stream = $null
    try {
        $stream = [IO.File]::Open($pending, 'CreateNew', 'Write', 'None')
        $stream.Dispose()
        $stream = $null
        $acl = New-Object Security.AccessControl.FileSecurity
        $acl.SetAccessRuleProtection($true, $false)
        $userSid = [Security.Principal.WindowsIdentity]::GetCurrent().User
        $systemSid = New-Object Security.Principal.SecurityIdentifier('S-1-5-18')
        $acl.SetOwner($userSid)
        foreach ($sid in @($userSid, $systemSid)) {
            $acl.AddAccessRule((New-Object Security.AccessControl.FileSystemAccessRule($sid, 'FullControl', 'Allow')))
        }
        Set-Acl -LiteralPath $pending -AclObject $acl
        $stream = [IO.File]::Open($pending, 'Open', 'Write', 'None')
        $bytes = (New-Object Text.UTF8Encoding($false)).GetBytes($protected + "`n")
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.Flush($true)
        $stream.Dispose()
        $stream = $null
        if (Test-Path -LiteralPath $store) {
            [IO.File]::Replace($pending, $store, [NullString]::Value)
        } else {
            [IO.File]::Move($pending, $store)
        }
    } finally {
        if ($null -ne $stream) { $stream.Dispose() }
        if (Test-Path -LiteralPath $pending) { Remove-Item -LiteralPath $pending -Force }
    }
    return $true
}

Export-ModuleMember -Function Get-ReleaseKeyPassword, Save-ReleaseKeyPassword
