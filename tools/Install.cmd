<# : Launch the PowerShell code below from a single double-clickable file.
@echo off
setlocal DisableDelayedExpansion
set "PSModulePath="
set "SPINEAE_SETUP=%~f0"
set "SPINEAE_TARGET=%~1"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -Command "& ([scriptblock]::Create([IO.File]::ReadAllText($env:SPINEAE_SETUP)))"
set "rc=%errorlevel%"
if not defined SPINEAE_TARGET pause
exit /b %rc%
#>

$ErrorActionPreference = 'Stop'
$base = [IO.Path]::GetDirectoryName($env:SPINEAE_SETUP)
$source = Join-Path $base 'SpineAE.aex'

function Get-AEFolder([string]$path) {
    $path = $path.Trim().Trim('"')
    if (!$path) { return }
    if ($path -like '*\AfterFX.exe') { $path = [IO.Path]::GetDirectoryName($path) }
    if (![IO.File]::Exists("$path\AfterFX.exe")) { $path = "$path\Support Files" }
    if ([IO.File]::Exists("$path\AfterFX.exe")) {
        [IO.FileInfo]::new("$path\AfterFX.exe").DirectoryName
    }
}

function Get-AEFolders {
    $keys = 'HKLM:\SOFTWARE\Adobe\After Effects\*', 'HKLM:\SOFTWARE\WOW6432Node\Adobe\After Effects\*',
            'HKCU:\SOFTWARE\Adobe\After Effects\*'
    Get-ItemProperty -Path $keys -Name InstallPath -ErrorAction SilentlyContinue |
        ForEach-Object { Get-AEFolder $_.InstallPath }
    Get-ChildItem -LiteralPath "$env:ProgramW6432\Adobe" -Directory -Filter 'Adobe After Effects*' -ErrorAction SilentlyContinue |
        ForEach-Object { Get-AEFolder $_.FullName }
}

function Get-AEInstalls {
    Get-AEFolders | Sort-Object -Unique | ForEach-Object {
        $info = [Diagnostics.FileVersionInfo]::GetVersionInfo("$_\AfterFX.exe")
        $directory = [IO.Directory]::GetParent($_).Name
        $name = if ($info.ProductName) { $info.ProductName } else { $directory }
        [pscustomobject]@{
            Name = $name
            Year = [regex]::Match("$name $directory", '\b20\d\d\b').Value
            Version = $info.ProductVersion
            Folder = $_
        }
    } | Sort-Object Year, Name -Descending
}

function Select-AEFolder {
    $apps = @(Get-AEInstalls)
    Write-Host 'SpineAE  |  选择 After Effects 版本' -ForegroundColor Cyan
    if (!$apps.Count) { Write-Host '未自动找到 After Effects。' }
    for ($i = 0; $i -lt $apps.Count; ++$i) {
        $app = $apps[$i]
        $status = if ([IO.File]::Exists("$($app.Folder)\Plug-ins\SpineAE.aex")) { '已安装' } else { '未安装' }
        Write-Host "  [$($i+1)] $($app.Name)  $($app.Version)  $status"
        Write-Host "      $($app.Folder)\Plug-ins"
    }
    if ($env:SPINEAE_TARGET -eq '-List') { return }
    if (!$env:SPINEAE_TARGET) { Write-Host '选择后将替换该版本的同名插件。' }
    while ($true) {
        $choice = $env:SPINEAE_TARGET
        if (!$choice) { $choice = Read-Host '输入序号、年份或 AE 安装目录（回车退出）' }
        if ([string]::IsNullOrWhiteSpace($choice)) { return }
        $choice = $choice.Trim()
        if ($choice -match '^20\d\d$') {
            $matchesForYear = @($apps | Where-Object Year -eq $choice)
            if ($matchesForYear.Count -eq 1) { return $matchesForYear[0].Folder }
            $message = if ($matchesForYear.Count) { '该年份有多个版本，请指定序号或路径。' } else { "未找到 AE $choice。" }
        } elseif ($choice -match '^[1-9]\d{0,2}$' -and [int]$choice -le $apps.Count) {
            return $apps[[int]$choice - 1].Folder
        } else {
            $folder = Get-AEFolder $choice
            if ($folder) { return $folder }
            $message = '请选择列表中的版本，或输入包含 AfterFX.exe 的目录。'
        }
        if ($env:SPINEAE_TARGET) { throw $message }
        Write-Host $message -ForegroundColor Yellow
    }
}

function Get-PluginHash($path) {
    if ([IO.File]::Exists($path)) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash }
}

function Install-SpineAE($folder, $destination, $hash) {
    # Stage on the target volume, outside Plug-ins. AE may still have the old module loaded.
    $id = [guid]::NewGuid().ToString('N')
    $new = "$folder\SpineAE.new.$id.tmp"
    $old = "$folder\SpineAE.old.$id.tmp"
    $placed = $false
    Get-ChildItem -LiteralPath $folder -Filter 'SpineAE.old.*.tmp' -File |
        Where-Object Name -Match '^SpineAE\.old\.[0-9a-f]{32}\.tmp$' |
        Remove-Item -ErrorAction SilentlyContinue
    try {
        [IO.File]::Copy($source, $new)
        if ((Get-PluginHash $new) -ne $hash) { throw '安装文件校验失败。' }
        [void][IO.Directory]::CreateDirectory("$folder\Plug-ins")
        if ([IO.File]::Exists($destination)) { [IO.File]::Move($destination, $old) }
        try {
            [IO.File]::Move($new, $destination)
            $placed = $true
            if ((Get-PluginHash $destination) -ne $hash) { throw '安装文件校验失败。' }
        } catch {
            if ($placed) { [IO.File]::Delete($destination) }
            if ([IO.File]::Exists($old)) { [IO.File]::Move($old, $destination) }
            throw
        }
        Remove-Item -LiteralPath $old -ErrorAction SilentlyContinue
    } finally {
        Remove-Item -LiteralPath $new -ErrorAction SilentlyContinue
    }
}

try {
    $folder = Select-AEFolder
    if (!$folder) { exit 0 }
    if (![IO.File]::Exists($source) -or !([IO.FileInfo]::new($source).Length)) {
        throw '请将 SpineAE.aex 与安装脚本放在同一目录。'
    }
    $destination = "$folder\Plug-ins\SpineAE.aex"
    $hash = Get-PluginHash $source
    Write-Host "正在安装到 $destination"
    try {
        $owner = $false
        $guard = [Threading.Mutex]::new($false, 'Local\SpineAE.Install', [ref]$owner)
        try {
            if (!$owner) { throw '安装程序正在运行。' }
            Install-SpineAE $folder $destination $hash
        } finally { $guard.Dispose() }
    } catch [UnauthorizedAccessException] {
        $user = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
        if ($user.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { throw }
        Write-Host '写入该目录需要管理员权限，请在系统提示中确认。'
        $request = [Diagnostics.ProcessStartInfo]::new($env:SPINEAE_SETUP, ('"{0}"' -f $folder))
        $request.UseShellExecute = $true
        $request.Verb = 'runas'
        $request.WorkingDirectory = $base
        $request.WindowStyle = 'Hidden'
        try { $child = [Diagnostics.Process]::Start($request) }
        catch {
            $cause = $_.Exception.GetBaseException()
            if ($cause -isnot [ComponentModel.Win32Exception] -or $cause.NativeErrorCode -ne 1223) { throw }
            Write-Host '已取消管理员授权，安装未完成。' -ForegroundColor Yellow
            exit 1223
        }
        try {
            $child.WaitForExit()
            if ($child.ExitCode -ne 0 -or (Get-PluginHash $destination) -ne $hash) { throw '管理员安装失败，请检查目录权限。' }
        } finally { $child.Dispose() }
    }
    Write-Host '安装成功，文件校验通过。' -ForegroundColor Green
    Write-Host '如果 AE 正在运行，请保存工程并重启 AE。'
} catch {
    Write-Host "安装失败。$($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
