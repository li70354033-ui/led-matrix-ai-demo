[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$Out,
    [string]$CompilerPath='C:\Program Files (x86)\Tencent\微信web开发者工具\resources\app.asar.unpacked\node_modules\wcc-exec'
)
$ErrorActionPreference = 'Stop'
if (-not [IO.Path]::IsPathRooted($Out)) {throw 'Absolute output path required.'}
if ([IO.Path]::GetFullPath($Out).StartsWith($PSScriptRoot,[StringComparison]::OrdinalIgnoreCase)) {throw 'Keep output outside the sources.'}
function Assert-ProcessSuccess {
    if ($LASTEXITCODE -ne 0) {throw "Process failed with code $LASTEXITCODE"}
}
[IO.Directory]::CreateDirectory($Out) | Out-Null
Push-Location -LiteralPath $PSScriptRoot
try {
    node --test --test-reporter=spec tests/*.test.js
    Assert-ProcessSuccess
    # Compile the actual distribution copy. Compiling WXML alone misses missing page registration files.
    $client = Join-Path $Out 'client-check'
    & .\prepare.ps1 -Out $client
    node tests/check-package.cjs $client
    Assert-ProcessSuccess
    Get-ChildItem 'mini','uniCloud-alipay','simulation','live','mailbox' -Filter '*.json' -Recurse -File | ForEach-Object {
        $null=Get-Content -LiteralPath $_.FullName -Raw -Encoding utf8 | ConvertFrom-Json
    }
    Get-ChildItem 'mini','uniCloud-alipay','simulation','live','mailbox' -Filter '*.js' -Recurse -File | ForEach-Object {
        node --check $_.FullName
        Assert-ProcessSuccess
    }
    Set-Location -LiteralPath (Join-Path $client 'mini')
    $js=Join-Path $Out 'ui.generated.js'
    $css=Join-Path $Out 'ui.compiled.css'
    & (Join-Path $CompilerPath 'wcc.exe') -o $js ./pages/mailbox/index.wxml
    Assert-ProcessSuccess
    & (Join-Path $CompilerPath 'wcsc.exe') -pc 2 -o $css ./app.wxss ./pages/mailbox/index.wxss
    Assert-ProcessSuccess
    if((Get-Item -LiteralPath $css).Length -eq 0){throw 'Empty styles'}
    node (Join-Path $PSScriptRoot 'tests/compiled-mailbox.cjs') $js
    Assert-ProcessSuccess
} finally {
    Pop-Location
}
