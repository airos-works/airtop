#pragma once
// AirTop's touch view in air/OS Mobile: an activity monitor after the
// iPhone's. Segments for CPU, memory, processes, disks, network and the
// system; graphs sized to the width; a searchable process list whose rows
// open a page with Quit and Kill. A tablet shows the graphs and the process
// list side by side.
#include "Sampler.h"
#include <GroupView.h>
#include <MessageRunner.h>
#include <deque>
#include <string>
#include <vector>

namespace BMobileKit {
class MetalButton;
class NavigationView;
class SearchField;
class SegmentedControl;
class TableView;
class TitleView;
}
class BCardLayout;
class BMenuField;
class GraphCard;
class SectionContent;
class ProcessPage;

class MobileMonitor : public BGroupView {
public:
    explicit MobileMonitor(Sampler& sampler);
    ~MobileMonitor() override;
    // Starts or stops the refresh timer (the view is hidden on the desktop).
    void SetActive(bool active);
    void AttachedToWindow() override;
    void FrameResized(float width, float height) override;
    void MessageReceived(BMessage* message) override;

private:
    enum Section { kCPU, kMemory, kProcesses, kDisks, kNetwork, kSystem };
    void Tick();
    void UpdateLayout();
    void ShowSection(int section);
    int SectionOfSegment(int segment) const;
    void UpdateCPU();
    void UpdateMemory();
    void UpdateDisks();
    void UpdateNetwork();
    void UpdateSystem();
    void UpdateProcesses(bool resetScroll);
    void OpenProcess(team_id team);
    void ChooseInterval();
    const Process* FindProcess(team_id team) const;

    Sampler& fSampler;
    Snapshot fData;
    BMessageRunner* fRunner = nullptr;
    BMobileKit::NavigationView* fNav;
    BGroupView* fRoot;
    BMobileKit::MetalButton* fPause;
    BMobileKit::MetalButton* fInterval;
    BMobileKit::SegmentedControl* fSegments;
    BView* fTitle;
    BView* fSectionBar;
    BMenuField* fSectionMenu;
    BMenuField* fSortMenu;
    BGroupView* fLeft;
    BCardLayout* fCards;
    BGroupView* fProcessColumn;
    BMobileKit::SearchField* fSearch;
    BMobileKit::SegmentedControl* fSort;
    BMobileKit::TableView* fProcessTable;
    GraphCard* fCPUCard;
    GraphCard* fMemoryCard;
    GraphCard* fDiskCard;
    GraphCard* fNetworkCard;
    GraphCard* fSystemCard;
    BMobileKit::TableView* fTables[6] = {};
    SectionContent* fSections[6] = {};
    std::deque<Animation::Sample> fMemoryHistory, fTemperatureHistory;
    std::vector<team_id> fShown;
    std::string fFilter, fGpu;
    ProcessPage* fPage = nullptr;
    int fSection = kCPU;
    bool fTablet = false, fLaidOut = false, fPaused = false, fActive = false;
    friend class ProcessPage;
};

// Messages the monitor's action sheets send to the window, which hands them
// to the monitor.
constexpr uint32 kMobileQuitConfirmed = 'mqtc', kMobileKillConfirmed = 'mklc',
    kMobileIntervalChosen = 'mivc';
