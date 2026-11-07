<#
.SYNOPSIS
  Builds llama.cpp's llama-server and llama-bench for RedSquirrel's local models: CUDA for an
  NVIDIA workstation, or CPU-only for laptops. Checks the machine first and says what is missing.

.EXAMPLE
  .\Build-LlamaServer.ps1 -Source D:\src\llama.cpp            # CUDA (RTX 50 series: sm_120)
  .\Build-LlamaServer.ps1 -Source D:\src\llama.cpp -Cpu       # CPU only (Core Ultra, Ryzen)

  llama.cpp is MIT-licensed; clone it once with: git clone https://github.com/ggml-org/llama.cpp
#>
param(
    [Parameter(Mandatory = $true)] [string] $Source,
    [switch] $Cpu,
    [string] $CudaArchitectures = "120",   # RTX 50 series (Blackwell); 89 for RTX 40, 86 for RTX 30
    [string] $Output = (Join-Path $env:LOCALAPPDATA "RedSquirrel\llama")
)
$ErrorActionPreference = "Stop"

function Find-Tool([string] $name) {
    $tool = Get-Command $name -ErrorAction SilentlyContinue
    if ($tool) { return $tool.Source }
    return $null
}

Write-Host "== Machine" -ForegroundColor Cyan
$cmake = Find-Tool "cmake"
if (-not $cmake) { throw "cmake is not on the PATH (it comes with Visual Studio's C++ workload)" }
Write-Host "cmake:   $cmake"
if (-not $Cpu) {
    $smi = Find-Tool "nvidia-smi"
    if (-not $smi) { throw "nvidia-smi not found: is the NVIDIA driver installed? Use -Cpu for a CPU build." }
    $gpu = & $smi --query-gpu=name,memory.total,driver_version --format=csv,noheader
    Write-Host "GPU:     $gpu"
    $nvcc = Find-Tool "nvcc"
    if (-not $nvcc -and $env:CUDA_PATH) { $nvcc = Join-Path $env:CUDA_PATH "bin\nvcc.exe" }
    if (-not $nvcc -or -not (Test-Path $nvcc)) { throw "nvcc not found: install the CUDA Toolkit (12.8 or later for RTX 50 series)" }
    $cudaVersion = (& $nvcc --version | Select-String "release").ToString()
    Write-Host "CUDA:    $cudaVersion"
    if ($CudaArchitectures -eq "120" -and $cudaVersion -match "release (\d+)\.(\d+)") {
        if ([int]$Matches[1] -lt 12 -or ([int]$Matches[1] -eq 12 -and [int]$Matches[2] -lt 8)) {
            throw "RTX 50 series needs CUDA 12.8 or later; found $($Matches[0])"
        }
    }
}
if (-not (Test-Path (Join-Path $Source "CMakeLists.txt"))) { throw "$Source is not a llama.cpp checkout" }

$flavour = if ($Cpu) { "cpu" } else { "cuda" }
$build = Join-Path $Source "build-redsquirrel-$flavour"
$options = @("-S", $Source, "-B", $build, "-DLLAMA_CURL=OFF", "-DLLAMA_BUILD_TESTS=OFF", "-DLLAMA_BUILD_EXAMPLES=OFF", "-DLLAMA_BUILD_SERVER=ON")
if ($Cpu) {
    $options += @("-DGGML_CUDA=OFF", "-DGGML_NATIVE=OFF", "-DGGML_AVX2=ON")   # runs on any CPU with AVX2, not only this one
} else {
    $options += @("-DGGML_CUDA=ON", "-DCMAKE_CUDA_ARCHITECTURES=$CudaArchitectures")
}

Write-Host "== Configure ($flavour)" -ForegroundColor Cyan
& $cmake @options
if ($LASTEXITCODE -ne 0) { throw "configure failed" }
Write-Host "== Build" -ForegroundColor Cyan
& $cmake --build $build --config Release --target llama-server llama-bench -j
if ($LASTEXITCODE -ne 0) { throw "build failed" }

$target = Join-Path $Output $flavour
New-Item -ItemType Directory -Force -Path $target | Out-Null
$binaries = Get-ChildItem -Path $build -Recurse -Include "llama-server.exe", "llama-bench.exe", "*.dll" | Where-Object { $_.FullName -match "Release" }
$binaries | Copy-Item -Destination $target -Force
if (-not $Cpu -and $env:CUDA_PATH) {
    # The CUDA runtime the build links, so the folder also runs on a machine without the toolkit (the 20 GB station).
    Get-ChildItem (Join-Path $env:CUDA_PATH "bin") -Include "cudart64_*.dll", "cublas64_*.dll", "cublasLt64_*.dll" -Recurse | Copy-Item -Destination $target -Force
}
Write-Host "== Done: $target" -ForegroundColor Green
Get-ChildItem $target | Select-Object Name, Length | Format-Table -AutoSize
