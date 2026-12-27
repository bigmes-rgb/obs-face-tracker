# "Install when OBS closes" (src/x70-update.cpp): the plugin starts its installer as OBS shuts down, with OBS's process
# number. The installer must wait until that process is gone, then replace the plugin's files without a question.
# The real installer script (installer/installer-Windows.iss.in) around a pretend plugin; the pretend OBS keeps the
# installed plugin open, as OBS does with a plugin it has loaded.
param([string]$Setup, [string]$Plugin) # a finished installer and the plugin in it; without them, a pretend plugin's
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/..").Path
$work = Join-Path ([IO.Path]::GetTempPath()) ("setup-test-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory "$work\build", "$work\release\face-tracker\data" | Out-Null

if (-not $Setup) {
	$Plugin = "$work\release\face-tracker\face-tracker.dll"
	$bytes = New-Object byte[] 3000000
	(New-Object Random 1).NextBytes($bytes)
	[IO.File]::WriteAllBytes($Plugin, $bytes)
	Set-Content "$work\release\face-tracker\data\a.txt" 'data'
	(Get-Content "$root\installer\installer-Windows.iss.in" -Raw) -replace '@PROJECT_NAME@', 'face-tracker' `
		-replace '@PROJECT_VERSION@', '0.0.1' -replace '@PLUGIN_AUTHOR@', 'test' -replace '@PLUGIN_URL@', 'https://example.com/' `
		-replace '@WIN_INSTALLER_UUID@', '723828DB-04B8-41F7-9F7A-AF692B2CDF3D' | Set-Content "$work\build\setup.iss"
	$iscc = (Get-Command iscc -ErrorAction SilentlyContinue).Source
	if (-not $iscc) { $iscc = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" }
	& $iscc /Q "$work\build\setup.iss" "/O$work" /Fsetup
	if ($LASTEXITCODE -ne 0) { throw "the installer script does not compile" }
	$Setup = "$work\setup.exe"
}
$Setup = (Resolve-Path $Setup).Path

$dir = "$env:ProgramData\obs-studio\plugins\face-tracker"
$dll = "$dir\face-tracker.dll"
New-Item -ItemType Directory -Force $dir | Out-Null
[IO.File]::WriteAllText($dll, 'old')
@'
param($file)
$f = [IO.File]::Open($file, 'Open', 'Read', 'Read')
Start-Sleep 12
'@ | Set-Content "$work\obs.ps1"
$obs = Start-Process pwsh -ArgumentList "-NoProfile -File `"$work\obs.ps1`" `"$dll`"" -PassThru -WindowStyle Hidden
Start-Sleep 2
$log = "$work\setup.log"
$s = Start-Process $Setup -ArgumentList "/SILENT /SUPPRESSMSGBOXES /NORESTART /WAITPID=$($obs.Id) /LOG=`"$log`"" -PassThru
$null = $s.Handle # (keeps the exit code readable)
$t0 = Get-Date
$early = $false
while (-not $s.HasExited -and ((Get-Date) - $t0).TotalSeconds -lt 90) {
	$is = if (Test-Path $dll) { (Get-Item $dll).Length } else { 'gone' }
	$up = -not $obs.HasExited
	Write-Host ("{0,5:N1} s  pretend OBS {1}  plugin: {2}" -f ((Get-Date) - $t0).TotalSeconds, $(if ($up) { 'runs ' } else { 'ended' }), $is)
	if ($up -and $is -ne 3) { $early = $true }
	Start-Sleep -Milliseconds 500
}
Write-Host "-- the installer's own log"
if (Test-Path $log) { Get-Content $log | ForEach-Object { Write-Host "   $_" } }
Write-Host "-- in the plugin's folder now"
Get-ChildItem $dir -ErrorAction SilentlyContinue | ForEach-Object { Write-Host "   $($_.Length) $($_.Name)" }
if (-not $s.HasExited) { throw "it did not finish" }
if ($early) { throw "it did not wait for OBS" }
if (-not $obs.HasExited) { throw "it ended while OBS still ran" }
if ($s.ExitCode -ne 0) { throw "it failed: exit code $($s.ExitCode)" }
if (-not (Test-Path $dll) -or (Get-FileHash $dll).Hash -ne (Get-FileHash $Plugin).Hash) { throw "the old plugin is still there" }
Remove-Item $dir -Recurse -Force
Write-Host "PASSED: it waited for OBS, then replaced the plugin"
