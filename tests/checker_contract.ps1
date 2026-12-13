# Windows PowerShell 5.1: reproduce native stderr + expected nonzero CUDA exit.
$ErrorActionPreference = 'Stop'
$root = Join-Path ([IO.Path]::GetTempPath()) ('ASE checker ' + [Guid]::NewGuid().ToString())
New-Item -ItemType Directory -Path $root | Out-Null
try {
    $exe = Join-Path $root 'test native.exe'
    $video = Join-Path $root ('video ' + [char]0x0442 + "'s.mp4")
    [IO.File]::WriteAllText($video, 'immutable fixture')
    $code = @'
using System;
using System.IO;
using System.Linq;
public class NativeFixture {
  static int Main(string[] a) {
    if(a.Contains("--capabilities")) { Console.WriteLine("{\"event\":\"capabilities\"}"); return 0; }
    var v = a[Array.IndexOf(a,"--video")+1];
    if(!File.Exists(v)) { Console.Error.WriteLine("argument quoting broken"); return 7; }
    if(a.Contains("--scenario-profile")) {
      if(Environment.GetEnvironmentVariable("ASE_TEST_CPU_FAIL")=="1") { Console.Error.WriteLine("CPU test failure"); return 8; }
      var d = a[Array.IndexOf(a,"--output")+1];
      Directory.CreateDirectory(d);
      var p = Path.Combine(d,"run.json");
      File.WriteAllText(p,"{}");
      Console.WriteLine("{\"event\":\"scenario_done\",\"status\":\"completed\",\"report\":\""+p.Replace("\\","\\\\").Replace("\"","\\\"")+"\"}");
      return 0;
    }
    if(Environment.GetEnvironmentVariable("ASE_TEST_CUDA_OTHER")=="1") {
      Console.Error.WriteLine("{\"category\":\"processing_failed\",\"event\":\"error\",\"exitCode\":4,\"message\":\"unexpected processing failure\"}"); return 4;
    }
    Console.Error.WriteLine("{\"category\":\"processing_failed\",\"event\":\"error\",\"exitCode\":4,\"message\":\"Failed to open video for analysis: Requested video decoder CUDA failed initialization or real frame decode: cuda: init failed; \"}");
    return 4;
  }
}
'@
    Add-Type -TypeDefinition $code -OutputAssembly $exe -OutputType ConsoleApplication
    $checker = Join-Path (Split-Path -Parent $PSScriptRoot) 'tools\ASE_check_v6.ps1'
    function Test-Case([string]$Name,[int]$Expected,[string]$Cpu,[string]$Cuda) {
        $out = Join-Path $root $Name
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $checker -Exe $exe -Video $video -Output $out
        $rc = $LASTEXITCODE
        if ($rc -ne $Expected) { throw "$Name exit $rc != $Expected" }
        $summary = Get-Content -LiteralPath (Join-Path $out 'summary.json') -Raw -Encoding UTF8 | ConvertFrom-Json
        if ($summary.checks.Count -ne 3 -or -not $summary.sourceUnchanged -or $summary.cpuStatus -ne $Cpu -or $summary.cudaStatus -ne $Cuda -or $summary.passed -ne ($Expected -eq 0)) { throw "Invalid summary: $Name" }
    }
    Test-Case 'normal no CUDA' 0 'completed' 'unavailable'
    $env:ASE_TEST_CPU_FAIL='1'
    Test-Case 'CPU failure' 1 'failed' 'unavailable'
    Remove-Item Env:\ASE_TEST_CPU_FAIL
    $env:ASE_TEST_CUDA_OTHER='1'
    Test-Case 'other CUDA error' 1 'completed' 'failed'
    Remove-Item Env:\ASE_TEST_CUDA_OTHER
    Write-Host 'Checker contract PASS: PS5 native stderr, spaces/Unicode/apostrophe, expected CUDA failure, real failures, final report.'
} finally {
    Remove-Item Env:\ASE_TEST_CPU_FAIL,Env:\ASE_TEST_CUDA_OTHER -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $root -Recurse -Force
}
