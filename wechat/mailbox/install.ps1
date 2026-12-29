# A service operation for one explicitly selected USB board. Never called by build.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Vault,
    [Parameter(Mandatory)][ValidatePattern('^[A-Z0-9][A-Z0-9_-]{2,23}\z')][string]$Device,
    [switch]$Apply
)
$ErrorActionPreference='Stop'
if (!$Apply -or !$IsWindows -or $PSVersionTable.PSVersion.Major -lt 7 -or
    ![IO.Path]::IsPathFullyQualified($Vault) -or $Device -cnotmatch '^[A-Z0-9][A-Z0-9_-]{2,23}\z') {
    throw 'Requires explicit -Apply, PowerShell 7 on Windows, absolute vault path and exact board ID.'
}
try {
    $cipher=Get-Content -LiteralPath (Join-Path $Vault ($Device+'.dpapi')) -Raw
    $secure=ConvertTo-SecureString $cipher
    $plain=[Net.NetworkCredential]::new('',$secure).Password
    if (($plain|ConvertFrom-Json).id -cne $Device) { throw 'Wrong device.' }
    $plain | python -B (Join-Path $PSScriptRoot '../../firmware19d/service/mailbox.py') --apply
    if ($LASTEXITCODE -ne 0) {throw 'USB provisioning failed.'}
} catch {
    throw 'Provisioning not confirmed. Check vault, board identity and USB state before retrying.'
} finally {
    $plain=$null
    if ($secure) {$secure.Dispose()}
}
