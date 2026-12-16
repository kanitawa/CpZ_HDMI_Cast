#define _POSIX_C_SOURCE 200809L

#include <SDL.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_FB_PRIMARY "/dev/fb_lcd"
#define DEFAULT_FB_FALLBACK "/dev/fb0"
#define DEFAULT_FPS 30
#define MIN_FPS 1
#define MAX_FPS 60

static volatile sig_atomic_t g_stop = 0;

static void handle_signal(int signo) {
    (void)signo;
    g_stop = 1;
}

static void print_usage(const char *prog) {
    fprintf(stderr, "Usage: %s [-d fb_device] [-f fps] [-h]\n", prog);
}

static const char *resolve_fb_device(const char *arg_dev) {
    if (arg_dev != NULL && arg_dev[0] != '\0') {
        return arg_dev;
    }
    if (access(DEFAULT_FB_PRIMARY, R_OK) == 0) {
        return DEFAULT_FB_PRIMARY;
    }
    return DEFAULT_FB_FALLBACK;
}

static SDL_Rect compute_letterbox_rect(int out_w, int out_h, int src_w, int src_h) {
    SDL_Rect dst = {0, 0, out_w, out_h};
    if (out_w <= 0 || out_h <= 0 || src_w <= 0 || src_h <= 0) {
        return dst;
    }

    int64_t lhs = (int64_t)out_w * (int64_t)src_h;
    int64_t rhs = (int64_t)out_h * (int64_t)src_w;

    if (lhs >= rhs) {
        /* Output is wider than source: pillarbox */
        dst.h = out_h;
        dst.w = (int)(((int64_t)out_h * (int64_t)src_w) / (int64_t)src_h);
        if (dst.w < 1) {
            dst.w = 1;
        }
        dst.x = (out_w - dst.w) / 2;
        dst.y = 0;
    } else {
        /* Output is taller than source: letterbox */
        dst.w = out_w;
        dst.h = (int)(((int64_t)out_w * (int64_t)src_h) / (int64_t)src_w);
        if (dst.h < 1) {
            dst.h = 1;
        }
        dst.x = 0;
        dst.y = (out_h - dst.h) / 2;
    }
    return dst;
}

static void copy_fb_frame(uint8_t *dst, const uint8_t *src_base,
                          uint32_t xres, uint32_t yres,
                          uint32_t line_length, uint32_t yoffset) {
    size_t row_bytes = (size_t)xres * 2u;
    const uint8_t *src = src_base + (size_t)yoffset * (size_t)line_length;

    if (line_length == row_bytes) {
        memcpy(dst, src, row_bytes * (size_t)yres);
        return;
    }

    for (uint32_t y = 0; y < yres; ++y) {
        memcpy(dst + (size_t)y * row_bytes, src + (size_t)y * (size_t)line_length, row_bytes);
    }
}

static int64_t diff_ns(const struct timespec *start, const struct timespec *end) {
    return ((int64_t)end->tv_sec - (int64_t)start->tv_sec) * 1000000000LL +
           ((int64_t)end->tv_nsec - (int64_t)start->tv_nsec);
}

int main(int argc, char **argv) {
    const char *fb_arg = NULL;
    int fps = DEFAULT_FPS;
    int opt;

    while ((opt = getopt(argc, argv, "d:f:h")) != -1) {
        switch (opt) {
            case 'd':
                fb_arg = optarg;
                break;
            case 'f': {
                char *endp = NULL;
                long val = strtol(optarg, &endp, 10);
                if (endp == optarg || *endp != '\0' || val < MIN_FPS || val > MAX_FPS) {
                    fprintf(stderr, "cpz-hdmi-cast: invalid fps '%s' (expected %d..%d)\n",
                            optarg, MIN_FPS, MAX_FPS);
                    return 2;
                }
                fps = (int)val;
                break;
            }
            case 'h':
                print_usage(argv[0]);
                return 0;
            default:
                print_usage(argv[0]);
                return 2;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGTERM, &sa, NULL) != 0 || sigaction(SIGINT, &sa, NULL) != 0) {
        perror("cpz-hdmi-cast: sigaction");
        return 1;
    }

    const char *fb_path = resolve_fb_device(fb_arg);
    int fb_fd = open(fb_path, O_RDONLY);
    if (fb_fd < 0) {
        fprintf(stderr, "cpz-hdmi-cast: failed to open %s: %s\n", fb_path, strerror(errno));
        return 1;
    }

    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &vinfo) != 0) {
        fprintf(stderr, "cpz-hdmi-cast: FBIOGET_VSCREENINFO failed on %s: %s\n",
                fb_path, strerror(errno));
        close(fb_fd);
        return 1;
    }
    if (ioctl(fb_fd, FBIOGET_FSCREENINFO, &finfo) != 0) {
        fprintf(stderr, "cpz-hdmi-cast: FBIOGET_FSCREENINFO failed on %s: %s\n",
                fb_path, strerror(errno));
        close(fb_fd);
        return 1;
    }

    if (vinfo.xres == 0 || vinfo.yres == 0) {
        fprintf(stderr, "cpz-hdmi-cast: invalid framebuffer dimensions %ux%u\n",
                vinfo.xres, vinfo.yres);
        close(fb_fd);
        return 1;
    }

    if (vinfo.bits_per_pixel != 16 ||
        vinfo.red.offset != 11 || vinfo.red.length != 5 ||
        vinfo.green.offset != 5 || vinfo.green.length != 6 ||
        vinfo.blue.offset != 0 || vinfo.blue.length != 5) {
        fprintf(stderr,
                "cpz-hdmi-cast: unsupported framebuffer format: %ubpp R(%u/%u) G(%u/%u) B(%u/%u); expected 16bpp RGB565\n",
                vinfo.bits_per_pixel,
                vinfo.red.length, vinfo.red.offset,
                vinfo.green.length, vinfo.green.offset,
                vinfo.blue.length, vinfo.blue.offset);
        close(fb_fd);
        return 1;
    }

    size_t row_bytes = (size_t)vinfo.xres * 2u;
    if (finfo.line_length < row_bytes) {
        fprintf(stderr, "cpz-hdmi-cast: invalid line_length %u < %zu\n",
                finfo.line_length, row_bytes);
        close(fb_fd);
        return 1;
    }

    size_t required_bytes = (size_t)finfo.line_length * ((size_t)vinfo.yoffset + (size_t)vinfo.yres);
    size_t map_len = (size_t)finfo.smem_len;
    if (map_len < required_bytes) {
        fprintf(stderr, "cpz-hdmi-cast: smem_len %zu < required %zu\n",
                map_len, required_bytes);
        close(fb_fd);
        return 1;
    }

    void *fb_map = mmap(NULL, map_len, PROT_READ, MAP_SHARED, fb_fd, 0);
    if (fb_map == MAP_FAILED) {
        fprintf(stderr, "cpz-hdmi-cast: mmap failed on %s: %s\n", fb_path, strerror(errno));
        close(fb_fd);
        return 1;
    }

    fprintf(stderr,
            "cpz-hdmi-cast: opened %s (%ux%u, 16bpp RGB565, line_length=%u, yoffset=%u, smem_len=%zu)\n",
            fb_path, vinfo.xres, vinfo.yres, finfo.line_length, vinfo.yoffset, map_len);

    if (setenv("SDL_VIDEODRIVER", "wayland", 1) != 0) {
        perror("cpz-hdmi-cast: setenv SDL_VIDEODRIVER");
        munmap(fb_map, map_len);
        close(fb_fd);
        return 1;
    }

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "cpz-hdmi-cast: SDL_Init failed: %s\n", SDL_GetError());
        munmap(fb_map, map_len);
        close(fb_fd);
        return 1;
    }

    int num_displays = SDL_GetNumVideoDisplays();
    if (num_displays <= 0) {
        fprintf(stderr, "cpz-hdmi-cast: no active video display detected (count=%d)\n", num_displays);
        SDL_Quit();
        munmap(fb_map, map_len);
        close(fb_fd);
        return 0;
    }

    SDL_Window *window = SDL_CreateWindow(
        "HDMI Cast",
        SDL_WINDOWPOS_UNDEFINED,
        SDL_WINDOWPOS_UNDEFINED,
        0,
        0,
        SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_ALLOW_HIGHDPI
    );
    if (window == NULL) {
        fprintf(stderr, "cpz-hdmi-cast: SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        munmap(fb_map, map_len);
        close(fb_fd);
        return 1;
    }

    SDL_ShowCursor(SDL_DISABLE);

    /* Prefer opengles2 without vsync (labwc handles compositor sync; lower CPU & faster init) */
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengles2");
    SDL_Renderer *renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    if (renderer == NULL) {
        fprintf(stderr, "cpz-hdmi-cast: opengles2 renderer unavailable (%s); falling back to default accelerated renderer\n",
                SDL_GetError());
        SDL_SetHint(SDL_HINT_RENDER_DRIVER, "");
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    }
    if (renderer == NULL) {
        fprintf(stderr, "cpz-hdmi-cast: SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        munmap(fb_map, map_len);
        close(fb_fd);
        return 1;
    }

    SDL_RendererInfo rinfo;
    if (SDL_GetRendererInfo(renderer, &rinfo) == 0) {
        int out_w = 0, out_h = 0;
        SDL_GetRendererOutputSize(renderer, &out_w, &out_h);
        fprintf(stderr,
                "cpz-hdmi-cast: SDL initialized (driver=%s, renderer=%s, output=%dx%d, fps_cap=%d)\n",
                SDL_GetCurrentVideoDriver(), rinfo.name, out_w, out_h, fps);
    }

    SDL_Texture *texture = SDL_CreateTexture(
        renderer,
        SDL_PIXELFORMAT_RGB565,
        SDL_TEXTUREACCESS_STREAMING,
        (int)vinfo.xres,
        (int)vinfo.yres
    );
    if (texture == NULL) {
        fprintf(stderr, "cpz-hdmi-cast: SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        munmap(fb_map, map_len);
        close(fb_fd);
        return 1;
    }

    size_t frame_bytes = row_bytes * (size_t)vinfo.yres;
    uint8_t *curr_buf = (uint8_t *)malloc(frame_bytes);
    uint8_t *prev_buf = (uint8_t *)malloc(frame_bytes);
    if (curr_buf == NULL || prev_buf == NULL) {
        fprintf(stderr, "cpz-hdmi-cast: out of memory allocating frame buffers\n");
        free(curr_buf);
        free(prev_buf);
        SDL_DestroyTexture(texture);
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        munmap(fb_map, map_len);
        close(fb_fd);
        return 1;
    }

    bool first_frame = true;
    bool need_redraw = true;
    bool display_disconnected = false;
    int last_out_w = 0;
    int last_out_h = 0;
    const int64_t frame_interval_ns = 1000000000LL / (int64_t)fps;

    while (!g_stop) {
        struct timespec t_start;
        clock_gettime(CLOCK_MONOTONIC, &t_start);

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
                case SDL_QUIT:
                    g_stop = 1;
                    break;
                case SDL_WINDOWEVENT:
                    if (ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                        g_stop = 1;
                    } else if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                               ev.window.event == SDL_WINDOWEVENT_RESIZED ||
                               ev.window.event == SDL_WINDOWEVENT_EXPOSED) {
                        need_redraw = true;
                    }
                    break;
                case SDL_DISPLAYEVENT:
                    if (ev.display.event == SDL_DISPLAYEVENT_DISCONNECTED) {
                        if (SDL_GetNumVideoDisplays() <= 0) {
                            fprintf(stderr, "cpz-hdmi-cast: display disconnected; exiting\n");
                            display_disconnected = true;
                            g_stop = 1;
                        } else {
                            need_redraw = true;
                        }
                    } else {
                        need_redraw = true;
                    }
                    break;
                case SDL_KEYDOWN:
                case SDL_KEYUP:
                    /* Intentionally ignored to prevent accidental exit during device operation */
                    break;
                default:
                    break;
            }
        }

        if (g_stop) {
            break;
        }

        copy_fb_frame(curr_buf, (const uint8_t *)fb_map,
                      vinfo.xres, vinfo.yres, finfo.line_length, vinfo.yoffset);

        if (first_frame || memcmp(curr_buf, prev_buf, frame_bytes) != 0) {
            memcpy(prev_buf, curr_buf, frame_bytes);
            if (SDL_UpdateTexture(texture, NULL, curr_buf, (int)row_bytes) != 0) {
                fprintf(stderr, "cpz-hdmi-cast: SDL_UpdateTexture failed: %s\n", SDL_GetError());
                break;
            }
            first_frame = false;
            need_redraw = true;
        }

        int out_w = 0, out_h = 0;
        if (SDL_GetRendererOutputSize(renderer, &out_w, &out_h) == 0 && out_w > 0 && out_h > 0) {
            if (out_w != last_out_w || out_h != last_out_h) {
                last_out_w = out_w;
                last_out_h = out_h;
                need_redraw = true;
                fprintf(stderr, "cpz-hdmi-cast: renderer output size changed to %dx%d\n",
                        out_w, out_h);
            }

            if (need_redraw) {
                SDL_Rect dst = compute_letterbox_rect(out_w, out_h, (int)vinfo.xres, (int)vinfo.yres);
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
                SDL_RenderClear(renderer);
                if (SDL_RenderCopy(renderer, texture, NULL, &dst) != 0) {
                    fprintf(stderr, "cpz-hdmi-cast: SDL_RenderCopy failed: %s\n", SDL_GetError());
                    break;
                }
                SDL_RenderPresent(renderer);
                need_redraw = false;
            }
        }

        struct timespec t_end;
        clock_gettime(CLOCK_MONOTONIC, &t_end);
        int64_t elapsed_ns = diff_ns(&t_start, &t_end);
        if (elapsed_ns < frame_interval_ns) {
            int64_t remain_ns = frame_interval_ns - elapsed_ns;
            struct timespec ts;
            ts.tv_sec = (time_t)(remain_ns / 1000000000LL);
            ts.tv_nsec = (long)(remain_ns % 1000000000LL);
            nanosleep(&ts, NULL);
        }
    }

    fprintf(stderr, "cpz-hdmi-cast: shutting down cleanly\n");
    fflush(stderr);
    free(curr_buf);
    free(prev_buf);
    munmap(fb_map, map_len);
    close(fb_fd);
    if (display_disconnected) {
        /* Avoid SDL2/Mesa EGL teardown SIGSEGV after wl_output removal */
        _exit(0);
    }
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
