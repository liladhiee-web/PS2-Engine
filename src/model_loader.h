#ifndef MODEL_LOADER_H
#define MODEL_LOADER_H

#include "mesh.h"
#include "anim.h"

bool model_load_glb(const char *filepath, Mesh *m);
bool model_load_fbx(const char *filepath, Mesh *m);
bool model_load_glb_animations(const char *filepath, AnimLibrary *out_lib);
bool model_load_fbx_animations(const char *filepath, AnimLibrary *out_lib);

#endif
