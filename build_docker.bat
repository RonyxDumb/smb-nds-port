@echo off
setlocal
cd /d "%~dp0"
where docker >nul 2>nul || (echo Docker non trovato. & pause & exit /b 1)
if not exist "nds_data\smb.nes" (echo Copia la tua ROM SMB1 in nds_data\smb.nes & pause & exit /b 1)
for /f "usebackq delims=" %%H in (`powershell -NoProfile -Command "(Get-FileHash -LiteralPath 'nds_data\smb.nes' -Algorithm SHA1).Hash"`) do set "SMB_ROM_SHA1=%%H"
if /I not "%SMB_ROM_SHA1%"=="EA343F4E445A9050D4B4FBAC2C77D0693B1D0922" (
  echo ROM non compatibile con il core attuale.
  echo SHA-1 rilevato: %SMB_ROM_SHA1%
  echo Richiesto: EA343F4E445A9050D4B4FBAC2C77D0693B1D0922 ^(SMB1 World/NTSC^)
  echo La ROM europea PAL AB30029EFEC6CCFC5D65DFDA7FBC6E6489A80805 non e' supportata.
  pause
  exit /b 1
)
docker build -f Dockerfile.nds -t smb-vanilla-nds . || (pause & exit /b 1)
if not defined SMB_NDS_AUDIO set "SMB_NDS_AUDIO=1"
docker run --rm -v "%cd%:/project" -w /project smb-vanilla-nds sh -c "make -f Makefile.nds clean && make -f Makefile.nds AUDIO=%SMB_NDS_AUDIO%" || (pause & exit /b 1)
echo ROM generata: smb-vanilla-ds.nds
pause
