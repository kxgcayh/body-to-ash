#!/bin/bash
# Builds the DLL, Papyrus script, ESP and generated audio under build/.
set -euo pipefail
if [[ $# -gt 1 || ( $# -eq 1 && "$1" != "--dll-only" ) ]]; then echo "Usage: bash build.sh [--dll-only]" >&2; exit 2; fi
cd "$(dirname "$0")"; mkdir -p build/pex
SDK="${WINSDK_PATH:-/Volumes/S512/Windows/Build-Tools/winsdk}"; V="${VCPKG_INSTALLED:-/Volumes/S512/Windows/Build-Tools/vcpkg/installed/x64-windows-cross}"
NG="${COMMONLIB:-/Volumes/S512/Projects/ETC/skyrim-workspace/mods/DovaJump-1.7/extern/CommonLibSSE-NG}"; NGLIB="${COMMONLIB_LIB:-/Volumes/S512/Projects/ETC/skyrim-workspace/mods/DovaJump-1.7/build-ng15/CommonLibSSE/CommonLibSSE.lib}"
nice -n 19 /opt/homebrew/opt/llvm/bin/clang-cl --target=x86_64-pc-windows-msvc /c /EHsc /O2 /MD -clang:-std=c++23 /Zc:preprocessor /DNDEBUG \
  -imsvc "$SDK/crt/include" -imsvc "$SDK/sdk/include/ucrt" -imsvc "$SDK/sdk/include/shared" -imsvc "$SDK/sdk/include/um" -imsvc "$SDK/sdk/include/winrt" \
  -DENABLE_SKYRIM_AE=1 -DENABLE_SKYRIM_SE=1 -DHAS_SKYRIM_MULTI_TARGETING=1 -DNOMINMAX -DSKSE_SUPPORT_PATCH_SAFETY=1 -DSPDLOG_COMPILED_LIB -DSPDLOG_FMT_EXTERNAL \
  -DSPDLOG_WCHAR_TO_UTF8_SUPPORT -DWINVER=0x0601 -D_WIN32_WINNT=0x0601 -I"$NG/include" -I"$NG/extern/openvr/headers" -imsvc "$V/include" \
  -Wno-microsoft-pure-definition -Wno-ignored-reference-qualifiers -Wno-nonportable-include-path -Wno-character-conversion -clang:-ffile-prefix-map="$NG"=CommonLibSSE-NG -clang:-ffile-prefix-map="$V"=vcpkg /Fobuild/main.obj src/main.cpp
nice -n 19 /opt/homebrew/bin/lld-link /nologo /dll /machine:x64 /out:build/BodyToAsh.dll build/main.obj "$NGLIB" "$V/lib/spdlog.lib" "$V/lib/fmt.lib" \
  "/libpath:$SDK/crt/lib/x86_64" "/libpath:$SDK/sdk/lib/ucrt/x86_64" "/libpath:$SDK/sdk/lib/um/x86_64" \
  advapi32.lib bcrypt.lib d3d11.lib d3dcompiler.lib dbghelp.lib dxgi.lib ole32.lib version.lib kernel32.lib user32.lib shell32.lib uuid.lib /opt:ref /opt:icf
! grep -aqE "/Users|$(id -un)" build/BodyToAsh.dll || { echo "personal data left in the DLL"; exit 1; }
if [[ ${1:-} == --dll-only ]]; then ls -l build/BodyToAsh.dll; exit 0; fi
(cd papyrus && caprica --game skyrim -f stubs/Flags.flg -i . -i stubs --anonymize -o "$PWD/../build/pex" BodyToAsh.psc)
python3 scrub_pex.py build/pex/BodyToAsh.pex
! grep -aqE "/Users|/Volumes|$(id -un)" build/pex/BodyToAsh.pex || { echo "personal data left in the .pex"; exit 1; }
python3 audio/synthesize.py build/Sound/fx/BodyToAsh
SPRIGGIT=("${SPRIGGIT_CLI:-spriggit}")
if [[ "${SPRIGGIT[0]}" == *.sh ]]; then SPRIGGIT=(bash "${SPRIGGIT[0]}"); fi
"${SPRIGGIT[@]}" deserialize --InputPath "$PWD/data/plugin" --OutputPath "$PWD/build/BodyToAsh.esp"
ls -l build/BodyToAsh.dll build/BodyToAsh.esp build/pex/BodyToAsh.pex
