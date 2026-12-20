CC = gcc
CFLAGS = -std=c99 -O2 -Wall -Wextra -Wno-unused-parameter
LDFLAGS = -mwindows -lopengl32 -lgdi32 -luser32 -lcomdlg32 -lshell32 -lgdiplus -lole32 -lwinhttp -lm

SRCS = src/main.c src/math3d.c src/mesh.c src/model_loader.c src/tex_loader.c src/rig.c src/anim.c src/anim_layers.c src/control_rig.c src/scene.c src/gizmo.c src/terrain.c src/sky_shadow.c src/ui.c src/project.c src/gvhmr_net.c
TARGET = ps2_engine.exe

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) $(SRCS) -o $(TARGET) $(LDFLAGS)

clean:
	del /Q $(TARGET) 2>nul
