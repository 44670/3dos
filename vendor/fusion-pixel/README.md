# 3DOS Mono 12

This bitmap font is derived from [Fusion Pixel Font v2026.11.10](https://github.com/TakWolf/fusion-pixel-font/releases/tag/2026.11.10), copyright (c) 2022 TakWolf. The font retains the SIL Open Font License 1.1. [NOTICES.txt](NOTICES.txt) contains the notices and license texts supplied in the release for Fusion Pixel, Ark Pixel, Cubic 11 and Galmuri.

On 2026-12-20 the 3DOS contributors repacked the monospaced `zh_hant` BDF into 37,939 sorted records, including all 11,172 modern Hangul syllables. The renderer supplies the default box separately. Each 21-byte record stores a big-endian 24-bit key (Unicode scalar shifted left once, bit 0 for a full cell) and twelve left-to-right 12-bit rows packed in pairs. Six combining marks use full cells with zero advance. Two vertical kana repeat signs and four private-use icons are resampled into 12 × 12 cells.

The [3DS SDK build](../../3ds/sdk/build.rs) also extracts a resident subset for the SD browser. It includes ASCII, punctuation, kana, Hangul compatibility jamo and characters from common CJK folder names. Ship the full `mono12.bin` under `/3dos/fonts/` for the browser's on-demand lookups.

Normal builds use the checked-in data. To regenerate it from the [original BDF ZIP](https://github.com/TakWolf/fusion-pixel-font/releases/download/2026.11.10/fusion-pixel-font-12px-monospaced-bdf-v2026.11.10.zip), run the following from the source root.

```sh
python3 tools/pack_font.py tmp/fusion-pixel-font-12px-monospaced-bdf-v2026.11.10.zip
```

The converter verifies the input SHA-256 `bbf8efa39f165dee5e52ed1c2ccc21f7d7d32dd6e536190cba55065220b2c0a5`. The output SHA-256 is `69281a490972ad59075621a4d5f63749570ff42def381fc0265a11f7dc354168`. Preserve the accompanying notices with any binary containing this font. The SDK includes them in `COPYING.txt`.
