# Third-party notices

## texoverride

Parts of assetlister are adapted from blanco's texoverride (https://github.com/blancodagoat/texoverride):
the streaming hook pattern, the fwEvent subscription (`src/cfx.cpp`), the streaming store
lookups (`src/strstore.cpp`), the raw streamer entry layout (`src/rawtable.cpp`), the ped part
naming rule (`src/clothes.cpp`), `build.bat` and the `FX_ASI_BUILD` stamps in `assetlister.rc`.

```
MIT License

Copyright (c) 2026 blancodagoat

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## MinHook

`minhook/` is MinHook, Copyright (C) 2009-2017 Tsuda Kageyu, BSD 2-Clause License (full text in
the header of `minhook/include/MinHook.h`). It includes the Hacker Disassembler Engine,
Copyright (c) 2008-2009 Vyacheslav Patkov, BSD 2-Clause. This copy is texoverride's, with the
thread-freeze code removed; `minhook/UPSTREAM.md` says exactly what differs.

## Cfx.re / FiveM

Patterns and structure offsets used by `src/w2.cpp`, `src/rawtable.cpp`, `src/tattoos.cpp` and
`src/names.cpp` are the ones FiveM's own open source code uses (https://github.com/citizenfx/fivem):

- `extra-natives-five/src/WeaponExtraNatives.cpp`: local ped, weapon manager, weapon and component layout
- `extra-natives-five/src/EntityExtraNatives.cpp`: the ped decoration list (`GET_PED_DECORATIONS`)
- `gta-streaming-five/include/EntitySystem.h`: entity and archetype layout
- `gta-streaming-five/src/Streaming.cpp`: raw streamers and the streaming name exports
- `gta-streaming-five/src/PatchTattooSort.cpp`: the `PedDecorationManager` pattern

No FiveM code is included.
