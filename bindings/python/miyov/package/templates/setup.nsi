; Installs the app for the current user, which needs no administrator.
Unicode true
SetCompressor /SOLID lzma
!include "MUI2.nsh"

Name "@NAME@"
OutFile "@OUTPUT@"
InstallDir "$LOCALAPPDATA\Programs\@FOLDER@"
InstallDirRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\@ID@" "InstallLocation"
RequestExecutionLevel user
BrandingText " "
VIProductVersion "@NUMBERS@"
VIAddVersionKey "ProductName" "@NAME@"
VIAddVersionKey "ProductVersion" "@VERSION@"
VIAddVersionKey "FileVersion" "@VERSION@"
VIAddVersionKey "FileDescription" "@NAME@ Setup"
VIAddVersionKey "CompanyName" "@PUBLISHER@"
VIAddVersionKey "LegalCopyright" "@PUBLISHER@"

!define MUI_ICON "@ICON@"
!define MUI_UNICON "@ICON@"
!define MUI_FINISHPAGE_RUN "$INSTDIR\@PROGRAM@"
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; Files that an older version installed, and nothing else in the folder.
!macro REMOVE_FILES
@REMOVE_LINE@
!macroend

Section
  ; Fails, instead of leaving half an update, while the app runs.
  ClearErrors
  ${If} ${FileExists} "$INSTDIR\@PROGRAM@"
    Delete "$INSTDIR\@PROGRAM@"
    ${If} ${Errors}
      MessageBox MB_OK|MB_ICONEXCLAMATION "@NAME@ is running. Close it and start the installation again." /SD IDOK
      SetErrorLevel 1
      Quit
    ${EndIf}
  ${EndIf}
  ${If} ${FileExists} "$INSTDIR\uninstall.exe"
    ExecWait '"$INSTDIR\uninstall.exe" /S _?=$INSTDIR'
  ${EndIf}
  SetOutPath "$INSTDIR"
  File /r "@TREE@\*.*"
  File "/oname=app.ico" "@ICON@"
  WriteUninstaller "$INSTDIR\uninstall.exe"
  CreateShortcut "$SMPROGRAMS\@FOLDER@.lnk" "$INSTDIR\@PROGRAM@" "" "$INSTDIR\app.ico"
  !define KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\@ID@"
  WriteRegStr HKCU "${KEY}" "DisplayName" "@NAME@"
  WriteRegStr HKCU "${KEY}" "DisplayVersion" "@VERSION@"
  WriteRegStr HKCU "${KEY}" "DisplayIcon" "$INSTDIR\app.ico"
  WriteRegStr HKCU "${KEY}" "Publisher" "@PUBLISHER@"
  WriteRegStr HKCU "${KEY}" "URLInfoAbout" "@HOMEPAGE@"
  WriteRegStr HKCU "${KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "${KEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKCU "${KEY}" "EstimatedSize" @INSTALLED_KB@
  WriteRegDWORD HKCU "${KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${KEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
  !insertmacro REMOVE_FILES
  Delete "$INSTDIR\app.ico"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\@FOLDER@.lnk"
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\@ID@"
SectionEnd
