#pragma once
#include "MonitorManager.h"
#include "Glass.h"
#include <thread>
#include <mutex>

class Launcher {
    enum class Category {
        other, productivity, utilities, developer, games, entertainment, creativity, accessibility, reading, count
    };
    struct AppItem {
        std::wstring name,path,searchName,appId,shortcut,iconPath;
        Category category;
        ComPtr<ID2D1Bitmap1> bitmap;
    };
    struct Load {
        std::mutex lock;
        std::optional<std::vector<AppItem>> ready;
        std::vector<std::pair<size_t,std::shared_ptr<void>>> icons;
    };
    std::shared_ptr<Load> load_;
    std::jthread worker_;
    bool loaded_{};
    HWND window_{}, host_{}, previousForeground_{};
    Renderer& renderer_;
    Glass& glass_;
    GlassPanel pane_;
    UINT layoutDpi_{96};
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> root_;
    Layer panel_,searchLayer_;
    SIZE searchSize_{};
    float searchLevel_{},searchFrom_{};
    double searchStarted_{};
    bool searchMoving_{},caret_{};
    void drawSearch();
    void setSearchActive(bool);
    std::vector<AppItem> items_;
    std::vector<size_t> visible_;
    std::array<std::vector<size_t>,static_cast<size_t>(Category::count)> groups_;
    std::wstring query_,launchError_;
    bool searchActive_{};
    size_t page_{};
    bool categoryView_{true};
    std::optional<Category> category_;
    float width_{}, height_{};
    int columns_{},offsetX_{};
    float gridTop_{},gridBottom_{};
    SIZE panelSize_{};
    static constexpr float sectionHeader_=36;
    bool closing_{},moving_{};
    double started_{};
    float opacity_{},from_{},to_{};
    ComPtr<IDCompositionEffectGroup> effect_;
    static std::vector<AppItem> enumerate(std::stop_token);
    static Category classify(std::wstring metadata);
    bool showingCategories() const {return categoryView_ && !category_ && query_.empty();}
    int categoryRows() const;
    size_t categoryCapacity() const;
    size_t pageCount() const;
    float appGridTop() const {return gridTop_+(category_?sectionHeader_:0);}
    int appRows() const;
    float appRowHeight() const;
    D2D1_RECT_F appSlot(size_t slot) const;
    D2D1_RECT_F backButton() const;
    size_t appCapacity() const;
    D2D1_RECT_F searchField() const;
    D2D1_RECT_F viewButton() const;
    D2D1_RECT_F categoryCell(size_t slot) const;
    void drawCategories();
    void openCategory(Category);
    void goBack();
    void place(const Monitor&);
    void focusWindow();
    void drawIcon(const AppItem&,D2D1_RECT_F);
    void draw();
    void fade(float from,float to);
    void close();
    void launch(size_t index);
    LRESULT message(UINT,WPARAM,LPARAM);
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
public:
    Launcher(Renderer&,Glass&,HWND);
    ~Launcher();
    void toggle(const Monitor&);
    void moveTo(const Monitor&);
    void hide();
    bool categoryOpen() const {return visible() && category_.has_value();}
    void dismissOutside(POINT);
    void prepare();
    void backdrop();
    bool visible() const {return IsWindowVisible(window_)!=FALSE;}
    bool frame(double now);
};
