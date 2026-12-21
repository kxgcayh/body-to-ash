# Building

`./build.sh` cross-compiles the SKSE DLL and Papyrus script, builds the ESP from `data/plugin/`, and generates the PCM audio in `build/` on macOS. Distribution archives use the workspace release tool and `release.toml`.

For C++ changes only, run `bash build.sh --dll-only`. This rebuilds the DLL from `src/main.cpp` and `src/Cremation.h` and leaves the script, ESP and audio unchanged. Run the full build from a clean checkout or after changing any of those assets.

| Needed | Setting |
|---|---|
| LLVM (`clang-cl`) and `lld-link` from Homebrew | paths in `build.sh` |
| Windows SDK and CRT from `xwin` (`crt/`, `sdk/`) | `WINSDK_PATH` |
| [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) v15.5.0 source | `COMMONLIB` |
| the same version compiled to `CommonLibSSE.lib` (x64, static, `/MD`) | `COMMONLIB_LIB` |
| `spdlog` and `fmt` for x64 Windows from vcpkg | `VCPKG_INSTALLED` |
| [Caprica](https://github.com/Orvid/Caprica) 0.3.0 and Python 3 | on `PATH` |
| [Spriggit](https://github.com/Mutagen-Modding/Spriggit) with Skyrim YAML translation package 0.41.0 | `spriggit` on `PATH` or `SPRIGGIT_CLI` pointing to the toolkit's `tools/spriggit-cli.sh` on macOS |

`papyrus/stubs/` declares only the vanilla functions the script calls, so the game's script sources are not needed. `scrub_pex.py` removes the source path, user name and computer name that Caprica writes into the `.pex`; the build stops if any are left.

The version appears in `data/BodyToAsh.ini`, `README.md`, `release.toml` and `src/main.cpp` (log line and `PluginVersion`).
