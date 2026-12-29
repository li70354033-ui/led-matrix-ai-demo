# Windows PowerShell 7. No serial or network activity.
[CmdletBinding(DefaultParameterSetName='Template')]
param(
    [Parameter(Mandatory)][string]$Out,
    [string]$LoginClient,
    [Parameter(ParameterSetName='Template',Mandatory)][switch]$Template,
    [Parameter(ParameterSetName='Fleet',Mandatory)][string]$Devices,
    [Parameter(ParameterSetName='Fleet',Mandatory)][string]$Vault
)
$ErrorActionPreference='Stop'
if (!$IsWindows -or $PSVersionTable.PSVersion.Major -lt 7) { throw 'Use PowerShell 7 on Windows.' }
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
function Get-ExternalPath([string]$Path) {
    if (![IO.Path]::IsPathFullyQualified($Path)) { throw 'Absolute path required.' }
    $full=[IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath($Path))
    if ($full.StartsWith($repo,[StringComparison]::OrdinalIgnoreCase)) { throw 'Keep files outside the sources.' }
    return $full
}
$Out=Get-ExternalPath $Out
if (Test-Path -LiteralPath $Out) { throw 'Choose a fresh output folder.' }
$options=@{}
if ($LoginClient) {
    $app=Get-Content -LiteralPath (Join-Path $LoginClient 'project.config.json') -Raw | ConvertFrom-Json
    $settings=Get-Content -LiteralPath (Join-Path $LoginClient 'mini/config.js') -Raw
    if ($app.appid -cnotmatch '^wx[0-9a-f]{16}$' -or
        $settings -cnotmatch "^\s*module.exports\s*=\s*\{\s*endpoint:\s*'(https://([a-z0-9][a-z0-9-]{0,61}[a-z0-9]\.dev-hz\.cloudbasefunction\.cn)/d1/check)'\s*\}\s*;?\s*$") {
        throw 'Use the approved login client.'
    }
    $server=$Matches[2]
    $options=@{AppId=$app.appid;Endpoint=$Matches[1]}
}
$records=@()
$mode=@()
if ($Template) {
    $mode=@('--template')
} else {
    if (!$LoginClient) { throw 'A fleet requires a configured LoginClient.' }
    $Vault=Get-ExternalPath $Vault
    $Devices=Get-ExternalPath $Devices
    if ($Vault.StartsWith($Out,[StringComparison]::OrdinalIgnoreCase) -or
        $Out.StartsWith($Vault,[StringComparison]::OrdinalIgnoreCase)) { throw 'Keep vault and output separate.' }
    $boards=Get-Content -Raw -LiteralPath $Devices | ConvertFrom-Json -NoEnumerate
    if ($boards -isnot [array] -or $boards.Count -lt 1 -or $boards.Count -gt 64) { throw 'Expected a list of 1-64 boards.' }
    $seen=@{}
    foreach ($b in $boards) {
        if ($b.id -isnot [string] -or $b.id -cnotmatch '^[A-Z0-9][A-Z0-9_-]{2,23}\z' -or
            $b.id -match '^(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])$' -or
            $b.usbSha256 -isnot [string] -or $b.usbSha256 -cnotmatch '^[a-f0-9]{64}\z' -or
            ($null -ne $b.topic -and ($b.topic -isnot [string] -or $b.topic -cnotmatch '^[a-zA-Z0-9]{1,64}\z')) -or
            ($b.psobject.Properties.Name | Where-Object {$_ -cnotin 'id','topic','usbSha256'})) { throw 'Invalid board record.' }
        foreach ($k in @('id','usbSha256','topic')) {
            if (!$b.$k) {continue}
            $name=$k+'-'+$b.$k
            if ($seen[$name]) {throw 'Duplicate board, USB identity or wake topic.'}
            $seen[$name]=$true
        }
    }
    [IO.Directory]::CreateDirectory($Vault) | Out-Null
    foreach ($b in $boards) {
        $file=Join-Path $Vault ($b.id+'.dpapi')
        if (Test-Path -LiteralPath $file) {
            $cipher=Get-Content -Raw -LiteralPath $file
            $secure=ConvertTo-SecureString $cipher
            $device=[Net.NetworkCredential]::new('',$secure).Password | ConvertFrom-Json
            if ($device.id -cne $b.id -or $device.host -cne $server -or $device.usbSha256 -cne $b.usbSha256 -or
                $device.token -cnotmatch '^[0-9a-f]{64}\z') {throw 'Vault identity mismatch.'}
        } else {
            $device=@{id=$b.id;host=$server;usbSha256=$b.usbSha256;
                token=[Convert]::ToHexString([Security.Cryptography.RandomNumberGenerator]::GetBytes(32)).ToLowerInvariant()}
            $secure=ConvertTo-SecureString ($device|ConvertTo-Json -Compress) -AsPlainText -Force
            $cipher=ConvertFrom-SecureString $secure
            $stream=[IO.File]::Open($file,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
            try { $stream.Write([Text.Encoding]::ASCII.GetBytes($cipher)) } finally { $stream.Dispose() }
        }
        $bytes=[Text.Encoding]::ASCII.GetBytes($device.token)
        $digest=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant()
        [Array]::Clear($bytes)
        $secure.Dispose()
        $device=$null
        $item=@{id=$b.id;hash=$digest}
        if ($b.topic) {$item.topic=$b.topic}
        $records+=$item
    }
}
& (Join-Path $PSScriptRoot '../prepare.ps1') -Out (Join-Path $Out 'client') @options
ConvertTo-Json -InputObject $records -Compress | node (Join-Path $PSScriptRoot 'package.cjs') $Out @mode
if ($LASTEXITCODE -ne 0) { throw 'Package failed.' }
