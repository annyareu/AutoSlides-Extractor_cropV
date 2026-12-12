param([string]$Exe = (Join-Path $PSScriptRoot "AutoSlidesExtractor.exe"), [string]$Video = "", [string]$Output = "")
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { $Exe = 'C:\vid\AutoSlidesExtractor.exe' }
if (-not $Video) { $Video = 'C:\VIDEO\' + (-join ([char[]]@(1090,1077,1089,1090,95,1089,1083,1086,1078,1085,1099,1081))) + '.mp4' }
if (-not $Output) { $Output = Join-Path (Split-Path -Parent $Video) ('ASE_check_' + (Get-Date -Format 'yyyyMMdd_HHmmss')) }
if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { throw "Executable not found: $Exe" }
if (-not (Test-Path -LiteralPath $Video -PathType Leaf)) { throw "Video not found: $Video" }
if (Test-Path -LiteralPath $Output) { throw "Use a new report directory: $Output" }
New-Item -ItemType Directory -Path $Output | Out-Null
$initial = (Get-FileHash -LiteralPath $Video -Algorithm SHA256).Hash
$exeHash = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
$records = @()
function Invoke-Check([string]$Name,[string[]]$Arguments) {
  $log = Join-Path $Output ($Name + '.ndjson')
  $err = Join-Path $Output ($Name + '.stderr.txt')
  & $Exe @Arguments 2>$err | Tee-Object -FilePath $log
  $code = $LASTEXITCODE
  $script:records += [ordered]@{name=$Name;exitCode=$code;log=$log;stderr=$err}
  return $code
}
Invoke-Check 'capabilities' @('--cli','--capabilities') | Out-Host
Invoke-Check 'cpu-scenario' @('--cli','--scenario-profile','local-ml-smart','--video',$Video,'--output',(Join-Path $Output 'scenario')) | Out-Host
Invoke-Check 'cuda-strict' @('--cli','--json','--video',$Video,'--output',(Join-Path $Output 'cuda'),'--video-decoder','CUDA','--video-decoder-fallback','false') | Out-Host
$final = (Get-FileHash -LiteralPath $Video -Algorithm SHA256).Hash
[ordered]@{exe=$Exe;exeSha256=$exeHash;video=$Video;sourceBefore=$initial;sourceAfter=$final;sourceUnchanged=($initial -eq $final);checks=$records} | ConvertTo-Json -Depth 8 | Set-Content -Encoding UTF8 (Join-Path $Output 'summary.json')
if ($initial -ne $final) { throw "Source hash changed!" }
if ($records[0].exitCode -ne 0 -or $records[1].exitCode -ne 0) { throw "Core contract failed; see report: $Output" }
Write-Host "CPU scenario succeeded; CUDA availability is reported separately. Results: $Output"
