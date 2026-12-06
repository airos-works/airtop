#include "MobileMonitor.h"
#include "Metrics.h"
#include "Theme.h"
#include <CardLayout.h>
#include <CardView.h>
#include <LayoutBuilder.h>
#include <MobileKit.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <PopUpMenu.h>
#include <Screen.h>
#include <ScrollBar.h>
#include <Window.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <strings.h>

namespace mk = BMobileKit;

namespace {
constexpr uint32 kTick = 'mtik', kSectionChanged = 'msec', kSortChanged = 'msrt',
    kSearchChanged = 'msch', kPauseTapped = 'mpau', kIntervalTapped = 'mint',
    kProcessTapped = 'mprc', kBackTapped = 'mbck', kQuitTapped = 'mqut',
    kKillTapped = 'mkil', kPopPage = 'mpop';
constexpr bigtime_t kTickInterval = 200000;

const char* const kSectionNames[] = {"CPU", "Memory", "Processes", "Disks", "Network", "System"};
const char* const kSortNames[] = {"CPU", "Memory", "Name"};

void SetVisible(BView* view, bool visible) {
    if (view->IsHidden(view) == visible) {
        if (visible) view->Show();
        else view->Hide();
    }
}

template<size_t N>
BMenuField* ChoiceMenu(const char* name, const char* const (&labels)[N], uint32 what) {
    auto* menu = new BPopUpMenu(name);
    for (size_t i = 0; i < N; ++i) {
        auto* message = new BMessage(what);
        message->AddInt32("choice", i);
        menu->AddItem(new BMenuItem(labels[i], message));
    }
    menu->ItemAt(0)->SetMarked(true);
    return new BMenuField(name, nullptr, menu);
}

std::string Duration(bigtime_t micros) {
    int64 seconds = micros / 1000000, days = seconds / 86400;
    char text[64];
    if (days > 0) snprintf(text, sizeof(text), "%lld d %lld h", (long long)days, (long long)(seconds % 86400 / 3600));
    else snprintf(text, sizeof(text), "%lld h %02lld min", (long long)(seconds / 3600), (long long)(seconds % 3600 / 60));
    return text;
}

std::string Interval(bigtime_t interval) {
    char text[32];
    snprintf(text, sizeof(text), interval < 1000000 ? "%.2g s" : "%.0f s", interval / 1e6);
    return text;
}

// One row of a table that is updated in place while its shape stays the same.
struct Row {
    std::string title, detail;
    bool header = false, destructive = false;
    mk::RowAccessory accessory = mk::B_ROW_NO_ACCESSORY;
    uint32 what = 0;
};

void SetRows(mk::TableView* table, const std::vector<Row>& rows, bool resetScroll = false) {
    bool same = table->CountItems() == int32(rows.size());
    for (size_t i = 0; same && i < rows.size(); ++i) {
        mk::TableRow* row = table->RowAt(i);
        same = row != nullptr && row->IsHeader() == rows[i].header && row->Accessory() == rows[i].accessory;
    }
    if (same) {
        for (size_t i = 0; i < rows.size(); ++i) {
            mk::TableRow* row = table->RowAt(i);
            if (rows[i].title != row->Title() || rows[i].detail != row->Detail()) {
                row->SetTitle(rows[i].title.c_str()); row->SetDetail(rows[i].detail.c_str());
                table->InvalidateItem(i);
            }
        }
        if (resetScroll && table->ScrollBar(B_VERTICAL)) table->ScrollBar(B_VERTICAL)->SetValue(0);
        return;
    }
    BScrollBar* bar = table->ScrollBar(B_VERTICAL);
    float scroll = bar && !resetScroll ? bar->Value() : 0;
    table->RemoveRows();
    for (const Row& spec : rows) {
        auto* row = new mk::TableRow(spec.title.c_str(), spec.detail.empty() ? nullptr : spec.detail.c_str(),
            spec.what ? new BMessage(spec.what) : nullptr);
        row->SetHeader(spec.header); row->SetAccessory(spec.accessory); row->SetDestructive(spec.destructive);
        table->AddItem(row);
    }
    if (bar) bar->SetValue(scroll);
}

Row Header(const std::string& title) { Row row; row.title = title; row.header = true; return row; }
Row Value(const std::string& title, const std::string& detail) { Row row; row.title = title; row.detail = detail; return row; }
}

// A dark card after AirTop's dashboard panels: a title and a large value, an
// optional two-minute graph across the whole width and optional bars (one
// per core, or one per volume with its name).
class GraphCard : public BView {
public:
    struct Series { const std::deque<Animation::Sample>* history; rgb_color color; };
    struct BarValue { std::string label, value; double percent; };

    GraphCard(const char* name, rgb_color color, bool graph)
        : BView(name, B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE | B_FRAME_EVENTS), fColor(color), fGraph(graph) {
        SetViewColor(B_TRANSPARENT_COLOR);
        UpdateHeight();
    }
    void SetText(const std::string& title, const std::string& value, const std::string& subtitle) {
        if (title == fTitle && value == fValue && subtitle == fSubtitle) return;
        fTitle = title; fValue = value; fSubtitle = subtitle; Invalidate();
    }
    void SetSeries(std::vector<Series> series, double maximum, bigtime_t right) {
        fSeries = std::move(series); fMaximum = maximum; fRight = right; Invalidate();
    }
    void SetCores(const std::vector<double>& cores) { fCores = cores; UpdateHeight(); Invalidate(); }
    void SetBars(const std::vector<BarValue>& bars) {
        size_t old = fBars.size(); fBars = bars;
        if (old != bars.size()) UpdateHeight();
        Invalidate();
    }
    void SetTall(bool tall) { if (tall != fTall) { fTall = tall; UpdateHeight(); } }
    void SetGraphShown(bool shown) { if (shown != fGraph) { fGraph = shown; UpdateHeight(); Invalidate(); } }

    void Draw(BRect) override {
        BRect bounds = Bounds();
        SetHighColor(Theme::bg); FillRect(bounds);
        float pad = Pad(), size = be_plain_font->Size();
        BRect card = bounds.InsetByCopy(pad / 2, pad / 2);
        SetHighColor(Theme::panel); FillRoundRect(card, 8, 8);
        SetHighColor(Theme::border); StrokeRoundRect(card, 8, 8);
        SetDrawingMode(B_OP_ALPHA);
        BFont font(be_bold_font); font.SetSize(size); SetFont(&font);
        font_height fh; font.GetHeight(&fh);
        float x = card.left + pad, y = card.top + pad + fh.ascent;
        SetHighColor(Theme::muted); DrawString(fTitle.c_str(), BPoint(x, y));
        BFont big(be_bold_font); big.SetSize(size * 2); SetFont(&big);
        font_height bh; big.GetHeight(&bh);
        SetHighColor(fColor);
        DrawString(fValue.c_str(), BPoint(card.right - pad - big.StringWidth(fValue.c_str()), card.top + pad + bh.ascent));
        BFont plain(be_plain_font); SetFont(&plain);
        SetHighColor(Theme::ink);
        BString subtitle(fSubtitle.c_str());
        plain.TruncateString(&subtitle, B_TRUNCATE_END, card.Width() - pad * 3 - big.StringWidth(fValue.c_str()));
        DrawString(subtitle.String(), BPoint(x, y + fh.ascent + fh.descent + 4));
        float top = card.top + pad + bh.ascent + bh.descent + pad / 2;
        if (fGraph) {
            BRect graph(card.left + pad, top, card.right - pad, top + GraphHeight());
            DrawGraph(graph);
            top = graph.bottom + pad;
        }
        if (!fCores.empty()) {
            float cell = (card.Width() - pad * 2) / fCores.size();
            float gap = std::min(3.f, cell / 3), width = cell - gap;
            BRect bar(card.left + pad, top, card.left + pad + width, top + CoreHeight());
            for (double value : fCores) {
                SetHighColor(Theme::faint); FillRect(bar);
                BRect fill = bar; fill.top = bar.bottom - bar.Height() * std::clamp(value, 0.0, 100.0) / 100;
                SetHighColor(fColor); FillRect(fill);
                bar.OffsetBy(width + gap, 0);
            }
            top += CoreHeight() + pad;
        }
        for (const auto& bar : fBars) {
            BString label(bar.label.c_str());
            plain.TruncateString(&label, B_TRUNCATE_END,
                std::max(0.f, card.Width() - pad * 3 - plain.StringWidth(bar.value.c_str())));
            SetHighColor(Theme::ink); DrawString(label.String(), BPoint(x, top + fh.ascent));
            SetHighColor(Theme::muted);
            DrawString(bar.value.c_str(), BPoint(card.right - pad - plain.StringWidth(bar.value.c_str()), top + fh.ascent));
            BRect track(x, top + fh.ascent + fh.descent + 4, card.right - pad, top + fh.ascent + fh.descent + 12);
            SetHighColor(Theme::faint); FillRoundRect(track, 3, 3);
            BRect fill = track; fill.right = track.left + track.Width() * std::clamp(bar.percent, 0.0, 100.0) / 100;
            SetHighColor(bar.percent > 90 ? Theme::pink : fColor); FillRoundRect(fill, 3, 3);
            top += BarHeight();
        }
        SetDrawingMode(B_OP_COPY);
    }

private:
    float Pad() const { return ceilf(be_plain_font->Size()); }
    float GraphHeight() const { return mk::TargetSize() * (fTall ? 4 : 2.8f); }
    float CoreHeight() const { return mk::TargetSize() * 0.8f; }
    float BarHeight() const { return ceilf(be_plain_font->Size() * 3); }
    void UpdateHeight() {
        float size = be_plain_font->Size(), pad = Pad();
        float height = pad * 2 + size * 2.6f + pad / 2 + pad;
        if (fGraph) height += GraphHeight() + pad;
        if (!fCores.empty()) height += CoreHeight() + pad;
        height += fBars.size() * BarHeight();
        height = ceilf(height);
        if (ExplicitMinSize().height == height) return;
        SetExplicitMinSize(BSize(0, height)); SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, height));
        ResetLayoutInvalidation(); InvalidateLayout();
    }
    void DrawGraph(BRect graph) {
        SetHighColor(Theme::bg); FillRect(graph);
        SetHighColor(Theme::faint);
        for (int i = 1; i < 4; ++i) StrokeLine(BPoint(graph.left, graph.top + graph.Height() * i / 4), BPoint(graph.right, graph.top + graph.Height() * i / 4));
        double maximum = fMaximum;
        if (maximum <= 0) {
            maximum = 1024;
            for (const auto& series : fSeries) for (const auto& s : *series.history) maximum = std::max(maximum, s.value);
            maximum *= 1.15;
        }
        for (const auto& series : fSeries) {
            auto points = Animation::Graph(*series.history, fRight);
            if (points.size() < 2) continue;
            std::vector<BPoint> line;
            for (const auto& p : points)
                line.push_back(BPoint(graph.left + p.x * graph.Width(),
                    graph.bottom - graph.Height() * std::clamp(p.value / maximum, 0.0, 1.0)));
            std::vector<BPoint> area(line);
            area.push_back(BPoint(line.back().x, graph.bottom)); area.push_back(BPoint(line.front().x, graph.bottom));
            rgb_color fill = series.color; fill.alpha = 60;
            SetHighColor(fill); FillPolygon(area.data(), area.size());
            SetHighColor(series.color); SetPenSize(2);
            StrokePolygon(line.data(), line.size(), false);
            SetPenSize(1);
        }
        SetHighColor(Theme::border); StrokeRect(graph);
    }

    rgb_color fColor; bool fGraph, fTall = false;
    std::string fTitle, fValue, fSubtitle;
    std::vector<Series> fSeries; double fMaximum = 0; bigtime_t fRight = 0;
    std::vector<double> fCores; std::vector<BarValue> fBars;
};

// Scroll the chart and its rows together. The list's natural height can
// change when a core, interface or disk appears, including while scrolled.
class SectionContent : public BView {
public:
    SectionContent(GraphCard* card, mk::TableView* table)
        : BView("section", B_FRAME_EVENTS), fCard(card), fTable(table) {
        SetViewColor(ui_color(B_LIST_BACKGROUND_COLOR));
        AddChild(card);
        AddChild(table);
    }
    void FrameResized(float, float) override { Arrange(); }
    void Arrange() {
        float width = Bounds().Width(), height = Bounds().Height();
        float cardHeight = fCard->MinSize().height;
        float tableTop = cardHeight + 1;
        float rows = fTable->CountItems() ? fTable->ItemFrame(fTable->CountItems() - 1).bottom : 0;
        fCard->ResizeTo(width, cardHeight);
        fTable->MoveTo(0, tableTop);
        fTable->ResizeTo(width, std::max(rows, height - tableTop));
        if (BScrollBar* bar = ScrollBar(B_VERTICAL)) {
            float content = tableTop + rows;
            bar->SetRange(0, std::max(0.f, content - height));
            bar->SetProportion(std::min(1.f, height / content));
            bar->SetSteps(mk::TargetSize(), std::max(mk::TargetSize(), height - mk::TargetSize()));
        }
    }
private:
    GraphCard* fCard;
    mk::TableView* fTable;
};

// A process's page: what AirTop knows about it, and Quit and Kill.
class ProcessPage : public BGroupView {
public:
    ProcessPage(MobileMonitor* monitor, const Process& process)
        : BGroupView("processPage", B_VERTICAL, 0), fTeam(process.id), fName(process.name) {
        auto* bar = new mk::MetalBar("processBar");
        auto* back = new mk::MetalButton("back", "Processes", new BMessage(kBackTapped), mk::B_BACK_BUTTON);
        fTitle = new mk::TitleView("processTitle", process.name.c_str());
        BLayoutBuilder::Group<>(bar).Add(back).Add(fTitle, 1).AddStrut(back->PreferredSize().width);
        fTable = new mk::TableView("processDetails");
        BLayoutBuilder::Group<>(this).Add(bar).Add(mk::Scroll("processScroll", fTable), 1);
        back->SetTarget(monitor);
        Update(&process);
    }
    void SetTarget(BHandler* target) { fTable->SetTarget(target); }
    void Update(const Process* p) {
        std::vector<Row> rows;
        rows.push_back(Header(p ? "Process" : "Process (ended)"));
        if (p) {
            fAlive = true;
            rows.push_back(Value("CPU", Metrics::Number(p->cpu) + "%  (100% per core)"));
            rows.push_back(Value("Resident memory", Metrics::Bytes(p->resident)));
            rows.push_back(Value("Virtual memory", Metrics::Bytes(p->virtualSize)));
            rows.push_back(Value("Threads", std::to_string(p->threads)));
            rows.push_back(Value("Main thread priority", std::to_string(p->priority)));
            rows.push_back(Value("Team ID", std::to_string(p->id)));
            rows.push_back(Value("User ID", std::to_string(p->uid)));
            rows.push_back(Value("Command", p->command.empty() ? fName : p->command));
            rows.push_back(Header("Actions"));
            Row quit; quit.title = "Quit"; quit.detail = "Ask the application to quit"; quit.what = kQuitTapped;
            rows.push_back(quit);
            Row kill; kill.title = "Kill"; kill.detail = "End the process at once; unsaved work is lost";
            kill.what = kKillTapped; kill.destructive = true;
            rows.push_back(kill);
        } else {
            fAlive = false;
            rows.push_back(Value(fName, "Team " + std::to_string(fTeam) + " is no longer running"));
        }
        SetRows(fTable, rows);
    }
    team_id Team() const { return fTeam; }
    const std::string& Name() const { return fName; }
    bool Alive() const { return fAlive; }
private:
    team_id fTeam; std::string fName; bool fAlive = true;
    mk::TitleView* fTitle; mk::TableView* fTable;
};

MobileMonitor::MobileMonitor(Sampler& sampler)
    : BGroupView("mobileMonitor", B_VERTICAL, 0), fSampler(sampler) {
    SetFlags(Flags() | B_FRAME_EVENTS);
    fNav = new mk::NavigationView("monitorPages");
    fRoot = new BGroupView("monitorRoot", B_VERTICAL, 0);

    auto* top = new mk::MetalBar("monitorBar");
    fPause = new mk::MetalButton("pause", nullptr, new BMessage(kPauseTapped), mk::B_ROUNDED_BUTTON, mk::B_GLYPH_PAUSE);
    fInterval = new mk::MetalButton("interval", Interval(fSampler.Interval()).c_str(), new BMessage(kIntervalTapped));
    fTitle = new mk::TitleView("monitorTitle", "AirTop");
    fSectionMenu = ChoiceMenu("sectionMenu", kSectionNames, kSectionChanged);
    BLayoutBuilder::Group<>(top).Add(fPause).Add(fTitle, 1).Add(fSectionMenu, 1).Add(fInterval);
    auto* sectionBar = new mk::MetalBar("sectionBar");
    fSectionBar = sectionBar;
    fSegments = new mk::SegmentedControl("sections", new BMessage(kSectionChanged));
    BLayoutBuilder::Group<>(sectionBar).AddGlue().Add(fSegments).AddGlue();

    fCPUCard = new GraphCard("cpuCard", Theme::cyan, true);
    fMemoryCard = new GraphCard("memoryCard", Theme::purple, true);
    fDiskCard = new GraphCard("diskCard", Theme::amber, false);
    fNetworkCard = new GraphCard("networkCard", Theme::green, true);
    fSystemCard = new GraphCard("systemCard", Theme::pink, true);
    auto* cards = new BCardView("sectionCards");
    fCards = cards->CardLayout();
    GraphCard* sectionCards[] = {fCPUCard, fMemoryCard, nullptr, fDiskCard, fNetworkCard, fSystemCard};
    for (int section : {kCPU, kMemory, kDisks, kNetwork, kSystem}) {
        fTables[section] = new mk::TableView("sectionTable");
        fSections[section] = new SectionContent(sectionCards[section], fTables[section]);
        fCards->AddView(mk::Scroll("sectionScroll", fSections[section]));
    }
    fLeft = new BGroupView("overview", B_VERTICAL, 0);
    BLayoutBuilder::Group<>(fLeft).Add(cards, 1);

    auto* processBar = new mk::MetalBar("processBar");
    fSearch = new mk::SearchField("processSearch", "Search processes", new BMessage(kSearchChanged));
    fSort = new mk::SegmentedControl("processSort", new BMessage(kSortChanged));
    for (const char* label : kSortNames) fSort->AddSegment(label);
    fSortMenu = ChoiceMenu("sortMenu", kSortNames, kSortChanged);
    fSearch->SetExplicitMinSize(BSize(2 * mk::TargetSize(), mk::TargetSize()));
    BLayoutBuilder::Group<>(processBar).Add(fSearch, 1).Add(fSort).Add(fSortMenu);
    fProcessTable = new mk::TableView("processes");
    fProcessTable->SetEmptyText("No matching processes");
    fProcessColumn = new BGroupView("processColumn", B_VERTICAL, 0);
    BLayoutBuilder::Group<>(fProcessColumn).Add(processBar).Add(mk::Scroll("processScroll", fProcessTable), 1);

    BLayoutBuilder::Group<>(fRoot).Add(top).Add(sectionBar)
        .AddGroup(B_HORIZONTAL, 0, 1).Add(fLeft, 3).Add(fProcessColumn, 2).End();
    fNav->CardLayout()->AddView(fRoot);
    fNav->CardLayout()->SetVisibleItem((int32)0);
    BLayoutBuilder::Group<>(this).Add(fNav, 1);
}

MobileMonitor::~MobileMonitor() { delete fRunner; }

void MobileMonitor::AttachedToWindow() {
    BGroupView::AttachedToWindow();
    BMessenger self(this);
    for (BControl* control : std::initializer_list<BControl*>{fPause, fInterval, fSegments, fSort}) control->SetTarget(this);
    fSectionMenu->Menu()->SetTargetForItems(this);
    fSortMenu->Menu()->SetTargetForItems(this);
    fSearch->SetTarget(self);
    fProcessTable->SetTarget(this);
    accelerant_device_info gpu{};
    if (BScreen(Window()).GetDeviceInfo(&gpu) == B_OK) fGpu = std::string(gpu.name) + " / " + gpu.chipset;
    if (fGpu.empty()) fGpu = "Display adapter";
    UpdateLayout();
}

void MobileMonitor::SetActive(bool active) {
    if (active == fActive) return;
    fActive = active;
    delete fRunner; fRunner = nullptr;
    if (active) {
        BMessage tick(kTick);
        fRunner = new BMessageRunner(BMessenger(this), &tick, kTickInterval);
        fInterval->SetLabel(Interval(fSampler.Interval()).c_str());
        Tick();
    }
}

void MobileMonitor::FrameResized(float width, float height) {
    BGroupView::FrameResized(width, height);
    UpdateLayout();
}

void MobileMonitor::UpdateLayout() {
    float target = mk::TargetSize();
    bool tablet = Bounds().Width() >= 17 * target && Bounds().Height() >= 9 * target;
    if (!fLaidOut || tablet != fTablet) {
        fLaidOut = true; fTablet = tablet;
        if (tablet && fSection == kProcesses) fSection = kCPU;
        fSegments->RemoveSegments();
        for (int i = kCPU; i <= kSystem; ++i)
            if (!tablet || i != kProcesses) fSegments->AddSegment(kSectionNames[i]);
        for (GraphCard* card : {fCPUCard, fMemoryCard, fNetworkCard, fSystemCard}) card->SetTall(tablet);
        ShowSection(fSection);
    }
    bool compact = !tablet && (Bounds().Width() < fSegments->MinSize().width + target
        || Bounds().Height() < target * 6);
    SetVisible(fTitle, !compact);
    SetVisible(fSectionBar, !compact);
    SetVisible(fSectionMenu, compact);
    bool compactSort = !tablet && Bounds().Width() < target * 9;
    SetVisible(fSort, !compactSort);
    SetVisible(fSortMenu, compactSort);
}

int MobileMonitor::SectionOfSegment(int segment) const {
    static const int tablet[] = {kCPU, kMemory, kDisks, kNetwork, kSystem};
    if (segment < 0) return kCPU;
    return fTablet ? tablet[std::min(segment, 4)] : std::min(segment, int(kSystem));
}

void MobileMonitor::ShowSection(int section) {
    fSection = section;
    int segment = section;
    if (fTablet) segment = section == kCPU ? 0 : section == kMemory ? 1 : section == kDisks ? 2 : section == kNetwork ? 3 : 4;
    if (fSegments->Value() != segment) fSegments->Select(segment);
    fSectionMenu->Menu()->ItemAt(section)->SetMarked(true);
    bool processes = section == kProcesses;
    SetVisible(fLeft, fTablet || !processes);
    SetVisible(fProcessColumn, fTablet || processes);
    if (!processes) {
        fCards->SetVisibleItem(section < kProcesses ? section : section - 1);
        fSections[section]->Arrange();
    }
    Tick();
}

void MobileMonitor::Tick() {
    if (!fActive || fPaused) return;
    bigtime_t processTime = fData.processTime;
    bool fresh = fSampler.Latest(fData);
    if (fresh) {
        if (fData.totalMemory > 0)
            Animation::Append(fMemoryHistory, fData.time, Metrics::Percent(fData.totalMemory - fData.availableMemory, fData.totalMemory));
        if (fData.hasTemperature) Animation::Append(fTemperatureHistory, fData.time, fData.temperature);
    }
    if (!fData.valid) {
        fCPUCard->SetText("CPU", "–", fData.error.empty() ? "Waiting for the first sample" : fData.error);
        return;
    }
    // Draw one interval behind collection, as the dashboard does, so the
    // advancing edge interpolates between known samples.
    bigtime_t right = std::min(system_time() - fSampler.Interval(), fData.time);
    if (fSection == kCPU || fTablet) { fCPUCard->SetSeries({{&fData.cpuHistory, Theme::cyan}}, 100, right); if (fresh) UpdateCPU(); }
    if (fSection == kMemory) { fMemoryCard->SetSeries({{&fMemoryHistory, Theme::purple}}, 100, right); if (fresh) UpdateMemory(); }
    if (fSection == kDisks && fresh) UpdateDisks();
    if (fSection == kNetwork) { fNetworkCard->SetSeries({{&fData.downHistory, Theme::green}, {&fData.upHistory, Theme::amber}}, 0, right); if (fresh) UpdateNetwork(); }
    if (fSection == kSystem) { fSystemCard->SetSeries({{&fTemperatureHistory, Theme::pink}}, 110, right); if (fresh) UpdateSystem(); }
    if ((fSection == kProcesses || fTablet) && (processTime != fData.processTime || fProcessTable->CountItems() == 0)) UpdateProcesses(false);
    if (fresh && fSection != kProcesses) fSections[fSection]->Arrange();
    if (fPage != nullptr && fresh) fPage->Update(FindProcess(fPage->Team()));
}

void MobileMonitor::UpdateCPU() {
    fCPUCard->SetText("CPU", Metrics::Number(fData.cpu, 0) + "%",
        std::to_string(fData.cores.size()) + " cores · " + fData.cpuName);
    fCPUCard->SetCores(fData.cores);
    std::vector<Row> rows{Header("Processor")};
    rows.push_back(Value("Usage", Metrics::Number(fData.cpu) + "% of all cores"));
    rows.push_back(Value("Model", fData.cpuName.empty() ? "Unknown" : fData.cpuName));
    rows.push_back(Value("Cores", std::to_string(fData.cores.size())));
    if (fData.frequency > 0) rows.push_back(Value("Frequency", Metrics::Number(fData.frequency / 1e9, 2) + " GHz"));
    rows.push_back(Header("Load"));
    rows.push_back(Value("Teams", std::to_string(fData.teams)));
    rows.push_back(Value("Threads", std::to_string(fData.threads)));
    rows.push_back(Value("Page faults", Metrics::Number(fData.faults, 0) + " per second"));
    for (size_t i = 0; i < fData.cores.size(); ++i) {
        if (i == 0) rows.push_back(Header("Cores"));
        rows.push_back(Value("Core " + std::to_string(i + 1), Metrics::Number(fData.cores[i], 0) + "%"));
    }
    SetRows(fTables[kCPU], rows);
}

void MobileMonitor::UpdateMemory() {
    uint64 used = fData.totalMemory - fData.availableMemory;
    double percent = Metrics::Percent(used, fData.totalMemory);
    fMemoryCard->SetText("Memory", Metrics::Number(percent, 0) + "%",
        Metrics::Bytes(used) + " of " + Metrics::Bytes(fData.totalMemory) + " in use");
    std::vector<Row> rows{Header("Memory")};
    rows.push_back(Value("In use", Metrics::Bytes(used) + "  (" + Metrics::Number(percent) + "%)"));
    rows.push_back(Value("Available", Metrics::Bytes(fData.availableMemory)));
    rows.push_back(Value("Total", Metrics::Bytes(fData.totalMemory)));
    rows.push_back(Value("Cache", Metrics::Bytes(fData.cache)));
    rows.push_back(Value("Block cache", Metrics::Bytes(fData.blockCache)));
    rows.push_back(Header("Swap"));
    rows.push_back(Value("Swap used", fData.swapTotal ? Metrics::Bytes(fData.swapUsed) + " of " + Metrics::Bytes(fData.swapTotal) : "No swap file"));
    SetRows(fTables[kMemory], rows);
}

void MobileMonitor::UpdateDisks() {
    std::vector<GraphCard::BarValue> bars;
    std::vector<Row> rows{Header("Volumes")};
    uint64 capacity = 0, free = 0;
    for (const auto& disk : fData.disks) {
        double used = Metrics::Percent(disk.capacity - disk.free, disk.capacity);
        capacity += disk.capacity; free += disk.free;
        if (bars.size() < 6) bars.push_back({disk.name, Metrics::Number(used, 0) + "% used", used});
        rows.push_back(Value(disk.name, Metrics::Bytes(disk.free) + " free of " + Metrics::Bytes(disk.capacity)
            + " · " + disk.fs + (disk.readOnly ? " · read-only" : "") + " · " + disk.path));
    }
    if (fData.disks.empty()) rows.push_back(Value("No volumes", ""));
    fDiskCard->SetText("Storage", Metrics::Number(Metrics::Percent(capacity - free, capacity), 0) + "%",
        Metrics::Bytes(free) + " free on " + std::to_string(fData.disks.size()) + " volumes");
    fDiskCard->SetBars(bars);
    SetRows(fTables[kDisks], rows);
}

void MobileMonitor::UpdateNetwork() {
    fNetworkCard->SetText("Network", "↓ " + Metrics::Bytes(fData.down, true),
        "↑ " + Metrics::Bytes(fData.up, true) + " · green in, amber out");
    std::vector<Row> rows;
    for (const auto& net : fData.networks) {
        rows.push_back(Header(net.name + (net.link ? "" : " (no link)")));
        rows.push_back(Value("Address", net.address.empty() ? "None" : net.address));
        rows.push_back(Value("Now", "↓ " + Metrics::Bytes(net.down, true) + "   ↑ " + Metrics::Bytes(net.up, true)));
        rows.push_back(Value("Since start", "↓ " + Metrics::Bytes(net.received) + "   ↑ " + Metrics::Bytes(net.sent)
            + (net.errors ? " · " + std::to_string(net.errors) + (net.errors == 1 ? " error" : " errors") : "")));
    }
    if (rows.empty()) rows.push_back(Value("No network interfaces", ""));
    SetRows(fTables[kNetwork], rows);
}

void MobileMonitor::UpdateSystem() {
    fSystemCard->SetGraphShown(fData.hasTemperature);
    fSystemCard->SetText("Temperature", fData.hasTemperature ? Metrics::Number(fData.temperature, 0) + " °C" : "–",
        fData.hasTemperature ? fData.sensor : "No thermal sensor found");
    std::vector<Row> rows{Header("System")};
    rows.push_back(Value("Host", fData.host));
    rows.push_back(Value("Operating system", fData.os));
    rows.push_back(Value("Processor", fData.cpuName));
    rows.push_back(Value("Graphics", fData.gpu.empty() ? fGpu : fData.gpu));
    rows.push_back(Value("Up for", Duration(system_time())));
    rows.push_back(Header("Sensors"));
    rows.push_back(Value("Temperature", fData.hasTemperature ? Metrics::Number(fData.temperature, 1) + " °C · " + fData.sensor : "Unavailable"));
    const GpuStats& g = fData.gpuStats;
    if (g.valid) {
        rows.push_back(Header(g.name.empty() ? "Graphics" : g.name));
        if (g.hasLoad) {
            rows.push_back(Value("Load", Metrics::Number(g.load, 0) + "% · memory " + Metrics::Number(g.memoryLoad, 0) + "%"));
            rows.push_back(Value("Video", "encoder " + Metrics::Number(g.encoder, 0) + "% · decoder " + Metrics::Number(g.decoder, 0) + "%"));
        }
        if (g.hasMemory) rows.push_back(Value("Video memory", Metrics::Bytes(g.memoryUsed) + " of " + Metrics::Bytes(g.memoryTotal)));
        if (g.hasTemperature) rows.push_back(Value("Temperature", Metrics::Number(g.temperature, 1) + " °C · hottest " + Metrics::Number(g.hottest, 1) + " °C"));
        if (g.hasPower) rows.push_back(Value("Power", Metrics::Number(g.watts, 1) + " W"));
        if (g.hasClocks || g.pstate >= 0)
            rows.push_back(Value("Clocks", (g.pstate >= 0 ? "P" + std::to_string(g.pstate) + " · " : std::string())
                + (g.hasClocks ? Metrics::Number(g.graphicsMHz, 0) + " MHz · memory " + Metrics::Number(g.memoryMHz, 0) + " MHz" : "")));
    }
    rows.push_back(Header("AirTop"));
    rows.push_back(Value("Sampling", "Every " + Interval(fSampler.Interval()) + " · " + Metrics::Number(fData.sampleMs, 2) + " ms per sample"));
    SetRows(fTables[kSystem], rows);
}

void MobileMonitor::UpdateProcesses(bool resetScroll) {
    std::vector<const Process*> shown;
    for (const auto& p : fData.processes) {
        if (!fFilter.empty() && strcasestr(p.name.c_str(), fFilter.c_str()) == nullptr
            && strcasestr(p.command.c_str(), fFilter.c_str()) == nullptr) continue;
        shown.push_back(&p);
    }
    int sort = fSort->Value();
    std::stable_sort(shown.begin(), shown.end(), [sort](const Process* a, const Process* b) {
        if (sort == 1) return a->resident > b->resident;
        if (sort == 2) return strcasecmp(a->name.c_str(), b->name.c_str()) < 0;
        return a->cpu > b->cpu;
    });
    std::vector<Row> rows; fShown.clear();
    for (const Process* p : shown) {
        Row row; row.title = p->name; row.what = kProcessTapped; row.accessory = mk::B_ROW_CHEVRON;
        row.detail = Metrics::Number(p->cpu) + "% CPU · " + Metrics::Bytes(p->resident) + " · "
            + std::to_string(p->threads) + (p->threads == 1 ? " thread" : " threads") + " · team " + std::to_string(p->id);
        rows.push_back(row); fShown.push_back(p->id);
    }
    SetRows(fProcessTable, rows, resetScroll);
}

const Process* MobileMonitor::FindProcess(team_id team) const {
    for (const auto& p : fData.processes) if (p.id == team) return &p;
    return nullptr;
}

void MobileMonitor::OpenProcess(team_id team) {
    const Process* process = FindProcess(team);
    if (process == nullptr || fPage != nullptr) return;
    fPage = new ProcessPage(this, *process);
    fNav->Push(fPage);
    fPage->SetTarget(this);
}

void MobileMonitor::ChooseInterval() {
    auto* sheet = new mk::ActionSheet(Window(), "Refresh every");
    for (bigtime_t interval : {250000, 500000, 1000000, 2000000}) {
        BMessage choice(kMobileIntervalChosen); choice.AddInt64("interval", interval);
        std::string label = Interval(interval);
        if (interval == fSampler.Interval()) label = "✓  " + label;
        sheet->AddAction(label.c_str(), choice);
    }
    sheet->Open();
}

void MobileMonitor::MessageReceived(BMessage* message) {
    switch (message->what) {
        case kTick: Tick(); break;
        case kSectionChanged: {
            int section = message->GetInt32("choice", SectionOfSegment(fSegments->Value()));
            if (section >= kCPU && section <= kSystem) ShowSection(section);
            break;
        }
        case kSortChanged: {
            int sort = message->GetInt32("choice", fSort->Value());
            if (sort >= 0 && sort < fSortMenu->Menu()->CountItems()) {
                fSort->Select(sort);
                fSortMenu->Menu()->ItemAt(sort)->SetMarked(true);
                UpdateProcesses(true);
            }
            break;
        }
        case kSearchChanged: fFilter = fSearch->Text(); UpdateProcesses(true); break;
        case kPauseTapped:
            fPaused = !fPaused;
            fPause->SetGlyph(fPaused ? mk::B_GLYPH_PLAY : mk::B_GLYPH_PAUSE);
            mk::ShowToast(Window(), fPaused ? "Paused" : "Live", fPaused ? mk::B_GLYPH_PAUSE : mk::B_GLYPH_PLAY);
            Tick();
            break;
        case kIntervalTapped: ChooseInterval(); break;
        case kMobileIntervalChosen: {
            bigtime_t interval = message->GetInt64("interval", 0);
            if (interval == 250000 || interval == 500000 || interval == 1000000 || interval == 2000000) {
                fSampler.SetInterval(interval);
                fInterval->SetLabel(Interval(interval).c_str());
            }
            break;
        }
        case kProcessTapped: {
            int32 index = message->GetInt32("index", -1);
            if (index >= 0 && index < int32(fShown.size())) OpenProcess(fShown[index]);
            break;
        }
        case kBackTapped: Looper()->PostMessage(kPopPage, this); break;
        case kPopPage:
            if (fPage != nullptr) { fPage = nullptr; fNav->Back(); }
            break;
        case kQuitTapped:
        case kKillTapped: {
            if (fPage == nullptr || !fPage->Alive()) break;
            bool kill = message->what == kKillTapped;
            std::string title = (kill ? "Kill “" : "Quit “") + fPage->Name() + "”?";
            if (kill) title += " Unsaved work in it is lost.";
            auto* sheet = new mk::ActionSheet(Window(), title.c_str());
            BMessage confirm(kill ? kMobileKillConfirmed : kMobileQuitConfirmed);
            confirm.AddInt32("team", fPage->Team());
            sheet->AddAction(kill ? "Kill Process" : "Quit Process", confirm, kill ? mk::B_ACTION_DESTRUCTIVE : mk::B_ACTION_DEFAULT);
            sheet->Open();
            break;
        }
        case kMobileQuitConfirmed:
        case kMobileKillConfirmed: {
            team_id team = message->GetInt32("team", -1);
            if (fPage == nullptr || fPage->Team() != team) break;
            std::string name = fPage->Name();
            if (message->what == kMobileKillConfirmed) {
                status_t status = kill_team(team);
                if (status != B_OK) { mk::ShowToast(Window(), ("Could not kill: " + std::string(strerror(status))).c_str(), mk::B_GLYPH_STOP); break; }
                mk::ShowToast(Window(), (name + " killed").c_str());
            } else {
                BMessenger app(nullptr, team);
                if (!app.IsValid() || app.SendMessage(B_QUIT_REQUESTED) != B_OK) {
                    mk::ShowToast(Window(), "Not an application: use Kill", mk::B_GLYPH_STOP);
                    break;
                }
                mk::ShowToast(Window(), ("Asked " + name + " to quit").c_str());
            }
            Looper()->PostMessage(kPopPage, this);
            break;
        }
        default: BGroupView::MessageReceived(message);
    }
}
