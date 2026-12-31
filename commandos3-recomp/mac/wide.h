/* wide.h - a mission in a wide picture (wide.c), for port.c. */
#ifndef WIDE_H
#define WIDE_H
#include <stdint.h>
extern int g_size_w, g_size_h;     /* the mission's picture; 0: the size the game's own options say. Set before the game starts */
/* The game has read `got` bytes at `start` of a file of file_size bytes: corrects what is wrong in a wide picture. */
void wide_read(uint32_t file_size, uint32_t start, uint8_t *to, uint32_t got);
#endif
