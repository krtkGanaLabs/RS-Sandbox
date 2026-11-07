param(
    [Parameter(Mandatory = $true)]
    [string]$PythonEmbedZip,
    # Local model support is packaged only on request. Without -LocalLlm the
    # llama binding and the GGUF never enter the folder, so the local backend
    # cannot be switched on by accident in a build that was not meant to have it.
    [switch]$LocalLlm,
    [string]$LlamaWheel,
    [Parameter(Mandatory = $true)]
    [string]$Wheelhouse,
    [string]$ModelPath,
    [Parameter(Mandatory = $true)]
    [string]$GuiExe,
    [string]$PythonExe = "python",
    [string]$OutputDir = "dist\Cairn"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$output = Join-Path $root $OutputDir
$sitePackages = Join-Path $output "site-packages"
$models = Join-Path $output "models"

$inputs = @($PythonEmbedZip, $Wheelhouse, $GuiExe)
if ($LocalLlm) {
    if (-not $LlamaWheel -or -not $ModelPath) {
        throw "-LocalLlm needs -LlamaWheel and -ModelPath"
    }
    $inputs += @($LlamaWheel, $ModelPath)
}
foreach ($path in $inputs) {
    if (-not (Test-Path $path)) {
        throw "Required package input does not exist: $path"
    }
    if (-not (Get-Command $PythonExe -ErrorAction SilentlyContinue)) {
        throw "Packaging Python does not exist: $PythonExe"
    }
}

if (Test-Path $output) {
    Remove-Item -Recurse -Force $output
}
New-Item -ItemType Directory -Path $output, $sitePackages, $models | Out-Null
Expand-Archive -Path $PythonEmbedZip -DestinationPath $output

$packages = @($root)
if ($LocalLlm) { $packages = @($LlamaWheel) + $packages }
& $PythonExe -m pip install `
    --disable-pip-version-check `
    --no-index `
    --no-build-isolation `
    --find-links $Wheelhouse `
    --target $sitePackages `
    @packages
if ($LASTEXITCODE -ne 0) {
    throw "Offline dependency installation failed; verify every wheel is in $Wheelhouse"
}

Copy-Item $GuiExe (Join-Path $output "RedSquirrelApp.exe")
if ($LocalLlm) {
    Copy-Item $ModelPath (Join-Path $models (Split-Path -Leaf $ModelPath))
}
Copy-Item (Join-Path $root "ui\imgui\cairn_layout.ini") $output

$pythonDll = Get-ChildItem $output -Filter "python3*.dll" |
    Where-Object { $_.Name -match '^python3\d+\.dll$' } |
    Select-Object -First 1
if (-not $pythonDll) {
    throw "The embeddable runtime did not contain python3XY.dll"
}
$version = [System.IO.Path]::GetFileNameWithoutExtension($pythonDll.Name)
$pth = Join-Path $output ($version + "._pth")
@(
    ($version + ".zip"),
    ".",
    "site-packages",
    "import site"
) | Set-Content -Path $pth -Encoding ASCII

$modelName = Split-Path -Leaf $ModelPath
$modelHash = (Get-FileHash -Algorithm SHA256 $ModelPath).Hash.ToLowerInvariant()
@(
    "REDSQUIRREL_LLM__MODEL_PATH=models\$modelName",
    "REDSQUIRREL_LLM__ALLOWED_MODELS=[`"$modelHash`"]"
) | Set-Content -Path (Join-Path $output ".env") -Encoding ASCII

Write-Host "Packaged Cairn at $output"
Write-Host "Model SHA-256: $modelHash"
