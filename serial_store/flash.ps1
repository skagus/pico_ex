param(
    [string]$Elf = (Join-Path $PSScriptRoot 'build\rp1_fsto.elf'),
    [string]$PicoTools = 'D:\etc\pico',
    [string]$Interface = 'interface/cmsis-dap.cfg'
)

$ErrorActionPreference = 'Stop'
$elfPath = (Resolve-Path -LiteralPath $Elf).Path.Replace('\', '/')
if ($elfPath -match '[{}\r\n]') { throw 'ELF 경로에 OpenOCD에서 지원하지 않는 문자가 있습니다.' }
$openocd = Join-Path $PicoTools openocd\openocd.exe
$scripts = Join-Path $PicoTools openocd\scripts
& $openocd -s $scripts -f $Interface -f target/rp2040.cfg -c 'adapter speed 5000' -c "program {$elfPath} verify reset exit"
exit $LASTEXITCODE
