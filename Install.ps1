[CmdletBinding()]
param([switch]$Uninstall)

$ErrorActionPreference = 'Stop'
$installDirectory = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'ExplorerPathCopy'
$executable = Join-Path $installDirectory 'ExplorerPathCopy.exe'
$source = Join-Path $PSScriptRoot 'ExplorerPathCopy.cs'
$shellSource = Join-Path $PSScriptRoot 'ShellSelection.cs'
$bridgeSource = Join-Path $PSScriptRoot 'ShellCopyBridge.cpp'
$ownerName = 'ExplorerPathCopyOwner'
$entries = @(
    @{ Id = 'ExplorerPathCopy.Absolute'; Title = '复制绝对路径'; ClassId = '{9afbcb2c-d74c-4327-8bef-1a96884c1fbb}' }
    @{ Id = 'ExplorerPathCopy.Relative'; Title = '复制相对路径'; ClassId = '{1bd2f0ea-12d3-4657-ada6-4e7267015b7b}' }
)

foreach ($entry in $entries) {
    $entry.MenuKey = 'Software\Classes\AllFilesystemObjects\shell\' + $entry.Id
    $entry.ClassKey = 'Software\Classes\CLSID\' + $entry.ClassId
}
$legacyKeys = foreach ($shell in 'Software\Classes\*\shell', 'Software\Classes\Directory\shell') {
    foreach ($entry in $entries) {
        "$shell\$($entry.Id)"
    }
}
$ownedKeys = @($entries | ForEach-Object { $_.MenuKey; $_.ClassKey }) + $legacyKeys

# 先检查菜单项的归属，避免覆盖已有的右键工具。
$registry = [Microsoft.Win32.Registry]::CurrentUser
foreach ($key in $ownedKeys) {
    $existing = $registry.OpenSubKey($key)
    if ($null -eq $existing) { continue }
    try {
        if ($existing.GetValue($ownerName) -ne $executable) {
            throw "注册表项已被占用：$key"
        }
    } finally {
        $existing.Dispose()
    }
}

$hasExecutable = [IO.File]::Exists($executable)
if ($hasExecutable -and [Diagnostics.FileVersionInfo]::GetVersionInfo($executable).ProductName -ne 'ExplorerPathCopy') {
    throw "安装位置已有其他程序：$executable"
}

if (-not ('ExplorerPathCopyInstaller.NativeMethods' -as [type])) {
    Add-Type -Namespace ExplorerPathCopyInstaller -Name NativeMethods -MemberDefinition @'
        [System.Runtime.InteropServices.DllImport("shell32.dll")]
        public static extern void SHChangeNotify(int eventId, uint flags, System.IntPtr item1, System.IntPtr item2);

        [System.Runtime.InteropServices.DllImport("kernel32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode,
            ExactSpelling = true, SetLastError = true)]
        public static extern bool MoveFileExW(string source, string target, uint flags);
'@
}

if ($Uninstall) {
    foreach ($key in $ownedKeys) {
        $registry.DeleteSubKeyTree($key, $false)
    }
    if ($hasExecutable) {
        [IO.File]::Delete($executable)
    }
} else {
    $framework = if ([Environment]::Is64BitOperatingSystem) { 'Framework64' } else { 'Framework' }
    $compiler = Join-Path $env:WINDIR "Microsoft.NET\$framework\v4.0.30319\csc.exe"
    if (-not [IO.File]::Exists($compiler)) {
        throw '找不到 Windows 的 .NET Framework C# 编译器。'
    }

    [void][IO.Directory]::CreateDirectory($installDirectory)
    # Explorer 可能仍加载旧 DLL。按源码版本发布桥接 DLL，资源管理器无需先重启。
    $bridgeVersion = (Get-FileHash -LiteralPath $bridgeSource -Algorithm SHA256).Hash.Substring(0, 16)
    $bridgeDll = Join-Path $installDirectory ("ShellCopyBridge-$bridgeVersion.dll")
    if (-not [IO.File]::Exists($bridgeDll)) {
        $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
        $vsPath = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if (-not $vsPath) {
            throw '找不到 Visual Studio 的 C++ 生成工具。'
        }

        $nativeArch = if ([Environment]::Is64BitOperatingSystem) { 'x64' } else { 'x86' }
        $msvcVersion = (Get-Content -LiteralPath (Join-Path $vsPath 'VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt') -Raw).Trim()
        $msvc = Join-Path $vsPath "VC\Tools\MSVC\$msvcVersion"
        $nativeCompiler = Join-Path $msvc "bin\Host$nativeArch\$nativeArch\cl.exe"
        $sdkRoot = Get-ItemPropertyValue -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots' -Name KitsRoot10
        $sdk = Get-ChildItem -LiteralPath (Join-Path $sdkRoot 'Include') -Directory |
            Where-Object { Test-Path -LiteralPath (Join-Path $sdkRoot "Lib\$($_.Name)\um\$nativeArch\ole32.lib") } |
            Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
        if (-not $sdk) {
            throw '找不到 Windows SDK 的头文件和库文件。'
        }
        $sdkLibrary = Join-Path $sdkRoot "Lib\$($sdk.Name)"
        $includes = "/I$msvc\include", "/I$($sdk.FullName)\ucrt", "/I$($sdk.FullName)\shared", "/I$($sdk.FullName)\um", "/I$($sdk.FullName)\winrt"
        $libraries = "/LIBPATH:$msvc\lib\$nativeArch", "/LIBPATH:$sdkLibrary\ucrt\$nativeArch", "/LIBPATH:$sdkLibrary\um\$nativeArch"
        $buildId = [guid]::NewGuid().ToString('N')
        $bridgeBuild = Join-Path $installDirectory "BridgeBuild-$buildId.dll"
        $bridgeObject = Join-Path $installDirectory "BridgeBuild-$buildId.obj"
        $bridgeImport = Join-Path $installDirectory "BridgeBuild-$buildId.lib"
        $bridgeExport = Join-Path $installDirectory "BridgeBuild-$buildId.exp"
        try {
            & $nativeCompiler /nologo /LD /W4 /WX /EHsc /std:c++17 /O2 /MT /utf-8 @includes "/Fo$bridgeObject" $bridgeSource /link @libraries "/OUT:$bridgeBuild" "/IMPLIB:$bridgeImport" ole32.lib uuid.lib
            if ($LASTEXITCODE -ne 0) {
                throw '资源管理器桥接 DLL 编译失败。'
            }
            [IO.File]::Move($bridgeBuild, $bridgeDll)
        } finally {
            foreach ($buildFile in $bridgeBuild, $bridgeObject, $bridgeImport, $bridgeExport) {
                [IO.File]::Delete($buildFile)
            }
        }
    }

    $pendingExecutable = Join-Path $installDirectory ('Build-' + [guid]::NewGuid().ToString('N') + '.exe')
    try {
        & $compiler /nologo /target:winexe /codepage:65001 /optimize+ /reference:System.Drawing.dll,System.Windows.Forms.dll "/out:$pendingExecutable" $source $shellSource
        if ($LASTEXITCODE -ne 0) {
            throw '右键工具编译失败。'
        }

        # 先完成编译再发布程序，菜单始终指向已生成的可执行文件。
        $moveFlags = if ($hasExecutable) { 0x9 } else { 0x8 } # WRITE_THROUGH，升级时同时允许替换旧程序。
        if (-not [ExplorerPathCopyInstaller.NativeMethods]::MoveFileExW($pendingExecutable, $executable, $moveFlags)) {
            throw [ComponentModel.Win32Exception]::new([Runtime.InteropServices.Marshal]::GetLastWin32Error())
        }
    } finally {
        [IO.File]::Delete($pendingExecutable)
    }

    foreach ($entry in $entries) {
        $class = $registry.CreateSubKey($entry.ClassKey)
        try {
            $class.SetValue($ownerName, $executable)
            $server = $class.CreateSubKey('InprocServer32')
            try {
                $server.SetValue('', $bridgeDll)
                $server.SetValue('ThreadingModel', 'Apartment')
            } finally {
                $server.Dispose()
            }
            $class.DeleteSubKeyTree('LocalServer32', $false)
        } finally {
            $class.Dispose()
        }
    }

    foreach ($entry in $entries) {
        $menu = $registry.CreateSubKey($entry.MenuKey)
        try {
            $menu.SetValue($ownerName, $executable)
            $menu.SetValue('MUIVerb', $entry.Title)
            $menu.SetValue('MultiSelectModel', 'Player')
            $menu.SetValue('NeverDefault', '')
            $command = $menu.CreateSubKey('command')
            try {
                $command.SetValue('DelegateExecute', $entry.ClassId)
            } finally {
                $command.Dispose()
            }
        } finally {
            $menu.Dispose()
        }
    }

    # 新菜单支持文件和目录混选。新项就绪后，仅移除通过归属检查的旧版单选入口。
    foreach ($key in $legacyKeys) {
        $registry.DeleteSubKeyTree($key, $false)
    }
}

# 通知资源管理器更新菜单，现有窗口可以继续使用。
[ExplorerPathCopyInstaller.NativeMethods]::SHChangeNotify(0x08000000, 0x1000, [IntPtr]::Zero, [IntPtr]::Zero)

if ($Uninstall) {
    Write-Output '已卸载资源管理器路径复制工具。'
} else {
    Write-Output "已安装资源管理器路径复制工具。$executable"
}
