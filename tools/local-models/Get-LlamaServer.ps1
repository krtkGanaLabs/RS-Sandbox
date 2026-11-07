<#
.SYNOPSIS
  Downloads llama.cpp's own prebuilt llama-server for Windows (MIT) into
  %LOCALAPPDATA%\RedSquirrel\llama\cuda (or \cpu), so no CUDA Toolkit or build is needed.
  Only the NVIDIA driver must be installed. Building from source stays possible with Build-LlamaServer.ps1.

.EXAMPLE
  .\Get-LlamaServer.ps1          # CUDA build that the installed driver supports
  .\Get-LlamaServer.ps1 -Cpu     # CPU build, for laptops
#>
param(
    [switch] $Cpu,
    [string] $Output = (Join-Path $env:LOCALAPPDATA "RedSquirrel\llama")
)
$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"   # Invoke-WebRequest is much faster without the progress bar

# "latest" can be a release without builds (only a pointer file), so take the newest one that has Windows builds.
$wanted = if ($Cpu) { "cpu" } else { "cuda" }
$releases = Invoke-RestMethod "https://api.github.com/repos/ggml-org/llama.cpp/releases?per_page=30" -Headers @{ "User-Agent" = "RedSquirrel" }
$release = $releases | Where-Object { $_.assets | Where-Object { $_.name -like "*.zip" -and $_.name -match "win" -and $_.name -match $wanted } } | Select-Object -First 1
if (-not $release) { throw "None of the last 30 llama.cpp releases has a Windows $wanted build" }
Write-Host "llama.cpp release: $($release.tag_name)"
$assets = $release.assets | Where-Object { $_.name -like "*.zip" -and $_.name -match "win" -and $_.name -match "x64" }

if ($Cpu) {
    $main = $assets | Where-Object { $_.name -match "cpu" -and $_.name -notmatch "cuda|vulkan|hip|sycl|arm|cudart" } | Select-Object -First 1
    $runtime = $null
    $flavour = "cpu"
} else {
    $smi = Get-Command nvidia-smi -ErrorAction SilentlyContinue
    if (-not $smi) { throw "nvidia-smi not found: is the NVIDIA driver installed?" }
    # Older drivers print "CUDA Version: 12.8", newer ones "CUDA UMD Version: 13.5".
    $found = & nvidia-smi | Select-String "CUDA (UMD )?Version:\s+([\d.]+)" | Select-Object -First 1
    if ($found) {
        $driverCuda = [version]$found.Matches[0].Groups[2].Value
        Write-Host "Driver supports CUDA up to $driverCuda"
    } else {
        $driverCuda = [version]"99.0"
        Write-Warning "Could not read the driver's CUDA version from nvidia-smi; taking the newest CUDA build."
    }
    # Names like "...-bin-win-cuda-12.8-x64.zip"; a name without a version counts as any version.
    $cudaBuilds = $assets | Where-Object { $_.name -match "cuda" -and $_.name -notmatch "^cudart" } | ForEach-Object {
        $version = if ($_.name -match "cuda-?(\d+\.\d+)") { [version]$Matches[1] } else { [version]"0.0" }
        [pscustomobject]@{ Asset = $_; Cuda = $version }
    } | Where-Object { $_.Cuda -le $driverCuda } | Sort-Object Cuda -Descending
    if (-not $cudaBuilds) {
        throw "No CUDA build in $($release.tag_name) fits a driver with CUDA $driverCuda. Files: $(($release.assets | ForEach-Object name) -join ', ')"
    }
    $chosen = $cudaBuilds[0]
    $main = $chosen.Asset
    $runtime = $assets | Where-Object { $_.name -match "^cudart" -and ($chosen.Cuda -eq [version]"0.0" -or $_.name -match [regex]::Escape("cuda-$($chosen.Cuda)")) } | Select-Object -First 1
    if ($chosen.Cuda -ne [version]"0.0" -and $chosen.Cuda -lt [version]"12.8") {
        Write-Warning "This build uses CUDA $($chosen.Cuda); RTX 50 series cards are best with 12.8 or later (it still runs, the first load may be slower)."
    }
    $flavour = "cuda"
}
if (-not $main) { throw "No matching Windows build in $($release.tag_name); names were: $(($assets | ForEach-Object name) -join ', ')" }

$target = Join-Path $Output $flavour
New-Item -ItemType Directory -Force -Path $target | Out-Null
$temp = Join-Path $env:TEMP "redsquirrel-llama"
New-Item -ItemType Directory -Force -Path $temp | Out-Null
foreach ($asset in @($main, $runtime) | Where-Object { $_ }) {
    $zip = Join-Path $temp $asset.name
    Write-Host "Downloading $($asset.name) ($([math]::Round($asset.size / 1MB)) MB)"
    Invoke-WebRequest $asset.browser_download_url -OutFile $zip -Headers @{ "User-Agent" = "RedSquirrel" }
    Expand-Archive $zip -DestinationPath $target -Force
}
$server = Get-ChildItem $target -Recurse -Filter "llama-server.exe" | Select-Object -First 1
if (-not $server) { throw "The download has no llama-server.exe" }
if ($server.DirectoryName -ne $target) {
    Get-ChildItem $server.DirectoryName | Copy-Item -Destination $target -Force -Recurse   # flat folder, as the scripts expect
}
Set-Content -Path (Join-Path $target "release.txt") -Value "$($release.tag_name) $($main.name)"
Write-Host "Ready: $(Join-Path $target 'llama-server.exe')" -ForegroundColor Green
$ErrorActionPreference = "Continue"   # llama-server prints its version on stderr, which PowerShell 5 shows as an error
& cmd /c "`"$(Join-Path $target 'llama-server.exe')`" --version 2>&1" | Select-Object -First 3
