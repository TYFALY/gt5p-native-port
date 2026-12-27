#!/bin/sh
# The public download: sh tools/package.sh v0.1.0 [folder with gt5p_gpu.dll] -> dist/gt5p-native-port-<version>-win64.zip and its .sha256
# gt5p.exe is left out on purpose: it is translated game code. Texts and settings come from the last commit, not from the folder in use.
set -e
cd "$(dirname "$0")/.."; V=$1; [ -n "$V" ] || { echo "usage: sh tools/package.sh v0.1.0 [dll folder]"; exit 1; }
N=gt5p-native-port-$V-win64; D=dist/$N; rm -rf "$D" "$D.zip"; mkdir -p "$D"
cp launcher/build/PrologueLauncher.exe "${2:-recomp/build}/gt5p_gpu.dll" "$D/"
for f in gt5p.ini play.bat README.md; do git show "HEAD:release/$f" > "$D/$f"; done
git show HEAD:LICENSE > "$D/LICENSE.txt"
sed -i 's/\r$//; s/$/\r/' "$D"/*.bat "$D"/*.ini "$D"/*.md "$D"/LICENSE.txt   # Windows line ends
printf 'gt5p.exe goes in this folder.\r\n\r\nIt is not part of the download, because it is made from your own copy of the game.\r\nHow to build it: https://github.com/TYFALY/gt5p-native-port#build-it\r\n' > "$D/READ ME FIRST.txt"
python -c "import shutil,sys; shutil.make_archive('dist/'+sys.argv[1],'zip','dist',sys.argv[1])" "$N"
(cd dist && sha256sum "$N.zip" > "$N.zip.sha256" && cat "$N.zip.sha256"); python -c "import zipfile,sys; [print(i.file_size,i.filename) for i in zipfile.ZipFile(sys.argv[1]).infolist()]" "$D.zip"
