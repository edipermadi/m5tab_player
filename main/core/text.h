#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ID3 text (encoding byte: 0 Latin-1, 1 UTF-16 with BOM, 2 UTF-16BE, 3 UTF-8)
 * to UTF-8; stops at the first NUL, trims trailing blanks */
void text_from_id3(char *out, size_t cap, const uint8_t *in, size_t n, int enc);
/* a copy cut at a character boundary */
void text_copy(char *out, size_t cap, const char *in);
/* "/a/b/song name.mp3" -> "song name" */
void text_from_path(char *out, size_t cap, const char *path);
bool text_has_ext(const char *name, const char *ext);
bool text_is_audio(const char *name);
