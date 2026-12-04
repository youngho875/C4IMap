#pragma once
#include "MilitaryOverlay.h"
#pragma pack(push, 8)
#include "CTest_OverItem.h"
#include "ICOPS_Framework/IMapProjection.h"
#include "ICOPS_WarSym/IWarSymEditTool.h"
#include "ICOPS_WarSym/CwsSymEditOwner.h"
#include <memory>
#include <vector>
#include <set>
#include <map>

#pragma pack(8)

struct MilitaryPoint
{
    double lon = 0;
    double lat = 0;
};

// The SDK adapter owns symbol properties, drawing, editing and serialization.
class MilitaryItem : public CTest_OverItem
{
public:
    std::vector<MilitaryPoint> points;
    bool displayEnlarged = false; // Transient: never serialized as geographic geometry.
};

struct MilitaryHitBox
{
    int index = -1;
    Gdiplus::RectF bounds;
};

struct MilitaryHistoryState
{
    std::vector<BYTE> data;
    std::set<int> selection;
    int primary = -1;
};

struct CMilitaryOverlay::Impl
{
    std::vector<std::unique_ptr<MilitaryItem>> items;
    std::unique_ptr<MilitaryItem> adding;
    ICOPS::IMapProjectionPtr pixels;
    // SDK creation owns a separate reference-counted adapter. Finished geometry
    // is copied into the geographic model after the SDK event returns.
    std::unique_ptr<ICOPS::CwsSymEditOwner<Impl*>> creationOwner;
    ICOPS::IWarSymEditToolPtr creationTool;
    CWnd* creationWindow = nullptr;
    CCoordMgr* creationCoord = nullptr;
    bool creationCompleted = false;
    UINT creationRelease = 0;
    bool StartCreation(CWnd* window);
    void StopCreation();
    void GetEditables(ICOPS::CPtrArrayIWarSymEditable& result);
    void AddEditable(ICOPS::IWarSymEditable* editable, BOOL completed);
    void DeleteEditable(ICOPS::IWarSymEditable* editable);
    void DoContextMenu(Gdiplus::Graphics*, UINT, const CPoint&,
        ICOPS::CPtrArrayIWarSymEditable*);
    void Refresh();
    CWnd* GetWnd();
    ~Impl();
    CString lastCode;
    int tacticalDisplaySize = 0;
    void ApplyDisplaySize(MilitaryItem& item, std::vector<Gdiplus::PointF>& points);
    std::vector<MilitaryHistoryState> undo;
    std::vector<MilitaryHistoryState> redo;
    MilitaryHistoryState pending;
    bool pendingHistory = false;
    bool Capture(MilitaryHistoryState& state);
    bool Restore(const MilitaryHistoryState& state);
    bool BeginChange();
    void CommitChange();
    void ResetHistory();
    std::set<int> selection;
    std::set<int> selectionBefore;
    std::map<int, std::vector<MilitaryPoint>> original;
    std::vector<MilitaryHitBox> boxes;
    int selected = -1;
    int handle = -1;
    int nextGroup = 1;
    bool selectionMode = false;
    bool dragging = false;
    bool boxing = false;
    bool consumed = false;
    bool modifiedBefore = false;
    mutable bool modified = false;
    CPoint boxStart;
    CPoint boxEnd;
    MilitaryPoint last;

    bool Visible(int layer, const CLocalOverlay& overlay) const;
    bool Prepare(MilitaryItem& item, CCoordMgr* coord, std::vector<Gdiplus::PointF>& points);
    bool Ready();
    bool Bounds(MilitaryItem& item, Gdiplus::Graphics& graphics,
        const std::vector<Gdiplus::PointF>& points, Gdiplus::RectF& rectangle);
    void SelectUnit(int index, bool select);
    void UpdatePrimary();
};
#pragma pack(pop)
