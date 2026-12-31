#include "Dashboard.h"
#include "MonitorTables.h"
#include "MobileMonitor.h"
#include <MobileKit.h>
#include "Metrics.h"
#include "DisplayScale.h"
#include "AuxPanel.h"
#include <Button.h>
#include <LayoutBuilder.h>
#include <ScrollView.h>
#include <TextView.h>
#include <Application.h>
#include <File.h>
#include <FindDirectory.h>
#include <MenuBar.h>
#include <MenuItem.h>
#include <Path.h>
#include <PropertyInfo.h>
#include <Screen.h>
#include <ScrollBar.h>
#include <GroupView.h>
#include <MenuField.h>
#include <PopUpMenu.h>
#include <StringView.h>
#include <TabView.h>
#include <TextControl.h>
#include <Region.h>
#include <Shape.h>
#include <String.h>
#include <ctime>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <dlfcn.h>
#if __has_include(<SceneView.h>)
#include "CoreScene.h"
#endif
#if __has_include(<WindowEffects.h>)
#include <WindowEffects.h>
#endif

namespace {
constexpr uint32 kFilter = 'pfil', kSelection = 'psel', kDetails = 'pdet',
    kChooseInterval = 'cint', kNextNetwork = 'nnet';
constexpr bigtime_t kIntervals[] = {250000, 500000, 1000000, 2000000};
enum { kActivity, kProcesses, kVolumes };
BPath SettingsPath() { BPath path; find_directory(B_USER_SETTINGS_DIRECTORY, &path); path.Append("AirTop_settings"); return path; }

BRect InitialFrame() {
    float em = be_plain_font->Size();
    return BRect(60, 58, 60 + 74 * em, 58 + 52 * em);
}

class InformationWindow : public BWindow {
public:
    InformationWindow(BWindow* owner, const char* title, const char* text, const char* button)
        : BWindow(BRect(0, 0, 38 * be_plain_font->Size(), 28 * be_plain_font->Size()), title,
            B_TITLED_WINDOW_LOOK, B_MODAL_SUBSET_WINDOW_FEEL, B_ASYNCHRONOUS_CONTROLS | B_CLOSE_ON_ESCAPE) {
        AddToSubset(owner);
        auto* body = new BTextView("information");
        body->MakeEditable(false);
        body->SetWordWrap(true);
        body->SetText(text);
        float em = be_plain_font->Size();
        body->SetInsets(em, em, em, em);
        auto* scroll = new BScrollView("information scroll", body, 0, false, true, B_NO_BORDER);
        scroll->SetExplicitMinSize(BSize(0, 0));
        auto* close = new BButton("close", button, new BMessage(B_QUIT_REQUESTED));
        BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
            .Add(scroll, 1)
            .AddGroup(B_HORIZONTAL).SetInsets(B_USE_HALF_ITEM_INSETS).AddGlue().Add(close).End();
        SetDefaultButton(close);
        CenterIn(owner->Frame());
        MoveOnScreen(B_MOVE_IF_PARTIALLY_OFFSCREEN);
        Show();
    }
    void ScreenChanged(BRect frame, color_space depth) override {
        BWindow::ScreenChanged(frame, depth);
        MoveOnScreen(B_MOVE_IF_PARTIALLY_OFFSCREEN);
    }
};

// The bitmap covers only the viewport. Moving the thumb repaints that viewport
// at its new document offset, even while sampling is paused.
class DashboardScrollBar : public BScrollBar {
public:
    DashboardScrollBar() : BScrollBar(BRect(0, 0, B_V_SCROLL_BAR_WIDTH, 100),
        "dashboard scroll", nullptr, 0, 0, B_VERTICAL) {}
    void ValueChanged(float) override { if (Parent()) Parent()->Invalidate(); }
};

}

Dashboard::Dashboard(Sampler& sampler, MonitorWindow& owner)
    : BView("Activity", B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE | B_PULSE_NEEDED | B_NAVIGABLE | B_FRAME_EVENTS),
      fSampler(sampler), fOwner(owner) {
    // A plain BView uses its current frame as its implicit minimum. This
    // viewport reflows and scrolls independently of its previous width.
    SetExplicitMinSize(BSize(0, 0));
    SetViewColor(B_TRANSPARENT_COLOR);
    UpdateColors();
    fScroll = new DashboardScrollBar();
    AddChild(fScroll);
    fScroll->Hide();
}
static bool CompositedDesktop() {
    static const bool composited = [] {
        typedef bool (*Query)();
        Query query = (Query)dlsym(RTLD_DEFAULT, "is_composited_desktop");
        return query && query();
    }();
    return composited;
}
Dashboard::~Dashboard() { delete fBuffer; }
void Dashboard::AttachedToWindow() {
    BView::AttachedToWindow();
    accelerant_device_info gpu{}; BScreen screen(Window());
    if (screen.GetDeviceInfo(&gpu) == B_OK) fGpu = std::string(gpu.name) + "  /  " + gpu.chipset;
    if (fGpu.empty()) fGpu = "Display adapter";
    UpdateDisplayScale();
    Layout();
}
void Dashboard::UpdateDisplayScale() {
    BScreen screen(Window()); display_mode mode{};
    if (screen.GetMode(&mode) != B_OK) return;
    BRect frame = screen.Frame();
    float scale = DisplayScale::FromDimensions(mode.virtual_width, mode.virtual_height,
        frame.Width() + 1, frame.Height() + 1);
    if (scale == fBufferScale) return;
    fBufferScale = scale;
    delete fBuffer; fBuffer = nullptr; fBufferView = nullptr;
    Invalidate();
}
void Dashboard::Layout() {
    float width = Bounds().Width(), height = Bounds().Height();
    Arrange(width, height);
    bool scrolling = fCanvas.Height() > height / fLayoutScale + .01f;
    if (scrolling) {
        float gutter = fScroll->PreferredSize().width + 1;
        Arrange(width - gutter, height);
        fScroll->MoveTo(width - gutter + 1, 0);
        fScroll->ResizeTo(gutter - 1, height);
        if (fScroll->IsHidden(fScroll)) fScroll->Show();
    } else if (!fScroll->IsHidden(fScroll)) fScroll->Hide();
    float visible = height / fLayoutScale;
    fScroll->SetRange(0, scrolling ? std::ceil(std::max(0.f, fCanvas.Height() - visible)) : 0);
    fScroll->SetProportion(std::min(1.f, visible / fCanvas.Height()));
    fScroll->SetSteps(36, std::max(36.f, visible - 36));
}

void Dashboard::Arrange(float width, float height) {
    width = std::max(1.f, width);
    fLayoutScale = std::min(width / 280, be_plain_font->Size() / 12);
    float w = width / fLayoutScale, h = height / fLayoutScale;
    bool stacked = w < 625;
    const float margin = 14, gap = 20;
    float split = std::floor(w * .53f);
    float leftEnd = stacked ? w - margin : split - gap / 2;
    float rightStart = stacked ? margin : split + gap / 2;
    float top = margin;
    fCoreColumns = std::clamp(int((leftEnd - margin + 10) / 90), 1,
        fData.cores.size() > 32 ? 8 : 4);
    int rows = (int(fData.cores.size()) + fCoreColumns - 1) / fCoreColumns;
    float cpuHeight = std::max(220.f, 169.f + rows * 28);
    if (!stacked) cpuHeight = std::max(cpuHeight, std::max(241.f, (h - 2 * margin - gap) * .55f));
    fCPU.Set(margin, top, leftEnd, top + cpuHeight);
    float memoryTop = stacked ? fCPU.bottom + gap : top;
    fMemory.Set(rightStart, memoryTop, w - margin, stacked ? memoryTop + 241 : fCPU.bottom);
    float networkTop = fMemory.bottom + gap;
    float bottomHeight = stacked ? 178 : std::max(178.f, h - networkTop - margin);
    fNetwork.Set(margin, networkTop, leftEnd, networkTop + bottomHeight);
    float hardwareTop = stacked ? fNetwork.bottom + gap : networkTop;
    fHardware.Set(rightStart, hardwareTop, w - margin, hardwareTop + bottomHeight);
    fCanvas.Set(0, 0, w, fHardware.bottom + margin);
}

BPoint Dashboard::DocumentPoint(BPoint point) const {
    return BPoint(point.x / fLayoutScale, point.y / fLayoutScale + fScroll->Value());
}

void Dashboard::InvalidatePanel(BRect rect) {
    rect.OffsetBy(0, -fScroll->Value());
    rect = DisplayScale::Pixels(rect, fLayoutScale) & Bounds();
    if (rect.IsValid()) Invalidate(rect);
}

void Dashboard::FrameResized(float, float) {
    delete fBuffer; fBuffer = nullptr; fBufferView = nullptr;
    Layout(); Invalidate();
}
void Dashboard::Text(float x, float y, const std::string& text, rgb_color color, float size, bool bold) {
    BFont font(bold ? be_bold_font : be_plain_font); font.SetSize(size); fPainter->SetFont(&font); fPainter->SetHighColor(color); fPainter->DrawString(text.c_str(), BPoint(x, y));
}
void Dashboard::Right(float x, float y, const std::string& text, rgb_color color, float size) {
    BFont font(be_plain_font); font.SetSize(size); Text(x - font.StringWidth(text.c_str()), y, text, color, size);
}
void Dashboard::FitText(float x, float y, float width, const std::string& text, rgb_color color, float size, bool bold) {
    BFont font(bold ? be_bold_font : be_plain_font); font.SetSize(size); BString value(text.c_str()); font.TruncateString(&value, B_TRUNCATE_END, std::max(1.f, width)); Text(x, y, value.String(), color, size, bold);
}
void Dashboard::UpdateColors() {
    bg = panel = ui_color(B_PANEL_BACKGROUND_COLOR);
    ink = ui_color(B_PANEL_TEXT_COLOR);
    muted = mix_color(ink, bg, 50);
    border = mix_color(bg, ink, 75);
    faint = mix_color(bg, ink, 32);
    bool dark = bg.IsDark();
    cyan = dark ? rgb_color{108,194,247,255} : rgb_color{29,99,156,255};
    green = dark ? rgb_color{119,204,159,255} : rgb_color{37,118,78,255};
    purple = dark ? rgb_color{193,165,234,255} : rgb_color{113,76,155,255};
    amber = dark ? rgb_color{241,188,118,255} : rgb_color{147,88,22,255};
    pink = dark ? rgb_color{234,155,164,255} : rgb_color{154,65,82,255};
}

void Dashboard::Section(BRect rect, const std::string& title, const std::string& meta) {
    Text(rect.left, rect.top + 14, title, ink, 14, true);
    Right(rect.right, rect.top + 14, meta, muted, 11);
    fPainter->SetHighColor(border);
    fPainter->StrokeLine(BPoint(rect.left, rect.top + 22), BPoint(rect.right, rect.top + 22));
}
void Dashboard::Bar(BRect rect, double percent, rgb_color color) {
    fPainter->SetHighColor(faint); fPainter->FillRoundRect(rect, 2, 2);
    float end = rect.left + rect.Width() * Metrics::Percent(percent, 100) / 100;
    if (end > rect.left) { fPainter->SetHighColor(color); fPainter->FillRoundRect(BRect(rect.left, rect.top, end, rect.bottom), 2, 2); }
}
void Dashboard::Graph(BRect rect, const std::deque<Animation::Sample>& history, double maximum, rgb_color color, bool grid) {
    if (grid) {
        fPainter->SetHighColor(ui_color(B_DOCUMENT_BACKGROUND_COLOR));
        fPainter->FillRect(rect);
        fPainter->SetHighColor(faint); for (int i = 0; i < 4; ++i) { float y = rect.top + rect.Height() * i / 3; fPainter->StrokeLine(BPoint(rect.left, y), BPoint(rect.right, y)); } }
    const auto points = Animation::Graph(history, fGraphTime);
    if (points.empty() || maximum <= 0) return;
    rgb_color fill = mix_color(grid ? ui_color(B_DOCUMENT_BACKGROUND_COLOR) : panel, color, 45);
    BShape line, area;
    BPoint previous;
    for (size_t i = 0; i < points.size(); ++i) {
        BPoint point(rect.left + rect.Width() * points[i].x,
            rect.bottom - rect.Height() * std::clamp(points[i].value / maximum, 0.0, 1.0));
        if (i == 0) {
            line.MoveTo(point); area.MoveTo(BPoint(point.x, rect.bottom)); area.LineTo(point);
        } else {
            // Horizontal handles keep the curve within the observed endpoints:
            // rounded joins without spline overshoot or invented load spikes.
            float third = (point.x - previous.x) / 3;
            BPoint controls[] = {BPoint(previous.x + third, previous.y), BPoint(point.x - third, point.y), point};
            line.BezierTo(controls); area.BezierTo(controls);
        }
        previous = point;
    }
    area.LineTo(BPoint(previous.x, rect.bottom)); area.Close();
    fPainter->MovePenTo(B_ORIGIN); fPainter->SetHighColor(fill); fPainter->FillShape(&area);
    fPainter->MovePenTo(B_ORIGIN); fPainter->SetHighColor(color); fPainter->SetPenSize(1.5); fPainter->StrokeShape(&line); fPainter->SetPenSize(1);
    fPainter->FillEllipse(previous, 2.5, 2.5);
}
void Dashboard::Retarget(bigtime_t now) {
    bigtime_t duration = std::min<bigtime_t>(250000, fSampler.Interval());
    fCPUValue.Target(fData.cpu, now, duration);
    fMemoryValue.Target(Metrics::Percent(fData.totalMemory - fData.availableMemory, fData.totalMemory), now, duration);
    fSwapValue.Target(Metrics::Percent(fData.swapUsed, fData.swapTotal), now, duration);
    fTemperatureValue.Target(fData.temperature, now, duration);
    fCoreValues.resize(fData.cores.size());
    for (size_t i = 0; i < fData.cores.size(); ++i) fCoreValues[i].Target(fData.cores[i], now, duration);
    double maximum = 1024;
    for (const auto& s : fData.downHistory) maximum = std::max(maximum, s.value);
    for (const auto& s : fData.upHistory) maximum = std::max(maximum, s.value);
    fNetworkScale.Target(maximum, now, duration);
}
void Dashboard::Pulse() {
    // Also detect display changes while paused; cached pixels at the old
    // density must not be stretched when the desktop scale changes.
    bigtime_t now = system_time();
    if (now - fScaleCheckTime >= 1000000) {
        fScaleCheckTime = now; UpdateDisplayScale();
    }
    if (fPaused || fOwner.IsMobile() || Window()->IsMinimized()
        || !(Window()->Workspaces() & (1u << current_workspace()))) return;
    fFrameTime = system_time();
    bigtime_t processTime = fData.processTime, diskTime = fData.diskTime;
    size_t coreCount = fData.cores.size();
    if (fSampler.Latest(fData)) {
        if (coreCount != fData.cores.size()) { Layout(); Invalidate(); }
        Retarget(fFrameTime);
        InvalidatePanel(fMemory); InvalidatePanel(fHardware);
        fOwner.UpdateSnapshot(processTime != fData.processTime, diskTime != fData.diskTime);
    } else if (now == fScaleCheckTime) {
        fOwner.UpdateSnapshot(false, false);
    }
    if (IsHidden()) return;
    // Show one observation interval behind collection so the advancing edge
    // can interpolate known data. Never scroll backwards on an interval change.
    bigtime_t cursor = std::min(fFrameTime - fSampler.Interval(), fData.time);
    bool scrolling = cursor > fGraphTime;
    if (scrolling) fGraphTime = cursor;
    if (scrolling || fCPUValue.Moving(fFrameTime)) {
        InvalidatePanel(fCPU);
        InvalidatePanel(fNetwork);
    }
    if (fMemoryValue.Moving(fFrameTime) || fSwapValue.Moving(fFrameTime)) InvalidatePanel(fMemory);
    if (fTemperatureValue.Moving(fFrameTime)) InvalidatePanel(fHardware);
}
void Dashboard::Draw(BRect update) {
    bigtime_t started = system_time();
    bool fresh = false;
    if (!fBuffer) {
        BRect pixels = DisplayScale::Pixels(Bounds(), fBufferScale);
        fBuffer = new BBitmap(pixels, B_BITMAP_ACCEPTS_VIEWS, B_RGB32);
        if (fBuffer->InitCheck() == B_OK) {
            fBufferView = new BView(pixels, "frame buffer", B_FOLLOW_NONE, B_WILL_DRAW);
            fBuffer->AddChild(fBufferView);
            fresh = true;
        } else { delete fBuffer; fBuffer = nullptr; }
    }
    if (fBuffer && fBuffer->Lock()) {
        fPainter = fBufferView;
        BRect paint = fresh ? Bounds() : update;
        BRect pixels = DisplayScale::Pixels(paint, fBufferScale);
        BRegion clip(pixels);
        fPainter->PushState(); fPainter->ConstrainClippingRegion(&clip);
        fPainter->SetHighColor(bg); fPainter->FillRect(pixels);
        // Keep clipping in device pixels in the parent state, then rasterize
        // fonts and geometry at native density using logical layout units.
        fPainter->SetLowColor(panel);
        Render(paint, fBufferScale);
        fPainter->PopState(); fPainter->Sync();
        fBuffer->Unlock(); fPainter = this;
        // Present a completed frame; the user never sees the intermediate
        // background clear, graph fill, text, and line drawing operations.
        // The window's update clip limits the copy. Using the full mapping
        // avoids rounding a different scale for each partial dirty rectangle.
        // Composited, the buffer goes into the window one to one, without
        // app_server scaling it, and by the GPU where that is faster.
        BView::DrawBitmap(fBuffer, fBuffer->Bounds(), Bounds(),
            CompositedDesktop() ? 0x00001000 /* B_DEVICE_PIXEL_BITMAP */ : 0);
    } else { fPainter = this; Render(update, 1); }
    ++fFrames;
    fDrawMs = (system_time() - started) / 1000.0;
}
void Dashboard::Render(BRect update, float density) {
    update = BRect(DocumentPoint(update.LeftTop()), DocumentPoint(update.RightBottom()));
    update.InsetBy(-1 / fLayoutScale, -1 / fLayoutScale);
    fPainter->PushState();
    float scale = density * fLayoutScale;
    fPainter->SetOrigin(0, -fScroll->Value() * scale);
    fPainter->SetScale(scale);
    fPainter->SetHighColor(bg); fPainter->FillRect(update);
    if (!fData.valid) {
        Text(14, 28, fData.error.empty() ? "Waiting for system data…" : fData.error, ink);
        fPainter->PopState();
        return;
    }
    if (update.Intersects(fCPU)) DrawCPU();
    if (update.Intersects(fMemory)) DrawMemory();
    if (update.Intersects(fNetwork)) DrawNetwork();
    if (update.Intersects(fHardware)) DrawHardware();
    fPainter->PopState();
}
void Dashboard::DrawCPU() {
    BRect r = fCPU;
    Section(r, "Processor", "Last 2 minutes");
    const std::string load = fData.cpuValid ? Metrics::Number(fCPUValue.At(fFrameTime)) + "%" : "—";
    Right(r.right, r.top + 49, load, ink, 22);
    FitText(r.left, r.top + 46, r.Width() - 88, fData.cpuName, muted, 12);

    int columns = fCoreColumns;
    int rows = std::max(1, (int(fData.cores.size()) + columns - 1) / columns);
    BRect graph(r.left + 34, r.top + 60, r.right, r.bottom - 47 - rows * 28);
    Graph(graph, fData.cpuHistory, 100, cyan);
    Right(graph.left - 4, graph.top + 9, "100%", muted, 11);
    Right(graph.left - 4, graph.bottom, "0%", muted, 11);
    Text(graph.left, graph.bottom + 14, "2 min ago", muted, 11);
    Right(graph.right, graph.bottom + 14, "Now", muted, 11);

    float cell = (r.Width() + 10) / columns;
    for (size_t i = 0; i < fData.cores.size(); ++i) {
        int column = i / rows, row = i % rows;
        float x = r.left + column * cell, y = graph.bottom + 34 + row * 28;
        double value = fCoreValues[i].At(fFrameTime);
        Text(x, y, "CPU " + std::to_string(i + 1), muted, 11);
        Right(x + cell - 10, y, fData.cpuValid ? Metrics::Number(value, 0) + "%" : "—", ink, 11);
        Bar(BRect(x, y + 4, x + cell - 10, y + 8), value, cyan);
    }
    std::string speed = fData.frequency > 0 ? Metrics::Number(fData.frequency / 1e9, 2) + " GHz" : "Clock unavailable";
    FitText(r.left, r.bottom - 5, r.Width(), speed + "  ·  " + std::to_string(fData.threads) + " threads", muted, 12);
}
void Dashboard::DrawMemory() {
    BRect r = fMemory;
    Section(r, "Memory", Metrics::Bytes(fData.totalMemory) + " total");
    uint64 used = fData.totalMemory - fData.availableMemory;
    Text(r.left, r.top + 49, Metrics::Bytes(used), ink, 22, true);
    Right(r.right, r.top + 49, Metrics::Number(Metrics::Percent(used, fData.totalMemory)) + "%", ink, 17);
    Text(r.left, r.top + 69, "In use", muted, 12);
    Bar(BRect(r.left, r.top + 79, r.right, r.top + 86), fMemoryValue.At(fFrameTime), purple);
    const char* labels[] = {"Available", "Cached pages", "Block cache", "Swap"};
    std::string values[] = {Metrics::Bytes(fData.availableMemory), Metrics::Bytes(fData.cache),
        Metrics::Bytes(fData.blockCache), Metrics::Bytes(fData.swapUsed) + " / " + Metrics::Bytes(fData.swapTotal)};
    for (int i = 0; i < 4; ++i) {
        float y = r.top + 110 + i * 25;
        Text(r.left, y, labels[i], muted, 12);
        Right(r.right, y, values[i], ink, 12);
    }
    Bar(BRect(r.left, r.top + 195, r.right, r.top + 200), fSwapValue.At(fFrameTime), purple);
    Text(r.left, r.bottom - 5, Metrics::Number(fData.faults, 0) + " page faults/s", muted, 12);
}
void Dashboard::DrawNetwork() {
    BRect r = fNetwork;
    Section(r, "Network", "All interfaces");
    float half = r.left + r.Width() / 2;
    FitText(r.left, r.top + 47, half - r.left - 6, "In  " + Metrics::Bytes(fData.down, true), ink, 15, true);
    FitText(half + 6, r.top + 47, r.right - half - 6, "Out  " + Metrics::Bytes(fData.up, true), ink, 15, true);
    double max = std::max(1024.0, fNetworkScale.At(fFrameTime));
    for (const auto& p : Animation::Graph(fData.downHistory, fGraphTime)) max = std::max(max, p.value);
    for (const auto& p : Animation::Graph(fData.upHistory, fGraphTime)) max = std::max(max, p.value);
    Graph(BRect(r.left, r.top + 58, half - 6, r.bottom - 71), fData.downHistory, max, green);
    Graph(BRect(half + 6, r.top + 58, r.right, r.bottom - 71), fData.upHistory, max, cyan);
    Text(r.left, r.bottom - 54, "Scale  0–" + Metrics::Bytes(max, true), muted, 11);
    if (fData.networks.empty()) { Text(r.left, r.bottom - 6, "No network interfaces", muted, 12); return; }
    fNetIndex %= fData.networks.size();
    const auto& n = fData.networks[fNetIndex];
    std::string label = n.name + "  ·  " + n.address + (n.link ? "  ·  connected" : "  ·  disconnected");
    FitText(r.left, r.bottom - 28, r.Width(), label, ink, 12);
    FitText(r.left, r.bottom - 6, r.Width(), "Received " + Metrics::Bytes(n.received)
        + "  ·  Sent " + Metrics::Bytes(n.sent) + "  ·  Errors " + std::to_string(n.errors), muted, 12);
}
void Dashboard::DrawHardware() {
    BRect r = fHardware;
    Section(r, "Hardware", "");
    Text(r.left, r.top + 46, "CPU temperature", muted, 12);
    Right(r.right, r.top + 46, fData.hasTemperature
        ? Metrics::Number(fTemperatureValue.At(fFrameTime)) + " °C" : "Unavailable", ink, 12);
    if (fData.hasTemperature)
        FitText(r.left, r.top + 66, r.Width(), fData.sensor, muted, 12);
    fPainter->SetHighColor(border);
    fPainter->StrokeLine(BPoint(r.left, r.top + 77), BPoint(r.right, r.top + 77));
    const GpuStats& g = fData.gpuStats;
    if (!g.valid) {
        FitText(r.left, r.top + 101, r.Width(), fGpu, ink, 12, true);
        Text(r.left, r.top + 127, "GPU load", muted, 12);
        Right(r.right, r.top + 127, "Unavailable", ink, 12);
        return;
    }
    // NVIDIA (nvidia_rm): the resource manager's own figures.
    std::string state = g.pstate >= 0 ? "P" + std::to_string(g.pstate) : "";
    if (g.hasClocks) state += (state.empty() ? "" : "  ") + Metrics::Number(g.graphicsMHz, 0) + " / " + Metrics::Number(g.memoryMHz, 0) + " MHz";
    BFont stateFont(be_plain_font); stateFont.SetSize(10);
    float stateWidth = state.empty() ? 0 : stateFont.StringWidth(state.c_str()) + 12;
    FitText(r.left + 16, r.top + 102, r.Width() - 32 - stateWidth, g.name.empty() ? fGpu : g.name, ink, 11, true);
    if (!state.empty()) Right(r.right - 16, r.top + 102, state, muted, 10);
    Text(r.left + 16, r.top + 128, g.hasLoad ? "GPU  " + Metrics::Number(g.load, 0) + "%" : "GPU  —", purple, 14, true);
    Graph(BRect(r.left + 112, r.top + 112, r.right - 16, r.top + 132), fData.gpuHistory, 100, purple, false);
    std::string detail;
    auto add = [&](const std::string& part) { detail += (detail.empty() ? "" : "  •  ") + part; };
    if (g.hasMemory) add("VRAM " + Metrics::Bytes(g.memoryUsed) + " / " + Metrics::Bytes(g.memoryTotal));
    if (g.hasTemperature) add(Metrics::Number(g.temperature, 0) + " °C");
    if (g.hasPower) add(Metrics::Number(g.watts, g.watts < 10 ? 1 : 0) + " W");
    if (g.hasLoad && (g.encoder > 0 || g.decoder > 0))
        add("enc " + Metrics::Number(g.encoder, 0) + "%  dec " + Metrics::Number(g.decoder, 0) + "%");
    FitText(r.left + 16, r.bottom - 13, r.Width() - 32, detail, muted, 10);
}
void Dashboard::GetState(BMessage& state) const {
    state.AddBool("paused", fPaused);
    state.AddInt32("network_index", fNetIndex);
    state.AddInt64("frames", fFrames); state.AddInt64("graph_time", fGraphTime);
    state.AddInt64("process_time", fData.processTime); state.AddInt64("sample_time", fData.time);
    state.AddDouble("cpu_display", fCPUValue.At(fFrameTime)); state.AddDouble("cpu_sample", fData.cpu);
    state.AddDouble("draw_ms", fDrawMs); state.AddDouble("sample_ms", fData.sampleMs);
    state.AddBool("buffered", fBuffer != nullptr);
    state.AddDouble("render_scale", fBufferScale);
    state.AddDouble("layout_scale", fLayoutScale);
    state.AddBool("scrollable", !fScroll->IsHidden(fScroll));
    state.AddInt32("scroll_y", int32(fScroll->Value()));
    state.AddInt32("buffer_width", fBuffer ? fBuffer->Bounds().IntegerWidth() + 1 : 0);
    state.AddInt32("buffer_height", fBuffer ? fBuffer->Bounds().IntegerHeight() + 1 : 0);
    state.AddInt32("view_width", Bounds().IntegerWidth() + 1);
    state.AddInt32("view_height", Bounds().IntegerHeight() + 1);
    state.AddInt64("sequence", fData.sequence); state.AddInt64("interval", fSampler.Interval());
}
void Dashboard::TogglePause() {
    fPaused = !fPaused;
    if (!fPaused) Pulse();
    Invalidate();
}

void MonitorWindow::Help() {
    new InformationWindow(this, "AirTop",
        "Space   Pause or resume\n/   Find a process\nEscape   Clear the filter\n"
        "C, M, I, N, T   Sort by CPU, memory, team ID, name or threads\n"
        "Return   Show details for the selected process\n+ or −   Cycle the sampling interval\n\n"
        "Activity graphs show the last two minutes. CPU totals are averaged across enabled cores. "
        "A process using several cores can exceed 100%. Resident areas include shared pages. "
        "Memory in use is total memory minus the kernel’s available memory.", "Close");
}
void MonitorWindow::Details() {
    const Process* selected = fProcesses->Selected();
    if (!selected) return;
    const auto& p = *selected;
    std::string details = p.name + "\n\nTeam ID: " + std::to_string(p.id) + "\nCPU: " + Metrics::Number(p.cpu) + "% (100% per core)\nResident areas: " + Metrics::Bytes(p.resident) + "\nVirtual areas: " + Metrics::Bytes(p.virtualSize) + "\nThreads: " + std::to_string(p.threads) + "\nMain thread priority: " + std::to_string(p.priority) + "\nUser ID: " + std::to_string(p.uid) + "\n\nCommand (as reported by Haiku):\n" + p.command;
    new InformationWindow(this, "Process details", details.c_str(), "Close");
}
void Dashboard::NextNetwork() {
    if (!fData.networks.empty()) {
        fNetIndex = (fNetIndex + 1) % fData.networks.size();
        InvalidatePanel(fNetwork);
    }
}

void Dashboard::MouseDown(BPoint point) {
    MakeFocus();
    if (fNetwork.Contains(DocumentPoint(point))) NextNetwork();
}
void Dashboard::MessageReceived(BMessage* message) {
    if (message->what == B_MOUSE_WHEEL_CHANGED) {
        float delta = message->GetFloat("be:wheel_delta_y", 0);
        fScroll->SetValue(fScroll->Value() + delta * 36);
        return;
    }
    BView::MessageReceived(message);
    if (message->what == B_COLORS_UPDATED) {
        UpdateColors();
        Invalidate();
    } else if (message->what == B_FONTS_UPDATED) {
        Layout();
        Invalidate();
    }
}
MonitorWindow::MonitorWindow(Sampler& sampler, AuxPanel* panel, bool quitsApp)
    : BWindow(InitialFrame(), "AirTop", B_TITLED_WINDOW, B_ASYNCHRONOUS_CONTROLS), fSampler(sampler), fAuxPanel(panel), fQuitsApp(quitsApp) {
    fSampler.SetProcessDetailsEnabled(true);
    auto* bar = new BMenuBar("menu");
    auto* menu = new BMenu("AirTop");
    menu->AddItem(new BMenuItem("About AirTop…", new BMessage(B_ABOUT_REQUESTED)));
    menu->AddSeparatorItem();
    menu->AddItem(new BMenuItem("Quit", new BMessage(B_QUIT_REQUESTED), 'Q'));
    bar->AddItem(menu);
    auto* view = new BMenu("View");
    fPauseItem = new BMenuItem("Pause", new BMessage(kPause), 'P');
    view->AddItem(fPauseItem);
    view->AddItem(new BMenuItem("Change sampling interval", new BMessage(kSpeed), 'R'));
    fNetworkItem = new BMenuItem("Next network interface", new BMessage(kNextNetwork));
    view->AddItem(fNetworkItem);
    view->AddItem(new BMenuItem("Keyboard shortcuts…", new BMessage(kHelp)));
    view->AddSeparatorItem();
    fAuxItem = new BMenuItem("Show on auxiliary display", new BMessage(kAuxPanel));
    view->AddItem(fAuxItem);
    bar->AddItem(view);

    fDesktop = new BGroupView("Desktop", B_VERTICAL, 0);
    fDesktop->SetResizingMode(B_FOLLOW_ALL);
    fDesktop->ResizeTo(Bounds().Width(), Bounds().Height());
    fHost = new BStringView("Computer", "");
    fHost->SetTruncation(B_TRUNCATE_END);
    fHost->SetExplicitMinSize(BSize(0, B_SIZE_UNSET));
    fHost->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
    fPause = new BButton("Pause monitoring", "Pause", new BMessage(kPause));
    fInterval = new BPopUpMenu("Sampling interval");
    const char* labels[] = {"250 ms", "500 ms", "1 s", "2 s"};
    for (int i = 0; i < 4; ++i) {
        auto* action = new BMessage(kChooseInterval);
        action->AddInt64("interval", kIntervals[i]);
        fInterval->AddItem(new BMenuItem(labels[i], action));
    }
    auto* interval = new BMenuField("Interval", "Interval:", fInterval);
    interval->SetExplicitMaxSize(BSize(interval->PreferredSize().Width(), B_SIZE_UNSET));
    fTabs = new BTabView("Pages", B_WIDTH_FROM_LABEL);
    fDashboard = new Dashboard(fSampler, *this);
    fTabs->AddTab(fDashboard);

    auto* processes = new BGroupView("Processes", B_VERTICAL);
    fFilter = new BTextControl("Filter", "Filter:", "", nullptr);
    fFilter->SetModificationMessage(new BMessage(kFilter));
    fFilter->TextView()->SetMaxBytes(1024);
    fFilter->SetToolTip("Filter by process name, command or team ID");
    fProcesses = new ProcessTable();
    fProcesses->SetSelectionMessage(new BMessage(kSelection));
    fProcesses->SetInvocationMessage(new BMessage(kDetails));
    fDetails = new BButton("Process details", "Details…", new BMessage(kDetails));
    fDetails->SetEnabled(false);
    fCount = new BStringView("Process count", "");
    BLayoutBuilder::Group<>(processes).SetInsets(B_USE_DEFAULT_SPACING)
        .Add(fFilter).Add(fProcesses, 1)
        .AddGroup(B_HORIZONTAL).Add(fCount).AddGlue().Add(fDetails);
    fTabs->AddTab(processes);
    auto* volumes = new BGroupView("Volumes", B_VERTICAL);
    fVolumes = new VolumeTable();
    BLayoutBuilder::Group<>(volumes).SetInsets(B_USE_DEFAULT_SPACING).Add(fVolumes);
    fTabs->AddTab(volumes);
#if __has_include(<SceneView.h>)
    if (BScene3D::SceneView::Available()) {
        auto* history = new BGroupView("3D history", B_VERTICAL, 0);
        auto* legend = new BStringView("Sample", "Waiting for CPU samples…");
        legend->SetTruncation(B_TRUNCATE_END);
        legend->SetExplicitMinSize(BSize(0, B_SIZE_UNSET));
        fCoreScene = new CoreScene(legend);
        fCoreScene->SetToolTip("Drag to rotate. Scroll to zoom. Click a bar to inspect it.");
        BLayoutBuilder::Group<>(history).Add(fCoreScene, 1)
            .AddGroup(B_HORIZONTAL).SetInsets(B_USE_HALF_ITEM_INSETS)
                .Add(legend, 1).Add(new BButton("reset", "Reset view", new BMessage('3rst'))).End();
        fTabs->AddTab(history);
        view->AddItem(new BMenuItem("3D CPU history", new BMessage('3cpu'), '3'));
    }
#endif

    fStatus = new BStringView("Sampling status", "Waiting for system data…");
    fStatus->SetTruncation(B_TRUNCATE_END);
    fStatus->SetExplicitMinSize(BSize(0, B_SIZE_UNSET));
    fStatus->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
    BLayoutBuilder::Group<>(fDesktop).Add(bar)
        .AddGroup(B_HORIZONTAL).GetLayout(&fHeader)
            .SetInsets(B_USE_DEFAULT_SPACING, B_USE_HALF_ITEM_SPACING,
                B_USE_DEFAULT_SPACING, B_USE_HALF_ITEM_SPACING)
            .Add(fHost, 1)
            .AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING, 0).GetLayout(&fSamplingControls)
                .Add(interval).Add(fPause)
            .End()
        .End()
        .Add(fTabs, 1)
        .AddGroup(B_HORIZONTAL).SetInsets(B_USE_DEFAULT_SPACING, B_USE_HALF_ITEM_SPACING,
            B_USE_DEFAULT_SPACING, B_USE_HALF_ITEM_SPACING).Add(fStatus).End();
    AddChild(fDesktop);
    fProcesses->SetTarget(this);
    fInterval->SetTargetForItems(this);
    fDashboard->MakeFocus();
    BMessage settings; BFile file(SettingsPath().Path(), B_READ_ONLY); BRect saved;
    if (settings.Unflatten(&file) == B_OK) {
        if (settings.FindRect("frame", &saved) == B_OK && saved.Width() > 0 && saved.Height() > 0
            && std::isfinite(saved.left) && std::isfinite(saved.top)
            && std::isfinite(saved.Width()) && std::isfinite(saved.Height())) {
            MoveTo(saved.LeftTop());
            ResizeTo(saved.Width(), saved.Height());
        }
        int64 interval; if (settings.FindInt64("interval", &interval) == B_OK && (interval == 500000 || interval == 1000000 || interval == 2000000 || interval == 250000)) fSampler.SetInterval(interval);
    }
    UpdateControls();
    SetSizeLimits(std::max(319.f, fDesktop->MinSize().Width()), 32767, 239, 32767);
    MoveOnScreen(B_MOVE_IF_PARTIALLY_OFFSCREEN);
    SetPulseRate(33333); fSampler.Start();
    BMobileKit::PrepareWindow(this, [this](bool mobile) { SetMobile(mobile); });
    Show();
}
void MonitorWindow::SetMobile(bool mobile) {
    if (mobile == fIsMobile) return;
    fIsMobile = mobile;
    if (mobile) {
        fFitRestoredFrame = false;
        fDesktopFrame = Frame();
        if (fMobile == nullptr) {
            // A layout view under the window's frame-based views.
            fMobile = new MobileMonitor(fSampler);
            fMobile->SetResizingMode(B_FOLLOW_ALL);
            fMobile->MoveTo(0, 0); fMobile->ResizeTo(Bounds().Width(), Bounds().Height());
            AddChild(fMobile);
        } else fMobile->Show();
        fDesktop->Hide();
        SetSizeLimits(0, 32767, 0, 32767);
        fMobile->SetActive(true);
    } else {
        if (fMobile != nullptr) { fMobile->SetActive(false); fMobile->Hide(); }
        fDesktop->Show();
        SetSizeLimits(std::max(319.f, fDesktop->MinSize().Width()), 32767, 239, 32767);
        UpdateControls();
        fFitRestoredFrame = true;
        fDashboard->MakeFocus();
    }
    UpdatePauseEffect();
}
void MonitorWindow::LayoutHeader(float width) {
    float left, right;
    fHeader->GetInsets(&left, nullptr, &right, nullptr);
    float required = left + right + fHeader->Spacing() + fSamplingControls->MinSize().width
        + ceilf(fHost->StringWidth(fHost->Text())) + 2;
    fHeader->SetOrientation(width >= required ? B_HORIZONTAL : B_VERTICAL);
}

void MonitorWindow::FrameResized(float width, float height) {
    BWindow::FrameResized(width, height);
    if (fHeader) LayoutHeader(width);
}

void MonitorWindow::ScreenChanged(BRect frame, color_space depth) {
    BWindow::ScreenChanged(frame, depth);
    if (!fIsMobile) MoveOnScreen(B_MOVE_IF_PARTIALLY_OFFSCREEN);
}

void MonitorWindow::MenusBeginning() {
    fNetworkItem->SetEnabled(fDashboard->Data().networks.size() > 1);
    fAuxItem->SetEnabled(fAuxPanel != nullptr && (fAuxPanel->IsRunning() || BAuxDisplay::CountDisplays() > 0));
    fAuxItem->SetMarked(fAuxPanel != nullptr && fAuxPanel->IsRunning());
}
bool MonitorWindow::QuitRequested() {
    fSampler.SetProcessDetailsEnabled(false);
    BMessage settings; settings.AddRect("frame", fIsMobile ? fDesktopFrame : Frame()); settings.AddInt64("interval", fSampler.Interval());
    BFile file(SettingsPath().Path(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE); settings.Flatten(&file);
    if (fQuitsApp) be_app->PostMessage(B_QUIT_REQUESTED);
    return true;
}
BHandler* MonitorWindow::ResolveSpecifier(BMessage* message, int32 index, BMessage* specifier, int32 form, const char* property) {
    if (strcmp(property, "MonitorState") == 0) return this;
    return BWindow::ResolveSpecifier(message, index, specifier, form, property);
}
status_t MonitorWindow::GetSupportedSuites(BMessage* message) {
    static property_info properties[] = {
        {"MonitorState", {B_GET_PROPERTY, 0}, {B_DIRECT_SPECIFIER, 0}, "Read current monitor display state", 0, {B_MESSAGE_TYPE}, {}, {}},
        {nullptr, {0}, {0}, nullptr, 0, {0}, {}, {}}
    };
    BPropertyInfo info(properties); message->AddString("suites", "suite/vnd.AirOS-AirTop"); message->AddFlat("messages", &info);
    return BWindow::GetSupportedSuites(message);
}
void MonitorWindow::MessageReceived(BMessage* message) {
    // MobileShell sends the original desktop frame after switching the look
    // back. The display may have shrunk while the touch view was active.
    if (fFitRestoredFrame && message->what == B_SET_PROPERTY) {
        BMessage specifier;
        const char* property;
        if (message->GetCurrentSpecifier(nullptr, &specifier, nullptr, &property) == B_OK
            && strcmp(property, "Frame") == 0) {
            fFitRestoredFrame = false;
            BWindow::MessageReceived(message);
            MoveOnScreen(B_MOVE_IF_PARTIALLY_OFFSCREEN);
            return;
        }
    }
    if (message->what == B_GET_PROPERTY) {
        BMessage specifier; const char* property; int32 index, form;
        if (message->GetCurrentSpecifier(&index, &specifier, &form, &property) == B_OK && strcmp(property, "MonitorState") == 0) {
            BMessage reply(B_REPLY), state; fDashboard->GetState(state);
            bool descending;
            state.AddInt32("sort", fProcesses->SortKey(descending));
            state.AddBool("descending", descending);
            state.AddBool("focused", CurrentFocus() != nullptr);
            state.AddBool("filtering", CurrentFocus() == fFilter->TextView());
            state.AddString("filter", fFilter->Text());
            state.AddInt32("rows", fProcesses->CountRows());
            state.AddInt32("selected", fProcesses->Selected() ? fProcesses->Selected()->id : -1);
            state.AddInt32("offset", std::max(0, fProcesses->IndexOf(fProcesses->RowAt(fProcesses->ScrollView()->Bounds().LeftTop()))));
            state.AddInt32("disk_offset", std::max(0, fVolumes->IndexOf(fVolumes->RowAt(fVolumes->ScrollView()->Bounds().LeftTop()))));
            state.AddInt32("page", fTabs->Selection());
            reply.AddMessage("result", &state); reply.AddInt32("error", B_OK); message->SendReply(&reply); return;
        }
    }
    switch (message->what) {
        case kShowMonitor: Activate(); break;
        case BMobileKit::B_MOBILE_VIEW_CHANGED: SetMobile(message->GetBool("mobile", false)); break;
        case kMobileQuitConfirmed: case kMobileKillConfirmed: case kMobileIntervalChosen:
            if (fMobile != nullptr) fMobile->MessageReceived(message);
            break;
#if __has_include(<SceneView.h>)
        case '3cpu':
            if (fCoreScene && !fIsMobile) { fTabs->Select(3); fCoreScene->MakeFocus(); }
            break;
        case '3rst':
            if (fCoreScene) fCoreScene->Reset();
            break;
#endif
        case kPause:
            fDashboard->TogglePause();
            UpdateControls();
            UpdatePauseEffect(true);
            break;
        case kSpeed: {
            auto interval = fSampler.Interval();
            auto next = std::find(std::begin(kIntervals), std::end(kIntervals), interval);
            fSampler.SetInterval(next == std::end(kIntervals) || ++next == std::end(kIntervals)
                ? kIntervals[0] : *next);
            UpdateControls();
            break;
        }
        case kChooseInterval: fSampler.SetInterval(message->GetInt64("interval", 250000)); UpdateControls(); break;
        case kNextNetwork: fTabs->Select(kActivity); fDashboard->NextNetwork(); break;
        case kFilter: UpdateProcesses(); break;
        case kSelection: fDetails->SetEnabled(fProcesses->Selected() != nullptr); break;
        case kDetails: Details(); break;
        case kHelp: case B_ABOUT_REQUESTED: Help(); break;
        case kAuxPanel:
            if (fAuxPanel == nullptr) break;
            if (fAuxPanel->IsRunning()) fAuxPanel->Stop(); else fAuxPanel->Start();
            fAuxItem->SetMarked(fAuxPanel->IsRunning());
            break;
        default: BWindow::MessageReceived(message);
    }
}

void MonitorWindow::UpdateProcesses() {
    fProcesses->Refresh(fDashboard->Data().processes, fFilter->Text());
    int32 rows = fProcesses->CountRows();
    std::string count = rows == 0 && fFilter->Text()[0] ? "No matching processes"
        : std::to_string(rows) + (rows == 1 ? " process" : " processes");
    fCount->SetText(count.c_str());
    fDetails->SetEnabled(fProcesses->Selected() != nullptr);
}

void MonitorWindow::UpdateSnapshot(bool processesChanged, bool disksChanged) {
    const auto& data = fDashboard->Data();
#if __has_include(<SceneView.h>)
    if (fCoreScene) fCoreScene->Update(data);
#endif
    if (processesChanged) UpdateProcesses();
    if (disksChanged) fVolumes->Refresh(data.disks);
    std::string host = data.host;
    if (!data.cores.empty()) host += "  ·  " + std::to_string(data.cores.size()) + " CPUs";
    if (host != fHost->Text()) {
        fHost->SetText(host.c_str());
        fHost->SetToolTip(host.c_str());
        LayoutHeader(Bounds().Width());
    }
    if (!data.valid) return;
    auto seconds = data.time / 1000000;
    char uptime[64];
    snprintf(uptime, sizeof(uptime), "Up %lldd %02lldh %02lldm", (long long)(seconds / 86400),
        (long long)(seconds / 3600 % 24), (long long)(seconds / 60 % 60));
    std::string status = fDashboard->Paused() ? "Paused" : system_time() - data.time > 10000000
        ? "Sample delayed" : "Monitoring";
    status += "  ·  " + std::string(uptime) + "  ·  " + data.os;
    if (status != fStatus->Text()) {
        fStatus->SetText(status.c_str());
        fStatus->SetToolTip(status.c_str());
    }
}

// Mute the colors of frozen data while leaving the status and Resume
// control unchanged. All desktop pages share this viewport.
void MonitorWindow::UpdatePauseEffect(bool animate) {
#if __has_include(<WindowEffects.h>)
    static auto setEffects = (decltype(&set_window_effects))dlsym(RTLD_DEFAULT, "set_window_effects");
    if (!setEffects) return;
    bool paused = !fIsMobile && fDashboard->Paused();
    if (!paused && !fPausedArea.IsValid()) return;
    if (!paused && !animate) {
        setEffects(this, nullptr, 0);
        fPausedArea = BRect();
        return;
    }
    BView* pages = fTabs->ContainerView();
    BRect area = ConvertFromScreen(pages->ConvertToScreen(pages->Bounds()));
    if (!area.IsValid() || (!animate && area == fPausedArea)) return;
    window_effect effect;
    effect.frame = effect.initialFrame = area;
    auto muted = window_color_matrix::Saturation(0.3f);
    if (paused) effect.color = muted;
    else effect.initialColor = muted;
    effect.duration = animate ? 160000 : 0;
    if (setEffects(this, &effect, 1) == B_OK)
        fPausedArea = paused ? area : BRect();
#endif
}

void MonitorWindow::UpdateControls() {
    const char* label = fDashboard->Paused() ? "Resume" : "Pause";
    fPause->SetLabel(label);
    LayoutHeader(Bounds().Width());
    fPauseItem->SetLabel(label);
    for (int i = 0; i < 4; ++i)
        if (fSampler.Interval() == kIntervals[i]) fInterval->ItemAt(i)->SetMarked(true);
    UpdateSnapshot(false, false);
}

void MonitorWindow::ShowProcesses() {
    fTabs->Select(kProcesses);
    fProcesses->MakeFocus();
}

void MonitorWindow::DispatchMessage(BMessage* message, BHandler* handler) {
    bool keyDown = message->what == B_KEY_DOWN || message->what == B_UNMAPPED_KEY_DOWN;
    if (!fIsMobile && keyDown && fFilter && !(message->GetInt32("modifiers", 0)
            & (B_COMMAND_KEY | B_CONTROL_KEY | B_OPTION_KEY))) {
        if (message->GetInt32("key", 0) == B_F1_KEY) { Help(); return; }
        const char* bytes = message->GetString("bytes", "");
        const char key = bytes[0];
        bool editing = CurrentFocus() == fFilter->TextView();
        if (key == B_ESCAPE && (editing || fFilter->Text()[0])) {
            fFilter->SetText("");
            UpdateProcesses();
            ShowProcesses();
            return;
        }
        if (editing && key == B_ENTER) { ShowProcesses(); return; }
        if (!editing && key == '/') {
            fTabs->Select(kProcesses);
            fFilter->MakeFocus();
            fFilter->TextView()->SelectAll();
            return;
        }
        // Let controls handle their native activation and navigation keys.
        // Only the activity canvas and process rows interpret single-key commands.
        bool monitoring = CurrentFocus() == fDashboard || CurrentFocus() == fProcesses
            || CurrentFocus() == fProcesses->ScrollView();
#if __has_include(<SceneView.h>)
        if (fCoreScene && handler == fCoreScene && key == ' ') {
            PostMessage(kPause);
            return;
        }
#endif
        if (monitoring && !editing) {
            if (key == ' ') { PostMessage(kPause); return; }
            if (key == '+' || key == '-') { PostMessage(kSpeed); return; }
            const char* shortcuts = "cmint";
            const char* sort = key ? strchr(shortcuts, std::tolower(static_cast<unsigned char>(key))) : nullptr;
            if (sort) {
                ShowProcesses();
                fProcesses->SortBy(sort - shortcuts);
                return;
            }
            if (key == B_HOME || key == B_END) {
                ShowProcesses();
                auto* row = fProcesses->RowAt(key == B_HOME ? 0 : fProcesses->CountRows() - 1);
                if (row) {
                    fProcesses->DeselectAll();
                    fProcesses->SetFocusRow(row, true);
                    fProcesses->ScrollTo(row);
                }
                return;
            }
            if ((key == B_PAGE_UP || key == B_PAGE_DOWN
                    || key == B_DOWN_ARROW || key == B_UP_ARROW) && fTabs->Selection() != kProcesses) {
                ShowProcesses();
                handler = CurrentFocus();
            }
        }
    }
    bool layout = message->what == B_LAYOUT_WINDOW || message->what == B_WINDOW_RESIZED;
    BWindow::DispatchMessage(message, handler);
    if (layout && fDashboard->Paused() && !fIsMobile) UpdatePauseEffect();
}
