#pragma once
#include "Renderer.h"

void applyAcrylic(HWND,DWORD tint=0x1E282A30);
void clipGlass(HWND,int left,int top,int width,int height,int radius);
void paintGlass(Renderer&,float width,float height,float radius);
