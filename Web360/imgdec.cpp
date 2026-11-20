#include "imgdec.h"

#include <cstdlib>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_GIF
#define STBI_ONLY_BMP
#include "stb_image.h"

namespace {

constexpr uint32_t kMaxPicture = 1024;
constexpr uint64_t kMaxSourcePixels = 9000000;
constexpr size_t kMaxBytes = 10u * 1024u * 1024u;

uint32_t pow2_at_least(uint32_t value)
{
    uint32_t p = 32;
    while (p < value)
        p <<= 1;
    return p;
}

} // namespace

DecodedImage decode_image(const std::string &bytes)
{
    DecodedImage out;
    if (bytes.empty()) {
        out.error = "the server sent no picture data";
        return out;
    }
    if (bytes.size() > kMaxBytes) {
        out.error = "the picture file is too big";
        return out;
    }
    const stbi_uc *data = reinterpret_cast<const stbi_uc *>(bytes.data());
    const int length = static_cast<int>(bytes.size());
    int w = 0;
    int h = 0;
    int comp = 0;
    if (!stbi_info_from_memory(data, length, &w, &h, &comp)) {
        out.error = "not a JPEG, PNG, GIF or BMP picture";
        return out;
    }
    if (w <= 0 || h <= 0 || static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > kMaxSourcePixels) {
        out.error = "the picture is too large";
        return out;
    }
    stbi_uc *rgba = stbi_load_from_memory(data, length, &w, &h, &comp, 4);
    if (rgba == nullptr) {
        const char *reason = stbi_failure_reason();
        out.error = std::string("could not decode the picture (") + (reason ? reason : "unknown") + ")";
        return out;
    }

    uint32_t dw = static_cast<uint32_t>(w);
    uint32_t dh = static_cast<uint32_t>(h);
    const uint32_t longest = dw > dh ? dw : dh;
    if (longest > kMaxPicture) {
        dw = static_cast<uint32_t>(static_cast<uint64_t>(dw) * kMaxPicture / longest);
        dh = static_cast<uint32_t>(static_cast<uint64_t>(dh) * kMaxPicture / longest);
        if (dw < 1)
            dw = 1;
        if (dh < 1)
            dh = 1;
    }
    const uint32_t tw = pow2_at_least(dw);
    const uint32_t th = pow2_at_least(dh);
    out.words.assign(static_cast<size_t>(tw) * th, 0u);

    const uint32_t sw = static_cast<uint32_t>(w);
    const uint32_t sh = static_cast<uint32_t>(h);
    for (uint32_t dy = 0; dy < dh; dy++) {
        const uint32_t sy0 = static_cast<uint32_t>(static_cast<uint64_t>(dy) * sh / dh);
        uint32_t sy1 = static_cast<uint32_t>(static_cast<uint64_t>(dy + 1) * sh / dh);
        if (sy1 <= sy0)
            sy1 = sy0 + 1;
        if (sy1 > sh)
            sy1 = sh;
        for (uint32_t dx = 0; dx < dw; dx++) {
            const uint32_t sx0 = static_cast<uint32_t>(static_cast<uint64_t>(dx) * sw / dw);
            uint32_t sx1 = static_cast<uint32_t>(static_cast<uint64_t>(dx + 1) * sw / dw);
            if (sx1 <= sx0)
                sx1 = sx0 + 1;
            if (sx1 > sw)
                sx1 = sw;
            uint32_t r = 0;
            uint32_t g = 0;
            uint32_t b = 0;
            uint32_t a = 0;
            uint32_t n = 0;
            for (uint32_t sy = sy0; sy < sy1; sy++) {
                const stbi_uc *p = rgba + (static_cast<size_t>(sy) * sw + sx0) * 4;
                for (uint32_t sx = sx0; sx < sx1; sx++, p += 4) {
                    r += p[0];
                    g += p[1];
                    b += p[2];
                    a += p[3];
                    n++;
                }
            }
            if (n == 0)
                n = 1;
            out.words[static_cast<size_t>(dy) * tw + dx] = ((a / n) << 24) | ((r / n) << 16) | ((g / n) << 8) | (b / n);
        }
    }
    stbi_image_free(rgba);

    // Repeat the last column and row into the padding, so the GPU's smoothing at the edge shows no dark seam.
    for (uint32_t y = 0; y < dh; y++) {
        const uint32_t edge = out.words[static_cast<size_t>(y) * tw + dw - 1];
        for (uint32_t x = dw; x < tw; x++)
            out.words[static_cast<size_t>(y) * tw + x] = edge;
    }
    for (uint32_t y = dh; y < th; y++)
        memcpy(&out.words[static_cast<size_t>(y) * tw], &out.words[static_cast<size_t>(dh - 1) * tw],
               static_cast<size_t>(tw) * sizeof(uint32_t));

    out.src_w = w;
    out.src_h = h;
    out.pic_w = dw;
    out.pic_h = dh;
    out.tex_w = tw;
    out.tex_h = th;
    out.ok = true;
    return out;
}