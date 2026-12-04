@echo off
setlocal
cd /d "%~dp0"
where docker >nul 2>nul || (echo Docker non trovato. & pause & exit /b 1)
if not exist "nds_data\smb.nes" (echo Copia la tua ROM di Super Mario Bros. in nds_data\smb.nes & pause & exit /b 1)
for /f "usebackq delims=" %%H in (`powershell -NoProfile -Command "(Get-FileHash -LiteralPath 'nds_data\smb.nes' -Algorithm SHA1).Hash"`) do set "SMB_ROM_SHA1=%%H"
set "SMB_ROM_OK="
if /I "%SMB_ROM_SHA1%"=="EA343F4E445A9050D4B4FBAC2C77D0693B1D0922" set "SMB_ROM_OK=1"
if /I "%SMB_ROM_SHA1%"=="AB30029EFEC6CCFC5D65DFDA7FBC6E6489A80805" set "SMB_ROM_OK=1"
if not defined SMB_ROM_OK (
  echo ROM non riconosciuta. SHA-1 rilevato: %SMB_ROM_SHA1%
  echo Supportate: USA/Giappone EA343F4E445A9050D4B4FBAC2C77D0693B1D0922
  echo             Europa Rev A AB30029EFEC6CCFC5D65DFDA7FBC6E6489A80805
  pause
  exit /b 1
)
docker build -f Dockerfile.nds -t smb-vanilla-nds . || (pause & exit /b 1)
if not defined SMB_NDS_AUDIO set "SMB_NDS_AUDIO=1"
docker run --rm -v "%cd%:/project" -w /project smb-vanilla-nds sh -c "make -f Makefile.nds clean && make -f Makefile.nds -j4 AUDIO=%SMB_NDS_AUDIO%" || (pause & exit /b 1)
echo ROM generata: smb-vanilla-ds.nds
pause
