# PowerShell 7. Creates a fresh local operator key, never uploads or changes cloud resources.
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$Out,
    [Parameter(Mandatory=$true)][string]$LoginClient
)
$ErrorActionPreference = 'Stop'
if (!$IsWindows -or $PSVersionTable.PSVersion.Major -lt 7) {throw 'Use PowerShell 7 on Windows.'}
if (![IO.Path]::IsPathFullyQualified($Out) -or ![IO.Path]::IsPathFullyQualified($LoginClient)) {
    throw 'Use absolute paths.'
}
$Out = [IO.Path]::GetFullPath($Out)
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
if ($Out.StartsWith($repo, [StringComparison]::OrdinalIgnoreCase) -or (Test-Path -LiteralPath $Out)) {
    throw 'Choose a new directory outside the worktree.'
}
$app = Get-Content -LiteralPath (Join-Path $LoginClient 'project.config.json') -Raw | ConvertFrom-Json
$settings = Get-Content -LiteralPath (Join-Path $LoginClient 'mini/config.js') -Raw
if ($app.appid -cnotmatch '^wx[0-9a-f]{16}$' -or
    $settings -cnotmatch "^\s*module.exports\s*=\s*\{\s*endpoint:\s*'(https://[a-z0-9-]+\.dev-hz\.cloudbasefunction\.cn/d1/check)'\s*\}\s*;?\s*$") {
    throw 'Review the approved login project first.'
}
$endpoint = $Matches[1]
& (Join-Path $PSScriptRoot '../prepare.ps1') -Out (Join-Path $Out 'client') -AppId $app.appid -Endpoint $endpoint -Simulation
$key = [Convert]::ToHexString([Security.Cryptography.RandomNumberGenerator]::GetBytes(32)).ToLowerInvariant()
$sealed = ConvertFrom-SecureString (ConvertTo-SecureString $key -AsPlainText -Force)
[IO.File]::WriteAllText((Join-Path $Out 'panel.dpapi'),$sealed,[Text.Encoding]::ASCII)
$key | node (Join-Path $PSScriptRoot 'prepare.cjs') (Join-Path $Out 'R1')
if ($LASTEXITCODE -ne 0) { throw 'Failed to prepare live bundle.' }
