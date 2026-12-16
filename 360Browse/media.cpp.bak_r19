int settings_volume_percent(); // from settings.cpp
// Video and audio playback: HTTP stream -> FFmpeg -> GPU texture (video) and XSDK audio frames (sound).
#include "media.h"

#include <atomic>
#include <cerrno>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include "http.h"
#include "xsdk/audio.h"
#include "xsdk/gpu.h"
#include "xsdk/log.h"
#include "xsdk/thread.h"

namespace {

constexpr int kRate = XSDK_AUDIO_RATE_HZ;
constexpr size_t kRingFloats = static_cast<size_t>(kRate) * 2 * 2;  // two seconds of stereo
constexpr size_t kPrimeFloats = static_cast<size_t>(kRate) * 2 / 4; // start sound once 0.25 s is buffered
constexpr size_t kMaxReady = 6;
constexpr size_t kHardReady = 30; // most pictures held while waiting for the first sound

enum { S_IDLE, S_OPENING, S_PLAYING, S_ERROR };

struct VFrame {
    std::vector<uint32_t> px;
    double pts = 0;
};

struct Player {
    std::string url;
    std::atomic<int> state{S_OPENING};
    std::string error;
    std::atomic<bool> stop{false};
    std::atomic<bool> paused{false};
    std::atomic<bool> eof{false};
    std::thread dec, aud;

    std::mutex m; // guards ready, pool, sizes, error
    std::deque<VFrame> ready;
    std::vector<std::vector<uint32_t>> pool;
    int out_w = 0, out_h = 0, tex_w = 0, tex_h = 0;

    std::atomic<bool> has_audio{false};
    std::mutex am; // guards the ring
    std::vector<float> ring;
    size_t rd = 0, wr = 0, fill = 0;
    std::atomic<long long> played{0}; // stereo samples really played
    std::atomic<bool> primed{false};
    double a0 = 0;

    bool wall_started = false;
    double wall_base = 0, v0 = 0, pause_t = 0;
    bool ended = false;

    std::unique_ptr<XsdkTexture> tex; // main thread only
    float u1 = 1, v1 = 1;
    int pic_w = 0, pic_h = 0;
    bool have_picture = false;
};

struct Dying {
    std::unique_ptr<XsdkTexture> t;
    int frames;
};

std::unique_ptr<Player> g_p;
std::vector<Dying> g_dying;

void set_error(Player *p, const std::string &e)
{
    {
        std::lock_guard<std::mutex> l(p->m);
        p->error = e;
    }
    p->state = S_ERROR;
    xsdk_log_write("media: %s", e.c_str());
}

struct Io {
    HttpStream *s = nullptr;
    std::atomic<bool> *stop = nullptr;
    std::string url;
    long long pos = 0;
    long long total = -1;
};

int io_read(void *opaque, uint8_t *buf, int n)
{
    Io *io = static_cast<Io *>(opaque);
    if (io->stop->load())
        return AVERROR_EXIT;
    const int r = http_stream_read(io->s, buf, n);
    if (r > 0) {
        io->pos += r;
        return r;
    }
    return r == 0 ? AVERROR_EOF : AVERROR(EIO);
}

int64_t io_seek(void *opaque, int64_t off, int whence)
{
    Io *io = static_cast<Io *>(opaque);
    if (whence & AVSEEK_SIZE)
        return io->total;
    whence &= ~AVSEEK_FORCE;
    long long target;
    if (whence == SEEK_SET)
        target = off;
    else if (whence == SEEK_CUR)
        target = io->pos + off;
    else if (whence == SEEK_END && io->total > 0)
        target = io->total + off;
    else
        return -1;
    if (target < 0)
        return -1;
    if (target == io->pos)
        return target;
    if (target > io->pos && target - io->pos <= 1024 * 1024) { // a short skip forward: just read past it
        uint8_t skip[4096];
        while (io->pos < target) {
            long long want = target - io->pos;
            if (want > static_cast<long long>(sizeof skip))
                want = static_cast<long long>(sizeof skip);
            if (io->stop->load())
                return -1;
            const int r = http_stream_read(io->s, skip, static_cast<int>(want));
            if (r <= 0)
                return -1;
            io->pos += r;
        }
        return target;
    }
    std::string err;
    HttpStream *ns = http_stream_open_at(io->url, target, err, nullptr, nullptr);
    if (!ns) {
        xsdk_log_write("media: seek to %lld failed: %s", target, err.c_str());
        return -1;
    }
    http_stream_close(io->s);
    io->s = ns;
    io->pos = target;
    return target;
}

// ------------------------------------------------------------ audio thread
static float vol_now() { return static_cast<float>(settings_volume_percent()) / 100.0f; }

void audio_run(Player *p)
{
    while (!p->stop) {
        float *f = nullptr;
        const NTSTATUS s = xsdk_audio_next_frame(50, &f);
        if (!NT_SUCCESS(s) || f == nullptr) {
            if (p->stop)
                break;
            xsdk_thread_sleep(2);
            continue;
        }
        memset(f, 0, sizeof(float) * XSDK_AUDIO_FRAME_FLOATS);
        if (!p->paused && p->primed) {
            std::lock_guard<std::mutex> l(p->am);
            size_t n = p->fill / 2;
            if (n > XSDK_AUDIO_FRAME_SAMPLES)
                n = XSDK_AUDIO_FRAME_SAMPLES;
            for (size_t i = 0; i < n; i++) {
                f[XSDK_AUDIO_FRONT_LEFT * XSDK_AUDIO_FRAME_SAMPLES + i] = p->ring[p->rd] * vol_now();
                f[XSDK_AUDIO_FRONT_RIGHT * XSDK_AUDIO_FRAME_SAMPLES + i] = p->ring[p->rd + 1] * vol_now();
                p->rd = (p->rd + 2) % kRingFloats;
            }
            p->fill -= n * 2;
            p->played += static_cast<long long>(n);
        }
        xsdk_audio_queue_frame();
    }
}

void ring_push(Player *p, const float *data, size_t floats)
{
    size_t done = 0;
    while (done < floats && !p->stop) {
        {
            std::lock_guard<std::mutex> l(p->am);
            while (done < floats && p->fill < kRingFloats) {
                p->ring[p->wr] = data[done++];
                p->wr = (p->wr + 1) % kRingFloats;
                p->fill++;
            }
            if (p->fill >= kPrimeFloats)
                p->primed = true;
        }
        if (done < floats)
            xsdk_thread_sleep(5);
    }
}

// ------------------------------------------------------------ decoder thread
static bool g_threads_failed = false;

AVCodecContext *open_decoder(AVStream *st, bool video)
{
    const AVCodec *c = avcodec_find_decoder(st->codecpar->codec_id);
    if (!c)
        return nullptr;
    AVCodecContext *x = avcodec_alloc_context3(c);
    avcodec_parameters_to_context(x, st->codecpar);
    x->thread_count = (video && !g_threads_failed) ? 3 : 1;
    if (video) {
        if (x->thread_count > 1)
            x->thread_type = FF_THREAD_SLICE | FF_THREAD_FRAME;
        // big pictures: drop the deblocking filter entirely (a little softer, much faster)
        x->skip_loop_filter = st->codecpar->width >= 1000 ? AVDISCARD_ALL : AVDISCARD_NONREF;
        x->flags2 |= AV_CODEC_FLAG2_FAST;
    }
    if (avcodec_open2(x, c, nullptr) < 0) {
        avcodec_free_context(&x);
        if (video && !g_threads_failed) {
            g_threads_failed = true;
            xsdk_log_write("media: decoder would not open with threads, retrying with one");
            return open_decoder(st, video);
        }
        return nullptr;
    }
    if (video)
        xsdk_log_write("media: video decoder threads %d (%dx%d)", x->thread_count, st->codecpar->width,
                       st->codecpar->height);
    return x;
}

int pow2(int v)
{
    int r = 32;
    while (r < v)
        r <<= 1;
    return r;
}

void decode_run(Player *p)
{
    av_log_set_level(AV_LOG_QUIET);
    std::string err;
    Io io;
    io.stop = &p->stop;
    io.s = http_stream_open_at(p->url, 0, err, &io.total, &io.url);
    if (!io.s) {
        set_error(p, err);
        return;
    }
    uint8_t *iobuf = static_cast<uint8_t *>(av_malloc(262144));
    AVIOContext *avio = avio_alloc_context(iobuf, 262144, 0, &io, io_read, nullptr, io_seek);
    AVFormatContext *fmt = avformat_alloc_context();
    fmt->pb = avio;
    fmt->probesize = 1024 * 1024;
    fmt->max_analyze_duration = 3 * AV_TIME_BASE;

    AVCodecContext *vctx = nullptr, *actx = nullptr;
    SwsContext *sws = nullptr;
    SwrContext *swr = nullptr;
    AVFrame *frame = av_frame_alloc();
    AVPacket *pkt = av_packet_alloc();
    int vidx = -1, aidx = -1;
    double last_pts = 0;
    bool got_a0 = false;
    bool audio_open = false;
    std::vector<float> abuf;

    auto cleanup = [&]() {
        if (audio_open) {
            xsdk_audio_close();
            if (p->aud.joinable())
                p->aud.join();
        }
        sws_freeContext(sws);
        swr_free(&swr);
        avcodec_free_context(&vctx);
        avcodec_free_context(&actx);
        if (fmt)
            avformat_close_input(&fmt);
        if (avio) {
            av_freep(&avio->buffer);
            avio_context_free(&avio);
        }
        av_frame_free(&frame);
        av_packet_free(&pkt);
        http_stream_close(io.s);
    };

    if (avformat_open_input(&fmt, "stream", nullptr, nullptr) < 0) {
        fmt = nullptr; // freed by the failed open
        set_error(p, "FFmpeg could not recognise this file (is it a streamable MP4/WebM?).");
        cleanup();
        return;
    }
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        set_error(p, "FFmpeg could not read the stream's details.");
        cleanup();
        return;
    }
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        const int t = fmt->streams[i]->codecpar->codec_type;
        if (t == AVMEDIA_TYPE_VIDEO && vidx < 0)
            vidx = static_cast<int>(i);
        if (t == AVMEDIA_TYPE_AUDIO && aidx < 0)
            aidx = static_cast<int>(i);
    }
    if (vidx >= 0)
        vctx = open_decoder(fmt->streams[vidx], true);
    if (aidx >= 0)
        actx = open_decoder(fmt->streams[aidx], false);
    if (!vctx && !actx) {
        set_error(p, "No supported video or audio codec in this file.");
        cleanup();
        return;
    }
    const double vtb = vctx ? av_q2d(fmt->streams[vidx]->time_base) : 0;
    const double atb = actx ? av_q2d(fmt->streams[aidx]->time_base) : 0;

    if (actx) {
        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
        if (swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_FLT, kRate, &actx->ch_layout, actx->sample_fmt,
                                actx->sample_rate, 0, nullptr) == 0 &&
            swr_init(swr) == 0 && NT_SUCCESS(xsdk_audio_open(0))) {
            audio_open = true;
            p->ring.assign(kRingFloats, 0.0f);
            p->has_audio = true;
            p->aud = std::thread(audio_run, p);
        } else {
            xsdk_log_write("media: audio unavailable, playing video only");
            avcodec_free_context(&actx);
            swr_free(&swr);
        }
    }
    p->state = S_PLAYING;
    xsdk_log_write("media: playing (video %s, audio %s)", vctx ? vctx->codec->name : "none",
                   actx ? actx->codec->name : "none");

    auto decode_audio = [&](AVPacket *pk) {
        if (!actx)
            return;
        if (avcodec_send_packet(actx, pk) < 0)
            return;
        while (avcodec_receive_frame(actx, frame) == 0) {
            const int max = swr_get_out_samples(swr, frame->nb_samples);
            if (max <= 0)
                continue;
            abuf.resize(static_cast<size_t>(max) * 2);
            uint8_t *o[1] = {reinterpret_cast<uint8_t *>(abuf.data())};
            const int n = swr_convert(swr, o, max, const_cast<const uint8_t **>(frame->extended_data),
                                      frame->nb_samples);
            if (!got_a0) {
                p->a0 = frame->pts == AV_NOPTS_VALUE ? 0.0 : frame->pts * atb;
                got_a0 = true;
            }
            if (n > 0)
                ring_push(p, abuf.data(), static_cast<size_t>(n) * 2);
        }
    };

    auto decode_video = [&](AVPacket *pk) {
        if (!vctx)
            return;
        if (avcodec_send_packet(vctx, pk) < 0)
            return;
        while (avcodec_receive_frame(vctx, frame) == 0) {
            if (p->stop)
                return;
            if (!sws) {
                int ow = frame->width > 640 ? 640 : frame->width;
                ow &= ~1;
                int oh = (frame->height * ow / frame->width) & ~1;
                sws = sws_getContext(frame->width, frame->height, static_cast<AVPixelFormat>(frame->format), ow,
                                     oh, AV_PIX_FMT_ARGB, SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
                if (!sws) {
                    set_error(p, "Could not set up picture conversion.");
                    p->stop = true;
                    return;
                }
                std::lock_guard<std::mutex> l(p->m);
                p->out_w = ow;
                p->out_h = oh;
                p->tex_w = pow2(ow);
                p->tex_h = pow2(oh);
            }
            double pts = frame->best_effort_timestamp == AV_NOPTS_VALUE ? last_pts + 0.04
                                                                       : frame->best_effort_timestamp * vtb;
            last_pts = pts;
            VFrame vf;
            {
                std::lock_guard<std::mutex> l(p->m);
                if (!p->pool.empty()) {
                    vf.px = std::move(p->pool.back());
                    p->pool.pop_back();
                }
            }
            const size_t words = static_cast<size_t>(p->tex_w) * p->tex_h;
            if (vf.px.size() != words)
                vf.px.assign(words, 0xFF000000u);
            uint8_t *dst[4] = {reinterpret_cast<uint8_t *>(vf.px.data()), nullptr, nullptr, nullptr};
            int dstride[4] = {p->tex_w * 4, 0, 0, 0};
            sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dst, dstride);
            vf.pts = pts;
            std::lock_guard<std::mutex> l(p->m);
            p->ready.push_back(std::move(vf));
        }
    };

    long npk_v = 0, npk_a = 0;
    bool stall_logged = false;
    while (!p->stop) {
        if (p->paused) {
            xsdk_thread_sleep(10);
            continue;
        }
        bool wait = false;
        size_t nready = 0, nfill = 0;
        {
            std::lock_guard<std::mutex> l(p->m);
            nready = p->ready.size();
        }
        if (p->has_audio) {
            std::lock_guard<std::mutex> l(p->am);
            nfill = p->fill;
        }
        // Keep reading while the sound buffer is still empty, or the picture and sound wait for each other.
        if (nready >= kHardReady)
            wait = true;
        else if (nready >= kMaxReady && (!p->has_audio || nfill >= kPrimeFloats))
            wait = true;
        if (!wait && p->has_audio && nfill > kRingFloats * 3 / 4)
            wait = true;
        if (wait && nready >= kHardReady && p->has_audio && !p->primed && !stall_logged) {
            stall_logged = true;
            xsdk_log_write("media: stalled, %ld video packets, %ld audio packets, sound buffer %ld",
                           npk_v, npk_a, static_cast<long>(nfill));
        }
        if (wait) {
            xsdk_thread_sleep(5);
            continue;
        }
        const int r = av_read_frame(fmt, pkt);
        if (r < 0) {
            if (!p->stop)
            {
                char eb[80];
                av_strerror(r, eb, sizeof eb);
                xsdk_log_write("media: read ended: %s (%d) after %ld video and %ld audio packets", eb, r,
                               npk_v, npk_a);
            }
            break;
        }
        if (pkt->stream_index == aidx) {
            npk_a++;
            decode_audio(pkt);
        } else if (pkt->stream_index == vidx) {
            npk_v++;
            decode_video(pkt);
        }
        av_packet_unref(pkt);
    }
    if (!p->stop) {
        decode_video(nullptr); // flush
        decode_audio(nullptr);
        p->primed = true; // a clip shorter than the buffer still plays
        p->eof = true;
        while (!p->stop)
            xsdk_thread_sleep(20); // stay alive so the sound can finish
    }
    cleanup();
}

} // namespace

// ------------------------------------------------------------ public functions (main thread)
void media_stop()
{
    if (!g_p)
        return;
    g_p->stop = true;
    if (g_p->dec.joinable())
        g_p->dec.join();
    if (g_p->tex)
        g_dying.push_back({std::move(g_p->tex), 4}); // freed a few frames later, once the GPU is done with it
    g_p.reset();
}

void media_play(const std::string &url)
{
    media_stop();
    g_p.reset(new Player());
    g_p->url = url;
    xsdk_log_write("media: play %s", url.c_str());
    g_p->dec = std::thread(decode_run, g_p.get());
}

void media_toggle_pause(double now)
{
    if (!g_p || g_p->state != S_PLAYING)
        return;
    if (!g_p->paused) {
        g_p->pause_t = now;
        g_p->paused = true;
    } else {
        if (g_p->wall_started)
            g_p->wall_base += now - g_p->pause_t;
        g_p->paused = false;
    }
}

void media_update(double now)
{
    for (size_t i = 0; i < g_dying.size();) {
        if (--g_dying[i].frames <= 0) {
            xsdk_texture_free(g_dying[i].t.get());
            g_dying.erase(g_dying.begin() + static_cast<long>(i));
        } else {
            i++;
        }
    }
    Player *p = g_p.get();
    if (!p || p->state != S_PLAYING)
        return;

    double clock;
    if (p->has_audio) {
        if (!p->primed)
            return;
        clock = p->a0 + static_cast<double>(p->played.load()) / kRate - 0.04;
    } else {
        if (!p->wall_started) {
            std::lock_guard<std::mutex> l(p->m);
            if (p->ready.empty())
                return;
            p->v0 = p->ready.front().pts;
            p->wall_base = now;
            p->wall_started = true;
        }
        const double t = p->paused ? p->pause_t : now;
        clock = p->v0 + (t - p->wall_base);
    }

    VFrame cur;
    bool got = false;
    int tw = 0, th = 0, ow = 0, oh = 0;
    {
        std::lock_guard<std::mutex> l(p->m);
        while (!p->ready.empty() && p->ready.front().pts <= clock) {
            if (got)
                p->pool.push_back(std::move(cur.px));
            cur = std::move(p->ready.front());
            p->ready.pop_front();
            got = true;
        }
        tw = p->tex_w;
        th = p->tex_h;
        ow = p->out_w;
        oh = p->out_h;
        if (!got && p->eof && p->ready.empty()) {
            bool drained = true;
            if (p->has_audio) {
                std::lock_guard<std::mutex> al(p->am);
                drained = p->fill == 0;
            }
            p->ended = drained;
        }
    }
    if (!got)
        return;
    if (!p->tex) {
        std::unique_ptr<XsdkTexture> t(new XsdkTexture());
        const NTSTATUS s = xsdk_texture_create(t.get(), XSDK_FORMAT_A8R8G8B8, static_cast<uint32_t>(tw),
                                               static_cast<uint32_t>(th), 1, true);
        if (!NT_SUCCESS(s)) {
            set_error(p, "Could not create the video texture.");
            return;
        }
        p->tex = std::move(t);
        p->u1 = static_cast<float>(ow) / static_cast<float>(tw);
        p->v1 = static_cast<float>(oh) / static_cast<float>(th);
        p->pic_w = ow;
        p->pic_h = oh;
    }
    xsdk_texture_upload(p->tex.get(), 0, cur.px.data(), static_cast<uint32_t>(tw) * 4);
    xsdk_gpu_invalidate(p->tex->address, p->tex->size_bytes);
    p->have_picture = true;
    std::lock_guard<std::mutex> l(p->m);
    p->pool.push_back(std::move(cur.px));
}

bool media_view(MediaView &out)
{
    if (!g_p || !g_p->tex || !g_p->have_picture)
        return false;
    out.tex = g_p->tex.get();
    out.u1 = g_p->u1;
    out.v1 = g_p->v1;
    out.w = g_p->pic_w;
    out.h = g_p->pic_h;
    return true;
}

bool media_active() { return g_p != nullptr; }

std::string media_status()
{
    if (!g_p)
        return "";
    switch (g_p->state.load()) {
    case S_OPENING:
        return "Opening video...";
    case S_ERROR: {
        std::lock_guard<std::mutex> l(g_p->m);
        return "Video error: " + g_p->error;
    }
    default:
        if (g_p->ended)
            return "Ended";
        return g_p->paused ? "Paused" : (g_p->has_audio && !g_p->primed ? "Buffering..." : "Playing");
    }
}
