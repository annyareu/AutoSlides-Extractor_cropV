param([string]$Exe = (Join-Path $PSScriptRoot "AutoSlidesExtractor.exe"), [string]$Video = "", [string]$Output = "")
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { $Exe = 'C:\vid\AutoSlidesExtractor.exe' }
if (-not $Video) { $Video = 'C:\VIDEO\' + (-join ([char[]]@(1090,1077,1089,1090,95,1089,1083,1086,1078,1085,1099,1081))) + '.mp4' }
if (-not $Output) { $Output = Join-Path (Split-Path -Parent $Video) ('ASE_check_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff')) }
if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { throw "Executable not found: $Exe" }
if (-not (Test-Path -LiteralPath $Video -PathType Leaf)) { throw "Video not found: $Video" }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
$Video = (Resolve-Path -LiteralPath $Video).Path
$Output = [IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $Output) { throw "Use a new report directory: $Output" }
New-Item -ItemType Directory -Path $Output | Out-Null
$initial = (Get-FileHash -LiteralPath $Video -Algorithm SHA256).Hash
$exeHash = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
$records = @()

# Start-Process uses a Windows command-line string. Quote using the CRT
# backslash/quote rules, including paths with spaces and trailing backslashes.
function Quote-NativeArgument([string]$Value) {
    return '"' + (($Value -replace '(\\*)"', '$1$1\"') -replace '(\\+)$', '$1$1') + '"'
}
function Read-Events([string]$Path) {
    if (Test-Path -LiteralPath $Path) {
        foreach ($line in (Get-Content -LiteralPath $Path -Encoding UTF8)) {
            if ($line.TrimStart().StartsWith('{')) {
                try { $line | ConvertFrom-Json -ErrorAction Stop } catch { }
            }
        }
    }
}
function Invoke-Check([string]$Name,[string[]]$Arguments) {
    $log = Join-Path $Output ($Name + '.ndjson')
    $err = Join-Path $Output ($Name + '.stderr.txt')
    $code = -1
    $launchError = $null
    Write-Host "Running $Name; stdout: $log"
    try {
        $commandLine = ($Arguments | ForEach-Object { Quote-NativeArgument $_ }) -join ' '
        # No PowerShell native-command pipeline: stderr is ordinary child data,
        # not a NativeCommandError/terminating exception in Windows PS 5.1.
        $process = Start-Process -FilePath $Exe -ArgumentList $commandLine -NoNewWindow -Wait -PassThru -RedirectStandardOutput $log -RedirectStandardError $err
        $code = $process.ExitCode
        $process.Dispose()
    } catch {
        $launchError = $_.Exception.Message
        Write-Warning "$Name could not run: $launchError"
    }
    $events = @(Read-Events $log)
    $errors = @(Read-Events $err)
    $status = 'failed'
    if ($Name -eq 'capabilities' -and $code -eq 0 -and @($events | Where-Object { $_.event -eq 'capabilities' }).Count) { $status = 'passed' }
    if ($Name -eq 'cpu-scenario' -and $code -eq 0) {
        $done = $events | Where-Object { $_.event -eq 'scenario_done' } | Select-Object -Last 1
        if ($done -and $done.status -in @('completed','completed_with_warnings') -and $done.report -and (Test-Path -LiteralPath $done.report -PathType Leaf)) {
            $status = $done.status
        }
    }
    if ($Name -eq 'cuda-strict') {
        if ($code -eq 0 -and @($events | Where-Object { $_.event -eq 'done' }).Count) { $status = 'available' }
        elseif ($code -eq 4 -and @($errors | Where-Object { $_.event -eq 'error' -and $_.category -eq 'processing_failed' -and $_.message -match 'Requested video decoder CUDA failed initialization or real frame decode' }).Count) {
            $status = 'unavailable'
        }
    }
    $script:records += [ordered]@{name=$Name;exitCode=$code;status=$status;log=$log;stderr=$err;launchError=$launchError}
    Write-Host "$Name : $status (exit $code)"
    if ($status -eq 'failed' -and (Test-Path -LiteralPath $err)) { Get-Content -LiteralPath $err -Encoding UTF8 -Tail 5 | Out-Host }
}

Invoke-Check 'capabilities' @('--cli','--capabilities')
Invoke-Check 'cpu-scenario' @('--cli','--scenario-profile','local-ml-smart','--video',$Video,'--output',(Join-Path $Output 'scenario'))
Invoke-Check 'cuda-strict' @('--cli','--json','--video',$Video,'--output',(Join-Path $Output 'cuda'),'--video-decoder','CUDA','--video-decoder-fallback','false')
$final = (Get-FileHash -LiteralPath $Video -Algorithm SHA256).Hash
$cpuOk = $records[0].status -eq 'passed' -and $records[1].status -in @('completed','completed_with_warnings')
$cudaOk = $records[2].status -in @('available','unavailable')
$passed = $initial -eq $final -and $cpuOk -and $cudaOk
[ordered]@{checkerVersion=6;exe=$Exe;exeSha256=$exeHash;video=$Video;sourceBefore=$initial;sourceAfter=$final;sourceUnchanged=($initial -eq $final);cpuStatus=$records[1].status;cudaStatus=$records[2].status;passed=$passed;checks=$records} | ConvertTo-Json -Depth 8 | Set-Content -Encoding UTF8 (Join-Path $Output 'summary.json')
Write-Host "Report: $(Join-Path $Output 'summary.json')"
if (-not $passed) { Write-Host 'One or more required checks failed. See summary.json.'; exit 1 }
Write-Host 'CPU scenario succeeded; CUDA availability is reported separately.'
exit 0
