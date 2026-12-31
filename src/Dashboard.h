#pragma once
#include "Sampler.h"
#include <View.h>
#include <Bitmap.h>
#include <Window.h>
class BButton;
class BGroupView;
class BGroupLayout;
class BMenu;
class BScrollBar;
class BStringView;
class BTabView;
class BTextControl;
class ProcessTable;
class VolumeTable;

constexpr uint32 kPause = 'paus', kSpeed = 'sped', kHelp = 'help', kAuxPanel = 'auxp', kShowMonitor = 'shwm';
class AuxPanel;
class MobileMonitor;
class MonitorWindow;
class CoreScene;

// The activity page owns the animated plot buffer. Native controls and lists
// are updated when a new snapshot arrives, independently of the animation.
class Dashboard : public BView {
public:
    Dashboard(Sampler& sampler, MonitorWindow& owner);
    ~Dashboard() override;
    void AttachedToWindow() override;
    void Draw(BRect update) override;
    void Pulse() override;
    void MouseDown(BPoint point) override;
    void MessageReceived(BMessage* message) override;
    void FrameResized(float width, float height) override;
    void NextNetwork();
    void TogglePause();
    bool Paused() const { return fPaused; }
    const Snapshot& Data() const { return fData; }
    void GetState(BMessage& state) const;
private:
    Sampler& fSampler;
    MonitorWindow& fOwner;
    Snapshot fData;
    BBitmap* fBuffer = nullptr;
    BView* fPainter = this;
    BView* fBufferView = nullptr;
    float fBufferScale = 1;
    bigtime_t fScaleCheckTime = 0;
    bigtime_t fFrameTime = 0, fGraphTime = 0;
    uint64 fFrames = 0;
    double fDrawMs = 0;
    Animation::Value fCPUValue, fMemoryValue, fSwapValue, fTemperatureValue, fNetworkScale;
    std::vector<Animation::Value> fCoreValues;
    BScrollBar* fScroll;
    BRect fCanvas;
    float fLayoutScale = 1;
    int fCoreColumns = 1;
    void Arrange(float width, float height);
    BPoint DocumentPoint(BPoint point) const;
    void InvalidatePanel(BRect rect);
    void Render(BRect update, float density);
    void UpdateDisplayScale();
    void Retarget(bigtime_t now);
    bool fPaused = false;
    int fNetIndex = 0;
    std::string fGpu;
    BRect fCPU, fMemory, fNetwork, fHardware;
    void Layout();
    void Text(float x, float y, const std::string& text, rgb_color color, float size = 12, bool bold = false);
    void Right(float x, float y, const std::string& text, rgb_color color, float size = 12);
    void FitText(float x, float y, float width, const std::string& text, rgb_color color, float size = 12, bool bold = false);
    void Section(BRect rect, const std::string& title, const std::string& meta);
    void Bar(BRect rect, double percent, rgb_color color);
    void Graph(BRect rect, const std::deque<Animation::Sample>& history, double maximum, rgb_color color, bool grid = true);
    void DrawCPU(); void DrawMemory(); void DrawNetwork(); void DrawHardware();
    rgb_color bg, panel, border, ink, muted, faint, cyan, green, purple, amber, pink;
    void UpdateColors();
};

class MonitorWindow : public BWindow {
public:
    MonitorWindow(Sampler& sampler, AuxPanel* panel, bool quitsApp);
    bool QuitRequested() override;
    BHandler* ResolveSpecifier(BMessage*, int32, BMessage*, int32, const char*) override;
    status_t GetSupportedSuites(BMessage*) override;
    void MessageReceived(BMessage* message) override;
    void DispatchMessage(BMessage* message, BHandler* handler) override;
    void MenusBeginning() override;
    void FrameResized(float width, float height) override;
    void ScreenChanged(BRect frame, color_space depth) override;
    bool IsMobile() const { return fIsMobile; }
    void UpdateSnapshot(bool processesChanged, bool disksChanged);
private:
    void SetMobile(bool mobile);
    void UpdateControls();
    void UpdatePauseEffect(bool animate = false);
    BRect fPausedArea;
    void LayoutHeader(float width);
    void UpdateProcesses();
    void ShowProcesses();
    void Help();
    void Details();
    Sampler& fSampler; Dashboard* fDashboard;
    BGroupView* fDesktop;
    BGroupLayout* fHeader = nullptr;
    BGroupLayout* fSamplingControls;
    BTabView* fTabs;
    CoreScene* fCoreScene = nullptr;
    BButton* fPause;
    BMenuItem* fPauseItem;
    BMenu* fInterval;
    BMenuItem* fNetworkItem;
    BTextControl* fFilter;
    ProcessTable* fProcesses;
    VolumeTable* fVolumes;
    BButton* fDetails;
    BStringView *fHost, *fStatus, *fCount;
    MobileMonitor* fMobile = nullptr;
    BRect fDesktopFrame; bool fIsMobile = false, fFitRestoredFrame = false;
    AuxPanel* fAuxPanel; BMenuItem* fAuxItem = nullptr; bool fQuitsApp;
};
