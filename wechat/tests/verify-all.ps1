# Local-only regression. No serial devices, actual credentials, remote writes or uploads.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Out,
    [string]$SdkRoot='D:\LED_D1\sdk07',
    [switch]$SkipFirmwareBuild
)
$ErrorActionPreference = 'Stop'
if (!$IsWindows -or $PSVersionTable.PSVersion.Major -lt 7) {throw 'Use PowerShell 7 on Windows.'}
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
if (![IO.Path]::IsPathFullyQualified($Out)) {throw 'Use an absolute output path.'}
$Out=[IO.Path]::GetFullPath($Out)
if ($Out.StartsWith($repo,[StringComparison]::OrdinalIgnoreCase) -or (Test-Path -LiteralPath $Out)) {
    throw 'Use a fresh output directory outside this repository.'
}
[IO.Directory]::CreateDirectory($Out)|Out-Null
$results=[ordered]@{}
function Invoke-LocalCheck([string]$Name, [string]$Tool, [string[]]$Arguments) {
    $log=Join-Path $Out ($Name+'.log')
    $when=Get-Date
    Write-Output ("Starting "+$Name)
    & $Tool @Arguments *> $log
    $code=$LASTEXITCODE
    $results[$Name]=[ordered]@{exit=$code;seconds=[math]::Round(((Get-Date)-$when).TotalSeconds,1)}
    [IO.File]::WriteAllText((Join-Path $Out 'checks.json'),($results|ConvertTo-Json -Depth 4))
    if ($code) {throw ("Check failed in "+$Name+". See "+$log)}
}
Push-Location -LiteralPath $repo
try {
    $shell=(Get-Process -Id $PID).Path
    Invoke-LocalCheck 'wechat' $shell @('-NoProfile','-File','wechat/check.ps1','-Out',"$Out/client")
    Invoke-LocalCheck 'fleet' $shell @('-NoProfile','-File','wechat/tests/mailbox-build.ps1','-Out',"$Out/fake")
    Invoke-LocalCheck 'template' $shell @('-NoProfile','-File','wechat/mailbox/build.ps1','-Template','-Out',"$Out/template")
    $py=@('-B','-X','utf8')
    Invoke-LocalCheck 'service' 'python' ($py+@('-m','unittest','discover','-s','firmware19d/service','-p','test_*.py','-v'))
    Invoke-LocalCheck 'font' 'python' ($py+@('firmware19d/font/build.py','--check'))
    Invoke-LocalCheck 'portal' 'node' @('firmware19d/host_sim/test_setup.cjs')
    Invoke-LocalCheck 'web' 'node' @('firmware19d/host_sim/test_web.cjs')
    Invoke-LocalCheck 'game' 'python' ($py+@('-m','firmware19d.host_sim.snake_demo','--check'))
    Invoke-LocalCheck 'frames' 'python' ($py+@('-m','firmware19d.host_sim.phone_frames'))
    Invoke-LocalCheck 'host' 'python' ($py+@('-m','unittest','discover','-s','firmware19d/host_sim','-t','.','-v'))
    if (!$SkipFirmwareBuild) {
        Invoke-LocalCheck 'firmware' $shell @('-NoProfile','-File','firmware19d/build-19d.ps1','-Project',"$repo/firmware19d",'-SdkRoot',$SdkRoot,'-Out',"$Out/fw")
        Write-Output ("Application SHA-256 " + (Get-FileHash -LiteralPath "$Out/fw/led_matrix_demo.bin").Hash)
    }
    Get-Content -LiteralPath "$Out/host.log","$Out/service.log" | Select-String '^(Ran [0-9]+ tests|OK|.*\.\.\. skipped )'
    Get-Content -LiteralPath "$Out/wechat.log" | Select-String '(pass |fail |skipped )\d+$'
    Write-Output 'Completed offline checks. Physical hardware and hosted services require separate testing.'
} finally {Pop-Location}
