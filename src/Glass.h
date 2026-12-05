#pragma once
#include "Renderer.h"

void applyAcrylic(HWND);
void clipGlass(HWND,int left,int top,int width,int height,int radius,int cropTop=0);
void paintGlass(Renderer&,float width,float height,float radius,float opacity);
