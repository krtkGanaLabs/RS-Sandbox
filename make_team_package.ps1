# Queue action "package": builds the beta zip with tools\package_beta.cmd (plain cmd, as the laptops need) and copies
# it to EXPORTED\. Runs on the workstation only; the zip itself holds no scripts.
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
& cmd /c "`"$root\tools\package_beta.cmd`""
if ($LASTEXITCODE -ne 0) { Write-Output "package_beta.cmd failed with exit code $LASTEXITCODE"; exit $LASTEXITCODE }
$zip = Get-ChildItem (Join-Path $root "out\beta") -Filter "RedSquirrel_*-beta.zip" | Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $zip) { Write-Output "No beta zip found in out\beta"; exit 1 }
Copy-Item $zip.FullName (Join-Path $root "EXPORTED") -Force
Write-Output "Package: EXPORTED\$($zip.Name) ($([math]::Round($zip.Length / 1MB, 1)) MB)"
