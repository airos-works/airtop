// Copyright 2026, air/OS contributors. Distributed under the MIT License.
#pragma once
#include <SceneView.h>

// Each row is one sampler observation. Group very large machines into
// adjacent ranges, leaving exact per-core values on the Activity tab.
class CoreScene final : public BScene3D::SceneView {
public:
    explicit CoreScene(BStringView* legend) : SceneView("Core history"), fLegend(legend) {
        using namespace BScene3D;
        Scene& s = Graph();
        s.ambient = {.42f,.43f,.48f};
        auto& light = s[s.Add()];
        light.light.kind = Light::Directional;
        light.light.shadowSpan = 16;
        light.pose.rotation = Quaternion::Look({.45f,-1,-.6f});
        auto& base = s[s.Add()];
        base.mesh = Mesh::Box(9.4f,.14f,6.4f);
        base.pose.position.y = -.07f;
        base.material.color = {.18f,.25f,.34f};
        base.castsShadow = base.pickable = false;
        Reset();
    }

    void Reset() {
        fZoom = 1;
        SetOrbit({0,1.2f,0}, 14, -.38f, -.60f);
    }

    void Zoom(float factor) override {
        fZoom = std::clamp(fZoom*factor, .4f, 2.f);
        Refresh();
    }

    void Orbit(float dx, float dy) override {
        SetOrbit({0,1.2f,0}, 14, std::clamp(Yaw()+dx, -1.25f, 1.25f),
            std::clamp(Pitch()+dy, -1.48f, -.18f));
    }

    void Draw(BRect update) override {
        // Fit the full history, including 100% bars at the rear, after a
        // rotation or a resize. Preserve the user's manual magnification.
        float x = fabsf(cosf(Yaw())), z = fabsf(sinf(Yaw()));
        float aspect = (Bounds().Width()+1)/(Bounds().Height()+1);
        float span = (9.4f*x + 6.4f*z + 1.5f)/aspect;
        float vertical = (6.4f*x + 9.4f*z)*fabsf(sinf(Pitch())) + 4.5f*cosf(Pitch());
        Graph()[Graph().camera].camera.orthographicHeight =
            fZoom * std::max(span, vertical+1.3f);
        SceneView::Draw(update);
        if (fColumns == 0) return;
        PushState();
        SetDrawingMode(B_OP_OVER);
        SetHighColor(206, 221, 239);
        float end = -1000;
        for (size_t i = 0; i < fColumns; i++) {
            BPoint p;
            if (!Project(BScene3D::Root, {Graph()[fBars[i]].pose.position.x,0,3.5f}, p))
                break;
            size_t first = i*fGroup+1, last = std::min(fCPUs, first+fGroup-1);
            std::string name = "CPU " + std::to_string(first);
            if (last > first) name += "–" + std::to_string(last);
            float width = StringWidth(name.c_str());
            p.x -= width*.5f;
            if (p.x <= end) continue;
            DrawString(name.c_str(), BPoint(p.x, p.y + be_plain_font->Size()));
            end = p.x + width + be_plain_font->Size();
        }
        PopState();
    }

    void Update(const Snapshot& data) {
        using namespace BScene3D;
        if (!data.cpuValid || data.cores.empty() || data.sequence == fSequence) return;
        fSequence = data.sequence;
        Scene& s = Graph();
        if (data.cores.size() != fCPUs) {
            for (auto id : fBars) s.Remove(id);
            fBars.clear();
            fSamples.clear();
            fCPUs = data.cores.size();
            fGroup = (fCPUs + 23) / 24;
            fColumns = (fCPUs + fGroup - 1) / fGroup;
            auto block = Mesh::Box();
            for (size_t i = 0; i < fColumns * kRows; i++) {
                auto id = s.Add();
                fBars.push_back(id);
                Node& bar = s[id];
                bar.mesh = block;
                bar.material.specular = .04f;
                bar.pose.position.x = 9.f * ((i % fColumns + .5f) / fColumns - .5f);
                bar.pose.position.z = 3.f - (i / fColumns + .5f) * (6.f / kRows);
                bar.pose.scale = {7.8f/fColumns, 1, 4.9f/kRows};
            }
        }
        fSamples.push_front({data.time, data.cores});
        if (fSamples.size() > kRows) fSamples.pop_back();
        for (size_t i = 0; i < fBars.size(); i++) {
            Node& bar = s[fBars[i]];
            bar.hidden = i / fColumns >= fSamples.size();
            if (bar.hidden) continue;
            float load = Average(i) / 100;
            bar.pose.scale.y = .08f + 3.3f * load;
            bar.pose.position.y = bar.pose.scale.y * .5f;
            Vec3 idle = i < fColumns ? Vec3{.12f,.85f,.82f} : Vec3{.15f,.48f,.84f};
            bar.material.color = idle*(1-load) + Vec3{1,.42f,.13f}*load;
        }
        Legend();
        Refresh();
    }

    void Selected(const BScene3D::Hit& hit) override {
        auto pos = std::find(fBars.begin(), fBars.end(), hit.node);
        fSelection = pos == fBars.end() ? -1 : int(pos - fBars.begin());
        Legend();
        Refresh();
    }

private:
    float Average(size_t i) const {
        const auto& cores = fSamples[i / fColumns].cores;
        size_t start = i % fColumns * fGroup, end = std::min(start + fGroup, fCPUs);
        double sum = 0;
        for (size_t j = start; j < end; j++) sum += cores[j];
        return float(sum / (end-start));
    }

    void Legend() {
        for (size_t i = 0; i < fBars.size(); i++)
            Graph()[fBars[i]].material.emission = int(i) == fSelection
                ? BScene3D::Vec3{.52f,.32f,.05f} : BScene3D::Vec3{};
        if (fSelection < 0 || size_t(fSelection) >= fSamples.size() * fColumns) {
            fLegend->SetText("CPU usage  ·  Newest row in front  ·  Click a bar for details");
            return;
        }
        int first = fSelection % fColumns * fGroup;
        int last = int(std::min(first + fGroup, fCPUs)) - 1;
        std::string name = "CPU " + std::to_string(first + 1);
        if (last > first) name += "–" + std::to_string(last + 1) + " average";
        char text[128];
        double age = (fSamples.front().time - fSamples[fSelection / fColumns].time) / 1e6;
        snprintf(text, sizeof(text), "%s  ·  %.1f%%  ·  %.2f s before latest sample",
            name.c_str(), Average(fSelection), age);
        fLegend->SetText(text);
    }

    struct Sample { bigtime_t time; std::vector<double> cores; };
    static constexpr size_t kRows = 12;
    BStringView* fLegend;
    std::deque<Sample> fSamples;
    std::vector<BScene3D::NodeID> fBars;
    size_t fCPUs = 0, fGroup = 1, fColumns = 1;
    uint64 fSequence = 0;
    float fZoom = 1;
    int fSelection = -1;
};
