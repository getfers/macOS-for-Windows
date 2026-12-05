#pragma once
#include "Renderer.h"
#include "Media.h"
#include "MonitorManager.h"

struct Actions {
    HWND host;
    std::function<void(const fs::path&,bool)> pin;
    std::function<void(MediaCommand)> media;
};
enum MenuAction : UINT { openConfig = 100, reloadConfig, exitApp };
class Overlay {
    Renderer& gpu_;
    Actions actions_;
    Monitor monitor_;
    bool island_, inside_{}, expanded_{}, held_{};
    HWND hwnd_{};
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> root_;
    ComPtr<IDCompositionScaleTransform> capsule_;
    Layer background_, content_;
    Spring width_, height_;
    struct Tile { Layer layer; ComPtr<IDCompositionScaleTransform> scale; Spring spring; };
    std::vector<Tile> tiles_;
    std::vector<Entry> apps_;
    size_t first_{};
    float widthDip_{}, heightDip_{};
    NowPlaying media_;
    ComPtr<ID2D1Bitmap1> art_;
    int battery_{-1};
    std::wstring time_;
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
    LRESULT message(UINT,WPARAM,LPARAM);
    void position();
    void region(bool full);
    void dock();
    void islandContent();
    void expand(bool open);
    void hover(float x);
    int index(float x) const;
    void menu(POINT p);
    void click(float x,float y);
    void scroll(int delta);
    void attach(Layer&);
public:
    Overlay(Renderer&,Monitor,bool island,Actions);
    ~Overlay();
    void updateApps(const std::vector<Entry>&);
    void updateMedia(const NowPlaying&);
    void clock();
    void visibility(HWND foreground);
    HWND window() const { return hwnd_; }
};
