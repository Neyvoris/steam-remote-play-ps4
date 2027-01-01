/* SPDX-License-Identifier: GPL-3.0-only */
#include "screen.h"
#include "startup.h"
#include <stddef.h>
#include <time.h>
#include <stdio.h>
#include <string.h>
#include "font8x8.h"
#include "tv_font.h"
#include <orbis/VideoOut.h>
#include <orbis/GnmDriver.h>
#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

static int handle = -1;
static void *memory;
static off_t offset;
static int reserved;
static unsigned draw_buffer_index;
static int64_t flip = 1;
enum { DISPLAY_BUFFERS = 3 };
static int64_t buffer_flips[DISPLAY_BUFFERS];
static int64_t displayed_flip, submitted_flip;
static uint32_t *buffers[DISPLAY_BUFFERS];
static int output_width = SCREEN_WIDTH, output_height = SCREEN_HEIGHT;
static const size_t alignment = 0x200000;
static size_t buffer_size;
static const char area_path[] = "/data/steam-remote-ps4/screen-area.txt";
static const char area_temp[] = "/data/steam-remote-ps4/screen-area.tmp";

enum { SCREEN_LIMIT_X = SCREEN_WIDTH / 4, SCREEN_LIMIT_Y = SCREEN_HEIGHT / 4 };

static int clamp(int value, int min, int max)
{
    return value < min ? min : value > max ? max : value;
}

ScreenArea screen_area_default(void)
{
    return (ScreenArea){.right = SCREEN_WIDTH, .bottom = SCREEN_HEIGHT};
}

ScreenArea screen_area_load(void)
{
    FILE *file = fopen(area_path, "r");
    if (!file) return screen_area_default();
    ScreenArea saved;
    unsigned version, fill;
    int fields = fscanf(file, "%1u %5d %5d %5d %5d %1u", &version, &saved.left, &saved.top,
                        &saved.right, &saved.bottom, &fill);
    fclose(file);
    if (fields != 6 || (version < 1 || version > 4) || fill > 1 ||
        saved.left < -SCREEN_LIMIT_X || saved.top < -SCREEN_LIMIT_Y ||
        saved.right > SCREEN_WIDTH + SCREEN_LIMIT_X || saved.bottom > SCREEN_HEIGHT + SCREEN_LIMIT_Y ||
        saved.left > SCREEN_LIMIT_X || saved.top > SCREEN_LIMIT_Y ||
        saved.right < SCREEN_WIDTH - SCREEN_LIMIT_X || saved.bottom < SCREEN_HEIGHT - SCREEN_LIMIT_Y)
        return screen_area_default();
    /* Start older configurations in Fit to avoid cropping on upgrade. */
    screen_area_set_fill(&saved, version == 4 && fill != 0);
    return saved;
}

bool screen_area_save(ScreenArea area)
{
    FILE *file = fopen(area_temp, "w");
    if (!file) return false;
    bool ok = fprintf(file, "4 %d %d %d %d %u\n", area.left, area.top, area.right, area.bottom,
                      (unsigned)area.fill) > 0;
    if (fclose(file) != 0) ok = false;
    if (ok && rename(area_temp, area_path) == 0) return true;
    remove(area_temp);
    return false;
}

void screen_area_set_fill(ScreenArea *area, bool fill)
{
    area->fill = fill;
    if (fill) return;
    if (area->left < 0) area->left = 0;
    if (area->top < 0) area->top = 0;
    if (area->right > SCREEN_WIDTH) area->right = SCREEN_WIDTH;
    if (area->bottom > SCREEN_HEIGHT) area->bottom = SCREEN_HEIGHT;
}

void screen_area_move(ScreenArea *area, bool bottom_right, int dx, int dy)
{
    const int overscan_x = area->fill ? SCREEN_LIMIT_X : 0;
    const int overscan_y = area->fill ? SCREEN_LIMIT_Y : 0;
    if (bottom_right) {
        area->right = clamp(area->right + dx, SCREEN_WIDTH - SCREEN_LIMIT_X, SCREEN_WIDTH + overscan_x);
        area->bottom = clamp(area->bottom + dy, SCREEN_HEIGHT - SCREEN_LIMIT_Y, SCREEN_HEIGHT + overscan_y);
    } else {
        area->left = clamp(area->left + dx, -overscan_x, SCREEN_LIMIT_X);
        area->top = clamp(area->top + dy, -overscan_y, SCREEN_LIMIT_Y);
    }
}

ScreenArea screen_output_area(ScreenArea area, int width, int height)
{
    if (!area.fill) screen_area_set_fill(&area, false);
    area.left = area.left * width / SCREEN_WIDTH;
    area.right = area.right * width / SCREEN_WIDTH;
    area.top = area.top * height / SCREEN_HEIGHT;
    area.bottom = area.bottom * height / SCREEN_HEIGHT;
    return area;
}

static int register_buffers(int width, int height)
{
    const size_t pixels = (size_t)width * height * sizeof(uint32_t);
    buffer_size = (pixels + alignment - 1) & ~(alignment - 1);
    startup_log_step("allocate display buffers");
    int rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), DISPLAY_BUFFERS * buffer_size,
                                          alignment, 3, &offset);
    if (rc < 0) return rc;
    reserved = 1;
    startup_log_step("map display buffers");
    rc = sceKernelMapDirectMemory(&memory, DISPLAY_BUFFERS * buffer_size, 0x33, 0, offset, alignment);
    if (rc < 0) return rc;
    for (unsigned i = 0; i < DISPLAY_BUFFERS; ++i)
        buffers[i] = (uint32_t *)((char *)memory + i * buffer_size);
    OrbisVideoOutBufferAttribute format = {0};
    sceVideoOutSetBufferAttribute(&format, ORBIS_VIDEO_OUT_PIXEL_FORMAT_A8B8G8R8_SRGB,
        ORBIS_VIDEO_OUT_TILING_MODE_LINEAR, ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9,
        width, height, width);
    startup_log_step("register display buffers");
    rc = sceVideoOutRegisterBuffers(handle, 0, (void *const *)buffers, DISPLAY_BUFFERS, &format);
    if (rc >= 0) {
        output_width = width;
        output_height = height;
        startup_log_result("Display buffer width", width);
        startup_log_result("Display buffer height", height);
    }
    return rc;
}

ScreenArea screen_video_area(ScreenArea area, int aspect_width, int aspect_height)
{
    const int available_width = area.right - area.left, available_height = area.bottom - area.top;
    const bool source_wider = (int64_t)aspect_width * available_height > (int64_t)aspect_height * available_width;
    if (source_wider == area.fill) {
        int scaled_width = (int)((int64_t)available_height * aspect_width / aspect_height);
        if (scaled_width < 1) scaled_width = 1;
        area.left += (available_width - scaled_width) / 2;
        area.right = area.left + scaled_width;
    } else {
        int scaled_height = (int)((int64_t)available_width * aspect_height / aspect_width);
        if (scaled_height < 1) scaled_height = 1;
        area.top += (available_height - scaled_height) / 2;
        area.bottom = area.top + scaled_height;
    }
    return area;
}

static int open_display(int height)
{
    startup_log_step("sceVideoOutOpen");
    handle = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, NULL);
    if (handle < 0) return handle;
    OrbisVideoOutResolutionStatus resolution = {0};
    if (height == VIDEO_HEIGHT &&
        (sceVideoOutGetResolutionStatus(handle, &resolution) < 0 || !resolution.height ||
         resolution.height >= VIDEO_HEIGHT)) {
        int rc = register_buffers(VIDEO_WIDTH, VIDEO_HEIGHT);
        if (rc >= 0) return 0;
        startup_log_result("1080p VideoOut unavailable", rc);
        screen_shutdown();
        if (handle >= 0) return rc;
        handle = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, NULL);
        if (handle < 0) return handle;
    }
    int rc = register_buffers(SCREEN_WIDTH, SCREEN_HEIGHT);
    if (rc < 0) screen_shutdown();
    return rc < 0 ? rc : 0;
}

int screen_init(void)
{
    startup_log_result("load VideoOut module",
                       (int)sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_VIDEO_OUT));
    return open_display(VIDEO_HEIGHT);
}

int screen_set_stream_height(int height)
{
    if (height == output_height) return 0;
    int previous_height = output_height;
    screen_shutdown();
    if (handle >= 0) {
        startup_log_step("VideoOut kept the previous buffers");
        return 0;
    }
    int result = open_display(height);
    if (result < 0 && handle < 0) {
        startup_log_result("VideoOut mode change failed", result);
        result = open_display(previous_height);
    }
    return result;
}

void screen_shutdown(void)
{
    if (handle >= 0 && sceVideoOutClose(handle) < 0) return;
    handle = -1;
    if (memory) sceKernelMunmap(memory, DISPLAY_BUFFERS * buffer_size);
    if (reserved) sceKernelReleaseDirectMemory(offset, DISPLAY_BUFFERS * buffer_size);
    memory = NULL;
    reserved = 0;
    draw_buffer_index = 0;
    displayed_flip = submitted_flip = 0;
    for (unsigned i = 0; i < DISPLAY_BUFFERS; ++i) buffer_flips[i] = 0;
}

void screen_output_size(int *width, int *height)
{
    *width = output_width;
    *height = output_height;
}

// Presentation thread only. Count observed video flips, excluding UI redraws.
static uint64_t gate_start, last_seen;
static int64_t video_serial;
static unsigned gate_peak, gap_peak, shown, history[100], pos;

void screen_timing_reset(void)
{
    gate_start = last_seen = video_serial = 0;
    gate_peak = gap_peak = shown = pos = 0;
    memset(history, 0, sizeof(history));
}

unsigned screen_gate_peak(void)
{
    unsigned v = gate_peak;
    gate_peak = 0;
    return v;
}

unsigned screen_gap_peak(void)
{
    unsigned v = gap_peak;
    gap_peak = 0;
    return v;
}

unsigned screen_shown(void) { return shown; }

static void update_displayed_flip(void)
{
    OrbisVideoOutFlipStatus status = {0};
    if (sceVideoOutGetFlipStatus(handle, &status) >= 0 &&
        status.flipArg > displayed_flip && status.flipArg < flip)
        displayed_flip = status.flipArg;
    if (video_serial && displayed_flip >= video_serial) {
        if (displayed_flip == video_serial) {
            uint64_t now = sceKernelGetProcessTime();
            if (last_seen) {
                unsigned gap = (unsigned)(now - last_seen);
                if (gap > gap_peak) gap_peak = gap;
                history[pos++ % 100] = gap;
            }
            last_seen = now;
            ++shown;
        }
        video_serial = 0;
    }
}

static uint32_t *free_buffer(void)
{
    for (unsigned i = 0; i < DISPLAY_BUFFERS; ++i) {
        /* Reuse only buffers that are neither scanned out nor queued. */
        if (buffer_flips[i] == 0 || buffer_flips[i] < displayed_flip) {
            draw_buffer_index = i;
            return buffers[i];
        }
    }
    return NULL;
}

uint32_t *screen_pixels(void)
{
    if (handle < 0) return NULL;
    update_displayed_flip();
    return free_buffer();
}

uint32_t *screen_next_frame(void)
{
    if (handle < 0) return NULL;
    update_displayed_flip();
    if (submitted_flip > displayed_flip) {
        if (!gate_start) gate_start = sceKernelGetProcessTime();
        return NULL;
    }
    if (gate_start) {
        unsigned elapsed = (unsigned)(sceKernelGetProcessTime() - gate_start);
        if (elapsed > gate_peak) gate_peak = elapsed;
        gate_start = 0;
    }
    return free_buffer();
}

int screen_present(void)
{
    if (handle < 0) return -1;
    int rc = sceVideoOutSubmitFlip(handle, (int)draw_buffer_index, ORBIS_VIDEO_OUT_FLIP_VSYNC, flip);
    if (rc < 0) return rc;
    submitted_flip = flip;
    buffer_flips[draw_buffer_index] = flip++;
    (void)sceGnmSubmitDone();
    return 0;
}

int screen_present_video(bool fresh)
{
    int result = screen_present();
    if (result >= 0 && fresh) video_serial = submitted_flip;
    return result;
}

static void rect(uint32_t *fb, int x, int y, int w, int h, uint32_t color)
{
    const int right = clamp(x + w, 0, SCREEN_WIDTH) * output_width / SCREEN_WIDTH;
    const int bottom = clamp(y + h, 0, SCREEN_HEIGHT) * output_height / SCREEN_HEIGHT;
    const int left = clamp(x, 0, SCREEN_WIDTH) * output_width / SCREEN_WIDTH;
    const int top = clamp(y, 0, SCREEN_HEIGHT) * output_height / SCREEN_HEIGHT;
    for (int row = top; row < bottom; row++) {
        uint32_t *line = fb + row * output_width;
        for (int col = left; col < right; col++) line[col] = color;
    }
}

static void text(uint32_t *fb, int x, int y, int scale, uint32_t color, const char *label)
{
    for (const unsigned char *ch = (const unsigned char *)label;
         *ch && x + 8 * scale < SCREEN_WIDTH - 66; ch++, x += 8 * scale) {
        unsigned glyph = *ch >= 32 && *ch < 127 ? *ch : '?';
        for (int row = 0; row < 8; row++) {
            for (int col = 0; col < 8; col++) {
                if (font8x8_basic[glyph][row] & (1u << col))
                    rect(fb, x + col * scale, y + row * scale, scale, scale, color);
            }
        }
    }
}

void screen_diagnostics_overlay(uint32_t *fb, const char *label)
{
    rect(fb, 40, 32, 1190, 36, 0xff101010);
    const char *extra = strchr(label, '\n');
    if (extra) {
        char first[78];
        snprintf(first, sizeof(first), "%.*s", (int)(extra-label), label);
        text(fb, 52, 42, 2, 0xffffffff, first);
        rect(fb, 40, 120, 1190, 36, 0xff101010);
        text(fb, 52, 130, 2, 0xffb7e697, extra+1);
    } else text(fb, 52, 42, 2, 0xffffffff, label);
    rect(fb, 40, 68, 308, 52, 0xff101010);
    for (unsigned i = 0; i < 100; ++i) {
        unsigned gap = history[(pos + i) % 100];
        int h = gap > 48000 ? 48 : (int)(gap / 1000);
        if (h) rect(fb, 44 + 3*i, 118-h, 2, h, gap > 40000 ? 0xff7777ff :
                    gap > 24000 ? 0xff62ccff : 0xffb7e697);
    }
}

void screen_calibration_overlay(uint32_t *fb, const ScreenCalibration *calibration)
{
    const ScreenArea area = calibration->area;
    const int width = area.right - area.left, height = area.bottom - area.top;
    const uint32_t border = 0xfff7efdf, accent = 0xffb7e697;
    rect(fb, area.left, area.top, width, 4, border);
    rect(fb, area.left, area.bottom - 4, width, 4, border);
    rect(fb, area.left, area.top, 4, height, border);
    rect(fb, area.right - 4, area.top, 4, height, border);
    if (calibration->bottom_right) {
        rect(fb, area.right - 38, area.bottom - 8, 38, 8, accent);
        rect(fb, area.right - 8, area.bottom - 38, 8, 38, accent);
    } else {
        rect(fb, area.left, area.top, 38, 8, accent);
        rect(fb, area.left, area.top, 8, 38, accent);
    }
    rect(fb, 196, 231, 888, 258, 0xff100d0c);
    rect(fb, 196, 231, 888, 4, accent);
    text(fb, 224, 257, 4, border, "Screen settings");
    char detail[56];
    snprintf(detail, sizeof(detail), "%s: %d, %d    Mode: %s",
             calibration->bottom_right ? "Bottom-right" : "Top-left",
             calibration->bottom_right ? area.right : area.left,
             calibration->bottom_right ? area.bottom : area.top,
             area.fill ? "Fill" : "Fit");
    text(fb, 224, 313, 2, accent, detail);
    text(fb, 224, 355, 2, border, "L1 Top-left   R1 Bottom-right   D-pad Move");
    text(fb, 224, 395, 2, border, "TRIANGLE Fit/Fill   SQUARE Reset");
    text(fb, 224, 435, 2, border, calibration->save_failed ?
         "Save failed. CROSS Retry   CIRCLE Cancel" : "CROSS Save   CIRCLE Cancel");
}

bool screen_calibration_preview(const ScreenCalibration *calibration)
{
    uint32_t *fb = screen_pixels();
    if (!fb) return false;
    const ScreenArea area = calibration->area;
    rect(fb, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, 0xff100d0c);
    rect(fb, area.left, area.top, area.right - area.left, area.bottom - area.top, 0xff292524);
    screen_calibration_overlay(fb, calibration);
    return screen_present() >= 0;
}

/* VideoOut stores red in the low byte. Coordinates use the 720p UI canvas. */
static const uint32_t ink = 0xffffffff, muted = 0xffc9c5c4;
static const uint32_t focus = 0xffb7e697, panel = 0xff292524, backdrop = 0xff100d0c;

static uint32_t blend_text(uint32_t background, uint32_t foreground, unsigned alpha)
{
    uint32_t result = 0xff000000;
    for (unsigned shift = 0; shift < 24; shift += 8) {
        const unsigned bg = (background >> shift) & 255;
        const unsigned fg = (foreground >> shift) & 255;
        result |= ((bg * (255 - alpha) + fg * alpha + 127) / 255) << shift;
    }
    return result;
}

static void tv_text(uint32_t *fb, int x, int y, int size, int limit, uint32_t color, const char *label)
{
    int target_x = x * output_width / SCREEN_WIDTH;
    const int target_y = y * output_height / SCREEN_HEIGHT;
    const int scale = size * output_width / SCREEN_WIDTH;
    const int right = limit * output_width / SCREEN_WIDTH;
    for (const unsigned char *ch = (const unsigned char *)label; *ch; ++ch) {
        const unsigned glyph = (*ch >= 32 && *ch <= 126 ? *ch : '?') - 32;
        const int advance = (tv_advance[glyph] * scale + 16) / TV_FONT_SIZE;
        if (target_x + advance > right) break;
        if (*ch != ' ') {
            const uint8_t *coverage = tv_coverage + glyph * TV_GLYPH_WIDTH * TV_GLYPH_HEIGHT;
            const int width = TV_GLYPH_WIDTH * scale / TV_FONT_SIZE;
            const int height = TV_GLYPH_HEIGHT * scale / TV_FONT_SIZE;
            for (int row = 0; row < height && target_y + row < output_height; ++row) {
                const uint8_t *source = coverage + row * TV_FONT_SIZE / scale * TV_GLYPH_WIDTH;
                uint32_t *dest = fb + (target_y + row) * output_width + target_x;
                for (int col = 0; col < width && target_x + col < right; ++col) {
                    const unsigned alpha = source[col * TV_FONT_SIZE / scale];
                    if (alpha) dest[col] = blend_text(dest[col], color, alpha);
                }
            }
        }
        target_x += advance;
    }
}

static void box(uint32_t *f,int x,int y,int w,int h,int r,uint32_t c)
{
    rect(f,x,y+r,w,h-2*r,c);
    int d=r;
    for(int i=0;i<r;i++){
        while(d>0 && (r-d+1)*(r-d+1)+(r-i-1)*(r-i-1)<=r*r) --d;
        rect(f,x+d,y+i,w-2*d,1,c);
        rect(f,x+d,y+h-i-1,w-2*d,1,c);
    }
}

static void bold(uint32_t *f,int x,int y,int size,int limit,uint32_t c,const char *s)
{
    tv_text(f,x,y,size,limit,c,s);
    tv_text(f,x+1,y,size,limit,c,s);
}

static void monitor(uint32_t *f,int x,int y,int u,uint32_t c,uint32_t bg)
{
    box(f,x,y,16*u,11*u,2*u,c);
    box(f,x+u,y+u,14*u,9*u,u,bg);
    rect(f,x+7*u,y+11*u,2*u,2*u,c);
    box(f,x+3*u,y+13*u,10*u,u,u/2,c);
}

static void gear(uint32_t *f,int x,int y,uint32_t c,uint32_t bg)
{
    for(int j=-16;j<=16;j++)for(int i=-16;i<=16;i++){
        int a=i<0?-i:i,b=j<0?-j:j;
        int d=a*a+b*b;
        if((d>=100 && d<=169)||(d>=36 && d<=64)||
           (d>=144 && d<=256 && (a<3||b<3||(a-b<4&&b-a<4))))
            rect(f,x+i,y+j,1,1,c);
    }
    (void)bg;
}

static void brand(uint32_t *f,int x,int y)
{
    box(f,x,y,32,32,16,ink);
    box(f,x+15,y+4,14,14,7,backdrop);
    box(f,x+18,y+7,8,8,4,ink);
    for(int i=0;i<10;i++){
        rect(f,x+9+i,y+19-i,7,5,backdrop);
        rect(f,x+i,y+15+i/2,2,5,backdrop);
    }
    box(f,x+7,y+17,10,10,5,backdrop);
    bold(f,x+43,y,25,x+245,ink,"Remote Play");
}

static void hints(uint32_t *f,int x,int y,bool session)
{
    for(int i=0;i<17;i++){
        rect(f,x+i,y+i,3,3,focus);
        rect(f,x+16-i,y+i,3,3,focus);
    }
    tv_text(f,x+30,y-4,session?19:22,x+155,ink,session?"Select":"Connect");
    x+=session?141:167;
    if(!session){
        box(f,x,y,20,20,3,0xffb978ed);
        box(f,x+3,y+3,14,14,1,backdrop);
        tv_text(f,x+31,y-4,22,x+190,ink,"Pair again");
        x+=190;
    }
    box(f,x,y,20,20,10,0xff8081ff);
    box(f,x+3,y+3,14,14,7,backdrop);
    tv_text(f,x+31,y-4,session?19:22,x+135,ink,session?"Close":"Exit");
}

static void shell(uint32_t *f,const char *title,const char *footer)
{
    rect(f,0,0,1280,720,backdrop);
    brand(f,56,36);
    time_t now=time(NULL);
    struct tm *tm=now==(time_t)-1?NULL:localtime(&now);
    char clock_label[8]="--:--";
    if(tm) snprintf(clock_label,sizeof(clock_label),"%02d:%02d",tm->tm_hour,tm->tm_min);
    bold(f,1118,30,34,1236,ink,clock_label);
    bold(f,54,108,46,1226,ink,title);
    tv_text(f,55,652,22,1080,ink,footer);
    tv_text(f,1098,654,19,1240,muted,"PS4  0.2.13");
}

// Integer ease-out. Time is monotonic microseconds, independent of stream FPS.
static int ease(uint64_t elapsed,int duration)
{
    if(elapsed>=(uint64_t)duration)return 1000;
    int left=1000-(int)(elapsed*1000/duration);
    return 1000-left*left/1000;
}

void screen_tv_menu(unsigned tab,const char hosts[][64],unsigned count,unsigned selected,
                    const char *detail,const char *profile,const char *pin,
                    unsigned row,bool pair,bool stats,bool fill)
{
    uint32_t *f=screen_pixels();
    if(!f)return;
    static int last=-1;
    static uint64_t changed;
    int key=(int)(tab*100+selected*2+pair+row*1000);
    uint64_t now=sceKernelGetProcessTime();
    if(key!=last){last=key;changed=now;}
    int lift=6*ease(now-changed,145000)/1000;
    if(pin){
        shell(f,"Pair with Steam","O   Cancel pairing");
        box(f,54,200,1172,310,18,panel);
        bold(f,94,232,92,740,focus,pin);
        tv_text(f,94,376,27,1200,ink,"Enter this PIN on your PC.");
        tv_text(f,94,424,23,1200,muted,"Steam > Settings > Remote Play > Pair Steam Link");
    }else if(tab==2){
        shell(f,"Settings","Left / Right   Change profile       X   Select       O   Back");
        const char *names[]={"Stream quality","Screen size","Performance overlay","Check for updates","Download update"};
        const char *values[]={profile,fill?"Fill   >":"Fit   >",stats?"On":"Off",">",">"};
        for(unsigned i=0;i<5;i++){
            int y=185+i*77, pad=i==row?lift:0;
            uint32_t c=i==row?backdrop:ink;
            box(f,60-pad,y,1160+pad*2,66,12,i==row?focus:panel);
            tv_text(f,85,y+16,26,720,c,names[i]);
            tv_text(f,860,y+16,25,1200,c,values[i]);
        }
        tv_text(f,55,580,21,1226,muted,*detail?detail:"Video profiles apply on the next connection. Logs for FTP: /data/steam-remote-ps4-logs");
    }else{
        shell(f,"Computers",tab?"X   Settings      O   Back":pair?"X   Pair selected PC      O   Back":
              "");
        if(!tab&&!pair)hints(f,56,656,false);
        unsigned first=selected/2*2;
        for(unsigned i=0;i<3;i++){
            bool add=i==2, active=!tab&&(add?pair:!pair&&i+first==selected&&count);
            if(!add&&i+first>=count)continue;
            int x=56+394*i,y=193-(active?lift:0);
            uint32_t bg=active?focus:panel,c=active?backdrop:ink;
            if(active)box(f,x-4,y-4,386,228,16,ink);
            box(f,x,y,378,220,12,bg);
            if(add){
                box(f,x+28,y+58,62,6,3,c);
                box(f,x+56,y+30,6,62,3,c);
            }else monitor(f,x+28,y+29,5,c,bg);
            bold(f,x+25,y+130,27,x+360,c,add?"Pair a computer":hosts[i+first]);
            tv_text(f,x+25,y+167,22,x+357,active?backdrop:muted,
                    add?(pair&&count?hosts[selected]:""):active?"Ready to play":"Online");
        }
        if(!count)tv_text(f,56,260,28,819,muted,"Looking for Steam PCs on your network...");
        if(count>2){
            char pages[32];
            snprintf(pages,sizeof(pages),"%u / %u",selected+1,count);
            tv_text(f,1090,118,22,1226,muted,pages);
        }
        tv_text(f,56,444,20,1224,muted,detail);
        box(f,54,516,1172,86,13,tab?focus:panel);
        gear(f,107,559,tab?backdrop:ink,tab?focus:panel);
        bold(f,154,540,28,800,tab?backdrop:ink,"Settings");
        tv_text(f,1178,537,32,1224,tab?backdrop:ink,">");
    }
    (void)screen_present();
}

void screen_menu(const char *status,const char *host,const char *detail)
{
    uint32_t *f=screen_pixels();
    if(!f)return;
    shell(f,status,strncmp(status,"Opening ",8)==0||!strcmp(status,"Connecting")?"O   Cancel":"");
    tv_text(f,56,220,30,1226,focus,host);
    tv_text(f,56,295,21,1226,muted,detail);
    (void)screen_present();
}
// Only the presentation thread reads or writes this state.
static struct {
    bool open, desktop, settings, stats;
    int row, from, progress;
    uint64_t toggle, move;
    const char *profile;
} sheet;

bool screen_sheet(bool open,bool desktop,bool settings,int row,bool stats,const char *profile,uint64_t now)
{
    bool dirty=sheet.open!=open||sheet.row!=row||sheet.settings!=settings||
               sheet.stats!=stats||sheet.profile!=profile;
    if(sheet.open!=open){
        sheet.toggle=now;
        if(open)sheet.from=row*53;
    }else if(sheet.row!=row){
        sheet.from=sheet.row*53;
        sheet.move=now;
    }
    sheet.open=open;
    sheet.desktop=desktop;
    sheet.row=row;
    sheet.settings=settings;
    sheet.stats=stats;
    sheet.profile=profile;
    int progress=ease(now-sheet.toggle,165000);
    if(!open)progress=1000-progress;
    dirty|=progress!=sheet.progress;
    sheet.progress=progress;
    return dirty||(open&&now-sheet.move<120000);
}

void screen_sheet_draw(uint32_t *f)
{
    if(!sheet.progress)return;
    const char *items[]={"Resume",sheet.desktop?"Switch to Big Picture":"Switch to desktop",
                         "Screen size","Stream settings","Disconnect"};
    const char *options[]={sheet.profile,sheet.stats?"Performance overlay: On":"Performance overlay: Off","Back"};
    int n=sheet.settings?3:5;
    int x=42-38*(1000-sheet.progress)/1000,y=143;
    int h=156+n*53;
    box(f,x,y,398,h,19,0xff484543);
    box(f,x+1,y+1,396,h-2,18,backdrop);
    brand(f,x+21,y+17);
    bold(f,x+21,y+59,29,x+382,ink,sheet.settings?"Stream settings":"Session menu");
    int step=ease(sceKernelGetProcessTime()-sheet.move,120000);
    int target=sheet.row*53;
    int offset=(sheet.from-target)*(1000-step)/1000;
    for(int i=0;i<n;i++){
        bool active=i==sheet.row;
        int top=y+107+i*53;
        uint32_t bg=active?focus:panel,c=active?backdrop:ink;
        if(active)box(f,x+16,top-2,366,49,10,ink);
        box(f,x+18,top,362,45,9,bg);
        if(!sheet.settings&&i==1)monitor(f,x+35,top+15,1,c,bg);
        else if(!sheet.settings&&i==3)gear(f,x+43,top+22,c,bg);
        else if(!sheet.settings&&i==0){
            for(int j=0;j<12;j++)rect(f,x+38+j,top+11+j,1,24-j*2,c);
        }else if(!sheet.settings&&i==2){
            rect(f,x+33,top+14,21,17,c);
            rect(f,x+35,top+16,17,13,bg);
        }else tv_text(f,x+34,top+7,22,x+60,c,(!sheet.settings||i==2)?"<":">");
        tv_text(f,x+71,top+8,22,x+375,c,sheet.settings?options[i]:items[i]);
    }
    box(f,x+6,y+119+target+offset,4,22,2,focus);
    if(sheet.settings)tv_text(f,x+22,y+h-40,18,x+385,ink,
        sheet.row==1?"X   Toggle FPS graph    O   Back":sheet.row==2?"X   Back     O   Back":"X   Next profile     O   Back");
    else hints(f,x+23,y+h-37,true);
}
