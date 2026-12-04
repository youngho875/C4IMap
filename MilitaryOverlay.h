#pragma once
#include <string>
#include <afxwin.h>
class CCoordMgr;
class CLocalOverlay;
#pragma pack(push, 8)
class CMilitaryOverlay
{
public:
    CMilitaryOverlay();
    ~CMilitaryOverlay();
    bool Choose(CWnd* owner, int layer);
    bool Edit(CWnd* owner);
    bool FitToWindow(CCoordMgr* coord, const CRect& rectangle);
    void Draw(CDC* dc, CCoordMgr* coord, const CLocalOverlay& layers);
    void DrawSelection(CDC* dc, CCoordMgr* coord, const CLocalOverlay& layers);
    bool Down(CPoint point, CCoordMgr* coord, const CLocalOverlay& layers, UINT flags = 0);
    bool Move(CPoint point, CCoordMgr* coord);
    bool Up();
    bool Finish();
    bool CreationEvent(UINT message, UINT flags, CPoint point,
        CCoordMgr* coord, CWnd* window);
    void Cancel();
    bool Selected() const;
    size_t SelectionCount() const;
    void SelectMode();
    bool SelectionMode() const;
    void CancelGesture();
    bool GroupSelection(bool ungroup);
    bool CanGroup() const;
    bool CanUngroup() const;
    void SelectAll(const CLocalOverlay& layers);
    bool Undo();
    bool Redo();
    bool CanUndo() const;
    bool CanRedo() const;
    bool Modified() const;
    void Clear();
    bool Delete();
    size_t Count(int layer) const;
    std::string SyncObjects(CCoordMgr* coord) const;
    void MarkSaved();
    void SetTacticalDisplaySize(int pixels);
    int TacticalDisplaySize() const;
    void Swap(CMilitaryOverlay& other);
    void EnsureLayers(CLocalOverlay& overlay);
    bool Save(const CString& path, CString& error) const;
    bool Load(const CString& path, CString& error);
    bool LoadXml(const CString& path, CString& error, bool& recognized);
private:
    friend class MilitaryOverlayTests;
    struct Impl;
    Impl* p;
    CMilitaryOverlay(const CMilitaryOverlay&) = delete;
    CMilitaryOverlay& operator=(const CMilitaryOverlay&) = delete;
};
#pragma pack(pop)
