#ifndef FB_H
#define FB_H

#include <vfs/resource.h>

struct flanterm_context;

struct framebuffer {
	uint32_t *framebuffer;
	size_t width;
	size_t height;
	size_t pitch;
	uint8_t red_mask_size;
	uint8_t red_mask_shift;
	uint8_t green_mask_size;
	uint8_t green_mask_shift;
	uint8_t blue_mask_size;
	uint8_t blue_mask_shift;

	size_t rows;
	size_t cols;
};

extern struct framebuffer fb;

void fb_init(uint32_t *framebuffer, size_t width, size_t height, size_t pitch,
			 uint8_t red_mask_size, uint8_t red_mask_shift,
			 uint8_t green_mask_size, uint8_t green_mask_shift,
			 uint8_t blue_mask_size, uint8_t blue_mask_shift);
void fb_clear(void);
void fb_putchar(char c);
void fb_puts(const char *s);
void fb_write(const char *s, size_t len);

void fbdev_init(void);

#endif
