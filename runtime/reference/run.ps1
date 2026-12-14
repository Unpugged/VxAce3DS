$d=Split-Path $MyInvocation.MyCommand.Path; Set-Location $d; [Environment]::CurrentDirectory=$d
Add-Type -AssemblyName System.Windows.Forms
Add-Type @"
using System; using System.Runtime.InteropServices;
public class R { [DllImport("kernel32",CharSet=CharSet.Unicode)] public static extern IntPtr LoadLibrary(string f);
[DllImport("RGSS301.dll",CharSet=CharSet.Unicode)] public static extern int RGSSSetupRTP(string ini, System.Text.StringBuilder err, int n);
[DllImport("RGSS301.dll")] public static extern int RGSSInitialize3(IntPtr h);
[DllImport("RGSS301.dll",CharSet=CharSet.Unicode)] public static extern int RGSSGameMain(IntPtr w, string scripts, IntPtr ad); }
"@
$h=[R]::LoadLibrary("$d\RGSS301.dll")
$f=New-Object Windows.Forms.Form; $f.FormBorderStyle='None'; $f.ShowInTaskbar=$false; $f.StartPosition='Manual'
$f.Location=New-Object Drawing.Point(-3000,-3000); $f.ClientSize=New-Object Drawing.Size(544,416); $f.Show()
$e=New-Object Text.StringBuilder 1024; "rtp " + [R]::RGSSSetupRTP("$d\Game.ini",$e,1024) + " " + $e
"init " + [R]::RGSSInitialize3($h)
$z=[Runtime.InteropServices.Marshal]::AllocHGlobal(64); for($i=0;$i -lt 64;$i++){[Runtime.InteropServices.Marshal]::WriteByte($z,$i,0)}; "main " + [R]::RGSSGameMain($f.Handle,"Data\Scripts.rvdata2",$z)
