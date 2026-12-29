<#
.SYNOPSIS
将已编译的 Windows x64 Release 版打成便携 ZIP 和当前用户安装程序。
.PARAMETER Build
已配置并编译的 CMake 构建目录，相对于调用位置或为绝对路径。
.PARAMETER QtBin
与构建匹配的 Qt 6.8+ bin 目录，需包含 windeployqt.exe。
.PARAMETER MsvcRuntime
Visual Studio 可再发行的 x64 Microsoft.VC143.CRT 目录，OCR 也需要其中的 DLL。
.PARAMETER MinGWBin
MinGW 构建时指定配套编译器的 bin 目录。MSVC 构建时省略。
.NOTES
需要 Python、uv 和 makensis。任一依赖准备或打包步骤失败时，停止发布。
#>
param(
    [string]$Build = 'build-windows',
    [Parameter(Mandatory)][string]$QtBin,
    [Parameter(Mandatory)][string]$MsvcRuntime,
    [string]$MinGWBin
)

$ErrorActionPreference = 'Stop'
$Build = (Resolve-Path -LiteralPath $Build).Path
$QtBin = (Resolve-Path -LiteralPath $QtBin).Path
$MsvcRuntime = (Resolve-Path -LiteralPath $MsvcRuntime).Path
# 安装器、卸载项和程序共用此构建的 CMake 项目版本。
$versionEntry = Select-String -LiteralPath "$Build/CMakeCache.txt" `
    -Pattern '^CMAKE_PROJECT_VERSION:STATIC=(\d+\.\d+\.\d+)$' | Select-Object -First 1
if (!$versionEntry) { throw '无法读取构建的 SnapLing 版本' }
$version = $versionEntry.Matches[0].Groups[1].Value
$root = (Resolve-Path "$PSScriptRoot/../..").Path
$dist = Join-Path $root 'dist'
$work = Join-Path $dist ('.windows-' + [guid]::NewGuid().ToString('N'))
$stage = Join-Path $work 'SnapLing-Windows-x64'
$originalPath = $env:PATH
$zip = 'SnapLing-Windows-x64.zip'
$installer = 'SnapLing-Windows-x64-Setup.exe'

New-Item -ItemType Directory -Path $stage -Force | Out-Null
try {
    # 在空目录中部署，避免旧 Qt 插件或旧版本运行时混入新发行包。
    python "$root/tools/prepare-paddleocr-runtime.py" --target windows-x64 `
        --windows-crt $MsvcRuntime --output "$Build/paddleocr-runtime"
    if ($LASTEXITCODE -ne 0) { throw '无法准备 Windows OCR 运行时' }
    cmake --install $Build --config Release --component SnapLingRuntime --prefix $stage
    if ($LASTEXITCODE -ne 0) { throw '无法部署 SnapLing 安装文件' }

    $qtArgs = @('--release', '--no-translations', '--no-system-d3d-compiler',
        '--no-system-dxc-compiler', '--exclude-plugins', 'qopensslbackend',
        '--include-plugins', 'qsvgicon,qsvg,qschannelbackend')
    if ($MinGWBin) {
        $MinGWBin = (Resolve-Path -LiteralPath $MinGWBin).Path
        $env:PATH = "$MinGWBin;$env:PATH"
        $qtArgs += '--compiler-runtime'
        Copy-Item "$MinGWBin/../licenses" "$stage/share/licenses/mingw" -Recurse
    } else {
        # 应用本地加载 MSVC DLL，便携版和安装版均可使用同一套文件。
        $qtArgs += '--no-compiler-runtime'
        Copy-Item "$MsvcRuntime/*.dll" "$stage/bin"
    }
    # 使用 Windows 系统 TLS 实现 HTTPS，避免依赖另外安装 OpenSSL。
    & "$QtBin/windeployqt.exe" @qtArgs "$stage/bin/snapling.exe"
    if ($LASTEXITCODE -ne 0) { throw 'Qt 运行库部署失败' }
    foreach ($file in @('bin/platforms/qwindows.dll', 'bin/imageformats/qjpeg.dll',
        'bin/iconengines/qsvgicon.dll', 'bin/tls/qschannelbackend.dll',
        'share/snapling/paddleocr-runtime/rapidocr-worker.py',
        'share/snapling/paddleocr-runtime/python.exe')) {
        if (!(Test-Path -LiteralPath "$stage/$file" -PathType Leaf)) {
            throw "发行包缺少必需文件 $file"
        }
    }

    if (Test-Path "$QtBin/../sbom") {
        Copy-Item "$QtBin/../sbom" "$stage/share/licenses/qt" -Recurse
    }
    # SDK 提供组件清单，另从同一 Qt 版本的源码树保留许可证全文。
    $qtVersion = & "$QtBin/qtpaths.exe" --qt-version
    if ($LASTEXITCODE -ne 0 -or $qtVersion -notmatch '^\d+\.\d+\.\d+$') {
        throw '无法确定部署的 Qt 版本'
    }
    $qtLicenses = "https://raw.githubusercontent.com/qt/qtbase/v$qtVersion/LICENSES"
    New-Item -ItemType Directory -Path "$stage/share/licenses/qt" -Force | Out-Null
    foreach ($license in @('LGPL-3.0-only.txt', 'GPL-3.0-only.txt')) {
        Invoke-WebRequest "$qtLicenses/$license" -OutFile "$stage/share/licenses/qt/$license"
    }
    Copy-Item "$root/README.md", "$root/LICENSE" $stage
    [IO.Compression.ZipFile]::CreateFromDirectory($stage, "$work/$zip")
    & makensis "/DPAYLOAD=$stage" "/DSETUP_EXE=$work/$installer" `
        "/DSNAPLING_VERSION=$version" `
        "$PSScriptRoot/installer.nsi"
    if ($LASTEXITCODE -ne 0) { throw 'NSIS 安装程序生成失败' }

    # 两个包均生成后再发布，避免把打包失败误判为可交付版本。
    Move-Item "$work/$zip", "$work/$installer" $dist -Force
} finally {
    $env:PATH = $originalPath
    Remove-Item -LiteralPath $work -Recurse -Force
}
