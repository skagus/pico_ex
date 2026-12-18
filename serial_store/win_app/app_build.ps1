$ErrorActionPreference = 'Stop'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) {
    throw 'Visual Studio 설치를 찾을 수 없습니다.'
}
$compiler = & $vswhere -latest -products '*' -find 'MSBuild\**\Bin\Roslyn\csc.exe' | Select-Object -First 1
if (-not $compiler) {
    throw 'Visual Studio C# 컴파일러를 찾을 수 없습니다.'
}

$framework = Join-Path $env:windir 'Microsoft.NET\Framework\v4.0.30319'
$frameworkInfo = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\NET Framework Setup\NDP\v4\Full' -ErrorAction SilentlyContinue
if ($frameworkInfo.Release -lt 528040) {
    throw '.NET Framework 4.8 이상이 필요합니다.'
}

$output = Join-Path (Split-Path -Parent $PSScriptRoot) 'build-explorer'
New-Item -ItemType Directory -Force -Path $output | Out-Null
$exe = Join-Path $output 'NorExplorer.exe'
$references = 'mscorlib', 'System', 'System.Core', 'System.Drawing', 'System.Windows.Forms' | ForEach-Object {
    '/reference:' + (Join-Path $framework "$_.dll")
}
$sources = 'NorClient.cs', 'ExplorerForm.cs', 'DeviceFileDrop.cs' | ForEach-Object { Join-Path $PSScriptRoot $_ }
& $compiler /nologo /noconfig /nostdlib+ /target:winexe /platform:anycpu /codepage:65001 /warnaserror+ /optimize+ "/out:$exe" $references $sources
if ($LASTEXITCODE -ne 0) {
    throw "파일 탐색기 빌드 실패 ($LASTEXITCODE)"
}
Write-Output $exe
