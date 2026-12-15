# Building

`./build.sh` compiles the plugin and the script, then writes the zip and its `.meta` to `dist/`. Written for macOS with a cross toolchain.

| Needed | Setting |
|---|---|
| LLVM (`clang-cl`) and `lld-link` from Homebrew | paths in `build.sh` |
| Windows SDK and CRT from `xwin` (`crt/`, `sdk/`) | `WINSDK_PATH` |
| [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) v15.5.0 source | `COMMONLIB` |
| the same version compiled to `CommonLibSSE.lib` (x64, static, `/MD`) | `COMMONLIB_LIB` |
| `spdlog` and `fmt` for x64 Windows from vcpkg | `VCPKG_INSTALLED` |
| [Caprica](https://github.com/Orvid/Caprica) 0.3.0 and Python 3 | on `PATH` |

`papyrus/stubs/` declares only the vanilla functions the script calls, so the game's script sources are not needed. `scrub_pex.py` removes the source path, user name and computer name that Caprica writes into the `.pex`; the build stops if any are left.

The version is in four places: `build.sh`, `data/BodyToAsh.ini`, `README.md` and `src/main.cpp` (log line and `PluginVersion`).
