# Runs vxace3ds.3dsx in Azahar for N seconds, then prints the runtime log.
param([int]$Seconds = 60, [int]$Tail = 60)
$log = "$env:APPDATA\Azahar\sdmc\vxace3ds\log.txt"
Get-Process azahar -ErrorAction SilentlyContinue | Stop-Process
Remove-Item $log -ErrorAction SilentlyContinue
Start-Process "C:\Modding\3ds\Azahar\azahar.exe" -ArgumentList "`"$PSScriptRoot\..\vxace3ds.3dsx`"" | Out-Null
Start-Sleep $Seconds
Get-Process azahar -ErrorAction SilentlyContinue | Stop-Process
Get-Content $log -Tail $Tail
