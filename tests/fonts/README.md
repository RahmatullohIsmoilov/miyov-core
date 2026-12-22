# Test fonts

Subsets of Noto fonts, cut down to the characters of `tests/data/multiscript.txt`
plus ASCII, so text tests and benchmarks give the same results on every machine
without depending on installed system fonts.

| File | Source font | License |
|---|---|---|
| MiyovTestSans.ttf | Noto Sans Regular (Latin, Greek, Cyrillic) | SIL OFL 1.1, [OFL.txt](OFL.txt) |
| MiyovTestArabic.ttf | Noto Sans Arabic Regular | SIL OFL 1.1, [OFL.txt](OFL.txt) |
| MiyovTestHebrew.ttf | Noto Sans Hebrew Regular | SIL OFL 1.1, [OFL.txt](OFL.txt) |
| MiyovTestDevanagari.ttf | Noto Sans Devanagari Regular | SIL OFL 1.1, [OFL.txt](OFL.txt) |
| MiyovTestCJK.otf | Noto Sans CJK SC Regular | SIL OFL 1.1, [OFL-CJK.txt](OFL-CJK.txt) |
| MiyovTestEmoji.ttf | Noto Color Emoji (CBDT PNG strike): U+1F600, U+1F44D, skin tones U+1F3FB..1F3FF and their sequences | SIL OFL 1.1, [OFL.txt](OFL.txt) |

Copyright: The Noto Project Authors; Noto Sans CJK, Adobe (with Google).
Regenerate with fontTools:

    pyftsubset <font> --text-file=<chars> --layout-features='*' --no-hinting \
        --desubroutinize --notdef-outline --output-file=<out>

The emoji subset keeps the color bitmaps and the skin-tone ligatures:

    pyftsubset NotoColorEmoji.ttf --unicodes=U+1F600,U+1F44D,U+1F3FB-1F3FF,U+200D,U+FE0F \
        --layout-features='*' --output-file=MiyovTestEmoji.ttf
