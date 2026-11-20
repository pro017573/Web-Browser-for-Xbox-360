// Picture decoding: JPEG, PNG, GIF (first frame) and BMP through stb_image, shrunk to at most 1024 pixels on the long
// side and padded to a power-of-two texture of 0xAARRGGBB words, ready to upload as XSDK_FORMAT_A8R8G8B8.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct DecodedImage {
    bool ok = false;
    std::string error;
    int src_w = 0;               // the picture's own size, which is what the page layout is told
    int src_h = 0;
    uint32_t pic_w = 0;          // the size actually kept (after any shrinking)
    uint32_t pic_h = 0;
    uint32_t tex_w = 0;          // the texture's size: powers of two, at least 32
    uint32_t tex_h = 0;
    std::vector<uint32_t> words; // tex_w * tex_h pixels, 0xAARRGGBB, the picture at the top left, edges repeated
};

DecodedImage decode_image(const std::string &bytes);