#pragma once
#include <windows.h>
extern int g_d3d8_native_present;         /* the game's own Present, no presenter */
extern int g_d3d8_16;
extern unsigned g_d3d8_presents;
extern int g_d3d8_draws;                  /* 1: the next picture's draw calls into the log */
extern int g_d3d8_census, g_d3d8_ours;    /* d3d8census.c: --d3d8-census; the host itself is calling */
void d3d8_census_object(int kind, void* o);
void d3d8_census_say(void);
void shim_Direct3DCreate8(void);
/* host.c: a finished picture, 32 bits a pixel; the window and size of a new or reset device. */
void frame_put(const void* bits, int w, int h, int pitch);
void d3d8_window(HWND w, int width, int height);
