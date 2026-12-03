#ifndef TEX_LOADER_H
#define TEX_LOADER_H

#include <stddef.h>
#include <stdint.h>

void tex_loader_init(void);
void tex_loader_shutdown(void);

unsigned int tex_load_from_memory(const uint8_t *data, size_t len);
unsigned int tex_load_foliage_from_memory(const uint8_t *data, size_t len);
unsigned int tex_load_from_file(const char *filepath);
unsigned int tex_load_relative(const char *model_path, const char *tex_ref);

#endif
