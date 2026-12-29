[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$Out,
    [switch]$Initialize,
    [switch]$Open,
    [switch]$CheckOnly
)
$ErrorActionPreference = 'Stop'
if (!$IsWindows -or ![IO.Path]::IsPathFullyQualified($Out)) { throw 'Choose the Windows build output.' }
$settings = Get-Content -LiteralPath (Join-Path $Out 'client/mini/config.js') -Raw
if ($settings -cnotmatch "^module\.exports = \{ endpoint: '(https://[a-z0-9-]+\.dev-hz\.cloudbasefunction\.cn)/d1/check', devicesEndpoint: '\1/d1/live' \}$") {
    throw 'Check both approved HTTPS endpoints.'
}
$endpoint = $Matches[1] + '/d1/live'
$protected = (Get-Content -LiteralPath (Join-Path $Out 'panel.dpapi') -Raw).Trim()
$secret = ConvertTo-SecureString $protected
$key = [Net.NetworkCredential]::new('', $secret).Password
$key | node (Join-Path $PSScriptRoot 'prepare.cjs') (Join-Path $Out 'R1') --verify
if ($LASTEXITCODE -ne 0) { throw 'Verify the local bundle and expiry.' }
if ($CheckOnly -and ($Open -or $Initialize)) { throw 'Offline check must run alone.' }
if ($Initialize) {
    $result = Invoke-RestMethod -Method Post -Uri $endpoint -ContentType 'application/json' -MaximumRedirection 0 -TimeoutSec 18 -SkipHttpErrorCheck -Body '{"action":"init"}' -Headers @{Authorization="Bearer $key"}
    if (!$result.ok -or !$result.ready) { throw 'Check the deployment.' }
}
$mode = if ($CheckOnly) { '--self-test' } elseif ($Open) { '--open' } else { '--local' }
$key | node (Join-Path $PSScriptRoot 'panel.cjs') $Out $mode
if ($LASTEXITCODE -ne 0) { throw 'Panel could not run.' }
