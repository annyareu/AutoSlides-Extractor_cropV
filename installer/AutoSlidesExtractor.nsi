; AutoSlides Extractor NSIS Installer Script
; Copyright (c) 2025 bit-admin
; Licensed under MIT License

;--------------------------------
; Includes
!include "MUI2.nsh"
!include "payload-uninstall.nsh"

;--------------------------------
; General Configuration
Name "AutoSlides Extractor"
OutFile "${OUTFILE}"
Unicode True

; Default installation directory
InstallDir "$PROGRAMFILES\AutoSlides Extractor"

; Registry key to check for directory (so if you install again, it will
; overwrite the old one automatically)
InstallDirRegKey HKLM "Software\AutoSlidesExtractor" "Install_Dir"

; Request application privileges for Windows Vista/7/8/10/11
RequestExecutionLevel admin

; Version Information
VIProductVersion "2.2.3.0"
VIAddVersionKey "ProductName" "AutoSlides Extractor"
VIAddVersionKey "CompanyName" "AutoSlides Project"
VIAddVersionKey "LegalCopyright" "Copyright © 2025 bit-admin"
VIAddVersionKey "FileDescription" "AutoSlides Extractor Installer"
VIAddVersionKey "FileVersion" "2.2.3.0"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "InternalName" "AutoSlidesExtractor"
VIAddVersionKey "OriginalFilename" "AutoSlidesExtractor-Setup.exe"

;--------------------------------
; Interface Settings
!define MUI_ABORTWARNING
!define MUI_ICON "icon.ico"
!define MUI_UNICON "icon.ico"

; Header image (optional - can be added later)
; !define MUI_HEADERIMAGE
; !define MUI_HEADERIMAGE_BITMAP "header.bmp"

;--------------------------------
; Pages
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "license.txt"
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES

; Finish page
!define MUI_FINISHPAGE_RUN "$INSTDIR\AutoSlidesExtractor.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Launch AutoSlides Extractor"
!insertmacro MUI_PAGE_FINISH

; Uninstaller pages
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

;--------------------------------
; Languages
!insertmacro MUI_LANGUAGE "English"

;--------------------------------
; Installer Sections

; Core application files (required)
Section "AutoSlides Extractor (required)" SecCore
  SectionIn RO

  ; Set output path to the installation directory
  SetOutPath $INSTDIR

  ; Copy application files
  File /r /x "portable.mode" /x "settings.ini" "files\*.*"
  ; Explicit installed mode: independent of installation folder permissions.
  ClearErrors
  FileOpen $0 "$INSTDIR\installed.mode" w
  IfErrors 0 +2
    Abort "Cannot create installed-mode marker."
  FileWrite $0 "installed$\r$\n"
  FileClose $0

  ; Write the installation path into the registry
  WriteRegStr HKLM "Software\AutoSlidesExtractor" "Install_Dir" "$INSTDIR"

  ; Write the uninstall keys for Windows
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoSlidesExtractor" "DisplayName" "AutoSlides Extractor"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoSlidesExtractor" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoSlidesExtractor" "DisplayIcon" "$INSTDIR\AutoSlidesExtractor.exe"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoSlidesExtractor" "Publisher" "AutoSlides Project"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoSlidesExtractor" "DisplayVersion" "${VERSION}"
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoSlidesExtractor" "NoModify" 1
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoSlidesExtractor" "NoRepair" 1

  ; Create uninstaller
  WriteUninstaller "$INSTDIR\uninstall.exe"
SectionEnd

; Start Menu shortcuts
Section "Start Menu Shortcuts" SecStartMenu
  CreateDirectory "$SMPROGRAMS\AutoSlides Extractor"
  CreateShortcut "$SMPROGRAMS\AutoSlides Extractor\AutoSlides Extractor.lnk" "$INSTDIR\AutoSlidesExtractor.exe"
  CreateShortcut "$SMPROGRAMS\AutoSlides Extractor\Uninstall.lnk" "$INSTDIR\uninstall.exe"
SectionEnd

; Desktop shortcut
Section "Desktop Shortcut" SecDesktop
  CreateShortcut "$DESKTOP\AutoSlides Extractor.lnk" "$INSTDIR\AutoSlidesExtractor.exe"
SectionEnd

; File associations
Section /o "Add AutoSlides to Open with for MP4" SecFileAssoc
  ; Register an additional handler only. Never change the default MP4 player.
  WriteRegStr HKCR ".mp4\OpenWithProgids" "AutoSlides.MP4File" ""

  ; Add context menu entry
  WriteRegStr HKCR "AutoSlides.MP4File" "" "MP4 Video File"
  WriteRegStr HKCR "AutoSlides.MP4File\DefaultIcon" "" "$INSTDIR\AutoSlidesExtractor.exe,0"
  WriteRegStr HKCR "AutoSlides.MP4File\shell" "" "open"
  WriteRegStr HKCR "AutoSlides.MP4File\shell\open" "" "Open with AutoSlides Extractor"
  WriteRegStr HKCR "AutoSlides.MP4File\shell\open\command" "" '"$INSTDIR\AutoSlidesExtractor.exe" "%1"'

  ; Add "Extract Slides" context menu option
  WriteRegStr HKCR "AutoSlides.MP4File\shell\extract" "" "Extract Slides with AutoSlides Extractor"
  WriteRegStr HKCR "AutoSlides.MP4File\shell\extract\command" "" '"$INSTDIR\AutoSlidesExtractor.exe" "%1"'

  ; Refresh shell
  System::Call 'shell32.dll::SHChangeNotify(i, i, i, i) v (0x08000000, 0, 0, 0)'
SectionEnd

;--------------------------------
; Section Descriptions
!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecCore} "Core application files (required)"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecStartMenu} "Create shortcuts in Start Menu"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} "Create shortcut on Desktop"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecFileAssoc} "Add AutoSlides to Open with without changing the default player"
!insertmacro MUI_FUNCTION_DESCRIPTION_END

;--------------------------------
; Uninstaller Section

Section "Uninstall"
  ; Settings, scenarios, source media and other user files are not ours to delete.
  ReadRegStr $0 HKCR "AutoSlides.MP4File\shell\open\command" ""
  StrCmp $0 '"$INSTDIR\AutoSlidesExtractor.exe" "%1"' 0 KeepAssociation
    DeleteRegValue HKCR ".mp4\OpenWithProgids" "AutoSlides.MP4File"
    ReadRegStr $1 HKCR ".mp4" ""
    StrCmp $1 "AutoSlides.MP4File" 0 +2
      DeleteRegValue HKCR ".mp4" ""
    DeleteRegKey HKCR "AutoSlides.MP4File"
  KeepAssociation:
  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoSlidesExtractor"
  DeleteRegValue HKLM "Software\AutoSlidesExtractor" "Install_Dir"
  DeleteRegKey /ifempty HKLM "Software\AutoSlidesExtractor"

  !insertmacro ASE_REMOVE_PAYLOAD
  Delete "$INSTDIR\installed.mode"
  Delete "$INSTDIR\uninstall.exe"
  Delete "$SMPROGRAMS\AutoSlides Extractor\AutoSlides Extractor.lnk"
  Delete "$SMPROGRAMS\AutoSlides Extractor\Uninstall.lnk"
  Delete "$DESKTOP\AutoSlides Extractor.lnk"

  ; Non-recursive removal succeeds only if no user files are left.
  RMDir "$SMPROGRAMS\AutoSlides Extractor"
  RMDir "$INSTDIR"

  ; Refresh shell
  System::Call 'shell32.dll::SHChangeNotify(i, i, i, i) v (0x08000000, 0, 0, 0)'
SectionEnd

;--------------------------------
; Functions

; Function to run on installer initialization
Function .onInit
  ; Update in place. Never invoke a destructive legacy uninstaller.
  ReadRegStr $R0 HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoSlidesExtractor" "UninstallString"
  StrCmp $R0 "" done
  IfSilent done
  MessageBox MB_OKCANCEL|MB_ICONINFORMATION \
    "AutoSlides Extractor is already installed. Continue to update the application files without deleting user data." \
    IDOK done
  Abort
  done:
FunctionEnd
