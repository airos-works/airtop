#include "MonitorTables.h"
#include "Metrics.h"
#include <Message.h>
#include <private/interface/ColumnTypes.h>
#include <set>
#include <cctype>

// Keep the displayed text and its numeric sort key together. The kit handles
// header sorting, resizing, selection, scrolling and keyboard traversal.
namespace {
class NumberField : public BStringField {
public:
    NumberField() : BStringField("") {}
    double number = 0;
};

class NumberColumn : public BStringColumn {
public:
    NumberColumn(const char* title, float width, float em)
        : BStringColumn(title, width * em, 3 * em, 40 * em, B_TRUNCATE_END, B_ALIGN_RIGHT) {}
    int CompareFields(BField* a, BField* b) override {
        double left = static_cast<NumberField*>(a)->number;
        double right = static_cast<NumberField*>(b)->number;
        return left < right ? -1 : left > right;
    }
};

bool SetText(BRow* row, int index, const std::string& text) {
    auto* field = static_cast<BStringField*>(row->GetField(index));
    if (text == field->String()) return false;
    field->SetString(text.c_str());
    return true;
}

bool SetNumber(BRow* row, int index, double number, const std::string& text) {
    auto* field = static_cast<NumberField*>(row->GetField(index));
    bool changed = number != field->number;
    field->number = number;
    return SetText(row, index, text) || changed;
}

std::string Lower(std::string value) {
    for (char& c : value) c = std::tolower(static_cast<unsigned char>(c));
    return value;
}

class TeamRow : public BRow {
public:
    TeamRow() {
        for (int i = 0; i < 5; ++i) SetField(i == 3 ? new BStringField("") : new NumberField(), i);
    }
    Process process;
};
}

ProcessTable::ProcessTable()
    : BColumnListView("Process table", B_NAVIGABLE, B_FANCY_BORDER) {
    float em = be_plain_font->Size();
    SetSelectionMode(B_SINGLE_SELECTION_LIST);
    SetLatchWidth(0);
    fColumns[3] = new BStringColumn("Process", 20 * em, 6 * em, 80 * em, B_TRUNCATE_END);
    fColumns[0] = new NumberColumn("CPU (%)", 7, em);
    fColumns[1] = new NumberColumn("Memory", 8, em);
    fColumns[4] = new NumberColumn("Threads", 6, em);
    fColumns[2] = new NumberColumn("Team ID", 6, em);
    for (int index : {3, 0, 1, 4, 2}) AddColumn(fColumns[index], index);
    SetSortColumn(fColumns[0], false, false);
}

void ProcessTable::Refresh(const std::vector<Process>& processes, const char* filter) {
    std::string query = Lower(filter);
    std::set<team_id> included;
    for (const auto& process : processes) {
        if (!query.empty() && Lower(process.name + " " + process.command + " "
                + std::to_string(process.id)).find(query) == std::string::npos) continue;
        included.insert(process.id);
        BRow*& entry = fTeams[process.id];
        auto* row = static_cast<TeamRow*>(entry);
        if (row && row->process.start != process.start) {
            RemoveRow(row);
            delete row;
            entry = row = nullptr;
        }
        if (!row) row = new TeamRow();
        bool changed = SetText(row, 3, process.name);
        changed |= SetNumber(row, 0, process.cpu, Metrics::Number(process.cpu));
        changed |= SetNumber(row, 1, process.resident, Metrics::Bytes(process.resident));
        changed |= SetNumber(row, 4, process.threads, std::to_string(process.threads));
        changed |= SetNumber(row, 2, process.id, std::to_string(process.id));
        row->process = process;
        if (!entry) { entry = row; AddRow(row); }
        else if (changed) UpdateRow(row);
    }
    for (auto it = fTeams.begin(); it != fTeams.end();) {
        if (included.count(it->first)) { ++it; continue; }
        RemoveRow(it->second);
        delete it->second;
        it = fTeams.erase(it);
    }
}

const Process* ProcessTable::Selected() const {
    auto* row = static_cast<TeamRow*>(CurrentSelection());
    return row ? &row->process : nullptr;
}

int32 ProcessTable::SortKey(bool& descending) {
    BMessage state;
    SaveState(&state);
    descending = !state.GetBool("sortascending", true);
    return state.GetInt32("sortID", -1);
}

void ProcessTable::SortBy(int32 column) {
    bool descending;
    bool same = SortKey(descending) == column;
    SetSortColumn(fColumns[column], false, same ? descending : column == 3);
}

VolumeTable::VolumeTable()
    : BColumnListView("Volume table", B_NAVIGABLE, B_FANCY_BORDER) {
    float em = be_plain_font->Size();
    SetLatchWidth(0);
    int index = 0;
    for (const char* title : {"Volume", "Mount point", "File system"}) {
        AddColumn(new BStringColumn(title, (index == 1 ? 15 : 9) * em, 4 * em,
            80 * em, B_TRUNCATE_END), index);
        ++index;
    }
    AddColumn(new NumberColumn("Used (%)", 7, em), 3);
    AddColumn(new NumberColumn("Free", 8, em), 4);
    AddColumn(new NumberColumn("Capacity", 8, em), 5);
    AddColumn(new BStringColumn("Access", 9 * em, 4 * em, 40 * em, B_TRUNCATE_END), 6);
}

void VolumeTable::Refresh(const std::vector<Disk>& disks) {
    std::set<std::string> mounted;
    for (const auto& disk : disks) {
        mounted.insert(disk.path);
        auto*& row = fVolumes[disk.path];
        bool added = !row;
        if (added) {
            row = new BRow();
            for (int i = 0; i < 7; ++i)
                row->SetField(i >= 3 && i <= 5 ? new NumberField() : new BStringField(""), i);
        }
        double used = Metrics::Percent(disk.capacity - disk.free, disk.capacity);
        bool changed = SetText(row, 0, disk.name);
        changed |= SetText(row, 1, disk.path);
        changed |= SetText(row, 2, disk.fs);
        changed |= SetNumber(row, 3, used, Metrics::Number(used, 0));
        changed |= SetNumber(row, 4, disk.free, Metrics::Bytes(disk.free));
        changed |= SetNumber(row, 5, disk.capacity, Metrics::Bytes(disk.capacity));
        changed |= SetText(row, 6, disk.readOnly ? "Read only" : "Read/write");
        if (added) AddRow(row);
        else if (changed) UpdateRow(row);
    }
    for (auto it = fVolumes.begin(); it != fVolumes.end();) {
        if (mounted.count(it->first)) { ++it; continue; }
        RemoveRow(it->second);
        delete it->second;
        it = fVolumes.erase(it);
    }
}
