#pragma once
#include <string>
#include "xsdk/texture.h"

struct MediaView {
    XsdkTexture *tex = nullptr;
    float u1 = 1.0f, v1 = 1.0f;
    int w = 0, h = 0;
};

void media_play(const std::string &url);
void media_stop();
void media_toggle_pause(double now);
void media_update(double now);
bool media_view(MediaView &out);
bool media_active();
std::string media_status();
