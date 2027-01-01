#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { SCREEN_WIDTH = 1280, SCREEN_HEIGHT = 720, VIDEO_WIDTH = 1920, VIDEO_HEIGHT = 1080,
       PRO_WIDTH = 3840, PRO_HEIGHT = 2160 };
typedef struct {
    int left, top, right, bottom;
    bool fill;
} ScreenArea;

typedef struct {
    ScreenArea area;
    bool bottom_right;
    bool save_failed;
} ScreenCalibration;

int screen_init(void);
int screen_set_stream_height(int height);
/* Stop using the current buffer size and open the next best one. False if there is none. */
bool screen_reject_output(void);
/* True on a PS4 Pro, which runs the app in its own mode (param.sfo ATTRIBUTE 0x800000). */
bool screen_is_pro(void);
void screen_shutdown(void);
uint32_t *screen_pixels(void);
int screen_present(void);
void screen_output_size(int *width, int *height);
void screen_menu(const char *status, const char *host, const char *detail);
void screen_tv_menu(unsigned tab, const char hosts[][64], unsigned count, unsigned selected,
                    const char *detail, const char *profile, const char *pin,
                    unsigned row, bool pair, bool stats, bool fill);
bool screen_sheet(bool open, bool desktop, bool settings, int row, bool stats, const char *profile, uint64_t now);
void screen_sheet_draw(uint32_t *pixels);
ScreenArea screen_area_default(void);
ScreenArea screen_area_load(void);
bool screen_area_save(ScreenArea area);
void screen_area_set_fill(ScreenArea *area, bool fill);
void screen_area_move(ScreenArea *area, bool bottom_right, int dx, int dy);
ScreenArea screen_output_area(ScreenArea area, int width, int height);
ScreenArea screen_video_area(ScreenArea area, int aspect_width, int aspect_height);
void screen_diagnostics_overlay(uint32_t *pixels, const char *label);
void screen_calibration_overlay(uint32_t *pixels, const ScreenCalibration *calibration);
bool screen_calibration_preview(const ScreenCalibration *calibration);

uint32_t *screen_next_frame(void);
int screen_present_video(bool fresh);
void screen_timing_reset(void);
unsigned screen_gate_peak(void);
unsigned screen_gap_peak(void);
unsigned screen_shown(void);
