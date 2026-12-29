# Offline PowerShell 7 test. All identities are artificial, no serial commands.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference='Stop'
if (![IO.Path]::IsPathFullyQualified($Out) -or (Test-Path -LiteralPath $Out) -or
    [IO.Path]::GetFullPath($Out).StartsWith([IO.Path]::GetFullPath("$PSScriptRoot/../.."),[StringComparison]::OrdinalIgnoreCase)) {
    throw 'Use a fresh absolute directory outside the sources.'
}
$utf8=[Text.UTF8Encoding]::new($false)
[IO.Directory]::CreateDirectory("$Out/login/mini") | Out-Null
[IO.File]::WriteAllText("$Out/login/project.config.json",'{"appid":"wx0000000000000000"}',$utf8)
[IO.File]::WriteAllText("$Out/login/mini/config.js","module.exports = { endpoint: 'https://offline-test.dev-hz.cloudbasefunction.cn/d1/check' }",$utf8)
$rows=@(1..20 | ForEach-Object { @{id=("PANEL{0:d2}" -f $_);usbSha256=('{0:x64}' -f $_);topic="test$_"} })
$devices="$Out/fake.json"
$build=Join-Path $PSScriptRoot '../mailbox/build.ps1'
$params=@{LoginClient="$Out/login";Vault="$Out/fake-vault";Devices=$devices}
function Write-Fixture ($items) {
    [IO.File]::WriteAllText($devices,(ConvertTo-Json -InputObject $items -Compress),$utf8)
}
function Read-Registry ($name) {
    return Get-Content -LiteralPath "$Out/$name/uniCloud-alipay/cloudfunctions/d1-mailbox/registry.json" -Raw
}
Write-Fixture $rows
& $build @params -Out "$Out/fleet"
$raw=Read-Registry 'fleet'
$records=$raw|ConvertFrom-Json
if ($records.Count -ne 20 -or ($records.hash|Sort-Object -Unique).Count -ne 20 -or
    $raw -match 'usbSha256|token' -or (Get-ChildItem "$Out/fleet" -Recurse -Filter '*.dpapi')) {throw 'Registry isolation failed.'}
& $build @params -Out "$Out/repeat"
if ((Read-Registry 'repeat') -cne $raw) {throw 'Unexpected key rotation.'}
Write-Fixture @($rows[0])
& $build @params -Out "$Out/single"
if ((Read-Registry 'single') -notmatch '^\[') {throw 'Single-board registry must remain a list.'}
# The five sample boards must keep the same credentials even when input order changes.
Write-Fixture @($rows[4..0])
& $build @params -Out "$Out/five"
$five=Read-Registry 'five' | ConvertFrom-Json
if ($five.Count -ne 5) {throw 'Expected exactly five records.'}
foreach ($original in $records[0..4]) {
    $match=@($five | Where-Object { $_.id -ceq $original.id })
    if ($match.Count -ne 1 -or $match[0].topic -cne $original.topic -or $match[0].hash -cne $original.hash) {
        throw 'A sample board changed identity or wake topic.'
    }
}
$sealed=Get-Content "$Out/fake-vault/PANEL01.dpapi" -Raw | ConvertTo-SecureString
$device=[Net.NetworkCredential]::new('',$sealed).Password | ConvertFrom-Json
$sealed.Dispose()
$hash=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::ASCII.GetBytes($device.token))).ToLowerInvariant()
if ($hash -cne $records[0].hash -or $raw.Contains($device.token) -or $device.usbSha256 -cne $rows[0].usbSha256) {throw 'Wrong token binding.'}
$device=$null
foreach ($issue in 'duplicate','topic','changed') {
    if ($issue -eq 'duplicate') {Write-Fixture @($rows[0],$rows[0])}
    elseif ($issue -eq 'topic') {
        $other=$rows[1].Clone()
        $other.topic=$rows[0].topic
        Write-Fixture @($rows[0],$other)
    }
    else {$rows[0].usbSha256='f'*64;Write-Fixture @($rows[0])}
    $rejected=$false
    try { & $build @params -Out "$Out/$issue" } catch { $rejected=$true }
    if (!$rejected -or (Test-Path -LiteralPath "$Out/$issue")) {throw 'Unexpected provisioning success.'}
}
$errors=$null
$null=[Management.Automation.Language.Parser]::ParseFile((Resolve-Path "$PSScriptRoot/../mailbox/install.ps1").Path,[ref]$null,[ref]$errors)
if ($errors) {throw 'Invalid installer.'}
Write-Output 'Offline build OK. Single, five, twenty, reorder, repeat, duplicate identities/topics and changed identities.'
