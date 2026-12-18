# 3DOS Mono 12

This bitmap subset is derived from [Fusion Pixel Font v2026.11.10](https://github.com/TakWolf/fusion-pixel-font/releases/tag/2026.11.10), copyright (c) 2022 TakWolf. The font retains the SIL Open Font License 1.1. [NOTICES.txt](NOTICES.txt) contains the notices and license texts supplied in the release for Fusion Pixel, Ark Pixel, Cubic 11 and Galmuri.

On 2026-12-18 the 3DOS contributors converted the 12 px monospaced `zh_hant` BDF to 26,755 fixed records. The subset omits Hangul syllables, combining marks with zero advance, oversized forms and the BDF default glyph. Each record stores a big-endian 24-bit key (Unicode scalar shifted left once, bit 0 for full width) and twelve left-to-right 12-bit rows packed in pairs. A static table permits direct lookup without a heap, SD reads or runtime decompression.

Normal builds use the checked-in data. To regenerate it from the [original BDF ZIP](https://github.com/TakWolf/fusion-pixel-font/releases/download/2026.11.10/fusion-pixel-font-12px-monospaced-bdf-v2026.11.10.zip), run the following from the source root.

```sh
python3 tools/pack_font.py tmp/fusion-pixel-font-12px-monospaced-bdf-v2026.11.10.zip
```

The converter verifies the input SHA-256 `bbf8efa39f165dee5e52ed1c2ccc21f7d7d32dd6e536190cba55065220b2c0a5`. The output SHA-256 is `986c1f7640b28c42ad853f953e775628f5311dba3b0a8d6392f574f038c1f6c7`. Preserve the accompanying notices with any binary containing this font. The SDK includes them in `COPYING.txt`.
