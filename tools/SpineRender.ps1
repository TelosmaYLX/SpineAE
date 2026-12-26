param([string]$Project, [string]$Renderer='aerender.exe')

$ErrorActionPreference='Stop'
$file=(Get-Item -LiteralPath $Project).FullName
& $Renderer -project $file @args
exit $LASTEXITCODE
