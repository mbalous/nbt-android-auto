#ifndef NBT_VOLUME_POPUP_DRAW_HPP
#define NBT_VOLUME_POPUP_DRAW_HPP

namespace volume_popup {

struct Rect { int x, y, w, h; };

// Coordinates are top-left display pixels. The sink owns clipping and presentation.
typedef void (*FillRect)(void*, const Rect&, unsigned rgb);

inline void glyph(FillRect fill, void* context, int x, int y, const char* rows) {
    for (int i = 0; i < 15; ++i) {
        if (rows[i] == '1') {
            const Rect pixel = {x + (i % 3) * 2, y + (i / 3) * 2, 2, 2};
            fill(context, pixel, 0xffffff);
        }
    }
}

inline void draw(FillRect fill, void* context, const Rect& viewport, unsigned percent) {
    if (viewport.w < 192 || viewport.h < 56 || percent > 100) return;
    const int x = viewport.x + (viewport.w - 192) / 2;
    const int y = viewport.y + 18;
    const Rect panel = {x, y, 192, 38}, track = {x + 12, y + 24, 168, 6};
    fill(context, panel, 0x171b22);
    fill(context, track, 0x414b59);
    if (percent) {
        const Rect bar = {track.x, track.y, (track.w * static_cast<int>(percent) + 50) / 100, track.h};
        fill(context, bar, 0x4ab7ff);
    }
    static const char* const label[] = {
        "101111111101101", "111100110100111", "110101101101110", // MED
        "111010010010111", "010101111101101", "000000000000000", // IA
        "101101101101010", "111101101101111", "100100100100111", // VOL
        "101101101101111", "101111111101101", "111100110100111"  // UME
    };
    for (unsigned i = 0; i < sizeof(label) / sizeof(*label); ++i)
        glyph(fill, context, x + 12 + static_cast<int>(i) * 8, y + 8, label[i]);
    static const char* const digits[] = {
        "111101101101111", "010110010010111", "111001111100111", "111001111001111",
        "101101111001001", "111100111001111", "111100111101111", "111001001001001",
        "111101111101111", "111101111001111"
    };
    int number_x = x + 172;
    glyph(fill, context, number_x, y + 8, "101001010100101");
    do {
        number_x -= 8;
        glyph(fill, context, number_x, y + 8, digits[percent % 10]);
        percent /= 10;
    } while (percent);
}

} // namespace volume_popup

#endif
