# Bundled fonts (free, no Apple files)

| File | Source (public GitHub) | License |
|---|---|---|
| Inter-Regular.ttf, Inter-SemiBold.ttf | https://github.com/rsms/inter release v4.1 (`Inter-4.1.zip`, sha256 9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e), `extras/ttf/`, unmodified | SIL OFL-1.1 (`OFL-Inter.txt`) |
| NotoEmoji-Regular.ttf | https://github.com/google/fonts `ofl/notoemoji/NotoEmoji[wght].ttf`, static wght=400 instance via fontTools instancer | SIL OFL-1.1 (`OFL-NotoEmoji.txt`) |

Inter is the SF-like UI face; Noto Emoji is the monochrome emoji
fallback. Rasteriser: `src/third_party/stb_truetype.h` from
https://github.com/nothings/stb (public domain / MIT dual license,
notice in the header). No Apple font or emoji files are used.
