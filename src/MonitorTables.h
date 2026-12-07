#pragma once
#include "Sampler.h"
#include <private/interface/ColumnListView.h>

class ProcessTable : public BColumnListView {
public:
    ProcessTable();
    void Refresh(const std::vector<Process>& processes, const char* filter);
    void SortBy(int32 column);
    int32 SortKey(bool& descending);
    const Process* Selected() const;

private:
    BColumn* fColumns[5];
    std::map<team_id, BRow*> fTeams;
};

class VolumeTable : public BColumnListView {
public:
    VolumeTable();
    void Refresh(const std::vector<Disk>& disks);

private:
    std::map<std::string, BRow*> fVolumes;
};
