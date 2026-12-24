param([switch]$Replay,[int]$Seconds=0,[string]$ModRoot=(Split-Path (Split-Path $PSScriptRoot -Parent) -Parent))
$ErrorActionPreference='Stop'
$logs=Join-Path $ModRoot 'logs'
$source=Join-Path $logs 'chs_mod.log'
$target=Join-Path $logs ("whitecat_live_{0}.log" -f (Get-Date -Format yyyyMMdd_HHmmss))
if(!$Replay){Add-Type -Path (Join-Path $PSScriptRoot 'observer.cs')}
$writer=[IO.StreamWriter]::new($target,$false,[Text.Encoding]::UTF8)
$writer.AutoFlush=$true
function Write-CatTrace([string]$line){
 $writer.WriteLine($line)
 Write-Host $line
}
$reader=$null
$observer=$null
$game=$null
$timer=[Diagnostics.Stopwatch]::StartNew()
$probe=0
try{
 Write-CatTrace "Ys X White Cat observer  $target"
 if(!$Replay){Write-CatTrace 'Waiting for ysx_pn.exe, read-only. Ctrl+C to exit.'}
 while($Seconds -le 0 -or $timer.Elapsed.TotalSeconds -lt $Seconds){
  if(!$Replay -and !$game -and $timer.ElapsedMilliseconds -ge $probe){
   $probe=$timer.ElapsedMilliseconds+500
   $game=Get-Process -Name ysx_pn -ErrorAction SilentlyContinue | Select-Object -First 1
   if($game){
    $observer=[YsxObserver]::new($game.Id,$game.MainModule.BaseAddress.ToInt64())
    Write-CatTrace "Attached PID $($game.Id)"
   }
  }
  if($reader -and $reader.BaseStream.Length -lt $reader.BaseStream.Position){$reader.Dispose();$reader=$null}
  if(($Replay -or $game) -and !$reader -and (Test-Path -LiteralPath $source)){
   $stream=[IO.File]::Open($source,'Open','Read',([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
   $reader=[IO.StreamReader]::new($stream)
  }
  if($reader){
   while($null -ne ($line=$reader.ReadLine())){
    if($line -match '\[WC_FLASH\]|whitecat_ys9\\plugin.dll|\[MODMGR\].*(god_mode|one_hit_999999)'){Write-CatTrace $line}
   }
  }
  if($Replay){break}
  if($game){
   if($game.HasExited){Write-CatTrace 'Game exited.';break}
   $event=$observer.Sample()
   if($event){Write-CatTrace ("[{0:HH:mm:ss.fff}] {1}" -f [DateTime]::Now,$event)}
  }
  Start-Sleep -Milliseconds 15
 }
}finally{
 if($reader){$reader.Dispose()}
 if($observer){$observer.Dispose()}
 $writer.Dispose()
}
