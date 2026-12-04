#!/bin/sh
# Linux/macOS equivalent of build_docker.bat.
set -e
cd "$(dirname "$0")"
[ -f nds_data/smb.nes ] || { echo "Copia la tua ROM di Super Mario Bros. in nds_data/smb.nes"; exit 1; }
SHA=$( (sha1sum nds_data/smb.nes 2>/dev/null || shasum nds_data/smb.nes) | cut -d' ' -f1 | tr a-f A-F)
case "$SHA" in
  EA343F4E445A9050D4B4FBAC2C77D0693B1D0922|AB30029EFEC6CCFC5D65DFDA7FBC6E6489A80805) ;;
  *) echo "ROM non riconosciuta (SHA-1 $SHA). Servono USA/Giappone o Europa Rev A."; exit 1 ;;
esac
docker build -f Dockerfile.nds -t smb-vanilla-nds .
docker run --rm -v "$PWD:/project" -w /project smb-vanilla-nds \
  sh -c "make -f Makefile.nds clean && make -f Makefile.nds -j4 AUDIO=${SMB_NDS_AUDIO:-1}"
echo "ROM generata: smb-vanilla-ds.nds"
