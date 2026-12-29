# Source and distribution notices

The standalone project adapts the local C++ engine's Windows graphics and input code, Canvas2D bitmap glyphs, movement math, PCM decoding and audio mixing. Its player contains no original game packages, maps, textures, music or scripts. The included sample data and effects were made for this project.

- Lua 5.4.8, copyright 1994–2025 Lua.org, PUC-Rio. Source from https://www.lua.org/ftp/lua-5.4.8.tar.gz, SHA-256 `4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae`. The MIT license text is at the end of `thirdparty/lua-5.4.8/src/lua.h` and in `licenses/lua.h` in the player distribution.
- JSON for Modern C++ 3.12.0, copyright 2013–2025 Niels Lohmann. The unmodified headers and MIT license were copied from the local nlohmann-json source distribution. See `thirdparty/nlohmann/LICENSE.MIT` or `licenses/LICENSE.MIT` in the player distribution.

Keep these notices with redistributed binaries. The engine uses Windows system libraries for Direct3D, shader compilation, input, image decoding and audio output.
