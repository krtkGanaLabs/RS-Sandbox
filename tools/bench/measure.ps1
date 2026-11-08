# One command for the routine Windows check: build, test, index llama.cpp, time the questions, check ACO.
# Run from a RedSquirrel checkout (the CLI's worktree). Prints a short Markdown report and saves it as bench-results.md.
#   powershell -ExecutionPolicy Bypass -File tools\bench\measure.ps1 [-Clean] [-SkipBuild] [-SkipAco]
param(
    [string]$Llama = 'D:\0_Code\llama.cpp',
    [string]$LlamaData = 'D:\0_Code\rs-data-llama2',
    [string]$Aco = 'D:\0_Code\CodeAnalysis_Agentic\ACO_Exploration',
    [string]$AcoData = 'D:\0_Code\rs-data-aco',
    [int]$IndexLimitSeconds = 120,
    [switch]$Clean,
    [switch]$SkipBuild,
    [switch]$SkipAco
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$report = New-Object System.Collections.Generic.List[string]
function Add([string]$line) { $report.Add($line); Write-Host $line }
function Newest([string]$name) {
    Get-ChildItem -Path $root -Recurse -Filter $name -File -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -notmatch '\\CMakeFiles\\' } | Sort-Object LastWriteTime -Descending | Select-Object -First 1
}
# Runs a program, returns seconds, peak MB, exit code and the first lines of its output; kills it past the limit.
function Run([string]$exe, [string[]]$arguments, [int]$limitSeconds = 600, [int]$lines = 4) {
    $out = [System.IO.Path]::GetTempFileName()
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    $process = Start-Process -FilePath $exe -ArgumentList $arguments -NoNewWindow -PassThru -RedirectStandardOutput $out -RedirectStandardError "$out.err"
    $peak = 0
    while (-not $process.HasExited) {
        try { $process.Refresh(); $peak = [Math]::Max($peak, $process.PeakWorkingSet64) } catch {}
        if ($watch.Elapsed.TotalSeconds -gt $limitSeconds) { $process.Kill(); break }
        Start-Sleep -Milliseconds 100
    }
    $process.WaitForExit()
    $text = @(Get-Content $out -ErrorAction SilentlyContinue) + @(Get-Content "$out.err" -ErrorAction SilentlyContinue)
    Remove-Item $out, "$out.err" -ErrorAction SilentlyContinue
    [pscustomobject]@{ Seconds = [Math]::Round($watch.Elapsed.TotalSeconds, 2); PeakMb = [Math]::Round($peak / 1MB)
        Exit = $(if ($watch.Elapsed.TotalSeconds -gt $limitSeconds) { 'killed' } else { $process.ExitCode })
        Head = ($text | Select-Object -First $lines) -join ' / '; Text = $text }
}

Add "# Measurement at $(git -C $root rev-parse --short HEAD), $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
$busy = (Get-Counter '\Processor(_Total)\% Processor Time' -SampleInterval 1 -MaxSamples 2 | ForEach-Object { $_.CounterSamples.CookedValue } | Measure-Object -Average).Average
Add "CPU before start: $([Math]::Round($busy))%$(if ($busy -gt 15) { ' (busy: timings will be high)' })"

if (-not $SkipBuild) {
    Add ''; Add '## Build and tests'
    foreach ($tree in 'build', 'build-ui') {
        if ($Clean) { cmake --build "$root\$tree" --config Release --target clean | Out-Null }
        $watch = [System.Diagnostics.Stopwatch]::StartNew()
        $log = cmake --build "$root\$tree" --config Release --parallel 2>&1
        $problems = @($log | Select-String -Pattern ' (error|warning) [A-Z]+[0-9]+' | ForEach-Object { $_.Line.Trim() } | Sort-Object -Unique)
        Add "- $tree : exit $LASTEXITCODE, $([Math]::Round($watch.Elapsed.TotalSeconds))s, $($problems.Count) warnings/errors"
        $problems | Select-Object -First 5 | ForEach-Object { Add "  - $_" }
        if ($LASTEXITCODE -ne 0) { throw "build of $tree failed" }
    }
    foreach ($suite in 'RSCoreTests.exe', 'RedSquirrelTests.exe') {
        $exe = Newest $suite
        if (-not $exe) { Add "- $suite : not found"; continue }
        $run = Run $exe.FullName @('--gtest_brief=1') 900 0
        $summary = ($run.Text | Select-String -Pattern '^\[  (PASSED|FAILED|SKIPPED) ' | ForEach-Object { $_.Line.Trim() }) -join '; '
        Add "- $suite : $summary ($($run.Seconds)s)"
        $run.Text | Select-String -Pattern '^\[  FAILED  \] [A-Za-z]' | Select-Object -First 10 | ForEach-Object { Add "  - $($_.Line.Trim())" }
    }
}

$rs = Newest 'rs.exe'
if (-not $rs) { throw 'rs.exe not found; build first' }
Add ''; Add "## llama.cpp ($Llama, data $LlamaData)"
if ((git -C $Llama status --porcelain) -ne $null) { Add '- warning: the llama.cpp checkout has changes' }
$index = Run $rs.FullName @('--repo', $Llama, '--data', $LlamaData, 'index') $IndexLimitSeconds 2
Add "- index: $($index.Seconds)s, peak $($index.PeakMb) MB, exit $($index.Exit): $($index.Head)"
if ($index.Exit -ne 'killed') {
    Add ''; Add '| question | seconds | first lines |'; Add '| --- | --- | --- |'
    foreach ($question in @('callers llama_decode', 'callees llama_decode', 'callees llama_encode', 'explain_view view=impact target=llama_decode')) {
        $answer = Run $rs.FullName (@('--repo', $Llama, '--data', $LlamaData, '--no-index') + $question.Split(' ')) 120 3
        Add "| $question | $($answer.Seconds) | $($answer.Head -replace '\|', '/') |"
    }
}

if (-not $SkipAco) {
    Add ''; Add "## ACO ($Aco)"
    $acoBuild = Join-Path $env:TEMP 'rs-aco-build'
    $editor = if (Test-Path "$Aco\third_party\imgui") { 'ON' } else { 'OFF' }
    cmake -S $Aco -B $acoBuild -DACO_BUILD_EDITOR=$editor | Out-Null
    cmake --build $acoBuild --config Release --parallel 2>&1 | Out-Null
    Add "- build (editor $editor): exit $LASTEXITCODE"
    $tests = Get-ChildItem $acoBuild -Recurse -Filter 'aco_tests.exe' -File | Select-Object -First 1
    if ($tests) { $run = Run $tests.FullName @() 300 0; Add "- its tests: $(($run.Text | Select-Object -Last 1)) ($($run.Seconds)s)" }
    $eval = Run $rs.FullName @('--repo', $Aco, '--data', $AcoData, 'eval', "$root\tools\retrieval-eval\aco.eval.json") 300 0
    Add "- rs eval: $(($eval.Text | Select-String -Pattern '^Commands:' | Select-Object -First 1).Line) ($($eval.Seconds)s)"
    $eval.Text | Select-String -Pattern '^\| [0-9]+ .*\| (miss|error|partial)' | ForEach-Object { Add "  - $($_.Line)" }
}

$report | Set-Content -Path "$root\bench-results.md" -Encoding utf8
