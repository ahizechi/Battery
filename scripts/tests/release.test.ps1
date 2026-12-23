# e2e: the real release.ps1 against a fake GitHub and Git, with a disposable key in a disposable folder.
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\tests\release.test.ps1
$ErrorActionPreference = 'Stop'
$scripts = Split-Path -Parent $PSScriptRoot
Import-Module (Join-Path $scripts 'release-key.psm1') -Force

$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
$root = Join-Path $tempRoot ('battery-release-test-' + [guid]::NewGuid().ToString('N'))
$utf8 = New-Object Text.UTF8Encoding($false)
$global:FixtureCommit = 'a' * 40
$passwordText = 'fixture-only-password-17!'
$tempBefore = $env:TEMP
function Require($Condition, [string]$Message) { if (-not $Condition) { throw "FAIL: $Message" } }
function Get-Sha([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }
function New-Key {
    $parameters = New-Object Security.Cryptography.CngKeyCreationParameters
    $parameters.ExportPolicy = [Security.Cryptography.CngExportPolicies]::AllowPlaintextExport
    [Security.Cryptography.CngKey]::Create([Security.Cryptography.CngAlgorithm]::ECDsaP256, [NullString]::Value, $parameters)
}

# ---- Fakes: a clean main that is already tagged, and one draft whose files are those in $hub ----
function git {
    $global:LASTEXITCODE = 0
    $call = $args -join ' '
    if ($call -like '*branch --show-current') { return 'main' }
    if ($call -like '*ls-remote*') { return "$global:FixtureCommit`trefs/tags/v9.8.7^{}" }
    if ($call -like '*rev-parse*') { return $global:FixtureCommit }
    if ($call -like '*status --porcelain' -or $call -like '*fetch -q origin --tags') { return }
    throw "Unexpected git call: $call"
}
function gh {
    $global:LASTEXITCODE = 0
    $list = @($args)
    switch ("$($list[0]) $($list[1])") {
        'release view' {
            $assets = @(Get-ChildItem -LiteralPath $global:FixtureHub -File | ForEach-Object { @{ name = $_.Name; digest = 'sha256:' + (Get-Sha $_.FullName) } })
            return (@{ tagName = 'v9.8.7'; isDraft = $global:FixtureDraft; isPrerelease = $false; assets = $assets } | ConvertTo-Json -Depth 4 -Compress)
        }
        'release download' { Copy-Item -Path (Join-Path $global:FixtureHub '*') -Destination $list[[Array]::IndexOf($list, '-D') + 1]; return }
        'release upload' { $list | Select-Object -Skip 3 | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | ForEach-Object { Copy-Item -LiteralPath $_ -Destination $global:FixtureHub }; return }
        'release delete-asset' { Remove-Item -LiteralPath (Join-Path $global:FixtureHub $list[3]); return }
        'release edit' { if ($list -contains '--draft=false') { $global:FixtureDraft = $false }; return }
        default {
            if ($list[0] -eq 'api') { $global:LASTEXITCODE = 1; Write-Error 'HTTP 404: Not Found'; return }
            throw "Unexpected gh call: $($list -join ' ')"
        }
    }
}
Set-Item function:git.exe ${function:git}
Set-Item function:gh.exe ${function:gh}
function Invoke-RestMethod {
    param($Uri, $Headers, [switch]$UseBasicParsing)
    [pscustomobject]@{ tag_name = 'v9.8.7'; draft = $global:FixtureDraft
        assets = @(Get-ChildItem -LiteralPath $global:FixtureHub -File | ForEach-Object { [pscustomobject]@{ name = $_.Name; digest = 'sha256:' + (Get-Sha $_.FullName) } }) }
}

# Runs release.ps1 on a fresh draft and returns its error, or '' when it published.
function Invoke-Release([string[]]$Keys, [string]$ExtraFile) {
    $global:FixtureDraft = $true
    $global:FixtureHub = Join-Path $root ('hub-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $global:FixtureHub | Out-Null
    $sums = foreach ($name in 'BatteryHub-Setup-9.8.7.exe', 'BatteryHub-9.8.7-portable.zip') {
        [IO.File]::WriteAllText((Join-Path $global:FixtureHub $name), "bytes of $name", $utf8)
        "$(Get-Sha (Join-Path $global:FixtureHub $name))  $name"
    }
    [IO.File]::WriteAllText((Join-Path $global:FixtureHub 'SHA256SUMS.txt'), (($sums -join "`n") + "`n"), $utf8)
    if ($ExtraFile) { [IO.File]::WriteAllText((Join-Path $global:FixtureHub $ExtraFile), 'not built by CI', $utf8) }
    $lines = @($Keys | ForEach-Object { "    `"$_`"," })
    [IO.File]::WriteAllText("$root\repo\src\update_public_key.h", "inline constexpr const char* ReleaseKeys[] = {`r`n$($lines -join "`r`n")`r`n};`r`n", $utf8)
    try {
        & "$root\repo\scripts\release.ps1" -Version 9.8.7 -KeyFile "$root\key.wbk" -PasswordFile "$root\key.pass" *> $null
        ''
    } catch { $_.Exception.Message }
}
function Test-Signed { Test-Path -LiteralPath (Join-Path $global:FixtureHub 'SHA256SUMS.txt.sig') }

try {
    New-Item -ItemType Directory -Path "$root\repo\src", "$root\temp" | Out-Null
    Copy-Item -LiteralPath $scripts -Destination "$root\repo\scripts" -Recurse
    $env:TEMP = "$root\temp"
    $mine = New-Key
    $other = New-Key
    $private = $mine.Export([Security.Cryptography.CngKeyBlobFormat]::EccPrivateBlob)
    [IO.File]::WriteAllBytes("$root\key.wbk", (Protect-ReleaseKey $private (ConvertTo-SecureString $passwordText -AsPlainText -Force)))
    [Array]::Clear($private, 0, $private.Length)
    [IO.File]::WriteAllText("$root\key.pass", $passwordText, $utf8)
    $mineText = Get-PublicKeyText $mine
    $otherText = Get-PublicKeyText $other

    $err = Invoke-Release @($mineText)
    Require ($err -eq '' -and -not $global:FixtureDraft -and (Test-Signed)) "a normal release must be signed and published: $err"
    Write-Host 'PASS a normal release is signed and published'

    # docs/releasing.md "Changing the key": the new key is listed after the old one, then signs alone.
    $err = Invoke-Release @($otherText, $mineText)
    Require ($err -eq '' -and -not $global:FixtureDraft) "any key built into the app may sign: $err"
    Write-Host 'PASS the second key built into the app may sign'

    $err = Invoke-Release @($otherText)
    Require ($err -like '*does not match*' -and $global:FixtureDraft -and -not (Test-Signed)) "a key the app does not know must be refused: $err"
    Write-Host 'PASS a key the app does not know is refused'

    $err = Invoke-Release @($mineText) 'BatteryHub-Fix.exe'
    Require ($err -like '*BatteryHub-Fix.exe*' -and $global:FixtureDraft -and -not (Test-Signed)) "a file missing from the checksum list must stop the release: $err"
    Write-Host 'PASS a file missing from the checksum list stops the release'
} finally {
    $env:TEMP = $tempBefore
    if ($root.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -and (Test-Path -LiteralPath $root)) { Remove-Item -LiteralPath $root -Recurse -Force }
}
