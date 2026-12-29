# Third-party components

| Component | Licence | In the sources | In a release |
|---|---|---|---|
| [pugixml](https://pugixml.org) 1.15 | MIT | `third_party/pugixml` | in both programs |
| [dr_mp3](https://github.com/mackron/dr_libs) | public domain or MIT-0 | `third_party/dr_libs` | in the engine |
| [bgfx, bx, bimg](https://github.com/bkaradzic/bgfx), with the small libraries they include | BSD 2-clause | fetched by `tools/get_deps.sh` | in the engine |
| [Dear ImGui](https://github.com/ocornut/imgui) (with bgfx) | MIT | fetched | in the engine |
| [niflib](https://github.com/niftools/niflib) | BSD 3-clause | fetched | in the engine |
| [SDL3](https://libsdl.org) | zlib | MSYS2 package | `SDL3.dll` |
| [FFmpeg](https://ffmpeg.org) 9.1 | LGPL 2.1 or later | fetched by `tools/build_ffmpeg.sh` | `avcodec-63.dll`, `avformat-63.dll`, `avutil-61.dll` |
| GCC runtime | GPL 3 with the GCC Runtime Library Exception | MSYS2 package | `libstdc++-6.dll`, `libgcc_s_seh-1.dll` |
| [winpthreads](https://www.mingw-w64.org) | MIT and BSD | MSYS2 package | `libwinpthread-1.dll` |

A release has the licence texts in `licenses`.

FFmpeg is the unmodified release 9.1 from <https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz>,
built with the options in `tools/build_ffmpeg.sh`. It is used as separate DLLs, which
you may replace with your own build.
