# Build a client-only copy. Existing local AppID and endpoint survive source refreshes.
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$Out,
    [string]$Endpoint,
    [string]$AppId,
    [switch]$Simulation
)
$ErrorActionPreference = 'Stop'
if (-not [IO.Path]::IsPathRooted($Out)) { throw "Provide an absolute output path." }
$Out = [IO.Path]::GetFullPath($Out)
if ($Out.StartsWith($PSScriptRoot, [StringComparison]::OrdinalIgnoreCase)) { throw "Keep the import folder outside the sources." }
if ($PSBoundParameters.ContainsKey('Endpoint') -and $Endpoint -and $Endpoint -notmatch '^https://[a-z0-9.-]+(?::\d{1,5})?(?:/[a-z0-9._~/-]*)?$') {throw "Provide the HTTPS function URL, with no query or credentials."}
if ($AppId -and $AppId -cnotmatch '^wx[0-9a-f]{16}$') {throw 'Check the Mini Program AppID.'}
if ($Endpoint -and $Endpoint -cnotmatch '^https://[a-z0-9.-]+/d1/check$') { throw 'Use the approved login URL.' }
$route=if($Simulation){'/d1/live'}else{'/d1/device'}
$marker=if($Simulation){'.d1-20b3'}else{'.d1-mailbox'}
$DevicesEndpoint = if ($Endpoint) { $Endpoint -replace '/d1/check$', $route } else { '' }
$utf8 = [Text.UTF8Encoding]::new($false)
$config = Join-Path $Out 'project.config.json'
$template = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'project.config.json') -Raw -Encoding UTF8 | ConvertFrom-Json
if ((Test-Path -LiteralPath $Out) -and (Get-ChildItem -LiteralPath $Out -Force | Select-Object -First 1)) {
    if (-not (Test-Path -LiteralPath (Join-Path $Out $marker))) {throw 'Choose an empty folder.'}
}
[IO.Directory]::CreateDirectory($Out) | Out-Null
[IO.File]::WriteAllText((Join-Path $Out $marker),$marker,$utf8)
if ($Simulation) { $template.projectname='D1-20B-3' }
if ($AppId) { $template.appid=$AppId }
if (-not (Test-Path -LiteralPath $config) -or $AppId) {
    [IO.File]::WriteAllText($config, ($template|ConvertTo-Json -Depth 10),$utf8)
}
$source = Join-Path $PSScriptRoot 'mini'
$mini = Join-Path $Out 'mini'
[IO.Directory]::CreateDirectory($mini) | Out-Null
$files = @('app.js','app.json','app.wxss','sitemap.json')
$app = Get-Content -LiteralPath (Join-Path $source 'app.json') -Raw -Encoding UTF8 | ConvertFrom-Json
if ($Simulation) { $app.pages=@('pages/live/index') } else { $files+='matrix.js' }
foreach ($page in $app.pages) {
    if ($page -notmatch '^pages/[A-Za-z0-9_-]+(/[A-Za-z0-9_-]+)+$') {throw "Invalid page path: $page"}
    foreach ($extension in '.json','.js','.wxss','.wxml') {
        $files += "$page$extension"
    }
}
foreach($file in $files) {
    if (-not (Test-Path -LiteralPath (Join-Path $source $file) -PathType Leaf)) {throw "Missing client file: $file"}
}
foreach($file in $files) {
    $dest = Join-Path $mini $file
    [IO.Directory]::CreateDirectory((Split-Path $dest -Parent))|Out-Null
    Copy-Item -LiteralPath (Join-Path $source $file) -Destination $dest -Force
}
if ($Simulation) {
    [IO.File]::WriteAllText((Join-Path $mini 'app.json'),($app | ConvertTo-Json -Depth 8),$utf8)
} else {
    & node (Join-Path $PSScriptRoot 'mailbox/font.cjs') $mini
    if ($LASTEXITCODE -ne 0) { throw 'Font packaging failed.' }
}
$settings = Join-Path $mini 'config.js'
if ($PSBoundParameters.ContainsKey('Endpoint') -or -not (Test-Path -LiteralPath $settings)) {
    [IO.File]::WriteAllText($settings, ("module.exports = { endpoint: '" + $Endpoint + "', devicesEndpoint: '" + $DevicesEndpoint + "' }"),$utf8)
}
Write-Output "Ready to import: $Out"
