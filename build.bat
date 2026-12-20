@echo off
gcc -std=c99 -O2 -Wall -Wextra -Wno-unused-parameter src\main.c src\math3d.c src\mesh.c src\model_loader.c src\tex_loader.c src\rig.c src\anim.c src\anim_layers.c src\control_rig.c src\scene.c src\gizmo.c src\terrain.c src\sky_shadow.c src\ui.c src\project.c src\gvhmr_net.c -o ps2_engine.exe -mwindows -lopengl32 -lgdi32 -luser32 -lcomdlg32 -lshell32 -lgdiplus -lole32 -lwinhttp -lm
if %errorlevel% neq 0 (
    echo Build failed!
    exit /b %errorlevel%
)
echo Built ps2_engine.exe successfully!
