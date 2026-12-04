#include "pch.h"
#include "MilitaryOverlay.h"
#include "OverlayXmlFormat.h"
#include "MilitaryOverlayState.h"
#include "C4IMap.h"
#include "LocalOverlay.h"
#include "MapDecoration.h"
#include "GeoDC/CoordMgr.h"
#pragma pack(push, 8)
#include "ICOPS_WarSym/IWarSymbol.h"
#include "ICOPS_WarSym/IWarSymPropertyEditor.h"
#include "ICOPS_Framework/IMapProjection.h"
#include <vector>
#include <memory>
#include <cmath>
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <locale>
#include "cpl_minixml.h"
#include "cpl_conv.h"

bool CMilitaryOverlay::Impl::Ready()
{
    auto app=static_cast<CC4IMapApp*>(AfxGetApp());
    if(!app || !app->m_pAppCxt || !app->m_piSymFac) 
        return false;
    if(!pixels)
    {
        if(!app->m_pAppCxt->CreateObject(_T("ICOPS_Framework"),_T(".dll"),
            _T("CMapProjectionNone"),_T("IMapProjection"),(void**)&pixels))
            return false;
        ICOPS::SGeoCoord2 center={};
        ICOPS::SOrthoCoord2 origin={};
        pixels->SetCenter(&center); 
        pixels->SetViewOrigin(&origin);
        pixels->SetMapScale(1); 
        pixels->SetZoomFactor(1);
    }
    return true;
}

bool CMilitaryOverlay::Impl::Visible(int layer,const CLocalOverlay& overlay) const
{
    for(const auto& l:overlay.Layers()) 
        if(l.id==layer)
            return l.visible;
    return false;
}

bool CMilitaryOverlay::Impl::Prepare(MilitaryItem& item,CCoordMgr* coord,std::vector<Gdiplus::PointF>& pts)
{
    if(!coord || !Ready() || item.points.empty()) 
        return false;
    pts.clear();
    double originX=0, originY=0;
    for(const auto& gp:item.points)
    {
        double x,y;
        coord->WorldLonLat2ScreenXY(gp.lon,gp.lat,&x,&y,coord->m_fCenterX,coord->m_fCenterY,coord->m_fScale);
        if(!std::isfinite(x)||!std::isfinite(y))
            return false;
        if (pts.empty()) { originX=x; originY=y; }
        // Preserve tiny anchor differences until after enlargement; casting absolute
        // screen coordinates to float first can collapse metre-scale geometry.
        pts.emplace_back(float(x-originX),float(y-originY));
    }
    ApplyDisplaySize(item, pts);
    for (auto& point : pts)
    {
        point.X=float(originX+point.X);
        point.Y=float(originY+point.Y);
    }
    std::vector<ICOPS::SGeoCoord2> coords(pts.size());
    pixels->Inverse(pts.data(),coords.data(),(INT_PTR)pts.size());
    item.SetCoordinates(pixels,coords.data(),(INT_PTR)coords.size());
    return true;
}


CMilitaryOverlay::Impl::~Impl()
{
    StopCreation();
}

void CMilitaryOverlay::Impl::StopCreation()
{
    // Release the tool before its callback owner, including cancellation paths.
    creationTool = nullptr;
    creationOwner.reset();
    creationCompleted = false;
    creationCoord = nullptr;
    creationWindow = nullptr;
}

bool CMilitaryOverlay::Impl::StartCreation(CWnd* window)
{
    StopCreation();
    auto app = static_cast<CC4IMapApp*>(AfxGetApp());
    if (!adding || !Ready() || !app->m_pAppCxt->CreateObject(
        _T("IWarSymEditTool"), (void**)&creationTool))
        return false;
    creationWindow = window;
    creationOwner.reset(new ICOPS::CwsSymEditOwner<Impl*>(this));
    creationTool->SetEditOwner(creationOwner.get());
    creationTool->SetMapProjection(pixels);
    creationTool->SetMeterPerPixel(1.0);
    creationTool->SnapToGrid(FALSE);
    creationTool->SetEditingMode(ICOPS::RefreshOnChange);
    auto adapter = new CTest_OverItem;
    adapter->m_piSym = adding->m_piSym;
    ICOPS::IWarSymEditable* editable = nullptr;
    if (!adapter->QueryInterface(_T("IWarSymEditable"), (void**)&editable))
    {
        delete adapter;
        StopCreation();
        return false;
    }
    // Same transfer of ownership as test_warsym::OnSymbolSelect.
    creationTool->SetAddingSymbol(editable);
    return true;
}

void CMilitaryOverlay::Impl::GetEditables(ICOPS::CPtrArrayIWarSymEditable& result)
{
    result.RemoveAll(); // Existing objects keep C4IMap's group/undo editing.
}

void CMilitaryOverlay::Impl::AddEditable(ICOPS::IWarSymEditable* editable, BOOL completed)
{
    CTest_OverItemPtr adapter;
    if (editable && completed && adding && creationCoord &&
        editable->QueryInterface(_T("CTest_OverItem"), (void**)&adapter))
    {
        const INT_PTR count = adapter->GetCoordCount();
        const auto coordinates = adapter->GetCoordData(pixels);
        if (count > 0 && coordinates)
        {
            std::vector<Gdiplus::PointF> screen((size_t)count);
            pixels->Forward(coordinates, screen.data(), count);
            std::vector<MilitaryPoint> geographic;
            for (const auto& point : screen)
            {
                MilitaryPoint value;
                if (!MapScreenLonLat(creationCoord, point.X, point.Y, value.lon, value.lat))
                {
                    geographic.clear();
                    break;
                }
                geographic.push_back(value);
            }
            if (geographic.size() == (size_t)count)
            {
                adding->m_piSym = adapter->m_piSym;
                adding->points.swap(geographic);
                creationCompleted = true;
            }
        }
    }
    if (editable) editable->Release();
}

void CMilitaryOverlay::Impl::DeleteEditable(ICOPS::IWarSymEditable*) {}
void CMilitaryOverlay::Impl::DoContextMenu(Gdiplus::Graphics*, UINT,
    const CPoint&, ICOPS::CPtrArrayIWarSymEditable*) {}
void CMilitaryOverlay::Impl::Refresh()
{
    if (creationWindow && ::IsWindow(creationWindow->GetSafeHwnd()))
        creationWindow->Invalidate(FALSE);
}
CWnd* CMilitaryOverlay::Impl::GetWnd() { return creationWindow; }

bool CMilitaryOverlay::CreationEvent(UINT message, UINT flags, CPoint point,
    CCoordMgr* coord, CWnd* window)
{
    if (message == p->creationRelease && p->creationRelease != 0)
    {
        p->creationRelease = 0;
        return true;
    }
    if (!p->adding || !p->creationTool || !window || !coord)
        return false;
    p->creationCoord = coord;
    p->creationWindow = window;
    CRect rect;
    window->GetClientRect(&rect);
    p->pixels->SetViewRect(rect);
    CClientDC dc(window);
    Gdiplus::Graphics graphics(dc.GetSafeHdc());
    switch (message)
    {
    case WM_LBUTTONDOWN: p->creationTool->OnLButtonDown(&graphics, flags, point); break;
    case WM_LBUTTONUP: p->creationTool->OnLButtonUp(&graphics, flags, point); break;
    case WM_LBUTTONDBLCLK: p->creationTool->OnLButtonDblClk(&graphics, flags, point); break;
    case WM_RBUTTONDOWN: p->creationTool->OnRButtonDown(&graphics, flags, point); break;
    case WM_RBUTTONUP: p->creationTool->OnRButtonUp(&graphics, flags, point); break;
    case WM_MOUSEMOVE: p->creationTool->OnMouseMove(&graphics, flags, point); break;
    case WM_KEYDOWN: p->creationTool->OnKeyDown(&graphics, flags, 1, 0); break;
    default: return false;
    }
    if (p->creationCompleted)
    {
        // Never destroy the SDK tool from inside its completion callback.
        p->StopCreation();
        Finish();
        if (message == WM_RBUTTONDOWN) p->creationRelease = WM_RBUTTONUP;
        if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK)
            p->creationRelease = WM_LBUTTONUP;
    }
    window->Invalidate(FALSE);
    return true;
}

CMilitaryOverlay::CMilitaryOverlay():p(new Impl){}

CMilitaryOverlay::~CMilitaryOverlay(){delete p;}

// History contains serialized SDK properties and geographic coordinates, never
// SDK pointers or screen-projected anchor coordinates. A drag is one edit.
bool CMilitaryOverlay::Impl::Capture(MilitaryHistoryState& state)
{
    try
    {
        CMemFile file;
        CArchive archive(&file, CArchive::store);
        archive << nextGroup << (DWORD)items.size();
        for (auto& item : items)
        {
            item->SerializeSymbol(archive);
            archive << (DWORD)item->points.size();
            for (const auto& point : item->points)
                archive << point.lon << point.lat;
        }
        archive.Close();
        state.data.resize((size_t)file.GetLength());
        file.SeekToBegin();
        if (!state.data.empty())
            file.Read(state.data.data(), (UINT)state.data.size());
        state.selection = selection;
        state.primary = selected;
        return true;
    }
    catch (CException* error) 
    {
        error->Delete();
    }
    return false;
}

bool CMilitaryOverlay::Impl::Restore(const MilitaryHistoryState& state)
{
    try
    {
        CMemFile file(const_cast<BYTE*>(state.data.data()), (UINT)state.data.size());
        CArchive archive(&file, CArchive::load);
        int next;
        DWORD count;
        archive >> next >> count;
        std::vector<std::unique_ptr<MilitaryItem>> restored;
        for (DWORD index = 0; index < count; ++index)
        {
            auto item = std::make_unique<MilitaryItem>();
            item->SerializeSymbol(archive);
            DWORD countPoints;
            archive >> countPoints;
            item->points.resize(countPoints);
            for (auto& point : item->points)
                archive >> point.lon >> point.lat;
            restored.push_back(std::move(item));
        }
        archive.Close();
        items.swap(restored);
        nextGroup = next;
        selection = state.selection;
        selected = state.primary;
        boxes.clear();
        modified = true;
        return true;
    }
    catch (CException* error) { error->Delete(); }
    return false;
}

bool CMilitaryOverlay::Impl::BeginChange()
{
    pendingHistory = Capture(pending);
    return pendingHistory;
}

void CMilitaryOverlay::Impl::CommitChange()
{
    if (!pendingHistory) 
        return;
    MilitaryHistoryState after;
    if (Capture(after) && after.data != pending.data)
    {
        undo.push_back(std::move(pending));
        // Bound history memory growth for long editing sessions.
        if (undo.size() > 50) 
            undo.erase(undo.begin());
        redo.clear();
    }
    pendingHistory = false;
    pending = MilitaryHistoryState();
}

void CMilitaryOverlay::Impl::ResetHistory()
{
    undo.clear();
    redo.clear();
    pending = MilitaryHistoryState();
    pendingHistory = false;
}

bool CMilitaryOverlay::CanUndo() const { return !p->undo.empty(); }
bool CMilitaryOverlay::CanRedo() const { return !p->redo.empty(); }

bool CMilitaryOverlay::Undo()
{
    CancelGesture();
    p->StopCreation();
    p->adding.reset();
    if (!CanUndo())
        return false;
    MilitaryHistoryState current;
    if (!p->Capture(current) || !p->Restore(p->undo.back()))
        return false;
    p->redo.push_back(std::move(current));
    p->undo.pop_back();
    p->selectionMode = true;
    return true;
}

bool CMilitaryOverlay::Redo()
{
    CancelGesture();
    p->StopCreation();
    p->adding.reset();
    if (!CanRedo()) 
        return false;
    MilitaryHistoryState current;
    if (!p->Capture(current) || !p->Restore(p->redo.back()))
        return false;
    p->undo.push_back(std::move(current));
    p->redo.pop_back();
    p->selectionMode = true;
    return true;
}

bool CMilitaryOverlay::Choose(CWnd* owner,int layer)
{
    Cancel();
    if(!p->Ready())
    {
        AfxMessageBox(_T("군대부호 SDK가 초기화되지 않았습니다."));
        return false;
    }
    auto app=static_cast<CC4IMapApp*>(AfxGetApp());
    ICOPS::IWarSymPropertyEditorPtr editor;
    if(!app->m_piSymFac->CreatePropertyEditor(&editor) || !editor)
    {
        AfxMessageBox(_T("군대부호 선택창을 생성할 수 없습니다. ICOPS UI DLL과 설정을 확인하세요."));
        return false;
    }
    editor->SetWarSymFactory(app->m_piSymFac);
    auto item=std::make_unique<MilitaryItem>();
    if(!editor->OpenSymbolSelector(p->lastCode,owner,&item->m_piSym) || !item->m_piSym) 
        return false;
    p->lastCode=item->m_piSym->GetSymbolCode();
    item->layer=layer; 
    p->selected=-1;
    p->selectionMode=true;
    p->adding=std::move(item);
    if (!p->StartCreation(owner))
    {
        p->StopCreation();
        p->adding.reset();
        AfxMessageBox(_T("군대부호 입력 도구를 생성할 수 없습니다."));
        return false;
    }
    return true;
}

bool CMilitaryOverlay::Edit(CWnd* owner)
{
    if(SelectionCount()!=1 || !p->Ready()) 
        return false;
    ICOPS::IWarSymPropertyEditorPtr editor;
    auto app=static_cast<CC4IMapApp*>(AfxGetApp());
    if(!app->m_piSymFac->CreatePropertyEditor(&editor)||!editor)
        return false;
    editor->SetWarSymFactory(app->m_piSymFac);
    if (!p->BeginChange())
        return false;
    editor->SetTargetSymbol(p->items[p->selected]->m_piSym);
    const bool ok=!!editor->OpenEditor(_T("군대부호 속성 편집"),owner);
    p->modified=true;
    p->items[p->selected]->m_piSym->InvalidateSymbolImage();
    p->CommitChange();
    return ok;
}

bool CMilitaryOverlay::Impl::Bounds(MilitaryItem& item, Gdiplus::Graphics& graphics,
    const std::vector<Gdiplus::PointF>& points, Gdiplus::RectF& rectangle)
{
    if(points.empty())
        return false;
    const auto state = graphics.Save();
    Gdiplus::RectF sdkBox;
    const bool measured = item.GetBoundingRect(&graphics,pixels,1.0,&sdkBox,TRUE) != FALSE;
    graphics.Restore(state);
    if(measured && std::isfinite(sdkBox.X) && std::isfinite(sdkBox.Y) &&
        std::isfinite(sdkBox.Width) && std::isfinite(sdkBox.Height) &&
        sdkBox.Width>=0 && sdkBox.Height>=0 && sdkBox.Width+sdkBox.Height>0)
    {
        rectangle=sdkBox;
        if(rectangle.Width<8)
        {
            rectangle.X-=(8-rectangle.Width)/2;
            rectangle.Width=8;
        }
        if(rectangle.Height<8)
        {
            rectangle.Y-=(8-rectangle.Height)/2;
            rectangle.Height=8;
        }
        return true;
    }
    // Some SDK symbols have no cached device bounds until first rendering.
    float left=points[0].X,right=left,top=points[0].Y,bottom=top;
    for(const auto& point:points)
    {
        left=std::min(left,point.X);
        right=std::max(right,point.X);
        top=std::min(top,point.Y);
        bottom=std::max(bottom,point.Y);
    }
    const float size=item.m_piSym->GetSymbolSize();
    const float padding=std::isfinite(size)?std::max(12.f,std::min(size*.75f,256.f)):16.f;
    rectangle=Gdiplus::RectF(left-padding,top-padding,right-left+2*padding,bottom-top+2*padding);
    return true;
}

void CMilitaryOverlay::Draw(CDC* dc,CCoordMgr* coord,const CLocalOverlay& layers)
{
    if(!dc || !coord || (p->items.empty()&&!p->adding)) 
        return;
    for(auto it=p->selection.begin();it!=p->selection.end();)
    {
        if(!p->Visible(p->items[*it]->layer,layers))
            it=p->selection.erase(it);
        else 
            ++it;
    }
    p->UpdatePrimary();
    Gdiplus::Graphics graphics(dc->GetSafeHdc());
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::Pen pen(Gdiplus::Color(255,0,120,255),1);
    auto draw=[&](MilitaryItem& item)
    {
        if(!p->Visible(item.layer,layers))
            return;
        std::vector<Gdiplus::PointF> points;
        if(!p->Prepare(item,coord,points))
            return;
        const auto state=graphics.Save();
        const INT_PTR required=item.m_piSym->CountAnchorPoints(0,(INT_PTR)points.size());
        if((required>0 && points.size()>=(size_t)required)||(required<0 && points.size()>=(size_t)-required))
            item.Draw(&graphics,points.data(),(INT_PTR)points.size(),1.0);
        else if(points.size()>1)
            graphics.DrawLines(&pen,points.data(),(INT)points.size());
        graphics.Restore(state);
    };
    for(auto& item:p->items)
        draw(*item);
    if (p->adding && p->creationTool)
        p->creationTool->DrawEditingStatus(&graphics);
    else if (p->adding)
        draw(*p->adding);
}

void CMilitaryOverlay::DrawSelection(CDC* dc,CCoordMgr* coord,const CLocalOverlay& layers)
{
    if(!dc || !coord) 
        return;
    Gdiplus::Graphics graphics(dc->GetSafeHdc());
    graphics.SetPageUnit(Gdiplus::UnitPixel);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeNone);
    graphics.SetCompositingMode(Gdiplus::CompositingModeSourceOver);
    Gdiplus::Pen halo(Gdiplus::Color(255,255,255,255),4.f);
    Gdiplus::Pen outline(Gdiplus::Color(255,0,100,240),2.f);
    Gdiplus::SolidBrush white(Gdiplus::Color(255,255,255,255));
    Gdiplus::RectF combined;
    bool hasCombined=false;
    auto selection=[&](MilitaryItem& item,bool handles)
    {
        if(!p->Visible(item.layer,layers)) 
            return;
        std::vector<Gdiplus::PointF> points;
        if(!p->Prepare(item,coord,points))
            return;
        Gdiplus::RectF box;
        if(!p->Bounds(item,graphics,points,box))
            return;
        box.Inflate(4.f,4.f);
        graphics.DrawRectangle(&halo,box);
        graphics.DrawRectangle(&outline,box);
        if(hasCombined)
        {
            Gdiplus::RectF united;Gdiplus::RectF::Union(united,combined,box);
            combined=united;
        }
        else
        {
            combined=box;
            hasCombined=true;
        }
        if(handles && !item.displayEnlarged)
            for(const auto& point:points)
            {
                graphics.FillRectangle(&white,point.X-4,point.Y-4,8.f,8.f);
                graphics.DrawRectangle(&outline,point.X-4,point.Y-4,8.f,8.f);
            }
    };
    for(int index:p->selection)
        if(index>=0 && (size_t)index<p->items.size())
            selection(*p->items[index],p->selection.size()==1 && p->items[index]->group==0);
    if(p->adding) 
        selection(*p->adding,true);
    if(hasCombined && p->selection.size()>1)
    {
        combined.Inflate(5.f,5.f);
        graphics.DrawRectangle(&halo,combined);
        outline.SetDashStyle(Gdiplus::DashStyleDash);
        graphics.DrawRectangle(&outline,combined);
    }
    if(p->boxing)
    {
        CRect rectangle(p->boxStart,p->boxEnd);
        rectangle.NormalizeRect();
        Gdiplus::SolidBrush fill(Gdiplus::Color(35,0,120,255));
        outline.SetDashStyle(Gdiplus::DashStyleDash);
        graphics.FillRectangle(&fill,rectangle.left,rectangle.top,rectangle.Width(),rectangle.Height());
        graphics.DrawRectangle(&outline,rectangle.left,rectangle.top,rectangle.Width(),rectangle.Height());
    }
}

void CMilitaryOverlay::Impl::UpdatePrimary()
{
    if(!selection.count(selected))
        selected=selection.empty() ? -1 : *selection.rbegin();
}

void CMilitaryOverlay::Impl::SelectUnit(int index,bool select)
{
    const auto& item=*items[index];
    for(size_t i=0;i<items.size();++i)
    {
        if((int)i!=index && (item.group==0 || items[i]->group!=item.group))
            continue;
        if(select) 
            selection.insert((int)i);
        else 
            selection.erase((int)i);
    }
    UpdatePrimary();
}

bool CMilitaryOverlay::Down(CPoint point,CCoordMgr* coord,const CLocalOverlay& layers,UINT flags)
{
    MilitaryPoint location;
    if(!MapScreenLonLat(coord,point.x,point.y,location.lon,location.lat))
        return false;
    p->consumed=false;
    if(p->adding)
    {
        p->consumed=true;
        if(!p->Visible(p->adding->layer,layers))
        {
            Cancel();
            return true;
        }
        p->adding->points.push_back(location);
        const auto count=p->adding->m_piSym->CountAnchorPoints(0,(INT_PTR)p->adding->points.size());
        if(count>0 && p->adding->points.size()>=(size_t)count)
            Finish();
        return true;
    }

    const bool control=(flags & MK_CONTROL)!=0;
    const bool additive=control || (flags & MK_SHIFT)!=0;
    p->selectionBefore=p->selection;
    p->boxes.clear();
    p->handle=-1;
    CClientDC dc(AfxGetMainWnd());
    Gdiplus::Graphics graphics(dc.GetSafeHdc());
    int hit=-1;
    for(int i=(int)p->items.size()-1;i>=0;--i)
    {
        auto& item=*p->items[i];
        if(!p->Visible(item.layer,layers))
            continue;
        std::vector<Gdiplus::PointF> points;
        if(!p->Prepare(item,coord,points))
            continue;
        Gdiplus::RectF box;
        if(!p->Bounds(item,graphics,points,box))
            continue;
        // Include a small hit tolerance even for thin/point symbols.
        box.Inflate(5.f,5.f);
        p->boxes.push_back({i,box});
        if(hit<0 && box.Contains((float)point.x,(float)point.y))
        {
            hit=i;
            if(!item.displayEnlarged && p->selection.size()==1 && p->selection.count(i) && item.group==0 && !control)
                for(size_t k=0;k<points.size();++k)
                    if(std::hypot(points[k].X-point.x,points[k].Y-point.y)<=8)
                    {
                        p->handle=(int)k;
                        break;
                    }
        }
    }
    if(hit>=0)
    {
        p->selectionMode=true;
        p->consumed=true;
        if(control)
        {
            p->SelectUnit(hit,p->selection.count(hit)==0);
            return true;
        }
        if(!p->selection.count(hit))
        {
            p->selection.clear();
            p->SelectUnit(hit,true);
        }
        p->selected=hit;
        p->last=location;
        p->original.clear();
        for(int index:p->selection)
            p->original[index]=p->items[index]->points;
        if (!p->BeginChange())
            return true;
        p->modifiedBefore=p->modified;
        p->dragging=true;
        return true;
    }
    if(!p->selectionMode && !control)
    {
        p->selection.clear();p->UpdatePrimary();
        return false;
    }
    p->boxing=true;
    p->consumed=true;
    p->boxStart=p->boxEnd=point;
    if(!additive)
        p->selection.clear();
    p->UpdatePrimary();
    return true;
}

bool CMilitaryOverlay::Move(CPoint point,CCoordMgr* coord)
{
    if(p->boxing)
    {
        p->boxEnd=point;
        return true;
    }
    if(!p->dragging || !Selected())
        return false;
    MilitaryPoint location;
    if(!MapScreenLonLat(coord,point.x,point.y,location.lon,location.lat))
        return true;
    if(location.lon==p->last.lon && location.lat==p->last.lat)
        return true;
    if(p->handle>=0)
        p->items[p->selected]->points[p->handle]=location;
    else
    {
        const double dx=std::remainder(location.lon-p->last.lon,360.0);
        const double dy=location.lat-p->last.lat;
        // Validate the entire group before changing any member.
        for(int index:p->selection)
            for(const auto& vertex: p->items[index]->points)
                if(vertex.lat+dy < -90 || vertex.lat+dy > 90)
                    return true;
        for(int index:p->selection)
            for(auto& vertex:p->items[index]->points)
            {
                vertex.lon=std::remainder(vertex.lon+dx,360.0);
                vertex.lat+=dy;
            }
    }
    p->modified=true;
    p->last=location;
    return true;
}

bool CMilitaryOverlay::Up()
{
    const bool active=p->dragging || p->boxing || p->consumed;
    if(p->boxing)
    {
        CRect rectangle(p->boxStart,p->boxEnd);
        rectangle.NormalizeRect();
        if(rectangle.Width()>=3 || rectangle.Height()>=3)
        {
            Gdiplus::RectF area((float)rectangle.left,(float)rectangle.top,
                (float)std::max(1,rectangle.Width()),(float)std::max(1,rectangle.Height()));
            for(const auto& box:p->boxes)
                if(area.IntersectsWith(box.bounds))
                    p->SelectUnit(box.index,true);
        }
    }
    if (p->dragging) p->CommitChange();
    p->consumed=false;
    p->dragging=false;
    p->boxing=false;
    p->original.clear();
    p->selectionBefore.clear();
    p->boxes.clear();
    p->UpdatePrimary();
    return active;
}

bool CMilitaryOverlay::Finish()
{
    if(!p->adding || p->creationTool)
        return false;
    const auto n=p->adding->m_piSym->CountAnchorPoints(0,(INT_PTR)p->adding->points.size());
    if(n==0 || p->adding->points.size()<(size_t)std::abs(n))
        return false;
    if (!p->BeginChange())
        return false;
    p->modified=true;
    p->items.push_back(std::move(p->adding));
    p->selected=(int)p->items.size()-1;
    p->selection={p->selected};
    p->selectionMode=true;
    p->CommitChange();
    return true;
}

void CMilitaryOverlay::CancelGesture()
{
    p->pendingHistory=false;
    p->pending=MilitaryHistoryState();
    if(p->dragging)
    {
        for(const auto& entry:p->original)
            p->items[entry.first]->points=entry.second;
        p->modified=p->modifiedBefore;
    }
    if(p->boxing)
        p->selection=p->selectionBefore;
    p->dragging=p->boxing=p->consumed=false;
    p->original.clear();p->boxes.clear();p->selectionBefore.clear();
    p->UpdatePrimary();
}

void CMilitaryOverlay::Cancel()
{
    CancelGesture();
    p->StopCreation();
    p->adding.reset();
    p->selection.clear();p->selected=-1;
    p->selectionMode=false;
}

void CMilitaryOverlay::SelectMode()
{
    CancelGesture();
    p->StopCreation();
    p->adding.reset();
    p->selectionMode=true;
}

bool CMilitaryOverlay::SelectionMode() const 
{ 
    return p->selectionMode;
}

bool CMilitaryOverlay::Selected() const 
{ 
    return !p->selection.empty(); 
}

size_t CMilitaryOverlay::SelectionCount() const 
{ 
    return p->selection.size();
}

void CMilitaryOverlay::SelectAll(const CLocalOverlay& layers)
{
    SelectMode();
    p->selection.clear();
    for(size_t i=0;i<p->items.size();++i)
        if(p->Visible(p->items[i]->layer,layers) &&
            (!layers.ActiveLayer() || p->items[i]->layer==layers.ActiveLayer()))
            p->selection.insert((int)i);
    p->UpdatePrimary();
}

bool CMilitaryOverlay::CanGroup() const
{
    if(p->selection.size()<2 || p->dragging || p->boxing || p->adding) 
        return false;
    const auto& first=*p->items[*p->selection.begin()];
    bool different=first.group==0;
    for(int index:p->selection)
    {
        const auto& item=*p->items[index];
        if(item.layer!=first.layer) 
            return false;
        different |= item.group!=first.group;
    }
    return different;
}

bool CMilitaryOverlay::CanUngroup() const
{
    if(p->dragging || p->boxing || p->adding)
        return false;
    for(int index:p->selection) 
        if(p->items[index]->group>0) 
            return true;
    return false;
}

bool CMilitaryOverlay::GroupSelection(bool ungroup)
{
    if(ungroup ? !CanUngroup() : !CanGroup())
        return false;
    if (!ungroup && p->nextGroup==INT_MAX)
        return false;
    if (!p->BeginChange())
        return false;
    if(ungroup)
    {
        std::set<int> groups;
        for(int index:p->selection) 
            groups.insert(p->items[index]->group);
        groups.erase(0);
        for(auto& item:p->items) 
            if(groups.count(item->group))
                item->group=0;
        if(p->selected>=0) 
            p->selection={p->selected};
    }
    else
    {
        if(p->nextGroup==INT_MAX) 
            return false;
        const int group=p->nextGroup++;
        for(int index:p->selection)
            p->items[index]->group=group;
    }
    p->modified=true;
    p->CommitChange();
    return true;
}

bool CMilitaryOverlay::Delete()
{
    if(!Selected()) 
        return false;
    if (!p->BeginChange())
        return false;
    // Descending indices keep the remaining selections valid during erasure.
    for(auto index=p->selection.rbegin();index!=p->selection.rend();++index)
        p->items.erase(p->items.begin()+*index);
    p->selection.clear();
    p->selected=-1;
    p->original.clear();
    p->dragging=p->boxing=p->consumed=false;
    p->modified=true;
    p->CommitChange();
    return true;
}

bool CMilitaryOverlay::Modified()const
{
    return p->modified;
}

void CMilitaryOverlay::Clear()
{
    Cancel();
    p->items.clear();
    p->ResetHistory();
    p->nextGroup=1;
    p->modified=false;
}

size_t CMilitaryOverlay::Count(int layer)const
{
    size_t n=0;
    for(const auto& i:p->items)
        if(i->layer==layer)
            ++n;
    return n;
}

// SDK test_warsym XML: iov/item, symbol assembly, coordinates and SaveItemProperty.
// WGS84 anchors come from our model, never the SDK's temporary screen coordinates.
bool CMilitaryOverlay::Save(const CString& path, CString& error) const
{
    CString temporary = path + _T(".military.tmp");
    try
    {
        MSXML2::IXMLDOMDocument2Ptr document;
        if (FAILED(document.CreateInstance(__uuidof(MSXML2::DOMDocument60))))
            AfxThrowArchiveException(CArchiveException::badSchema);
        document->async = VARIANT_FALSE;
        document->validateOnParse = VARIANT_FALSE;
        document->resolveExternals = VARIANT_FALSE;
        if (document->loadXML(_bstr_t(L"<?xml version=\"1.0\" encoding=\"utf-8\"?><iov/>")) != VARIANT_TRUE)
            AfxThrowArchiveException(CArchiveException::badSchema);
        auto symbols = document->documentElement;
        for (const auto& item : p->items)
        {
            CString assembly;
            if (!item->m_piSym || !item->GetAssembleStream(assembly) || item->points.empty())
                AfxThrowArchiveException(CArchiveException::badSchema);
            auto element = document->createElement(_bstr_t("item"));
            element->setAttribute(_bstr_t("symbol"), _variant_t((LPCWSTR)CT2W(assembly, CP_ACP)));
            element->setAttribute(_bstr_t("code"), _variant_t(item->m_piSym->GetSymbolCode()));
            element->setAttribute(_bstr_t("layer"), _variant_t(item->layer));
            element->setAttribute(_bstr_t("group"), _variant_t(item->group));
            std::ostringstream coordinates;
            coordinates.imbue(std::locale::classic());
            coordinates << std::setprecision(17);
            for (size_t index = 0; index < item->points.size(); ++index)
            {
                if (index) coordinates << ',';
                coordinates << item->points[index].lon << ',' << item->points[index].lat;
            }
            element->setAttribute(_bstr_t("coord"), _variant_t(coordinates.str().c_str()));
            item->SaveItemProperty(element);
            element->setAttribute(_bstr_t("rotation"), _variant_t((double)item->m_piSym->GetSymbolRotate()));
            symbols->appendChild(element);
        }
        CW2A utf8((const wchar_t*)document->xml, CP_UTF8);
        std::unique_ptr<CPLXMLNode, decltype(&CPLDestroyXMLNode)> tree(
            CPLParseXMLString(utf8), CPLDestroyXMLNode);
        if (!tree)
            AfxThrowArchiveException(CArchiveException::badSchema);
        char* formatted = CPLSerializeXMLTree(tree.get());
        std::unique_ptr<char, decltype(&CPLFree)> text(formatted, CPLFree);
        if (!formatted)
            AfxThrowMemoryException();
        CFile file(temporary, CFile::modeCreate | CFile::modeWrite | CFile::shareExclusive);
        const std::string bytes = OverlayXmlFormat::EscapeAttributeWhitespace(formatted);
        file.Write(bytes.data(), (UINT)bytes.size());
        file.Flush();
        file.Close();
        if (!MoveFileEx(temporary, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            AfxThrowFileException(CFileException::genericException);
    
        return true;
    }
    catch (const _com_error&) 
    { 
        error = _T("Military symbol XML serialization failed."); 
    }
    catch (CException* exception)
    {
        exception->Delete();
        error = _T("Military symbol XML save failed. Existing file preserved.");
    }
    DeleteFile(temporary);
    return false;
}

bool CMilitaryOverlay::LoadXml(const CString& path, CString& error, bool& recognized)
{
    recognized = false;
    try
    {
        MSXML2::IXMLDOMDocument2Ptr document;
        if (FAILED(document.CreateInstance(__uuidof(MSXML2::DOMDocument60))))
            AfxThrowArchiveException(CArchiveException::badSchema);
        document->async = VARIANT_FALSE;
        document->validateOnParse = VARIANT_FALSE;
        document->resolveExternals = VARIANT_FALSE;
        if (document->load(_variant_t((LPCWSTR)CT2W(path, CP_ACP))) != VARIANT_TRUE)
            AfxThrowArchiveException(CArchiveException::badSchema);
        auto root = document->documentElement;
        if (!root)
            AfxThrowArchiveException(CArchiveException::badSchema);
        const bool standalone = _bstr_t(root->nodeName) == _bstr_t("iov");
        if (!standalone && _bstr_t(root->nodeName) != _bstr_t("ovd"))
            return true;
        recognized = true;
        auto nodes = root->selectNodes(_bstr_t(standalone ? "item" : "iov/item"));
        if (nodes->length > 100000 || (nodes->length && !p->Ready()))
            AfxThrowArchiveException(CArchiveException::badSchema);
        std::vector<std::unique_ptr<MilitaryItem>> loaded;
        std::map<int, int> groupLayers;
        int nextGroup = 1;
        auto app = static_cast<CC4IMapApp*>(AfxGetApp());
        for (long index = 0; index < nodes->length; ++index)
        {
            MSXML2::IXMLDOMNodePtr node = nodes->item[index];
            MSXML2::IXMLDOMElementPtr element = node;
            auto item = std::make_unique<MilitaryItem>();
            const auto attribute = [&](const char* name) -> CString 
            {
                auto value = element->getAttribute(_bstr_t(name));
                if (value.vt != VT_BSTR) 
                    AfxThrowArchiveException(CArchiveException::badSchema);
                return CString(CW2T(value.bstrVal, CP_ACP));
            };
            const auto integer = [&](const char* name) -> int {
                CString value = attribute(name);
                TCHAR* end = nullptr;
                long result = _tcstol(value, &end, 10);
                if (end == (LPCTSTR)value || *end || result < 0 || result > 1000000)
                    AfxThrowArchiveException(CArchiveException::badSchema);
                return (int)result;
            };
            const auto has = [&](const char* name) {
                return element->getAttribute(_bstr_t(name)).vt == VT_BSTR;
            };
            item->layer = has("layer") ? integer("layer") : 1;
            item->group = has("group") ? integer("group") : 0;
            CString assembly = attribute("symbol");
            CString code = has("code") ? attribute("code") : assembly.SpanExcluding(_T(";"));
            if (!app->m_piSymFac->CreateSymbol(code, &item->m_piSym) || !item->m_piSym ||
                !item->SetAssembleStream(assembly))
                AfxThrowArchiveException(CArchiveException::badSchema);
            CString coordinateText = attribute("coord");
            CT2A coordinateBytes(coordinateText, CP_UTF8);
            std::string coordinates(coordinateBytes);
            std::replace(coordinates.begin(), coordinates.end(), ',', ' ');
            std::istringstream input(coordinates);
            input.imbue(std::locale::classic());
            while (input >> std::ws && !input.eof())
            {
                MilitaryPoint point;
                if (!(input >> point.lon >> point.lat) || !std::isfinite(point.lon) ||
                    !std::isfinite(point.lat) || std::abs(point.lon) > 180 ||
                    std::abs(point.lat) > 90 || item->points.size() >= 100000)
                    AfxThrowArchiveException(CArchiveException::badSchema);
                item->points.push_back(point);
            }
            if (item->points.empty())
                AfxThrowArchiveException(CArchiveException::badSchema);
            item->LoadItemProperty(node);
            CString rotationText = has("rotation") ? attribute("rotation") : _T("0");
            CT2A rotationBytes(rotationText, CP_UTF8);
            std::istringstream rotationInput((const char*)rotationBytes);
            rotationInput.imbue(std::locale::classic());
            double rotation = 0;
            if (!(rotationInput >> rotation) || !std::isfinite(rotation) || rotationInput.peek() != EOF)
                AfxThrowArchiveException(CArchiveException::badSchema);
            item->m_piSym->SetSymbolRotate((Gdiplus::REAL)rotation);
            if (item->group)
            {
                if (groupLayers.count(item->group) && groupLayers[item->group] != item->layer)
                    AfxThrowArchiveException(CArchiveException::badSchema);
                groupLayers[item->group] = item->layer;
                nextGroup = std::max(nextGroup, item->group + 1);
            }
            loaded.push_back(std::move(item));
        }
        Cancel();
        p->ResetHistory();
        p->items.swap(loaded);
        p->nextGroup = nextGroup;
        p->modified = false;
        return true;
    }
    catch (const _com_error&) 
    {
        error = _T("Invalid military symbol XML.");
    }
    catch (CException* exception)
    {
        exception->Delete();
        error = _T("Military symbol XML load failed. Existing symbols preserved.");
    }
    return false;
}

bool CMilitaryOverlay::Load(const CString& path,CString& error)
{
    bool recognized = false;
    if (!LoadXml(path, error, recognized)) 
        return false;
    if (recognized)
        return true;
    if(GetFileAttributes(path+_T(".warsym"))==INVALID_FILE_ATTRIBUTES)
    {
        Clear();
        return true;
    }
    try
    {
        if(!p->Ready()) AfxThrowArchiveException(CArchiveException::badSchema);
        CFile file(path+_T(".warsym"),CFile::modeRead|CFile::shareDenyWrite);
        CArchive archive(&file,CArchive::load);
        DWORD magic,count;
        archive >> magic >> count;
        if((magic!=0x57535931 && magic!=0x57535932)||count>100000)
            AfxThrowArchiveException(CArchiveException::badSchema);
        std::vector<std::unique_ptr<MilitaryItem>> loaded;
        auto app=static_cast<CC4IMapApp*>(AfxGetApp());
        std::map<int,int> groupLayers;
        int nextGroup=1;
        for(DWORD index=0;index<count;++index)
        {
            auto item=std::make_unique<MilitaryItem>();
            DWORD points;
            if(magic==0x57535932)
                item->SerializeSymbol(archive);
            else
            {
                CString code,assembly;
                archive >> item->layer >> code >> assembly;
                if(!app->m_piSymFac->CreateSymbol(code,&item->m_piSym)||!item->m_piSym ||
                    !item->SetAssembleStream(assembly))
                    AfxThrowArchiveException(CArchiveException::badSchema);
            }
            archive >> points;
            if(points==0 || points>100000 || item->layer<0 || item->group<0 || item->group==INT_MAX)
                AfxThrowArchiveException(CArchiveException::badSchema);
            if(item->group>0)
            {
                if(groupLayers.count(item->group) && groupLayers[item->group]!=item->layer)
                    AfxThrowArchiveException(CArchiveException::badSchema);
                groupLayers[item->group]=item->layer;
                nextGroup=std::max(nextGroup,item->group+1);
            }
            item->points.resize(points);
            for(auto& vertex:item->points)
            {
                archive >> vertex.lon >> vertex.lat;
                if(!std::isfinite(vertex.lon)||!std::isfinite(vertex.lat)||
                    std::abs(vertex.lon)>180 || std::abs(vertex.lat)>90)
                    AfxThrowArchiveException(CArchiveException::badSchema);
            }
            loaded.push_back(std::move(item));
        }
        archive.Close();
        file.Close();
        Cancel();p->ResetHistory();
        p->items.swap(loaded);
        p->nextGroup=nextGroup;
        p->modified=false;
        return true;
    }
    catch(CException* exception)
    {
        exception->Delete();
        error=_T("군대부호 불러오기 실패. 파일 형식과 부호 데이터를 확인하세요 (.warsym).");
        return false;
    }
}
#pragma pack(pop)

#pragma pack(push,8)
#include "cpl_json.h"
#include "ICOPS_WarSym/ICOPS_WarSymCommon.h"
#pragma pack(8)
std::string CMilitaryOverlay::SyncObjects(CCoordMgr*) const
{
    CPLJSONArray objects;
    size_t index=0;
    for(const auto& item:p->items)
    {
        CPLJSONObject object;
        object.Add("id",std::to_string(index++));
        object.Add("layer",item->layer);
        object.Add("group",item->group);
        object.Add("symbolSize",(double)item->m_piSym->GetSymbolSize());
        object.Add("transparency",(int)item->m_piSym->GetTransparency());
        object.Add("rotation",(double)item->m_piSym->GetSymbolRotate());
        if (const auto mode=item->m_piSym->GetDrawMode())
        {
            object.Add("hasDrawMode",true);
            object.Add("bgWhite",mode->isBgWhite!=FALSE);
            object.Add("colorMode",mode->isColorMode!=FALSE);
            object.Add("fillFrame",mode->fillFrame!=FALSE);
            object.Add("showFrame",mode->showFrame!=FALSE);
            object.Add("showIcon",mode->showIcon!=FALSE);
            object.Add("civilian",mode->civ!=FALSE);
            object.Add("luminance",(int)mode->luminance);
            object.Add("displayType",(int)mode->dispType);
            object.Add("symbolState",(int)mode->symState);
        }
        CStringW code(item->m_piSym->GetSymbolCode()),assembly(item->m_piSym->GetAssembleStream());
        object.Add("code",std::string(CW2A(code,CP_UTF8)));
        object.Add("assembly",std::string(CW2A(assembly,CP_UTF8)));
        CPLJSONArray points;
        for(const auto& point:item->points)
        {
            CPLJSONArray pair;pair.Add(point.lon);pair.Add(point.lat);points.Add(pair);
        }
        object.Add("points",points);objects.Add(object);
    }
    return objects.Format(CPLJSONObject::PrettyFormat::Plain);
}

#pragma pack(pop)

void CMilitaryOverlay::Swap(CMilitaryOverlay& other)
{
    std::swap(p, other.p);
}

void CMilitaryOverlay::MarkSaved()
{
    p->modified = false;
}

void CMilitaryOverlay::EnsureLayers(CLocalOverlay& overlay)
{
    std::map<int, int> mapping;
    for (const auto& layer : overlay.Layers()) mapping[layer.id] = layer.id;
    for (auto& item : p->items)
    {
        auto found = mapping.find(item->layer);
        if (found == mapping.end())
        {
            CString name;
            name.Format(_T("군대부호 %d"), item->layer);
            const int layer = overlay.AddLayer(name);
            if (layer <= 0) continue;
            found = mapping.emplace(item->layer, layer).first;
        }
        item->layer = found->second;
    }
}

// Enlarge only projected anchors. item.points remains the authoritative WGS84 geometry.
void CMilitaryOverlay::Impl::ApplyDisplaySize(MilitaryItem& item, std::vector<Gdiplus::PointF>& points)
{
    item.displayEnlarged = false;
    if (tacticalDisplaySize <= 0 || points.size() < 2 || !item.m_piSym) return;
    CString code(item.m_piSym->GetSymbolCode());
    if (code.IsEmpty() || code[0] != _T('G')) return;
    float left=points[0].X, right=left, top=points[0].Y, bottom=top;
    for (const auto& point : points)
    {
        left=std::min(left,point.X);right=std::max(right,point.X);
        top=std::min(top,point.Y);bottom=std::max(bottom,point.Y);
    }
    const double span=std::max(right-left,bottom-top);
    const double symbolSize=item.m_piSym->GetSymbolSize();
    const double target=tacticalDisplaySize * (std::isfinite(symbolSize) && symbolSize>0 ? symbolSize/7. : 1.);
    if (!std::isfinite(span) || span < 1e-12 || span >= target) return;
    const double scale=std::min(target,2048.)/span;
    if (scale <= 1.) return;
    const double x=(double(left)+right)*.5, y=(double(top)+bottom)*.5;
    for (auto& point : points)
    {
        point.X=float(x+(point.X-x)*scale);
        point.Y=float(y+(point.Y-y)*scale);
    }
    item.displayEnlarged = true;
}
void CMilitaryOverlay::SetTacticalDisplaySize(int pixels)
{
    CancelGesture();
    p->tacticalDisplaySize=std::max(0,std::min(pixels,384));
}
int CMilitaryOverlay::TacticalDisplaySize() const { return p->tacticalDisplaySize; }

// Fit the collection as a whole; never resize individual geographic symbols.
bool CMilitaryOverlay::FitToWindow(CCoordMgr* coord, const CRect& rectangle)
{
    if (!coord || p->items.empty() || rectangle.Width() < 32 || rectangle.Height() < 32)
        return false;
    double left = DBL_MAX, right = -DBL_MAX, top = DBL_MAX, bottom = -DBL_MAX;
    for (const auto& item : p->items)
        for (const auto& point : item->points)
        {
            double x, y;
            coord->WorldLonLat2ScreenXY(point.lon, point.lat, &x, &y,
                coord->m_fCenterX, coord->m_fCenterY, coord->m_fScale);
            if (!std::isfinite(x) || !std::isfinite(y)) return false;
            left = std::min(left, x); right = std::max(right, x);
            top = std::min(top, y); bottom = std::max(bottom, y);
        }
    if (left > right || !(coord->m_fScale > 0)) return false;
    const double width = right-left, height = bottom-top;
    double ratio = 1.0;
    if (width > 1e-9 || height > 1e-9)
        ratio = std::min(rectangle.Width() * 0.75 / std::max(width, 1e-9),
            rectangle.Height() * 0.75 / std::max(height, 1e-9));
    const double scale = std::max(1e-6, std::min(1e9, coord->m_fScale * ratio));
    ratio = scale / coord->m_fScale;
    const auto center = rectangle.CenterPoint();
    coord->m_fCenterX = center.x - ((left+right)*0.5-coord->m_fCenterX)*ratio;
    coord->m_fCenterY = center.y - ((top+bottom)*0.5-coord->m_fCenterY)*ratio;
    coord->m_fScale = scale;
    return true;
}
