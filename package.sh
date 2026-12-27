#!/bin/sh
# package.sh VERSION [BUILD_FOLDER]: puts the release zip in dist/
set -e
cd "$(dirname "$0")"
v=${1:?version, for example 1.0.0}; n=ComixZone-v$v-Windows-x64
rm -rf "dist/$n" "dist/$n.zip"; mkdir -p "dist/$n"
cp "${2:-build}/ComixZone.exe" recomplauncher.json README.md LICENSE LICENSES.txt "dist/$n/"
(cd dist && python3 -c "import shutil,sys; shutil.make_archive(sys.argv[1],'zip','.',sys.argv[1])" "$n"); rm -r "dist/$n"
echo "dist/$n.zip"
