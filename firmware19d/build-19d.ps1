[CmdletBinding()]
param([string]$SdkRoot='D:\LED_D1\sdk07', [string]$Project=$PSScriptRoot,
      [string]$Out='D:\LED_D1\build19D-clean', [ValidateSet('build','size','reconfigure','partition-table','check')][string]$Action='build')
$ErrorActionPreference='Stop'
$env:IDF_PATH=(Join-Path $SdkRoot 'esp-idf-v6.0.1').Replace('\','/')
$env:IDF_TOOLS_PATH=Join-Path $SdkRoot 'tools'
$env:PYTHONUTF8='1'
$env:IDF_COMPONENT_MANAGER='0'
$env:IDF_TARGET='esp32s3'
$env:IDF_GITHUB_ASSETS='dl.espressif.com/github_assets'
$env:IDF_PYTHON_ENV_PATH=Join-Path $env:IDF_TOOLS_PATH 'python_env\idf6.0_py3.12_env'
$py=Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
if(!(Test-Path -LiteralPath $py)){ throw "ESP-IDF v6.0.1 Python 3.12 environment not found at $py" }
if(!(Test-Path (Join-Path $Project 'main\version.h'))){throw 'Invalid D1 path'}
$env:PATH=(Split-Path $py)+';'+$env:PATH
$envs=& $py "$env:IDF_PATH/tools/idf_tools.py" export --format key-value
if ($LASTEXITCODE -ne 0){throw 'Failed to export ESP-IDF environment'}
foreach($line in $envs){
    if($line -match '^([A-Z_0-9]+)=(.*)$'){
        [Environment]::SetEnvironmentVariable($Matches[1],$Matches[2].Replace('%PATH%',$env:PATH),'Process')
    }
}
if($Action -eq 'check'){
    & $py "$env:IDF_PATH/tools/idf_tools.py" check
    if($LASTEXITCODE -ne 0){throw 'Check failed'}
    & $py "$env:IDF_PATH/tools/idf.py" --version
} else {
    # idf.py resolves directory junctions and the Windows cross compiler cannot
    # open paths containing Chinese characters. Stage only build inputs.
    $stage=Join-Path $Out 'inputs'
    $src=Join-Path $stage 'firmware'
    $files=@('CMakeLists.txt','partitions.csv','sdkconfig.defaults')
    $files+=Get-ChildItem (Join-Path $Project 'main') -File | Where-Object { $_.Extension -in '.c','.h' -or $_.Name -in 'Kconfig.projbuild','CMakeLists.txt' } | ForEach-Object { 'main/'+$_.Name }
    $files+='d1_pinmap.h'
    $files+='main/web/index.html'
    $files+='main/web/setup.html'
    $files+='font/matrix16.bin'
    $hashes=[ordered]@{}
    foreach($file in $files) {
        $from=Join-Path $Project $file
        $to=[IO.Path]::GetFullPath((Join-Path $src $file))
        $null=New-Item -ItemType Directory -Force -Path (Split-Path $to)
        $h=(Get-FileHash -LiteralPath $from -Algorithm SHA256).Hash
        if(!(Test-Path -LiteralPath $to) -or (Get-FileHash -LiteralPath $to).Hash -ne $h) {
            Copy-Item -LiteralPath $from -Destination $to -Force
            # A copied file may predate a cached object, even if the hash changed.
            [IO.File]::SetLastWriteTimeUtc($to,[DateTime]::UtcNow)
        }
        if((Get-FileHash -LiteralPath $to).Hash -ne $h){throw "Stage mismatch $file"}
        $hashes[$file]=$h
    }
    $hashes|ConvertTo-Json|Set-Content -Encoding utf8 -LiteralPath "$stage/input-sha256.json"
    & $py "$env:IDF_PATH/tools/idf.py" -C $src -B $Out -D "SDKCONFIG=$Out/sdkconfig" $Action
}
if($LASTEXITCODE -ne 0){throw "IDF action failed: $Action"}
