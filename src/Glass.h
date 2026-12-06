#pragma once
#include "Renderer.h"

void applyAcrylic(HWND);
void paintGlass(Renderer&,float width,float height,float radius=8.f);

LRESULT glassHitTest(HWND,LPARAM,float radiusDip);
