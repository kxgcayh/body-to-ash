#!/bin/bash
# Builds build/BodyToAsh.dll with clang-cl against a CommonLibSSE-NG v15.5.0 that is already compiled, then packs dist/.
set -euo pipefail
cd "$(dirname "$0")"; mkdir -p build dist/stage/SKSE/Plugins dist/stage/Scripts dist/stage/Source/Scripts build/pex
SDK="${WINSDK_PATH:-/Volumes/S512/Windows/Build-Tools/winsdk}"; V="${VCPKG_INSTALLED:-/Volumes/S512/Windows/Build-Tools/vcpkg/installed/x64-windows-cross}"
NG="${COMMONLIB:-/Volumes/S512/Projects/ETC/skyrim-workspace/mods/DovaJump-1.7/extern/CommonLibSSE-NG}"; NGLIB="${COMMONLIB_LIB:-/Volumes/S512/Projects/ETC/skyrim-workspace/mods/DovaJump-1.7/build-ng15/CommonLibSSE/CommonLibSSE.lib}"
VER=0.2.0; NAME="Body to Ash"
nice -n 19 /opt/homebrew/opt/llvm/bin/clang-cl --target=x86_64-pc-windows-msvc /c /EHsc /O2 /MD -clang:-std=c++23 /Zc:preprocessor /DNDEBUG \
  -imsvc "$SDK/crt/include" -imsvc "$SDK/sdk/include/ucrt" -imsvc "$SDK/sdk/include/shared" -imsvc "$SDK/sdk/include/um" -imsvc "$SDK/sdk/include/winrt" \
  -DENABLE_SKYRIM_AE=1 -DENABLE_SKYRIM_SE=1 -DHAS_SKYRIM_MULTI_TARGETING=1 -DNOMINMAX -DSKSE_SUPPORT_PATCH_SAFETY=1 -DSPDLOG_COMPILED_LIB -DSPDLOG_FMT_EXTERNAL \
  -DSPDLOG_WCHAR_TO_UTF8_SUPPORT -DWINVER=0x0601 -D_WIN32_WINNT=0x0601 -I"$NG/include" -I"$NG/extern/openvr/headers" -imsvc "$V/include" \
  -Wno-microsoft-pure-definition -Wno-ignored-reference-qualifiers -Wno-nonportable-include-path -Wno-character-conversion /Fobuild/main.obj src/main.cpp
nice -n 19 /opt/homebrew/bin/lld-link /nologo /dll /machine:x64 /out:build/BodyToAsh.dll build/main.obj "$NGLIB" "$V/lib/spdlog.lib" "$V/lib/fmt.lib" \
  "/libpath:$SDK/crt/lib/x86_64" "/libpath:$SDK/sdk/lib/ucrt/x86_64" "/libpath:$SDK/sdk/lib/um/x86_64" \
  advapi32.lib bcrypt.lib d3d11.lib d3dcompiler.lib dbghelp.lib dxgi.lib ole32.lib version.lib kernel32.lib user32.lib shell32.lib uuid.lib /opt:ref /opt:icf
(cd papyrus && caprica --game skyrim -f stubs/Flags.flg -i . -i stubs --anonymize -o "$PWD/../build/pex" BodyToAsh.psc)
python3 scrub_pex.py build/pex/BodyToAsh.pex
! grep -aqE "/Users|/Volumes|$(id -un)" build/pex/BodyToAsh.pex || { echo "personal data left in the .pex"; exit 1; }
cp build/pex/BodyToAsh.pex dist/stage/Scripts/; cp papyrus/BodyToAsh.psc dist/stage/Source/Scripts/
cp build/BodyToAsh.dll data/BodyToAsh.ini dist/stage/SKSE/Plugins/
Z="$PWD/dist/$NAME $VER.zip"; [ ! -e "$Z" ] || mv "$Z" "$Z.old"
(cd dist/stage && zip -q -X -D -r "$Z" SKSE Scripts Source)
printf '[General]\r\ngameName=SkyrimSE\r\nmodID=0\r\nfileID=0\r\nname=%s\r\nmodName=%s\r\nversion=%s\r\ncategory=39\r\nfileCategory=1\r\ninstalled=false\r\nremoved=false\r\n' "$NAME" "$NAME" "$VER" > "$Z.meta"
ls -l build/BodyToAsh.dll "$Z"
