Unicode true
!include "MUI2.nsh"
!include "x64.nsh"

; 从同一个已部署目录生成安装器，安装版和 ZIP 使用相同的程序与模型。
!ifndef PAYLOAD
!error "Define PAYLOAD with the deployed SnapLing directory."
!endif
!ifndef SETUP_EXE
!define SETUP_EXE "SnapLing-Windows-x64-Setup.exe"
!endif

Name "SnapLing"
OutFile "${SETUP_EXE}"
InstallDir "$LOCALAPPDATA\Programs\SnapLing"
RequestExecutionLevel user
Icon "../../resources/snapling.ico"
SetCompressor lzma
!define MUI_FINISHPAGE_RUN "$INSTDIR\bin\snapling.exe"
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "SimpChinese"

; 发行构建传入项目版本，以便系统文件属性和应用列表显示同一版本。
!ifdef SNAPLING_VERSION
VIProductVersion "${SNAPLING_VERSION}.0"
VIAddVersionKey "ProductName" "SnapLing"
VIAddVersionKey "FileDescription" "SnapLing Setup"
VIAddVersionKey "ProductVersion" "${SNAPLING_VERSION}"
VIAddVersionKey "FileVersion" "${SNAPLING_VERSION}.0"
VIAddVersionKey "LegalCopyright" "Copyright (c) 2026 wave789"
!endif

; 在解包之前拦截 32 位系统，避免出现安装完成后才发现无法运行的情况。
Function .onInit
${IfNot} ${RunningX64}
    MessageBox MB_OK|MB_ICONSTOP "SnapLing 需要 64 位 Windows。" /SD IDOK
    SetErrorLevel 1
    Abort
${EndIf}
FunctionEnd

Section
SetShellVarContext current
SetOutPath "$INSTDIR"
File /r "${PAYLOAD}/*"
CreateShortcut "$SMPROGRAMS\SnapLing.lnk" "$INSTDIR\bin\snapling.exe"
WriteUninstaller "$INSTDIR\Uninstall.exe"
WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\SnapLing" "DisplayName" "SnapLing"
!ifdef SNAPLING_VERSION
WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\SnapLing" "DisplayVersion" "${SNAPLING_VERSION}"
!endif
WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\SnapLing" "DisplayIcon" "$INSTDIR\bin\snapling.exe"
WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\SnapLing" "InstallLocation" "$INSTDIR"
WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\SnapLing" "UninstallString" '"$INSTDIR\Uninstall.exe"'
SectionEnd
Section "Uninstall"
SetShellVarContext current
Delete "$SMPROGRAMS\SnapLing.lnk"
DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "SnapLing"
DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\SnapLing"
; 只清理包的文件与目录，保留用户单独保存的内容和应用配置。
RMDir /r "$INSTDIR\bin"
RMDir /r "$INSTDIR\share\doc\snapling"
RMDir /r "$INSTDIR\share\licenses"
RMDir /r "$INSTDIR\share\snapling"
RMDir "$INSTDIR\share\doc"
RMDir "$INSTDIR\share"
Delete "$INSTDIR\README.md"
Delete "$INSTDIR\LICENSE"
Delete "$INSTDIR\Uninstall.exe"
RMDir "$INSTDIR"
SectionEnd
