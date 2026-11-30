#ifndef MODEL_LOADER_H
#define MODEL_LOADER_H

#include "mesh.h"

bool model_load_glb(const char *filepath, Mesh *m);
bool model_load_fbx(const char *filepath, Mesh *m);

#endif
