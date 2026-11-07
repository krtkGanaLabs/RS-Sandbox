<#
.SYNOPSIS
  Starts llama-server with one model, sends three RedSquirrel-sized requests, and writes how fast
  it was to a Markdown table (one row per request), plus the model's SHA-256 for the allowlist.

.EXAMPLE
  .\Measure-LocalModel.ps1 -Model D:\models\Phi-4-mini-instruct-Q4_K_M.gguf
  .\Measure-LocalModel.ps1 -Model D:\models\Phi-4-mini-instruct-Q4_K_M.gguf -Cpu -Threads 6
#>
param(
    [Parameter(Mandatory = $true)] [string] $Model,
    [switch] $Cpu,
    [int] $Threads = 0,            # CPU: the performance cores; 0 lets llama.cpp choose
    [int] $Context = 8192,
    [int] $Port = 8080,
    [string] $Binaries = (Join-Path $env:LOCALAPPDATA ("RedSquirrel\llama\" + $(if ($Cpu) { "cpu" } else { "cuda" }))),
    [string] $Results = (Join-Path (Get-Location) "local-model-results.md")
)
$ErrorActionPreference = "Stop"
$server = Join-Path $Binaries "llama-server.exe"
if (-not (Test-Path $server)) { throw "No llama-server in $Binaries; run Build-LlamaServer.ps1 first" }
if (-not (Test-Path $Model)) { throw "No model file at $Model" }

$arguments = @("-m", $Model, "--host", "127.0.0.1", "--port", "$Port", "-c", "$Context", "--no-webui")
if ($Cpu) { $arguments += @("-ngl", "0"); if ($Threads -gt 0) { $arguments += @("-t", "$Threads") } }
else { $arguments += @("-ngl", "99") }

Write-Host "== Starting llama-server" -ForegroundColor Cyan
$started = Get-Date
$process = Start-Process -FilePath $server -ArgumentList $arguments -PassThru -WindowStyle Hidden
try {
    $base = "http://127.0.0.1:$Port"
    $ready = $false
    for ($attempt = 0; $attempt -lt 240 -and -not $ready; $attempt++) {
        Start-Sleep -Milliseconds 500
        if ($process.HasExited) { throw "llama-server stopped while loading (exit $($process.ExitCode))" }
        try { $ready = (Invoke-RestMethod "$base/health" -TimeoutSec 2).status -eq "ok" } catch { }
    }
    if (-not $ready) { throw "llama-server did not become ready in 2 minutes" }
    $loadSeconds = [math]::Round(((Get-Date) - $started).TotalSeconds, 1)

    $code = (1..40 | ForEach-Object { "void Axis::Step$_(int target) { if (target > limit) target = limit; Drive(target); }" }) -join "`n"
    $requests = @(
        @{ Name = "Title (short)";        Prompt = "Give a five-word title for: who calls Axis::Home and why?"; Tokens = 16 },
        @{ Name = "Commit message";       Prompt = "Write one commit message in the form type(scope): summary for this diff:`n-    Drive(target);`n+    Drive(Clamp(target));"; Tokens = 32 },
        @{ Name = "Summary (1500-token seed)"; Prompt = "Summarise in three sentences what this code does:`n$code"; Tokens = 96 }
    )
    $rows = @()
    foreach ($request in $requests) {
        $body = @{ prompt = $request.Prompt; n_predict = $request.Tokens; temperature = 0.2; cache_prompt = $false } | ConvertTo-Json
        $wall = [System.Diagnostics.Stopwatch]::StartNew()
        $reply = Invoke-RestMethod "$base/completion" -Method Post -Body $body -ContentType "application/json" -TimeoutSec 300
        $wall.Stop()
        $timings = $reply.timings
        $rows += "| $($request.Name) | $($timings.prompt_n) | $([math]::Round($timings.prompt_ms)) | $([math]::Round($timings.prompt_per_second)) | $($timings.predicted_n) | $([math]::Round($timings.predicted_per_second, 1)) | $([math]::Round($wall.Elapsed.TotalSeconds, 2)) |"
        Write-Host ("{0}: first token after {1} ms, {2} tokens/s" -f $request.Name, [math]::Round($timings.prompt_ms), [math]::Round($timings.predicted_per_second, 1))
    }

    $gpu = if ($Cpu) { "CPU only" } else { (& nvidia-smi --query-gpu=name,memory.total,driver_version --format=csv,noheader) -join "; " }
    $cpuName = (Get-CimInstance Win32_Processor | Select-Object -First 1).Name
    $hash = (Get-FileHash $Model -Algorithm SHA256).Hash.ToLower()
    $report = @(
        "## $(Split-Path $Model -Leaf) on $env:COMPUTERNAME ($(Get-Date -Format 'yyyy-MM-dd HH:mm'))",
        "",
        "- CPU: $cpuName",
        "- GPU: $gpu",
        "- Mode: $(if ($Cpu) { "CPU, threads $(if ($Threads -gt 0) { $Threads } else { 'auto' })" } else { 'CUDA, all layers on the GPU' }), context $Context",
        "- Load time: $loadSeconds s",
        "- SHA-256: ``$hash``",
        "",
        "| Request | Prompt tokens | First token (ms) | Prompt tokens/s | Answer tokens | Answer tokens/s | Wall (s) |",
        "|---|---|---|---|---|---|---|"
    ) + $rows + @("")
    Add-Content -Path $Results -Value ($report -join "`n") -Encoding UTF8
    Write-Host "== Written to $Results" -ForegroundColor Green
}
finally {
    if (-not $process.HasExited) { Stop-Process -Id $process.Id -Force }
}
