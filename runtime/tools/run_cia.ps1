# Installs vxace3ds.cia into Azahar, boots the installed title for N seconds, then prints the runtime log.
param([int]$Seconds = 60, [int]$Tail = 60, [string]$Cia = "$PSScriptRoot\..\vxace3ds.cia", [string]$TitleLow = "0fa3ce00")
$log = "$env:APPDATA\Azahar\sdmc\vxace3ds\log.txt"
$azahar = "C:\Modding\3ds\Azahar\azahar.exe"
Get-Process azahar -ErrorAction SilentlyContinue | Stop-Process
Start-Process $azahar -ArgumentList "-i `"$((Resolve-Path $Cia).Path)`"" -Wait -NoNewWindow
$app = Get-ChildItem "$env:APPDATA\Azahar\sdmc\Nintendo 3DS\*\*\title\00040000\$TitleLow\content\*.app" | Select-Object -First 1
if (-not $app) { "Installed title $TitleLow not found."; exit 1 }
Remove-Item $log -ErrorAction SilentlyContinue
Start-Process $azahar -ArgumentList "`"$($app.FullName)`"" | Out-Null
Start-Sleep $Seconds
Get-Process azahar -ErrorAction SilentlyContinue | Stop-Process
if (Test-Path $log) { Get-Content $log -Tail $Tail } else { "No runtime log: see $env:APPDATA\Azahar\log\azahar_log.txt" }
