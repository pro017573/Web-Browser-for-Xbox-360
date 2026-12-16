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

#define NANOSVG_IMPLEMENTATION
#include "nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvgrast.h"

int settings_max_picture(); // from settings.cpp
#define kMaxPicture static_cast<uint32_t>(settings_max_picture())
namespace {

constexpr uint64_t kMaxSourcePixels = 9000000;
constexpr size_t kMaxBytes = 10u * 1024u * 1024u;

uint32_t pow2_at_least(uint32_t value)
{
    uint32_t p = 32;
    while (p < value)
        p <<= 1;
    return p;
}

bool looks_like_svg(const std::string &b)
{
    const size_t n = b.size() < 1024 ? b.size() : 1024;
    return b.substr(0, n).find("<svg") != std::string::npos;
}

// Draws an SVG into RGBA bytes (malloc'ed, freed with stbi_image_free). Returns nullptr on failure.
stbi_uc *rasterize_svg(const std::string &b, int *w, int *h)
{
    std::string copy = b; // nsvgParse edits the text it is given
    NSVGimage *img = nsvgParse(&copy[0], "px", 96.0f);
    if (img == nullptr)
        return nullptr;
    const float iw = img->width;
    const float ih = img->height;
    if (iw < 1.0f || ih < 1.0f || iw > 16384.0f || ih > 16384.0f) {
        nsvgDelete(img);
        return nullptr;
    }
    const float longest = iw > ih ? iw : ih;
    const float target = longest < 128.0f ? 128.0f : (longest > 512.0f ? 512.0f : longest);
    const float scale = target / longest;
    int rw = static_cast<int>(iw * scale + 0.5f);
    int rh = static_cast<int>(ih * scale + 0.5f);
    if (rw < 1)
        rw = 1;
    if (rh < 1)
        rh = 1;
    stbi_uc *px = static_cast<stbi_uc *>(calloc(static_cast<size_t>(rw) * rh, 4));
    NSVGrasterizer *rast = nsvgCreateRasterizer();
    if (px == nullptr || rast == nullptr) {
        free(px);
        if (rast)
            nsvgDeleteRasterizer(rast);
        nsvgDelete(img);
        return nullptr;
    }
    nsvgRasterize(rast, img, 0.0f, 0.0f, scale, px, rw, rh, rw * 4);
    nsvgDeleteRasterizer(rast);
    nsvgDelete(img);
    *w = rw;
    *h = rh;
    return px;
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
    stbi_uc *svg_pixels = nullptr;
    if (looks_like_svg(bytes)) {
        svg_pixels = rasterize_svg(bytes, &w, &h);
        if (svg_pixels == nullptr) {
            out.error = "could not draw this SVG picture";
            return out;
        }
    } else if (!stbi_info_from_memory(data, length, &w, &h, &comp)) {
        out.error = "not a JPEG, PNG, GIF, BMP or SVG picture";
        return out;
    }
    if (w <= 0 || h <= 0 || static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > kMaxSourcePixels) {
        out.error = "the picture is too large";
        return out;
    }
    stbi_uc *rgba = svg_pixels ? svg_pixels : stbi_load_from_memory(data, length, &w, &h, &comp, 4);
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