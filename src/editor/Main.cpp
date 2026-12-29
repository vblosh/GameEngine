#include "Browser.hpp"
#include "Inspector.hpp"
#include "Preview.hpp"
#include "Viewport.hpp"
#include <objbase.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <algorithm>
#include <fstream>
#include <format>
#include <stdexcept>
#pragma comment(linker,"/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace editor {
namespace {
constexpr UINT updatePanels = WM_APP + 73;
enum Command {
    FileMenu=100, EditMenu, ViewMenu, AddMenu, SnapMenu, Help, Play, New, Open, Game, Save, SaveAs,
    Startup, Quit, Undo, Redo, Copy, Paste, Duplicate, Remove, Focus, AddBox, AddLight, AddWaypoint,
    AddTrigger, Camera, Environment, Tree, Properties, Bottom, Maximize, ClearLog,
    Tool=200, View=220, Overlay=230, Snap=240, Angle=250
};
constexpr const wchar_t* tools[]{L"Select",L"Move",L"Rotate",L"Scale",L"Draw box",L"Link"};
constexpr const wchar_t* modes[]{L"Perspective",L"Top",L"Front",L"Side"};
constexpr const wchar_t* layers[]{L"Grid",L"Collision bounds",L"Lights",L"Invisible objects and triggers",L"Navigation"};
constexpr float distances[]{0,.05f,.1f,.25f,.5f,1,2};
constexpr int angles[]{0,5,15,30,45,90};
constexpr COLORREF bg=RGB(22,25,32), panel=RGB(31,35,43), ink=RGB(224,230,240),
    muted=RGB(157,171,192), mint=RGB(72,210,187), active=RGB(40,77,79), line=RGB(50,57,69);

std::wstring wide(std::string_view input) {
    if (input.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8,0,input.data(),int(input.size()),nullptr,0);
    std::wstring out(n,0);
    MultiByteToWideChar(CP_UTF8,0,input.data(),int(input.size()),out.data(),n);
    return out;
}

Path chooseFile(HWND parent, const Path& root, bool game, bool save=false) {
    std::wstring name(32768,0);
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner=parent;
    dialog.lpstrTitle=game?L"Open game manifest":save?L"Save scene":L"Open scene";
    dialog.lpstrInitialDir=root.c_str();
    dialog.lpstrFilter=game?L"Game manifest (game.json)\0game.json\0\0":L"Scene (*.json)\0*.json\0\0";
    dialog.lpstrDefExt=L"json";
    dialog.lpstrFile=name.data();
    dialog.nMaxFile=DWORD(name.size());
    dialog.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    if (!(save?GetSaveFileNameW(&dialog):GetOpenFileNameW(&dialog))) return {};
    return Path(name.c_str());
}

Path chooseGame(HWND parent, Path base) {
    if (!exists(base/"games") && exists(base.parent_path()/"games")) base=base.parent_path();
    TASKDIALOGCONFIG c{sizeof(c)};
    c.hwndParent=parent;
    c.dwFlags=TDF_USE_COMMAND_LINKS|TDF_ALLOW_DIALOG_CANCELLATION|TDF_POSITION_RELATIVE_TO_WINDOW;
    c.pszWindowTitle=L"Level Editor";
    c.pszMainInstruction=L"Open a game";
    c.pszContent=L"Choose a project to edit its startup scene. Lua runs only when you press Play.";
    std::vector<TASKDIALOG_BUTTON> buttons;
    if (exists(base/"games/Arena/game.json")) buttons.push_back({101,L"Relay Arena\nArena geometry, spawn points and navigation"});
    if (exists(base/"games/Sandbox/game.json")) buttons.push_back({102,L"Courtyard Sandbox\nLanterns, steps and trigger volumes"});
    buttons.push_back({103,L"Browse…\nChoose a game.json file"});
    c.cButtons=UINT(buttons.size());
    c.pButtons=buttons.data();
    int id=0;
    if (FAILED(TaskDialogIndirect(&c,&id,nullptr,nullptr))) id=103;
    if (id==101) return base/"games/Arena";
    if (id==102) return base/"games/Sandbox";
    return id==103?chooseFile(parent,base,true).parent_path():Path{};
}

void fill(HDC dc, RECT rect, COLORREF color) {
    SetDCBrushColor(dc,color);
    FillRect(dc,&rect,(HBRUSH)GetStockObject(DC_BRUSH));
}

struct Button { int id; RECT rect; std::wstring text; };
struct App {
    Document doc;
    Viewport viewport;
    Inspector inspector;
    Browser browser;
    Preview preview;
    Path bin, screenshot;
    HWND window{}, log{};
    HFONT normal{}, bold{};
    HBRUSH logBackground=CreateSolidBrush(panel);
    int dpi=96, tool=0, mode=0, snap=3, angle=2, hot=0;
    bool layersOn[5]{true,false,true,true,true};
    bool left=true,right=true,bottom=true,maximized=false,ready=false,queued=false;
    int w{},h{},divider{},foot{},diag{},status{},bar{};
    std::vector<Button> buttons;
    std::wstring summary, hint;
    ~App(){DeleteObject(normal); DeleteObject(bold); DeleteObject(logBackground);}
    int px(int v) const {return MulDiv(v,dpi,96);}
    void fonts() {
        dpi=GetDpiForWindow(window);
        auto font=[&](int weight){return CreateFontW(-px(13),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");};
        auto n=font(FW_NORMAL),b=font(FW_SEMIBOLD);
        SendMessageW(log,WM_SETFONT,(WPARAM)n,TRUE);
        DeleteObject(normal); DeleteObject(bold); normal=n; bold=b;
    }
    void message(const std::string& msg) {
        if (msg.empty() || !log) return;
        auto text=wide(msg);
        if (text.size()>24000) text=text.substr(text.size()-24000);
        if (GetWindowTextLengthW(log)>30000) SetWindowTextW(log,L"");
        if (text.back()!='\n') text+=L"\r\n";
        SendMessageW(log,EM_SETSEL,-1,-1);
        SendMessageW(log,EM_REPLACESEL,0,(LPARAM)text.c_str());
        SendMessageW(log,EM_SCROLLCARET,0,0);
    }
    void schedule() {
        if (!queued){queued=true; PostMessageW(window,updatePanels,0,0);}
    }
    void error(const std::exception& e) {
        message(e.what());
        if (!screenshot.empty()) { OutputDebugStringW(wide(e.what()).c_str()); PostQuitMessage(2); return; }
        MessageBoxW(window,wide(e.what()).c_str(),L"Level Editor",MB_OK|MB_ICONERROR);
    }
    void update() {
        queued=false;
        if(!ready) return;
        viewport.refresh();
        browser.refresh();
        inspector.refresh();
        auto title=(doc.dirty()?L"* ":L"")+(doc.file.empty()?std::wstring(L"Untitled"):doc.file.filename().wstring())+
            L"    /    "+doc.root.filename().wstring()+L"    —    Level Editor";
        SetWindowTextW(window,title.c_str());
        summary=std::format(L"{} entities     {} lights     {} waypoints     {} selected",
            doc.world.entities.size(),doc.world.lights.size(),doc.world.waypoints.size(),doc.selection.size());
        std::set<std::string> seen;
        for(auto& [id,e]:doc.world.entities) if(!e.name.empty()&&!seen.insert(e.name).second){
            message("Duplicate name: "+e.name+". Lua finds the first matching entity."); break;
        }
        InvalidateRect(window,nullptr,FALSE);
    }
    void layout() {
        if (!ready) return;
        RECT rect{}; GetClientRect(window,&rect);
        w=rect.right; h=rect.bottom;
        if (!w || !h) return;
        bar=px(83); status=h-px(26);
        foot=status-((bottom&&!maximized)?std::min(px(174),h/4):0);
        divider=left&&!maximized?std::min(px(236),w/4):0;
        int end=right&&!maximized?w-std::min(px(306),w/3):w;
        diag=std::clamp(w/2,px(300),std::max(px(300),w-px(260)));
        auto place=[](HWND child,int x,int y,int width,int height,bool show) {
            SetWindowPos(child,nullptr,x,y,std::max(width,1),std::max(height,1),
                SWP_NOZORDER|SWP_NOACTIVATE|(show?SWP_SHOWWINDOW:SWP_HIDEWINDOW));
        };
        place(browser.tree(),0,bar,divider-1,foot-bar-1,divider!=0);
        place(viewport.hwnd(),divider,bar,end-divider,foot-bar-1,true);
        place(inspector.hwnd(),end+1,bar,w-end-1,foot-bar-1,end!=w);
        place(browser.assets(),0,foot,diag-1,status-foot-1,foot!=status);
        place(log,diag+px(12),foot+px(34),w-diag-px(20),status-foot-px(40),foot!=status);
        buttons.clear();
        int x=px(10);
        auto add=[&](int id,int width,std::wstring text,int row=0){
            int y=px(row?46:6);
            buttons.push_back({id,{x,y,x+px(width),y+px(30)},std::move(text)});
            x+=px(width+3);
        };
        add(FileMenu,48,L"File"); add(EditMenu,48,L"Edit"); add(ViewMenu,52,L"View");
        add(AddMenu,80,L"+ Create"); add(Help,48,L"Help");
        x+=px(12);
        add(Save,55,L"Save"); add(Undo,56,L"Undo"); add(Redo,56,L"Redo");
        x=w-px(112); add(Play,100,preview.running()?L"Running":L"▶  Play   F5");
        x=px(10);
        for(int i=0;i<6;++i) add(Tool+i,i==4?78:60,tools[i],1);
        x+=px(8);
        for(int i=0;i<4;++i) add(View+i,i?48:96,modes[i],1);
        x+=px(8);
        add(SnapMenu,130,std::format(L"Snap  {:g}  /  {}°",distances[snap],angles[angle]),1);
        if(foot!=status) buttons.push_back({ClearLog,{w-px(66),foot+px(3),w-px(8),foot+px(30)},L"Clear"});
        InvalidateRect(window,nullptr,FALSE);
    }
    void paint(HDC dc) {
        auto label=[&](RECT r,const std::wstring& s,COLORREF color,HFONT font,bool center=false) {
            SetTextColor(dc,color);
            SelectObject(dc,font);
            DrawTextW(dc,s.c_str(),-1,&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS|(center?DT_CENTER:DT_LEFT));
        };
        SetBkMode(dc,TRANSPARENT);
        fill(dc,{0,0,w,h},line);
        fill(dc,{0,0,w,px(41)},bg);
        fill(dc,{0,px(42),w,bar-1},panel);
        if(foot!=status) {
            fill(dc,{diag,foot,w,status-1},panel);
            label({diag+px(12),foot,w-px(70),foot+px(32)},L"DIAGNOSTICS",muted,bold);
        }
        fill(dc,{0,status,w,h},bg);
        label({px(12),status,w/2,h},summary,muted,normal);
        label({w/2,status,w-px(10),h},hint,mint,normal);
        for(auto& b:buttons) {
            bool on=b.id==Tool+tool||b.id==View+mode;
            bool play=b.id==Play;
            auto color=play?mint:b.id==hot?RGB(57,66,81):on?active:b.id==SnapMenu?line:0;
            if(color) {
                SelectObject(dc,GetStockObject(NULL_PEN));
                SelectObject(dc,GetStockObject(DC_BRUSH));
                SetDCBrushColor(dc,color);
                RoundRect(dc,b.rect.left,b.rect.top,b.rect.right,b.rect.bottom,px(9),px(9));
            }
            label(b.rect,b.text,play?bg:on?mint:ink,on||play?bold:normal,true);
        }
    }
    bool save(bool as=false) {
        Path path;
        if(as||doc.file.empty()) {
            path=chooseFile(window,doc.root,false,true);
            if(path.empty()) return false;
        }
        try {doc.save(path);}
        catch(const std::exception& e) {
            if(std::string(e.what()).find("externally")==std::string::npos) throw;
            if(MessageBoxW(window,L"The scene changed on disk. Overwrite the external changes?",L"Save scene",
                    MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)!=IDYES) return false;
            doc.save(path,true);
        }
        message("Scene saved.");
        schedule();
        return true;
    }
    bool confirm() {
        if(!doc.dirty()) return true;
        int choice=MessageBoxW(window,L"Save changes to the current level?",L"Level Editor",
            MB_YESNOCANCEL|MB_ICONQUESTION);
        return choice==IDNO || (choice==IDYES && save());
    }
    void add(int action) {
        Json next=doc.data;
        Vec pos=viewport.placement();
        Json v={pos.x,pos.y,pos.z};
        Kind kind=action==AddLight?Kind::Light:action==AddWaypoint?Kind::Waypoint:Kind::Entity;
        auto& array=next[kind==Kind::Light?"lights":kind==Kind::Waypoint?"waypoints":"entities"];
        Json obj={{"position",v}};
        if(kind==Kind::Waypoint) obj=v;
        if(kind==Kind::Entity) {
            bool trigger=action==AddTrigger;
            if(trigger){obj["trigger"]=true;obj["solid"]=false;obj["visible"]=false;}
            std::string prefix=trigger?"Trigger ":"Box ";
            size_t index=array.size()+1;
            while(doc.world.find(prefix+std::to_string(index)))++index;
            obj["name"]=prefix+std::to_string(index);
        }
        array.push_back(obj);
        auto index=array.size()-1;
        doc.apply(std::move(next),{{kind,index}});
        setTool(1);
    }
    void setTool(int id) {
        if(id==4 && mode>=2) viewport.setView(mode=1);
        viewport.setTool(id); tool=id;
        hint=id==4?L"Drag a footprint on the grid, then set the height.   Esc cancels.":
            id==5?L"Click two waypoints to connect them.   Esc cancels.":
            id==0?L"RMB + WASD   Fly      MMB   Pan      F   Focus      Ctrl + click   Multi-select":
            L"Drag an axis to transform.   Esc cancels.   F focuses the selection.";
        SetFocus(viewport.hwnd());
        InvalidateRect(window,nullptr,FALSE);
    }
    void popup(const Button& b) {
        POINT p{b.rect.left,b.rect.bottom}; ClientToScreen(window,&p);
        HMENU menu=CreatePopupMenu();
        auto item=[&](int id,const std::wstring& text,bool checked=false){
            AppendMenuW(menu,MF_STRING|(checked?MF_CHECKED:0),id,text.c_str());};
        auto sep=[&]{AppendMenuW(menu,MF_SEPARATOR,0,nullptr);};
        switch(b.id){
        case FileMenu:
            item(Game,L"Open game…"); item(New,L"New scene\tCtrl+N"); item(Open,L"Open scene…\tCtrl+O"); sep();
            item(Save,L"Save\tCtrl+S"); item(SaveAs,L"Save as…\tCtrl+Shift+S");
            item(Startup,L"Set as startup scene"); sep(); item(Quit,L"Exit\tAlt+F4");break;
        case EditMenu:
            item(Undo,L"Undo\tCtrl+Z"); item(Redo,L"Redo\tCtrl+Y");sep();
            item(Copy,L"Copy\tCtrl+C"); item(Paste,L"Paste\tCtrl+V");
            item(Duplicate,L"Duplicate\tCtrl+D"); item(Remove,L"Delete\tDel");break;
        case ViewMenu:
            item(Focus,L"Focus selection\tF"); item(Maximize,L"Maximize viewport\tF11",maximized);sep();
            item(Tree,L"Scene browser",left); item(Properties,L"Inspector",right); item(Bottom,L"Assets and diagnostics",bottom);sep();
            for(int i=0;i<5;++i)item(Overlay+i,layers[i],layersOn[i]);break;
        case AddMenu:
            item(Tool+4,L"Draw box\t5"); item(AddBox,L"Unit box"); item(AddTrigger,L"Trigger volume"); item(AddLight,L"Point light");
            item(AddWaypoint,L"Waypoint"); item(Tool+5,L"Link waypoints\t6");sep();
            item(Camera,L"Edit camera"); item(Environment,L"Edit background");break;
        case SnapMenu:
            for(int i=0;i<std::size(distances);++i)item(Snap+i,i?std::format(L"Grid  {:g}",distances[i]):L"Grid snap off",snap==i);
            sep();
            for(int i=0;i<std::size(angles);++i)item(Angle+i,i?std::format(L"Rotation  {}°",angles[i]):L"Rotation snap off",angle==i);
            break;
        }
        int id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_LEFTALIGN|TPM_TOPALIGN,p.x,p.y,0,window,nullptr);
        DestroyMenu(menu);
        if(id) command(id);
    }
    void command(int id) {
        if(id>=Tool && id<Tool+6) {setTool(id-Tool);return;}
        if(id>=View && id<View+4) {mode=id-View;if(tool==4 && mode>=2)setTool(0);viewport.setView(mode);SetFocus(viewport.hwnd());}
        if(id>=Overlay && id<Overlay+5) {auto& enabled=layersOn[id-Overlay];viewport.overlay(id-Overlay,enabled=!enabled);}
        if(id>=Snap && id<Snap+7) snap=id-Snap;
        if(id>=Angle && id<Angle+6) angle=id-Angle;
        if(id>=Snap) viewport.setSnap(distances[snap],float(angles[angle]));
        switch(id) {
        case New: if(confirm()) doc.create(doc.root);break;
        case Game: {auto path=chooseGame(window,bin); if(!path.empty()&&confirm()) doc.open(path);break;}
        case Open: {auto path=chooseFile(window,doc.root,false); if(!path.empty()&&confirm()) doc.open(doc.root,path);break;}
        case Save: save();return;
        case SaveAs: save(true);return;
        case Startup:
            if((doc.dirty()||doc.file.empty())&&!save()) return;
            if(MessageBoxW(window,L"Change game.json to start with this level?",L"Set startup scene",MB_YESNO)==IDYES){
                doc.setStartup(); message("Startup scene updated.");
            }break;
        case Quit: SendMessageW(window,WM_CLOSE,0,0);return;
        case Undo: doc.undo();break;
        case Redo: doc.redo();break;
        case Copy: doc.copy();message("Selection copied.");return;
        case Paste: doc.paste();break;
        case Duplicate: doc.duplicate();break;
        case Remove:
            for(auto ref:doc.selection) if(ref.kind==Kind::Entity && !doc.world.entities.at(ge::Id(ref.index+1)).name.empty()){
                if(MessageBoxW(window,L"Delete the selection? Lua may look up these objects by name.",L"Named object",MB_YESNO|MB_ICONWARNING)!=IDYES)return;
                break;
            }
            doc.erase();break;
        case AddBox:case AddTrigger:case AddLight:case AddWaypoint: add(id);break;
        case Environment:case Camera: doc.selection={{id==Camera?Kind::Camera:Kind::Scene,0}};right=true;maximized=false;break;
        case Focus: viewport.focusSelection();return;
        case Tree: left=!left;maximized=false;break;
        case Properties: right=!right;maximized=false;break;
        case Bottom: bottom=!bottom;maximized=false;break;
        case Maximize: maximized=!maximized;break;
        case ClearLog: SetWindowTextW(log,L"");return;
        case Play:
            if(!preview.running()) {
                preview.start(bin/"GameEngine.exe",doc.root,doc.data.dump());
                message("Playtest started from current edits. Close the player to return.");
            }
            break;
        case Help:
            MessageBoxW(window,L"Right mouse + WASD to fly, middle mouse to pan, wheel to zoom.\n"
                L"F focuses the selection. Ctrl-click adds or removes objects.\n"
                L"1–6 choose a tool. Esc cancels a drag. F11 expands the viewport.\n\n"
                L"Double-click a mesh to place it or a texture to assign it.\n"
                L"F5 runs your current edits. Only play games whose Lua you trust.\n\n"
                L"See docs/Editor.md for the full guide.",L"Level Editor controls",MB_OK);return;
        }
        layout();schedule();
    }
    bool shortcut(MSG msg) {
        if(msg.message!=WM_KEYDOWN || !IsChild(window,msg.hwnd) && msg.hwnd!=window) return false;
        wchar_t cls[64]{};
        GetClassNameW(msg.hwnd,cls,64);
        bool edit=!_wcsicmp(cls,L"Edit");
        bool ctrl=GetKeyState(VK_CONTROL)<0;
        int key=int(msg.wParam), id=0;
        if(key==VK_F5) id=Play;
        if(key==VK_F11) id=Maximize;
        if(ctrl){
            if(key=='S') id=GetKeyState(VK_SHIFT)<0?SaveAs:Save;
            if(key=='N') id=New;
            if(key=='O') id=Open;
            if(!edit) {
                if(key=='C') id=Copy;
                if(key=='V') id=Paste;
                if(key=='D') id=Duplicate;
                if(key=='Z') id=Undo;
                if(key=='Y') id=Redo;
            }
        } else if(!edit){
            if(key==VK_DELETE) id=Remove;
            if(key=='F') id=Focus;
            if(key>='1'&&key<='6') id=Tool+key-'1';
        }
        if(!id) return false;
        if(edit) SetFocus(window);
        SendMessageW(window,WM_COMMAND,id,0);
        return true;
    }
    void capture() {
        // WM_PRINT captures native controls. Composite the actual Direct3D frame separately.
        wchar_t path[MAX_PATH]{};
        if(!GetTempFileNameW(std::filesystem::temp_directory_path().c_str(),L"led",0,path))
            throw std::runtime_error("Cannot allocate viewport capture");
        struct Cleanup {
            const wchar_t* name;
            ~Cleanup(){ DeleteFileW(name); }
        } cleanup{path};
        if(!viewport.capture(path)) throw std::runtime_error("Viewport capture failed");
        auto view=(HBITMAP)LoadImageW(nullptr,path,IMAGE_BITMAP,0,0,LR_LOADFROMFILE|LR_CREATEDIBSECTION);

        if(!view) throw std::runtime_error("Invalid viewport capture");
        HDC screen=GetDC(window),dc=CreateCompatibleDC(screen),src=CreateCompatibleDC(screen);
        BITMAPINFO info{};
        auto& head=info.bmiHeader;
        head.biSize=sizeof(head); head.biWidth=w;head.biHeight=-h;
        head.biPlanes=1;head.biBitCount=32;head.biSizeImage=w*h*4;
        void* bits=nullptr;
        HBITMAP image=CreateDIBSection(screen,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        auto prev=SelectObject(dc,image), prevSrc=SelectObject(src,view);
        paint(dc);
        for(HWND child:{browser.tree(),browser.assets(),inspector.hwnd(),log}) {
            if(!IsWindowVisible(child)) continue;
            RECT r{}; GetWindowRect(child,&r);
            MapWindowPoints(nullptr,window,(POINT*)&r,2);
            int saved=SaveDC(dc);
            IntersectClipRect(dc,r.left,r.top,r.right,r.bottom);
            SetViewportOrgEx(dc,r.left,r.top,nullptr);
            SendMessageW(child,WM_PRINT,(WPARAM)dc,PRF_CLIENT|PRF_NONCLIENT|PRF_CHILDREN|PRF_ERASEBKGND);
            RestoreDC(dc,saved);
        }
        BITMAP size{};GetObjectW(view,sizeof(size),&size);
        BitBlt(dc,divider,bar,size.bmWidth,size.bmHeight,src,0,0,SRCCOPY);
        GdiFlush();
        BITMAPFILEHEADER file{0x4d42,54+head.biSizeImage,0,0,54};
        std::ofstream out(screenshot,std::ios::binary);
        out.write((char*)&file,sizeof(file)).write((char*)&head,sizeof(head)).write((char*)bits,head.biSizeImage);
        out.close();
        SelectObject(src,prevSrc);SelectObject(dc,prev);
        DeleteObject(view);DeleteObject(image);
        DeleteDC(src);DeleteDC(dc);ReleaseDC(window,screen);
        if(!out) throw std::runtime_error("Screenshot write failed");
    }
    LRESULT handle(UINT msg,WPARAM wp,LPARAM lp) {
        switch(msg){
        case WM_GETMINMAXINFO:{
            auto minimum=&((MINMAXINFO*)lp)->ptMinTrackSize;
            minimum->x=px(845);minimum->y=px(540);return 0;
        }
        case WM_DPICHANGED:{
            fonts();
            auto rc=(RECT*)lp;SetWindowPos(window,nullptr,rc->left,rc->top,rc->right-rc->left,rc->bottom-rc->top,SWP_NOZORDER);
            layout();return 0;
        }
        case WM_SIZE:if(wp!=SIZE_MINIMIZED)layout();return 0;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:{
            PAINTSTRUCT ps{};auto dc=BeginPaint(window,&ps);if(ready)paint(dc);EndPaint(window,&ps);return 0;
        }
        case WM_CTLCOLOREDIT:case WM_CTLCOLORSTATIC:
            SetTextColor((HDC)wp,ink);SetBkColor((HDC)wp,panel);return (LRESULT)logBackground;
        case WM_MOUSELEAVE:hot=0;InvalidateRect(window,nullptr,FALSE);return 0;
        case WM_LBUTTONDOWN:case WM_MOUSEMOVE:{
            POINT pos{short(LOWORD(lp)),short(HIWORD(lp))};
            if(msg==WM_LBUTTONDOWN) SetFocus(window);
            int next=0;
            for(auto b:buttons) if(PtInRect(&b.rect,pos)){
                if(msg==WM_LBUTTONDOWN){
                    if(b.id>=FileMenu&&b.id<=SnapMenu)popup(b);else command(b.id);
                    return 0;
                }
                next=b.id;
                break;
            }
            if(next!=hot) {
                hot=next; InvalidateRect(window,nullptr,FALSE);
                TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,window,0};TrackMouseEvent(&t);
            }
            return 0;
        }
        case WM_COMMAND: if(!lp) command(LOWORD(wp));return 0;
        case updatePanels: update();return 0;
        case WM_TIMER:
            if(wp==1&&preview.running()){
                message(preview.poll());
                if(!preview.running()){message("Playtest ended.");layout();}
            }
            if(wp==2){
                KillTimer(window,2);
                capture();

                DestroyWindow(window);
            }
            return 0;
        case WM_CLOSE:SetFocus(window);if(confirm())DestroyWindow(window);return 0;
        case WM_DESTROY:ready=false;PostQuitMessage(0);return 0;
        }
        return DefWindowProcW(window,msg,wp,lp);
    }
    static LRESULT CALLBACK procedure(HWND wnd,UINT msg,WPARAM wp,LPARAM lp) {
        auto self=(App*)GetWindowLongPtrW(wnd,GWLP_USERDATA);
        if(msg==WM_NCCREATE){
            self=(App*)((CREATESTRUCTW*)lp)->lpCreateParams;
            self->window=wnd;
            SetWindowLongPtrW(wnd,GWLP_USERDATA,(LONG_PTR)self);
        }
        if(!self) return DefWindowProcW(wnd,msg,wp,lp);
        try{return self->handle(msg,wp,lp);}
        catch(const std::exception& e){self->error(e);return 0;}
    }
    int run(int argc,wchar_t** argv) {
        std::wstring exe(32768,0);
        exe.resize(GetModuleFileNameW(nullptr,exe.data(),DWORD(exe.size())));
        bin=Path(exe).parent_path();
        Path game,scene;
        for(int i=1;i<argc;++i) {
            std::wstring key=argv[i];
            if(++i==argc)throw std::runtime_error("Expected a path after option");
            if(key==L"--game")game=argv[i];
            else if(key==L"--scene")scene=argv[i];
            else if(key==L"--screenshot") screenshot=argv[i];
            else throw std::runtime_error("Usage: LevelEditor [--game folder] [--scene relative/path.json]");
        }
        if(!screenshot.empty() && _wcsicmp(screenshot.extension().c_str(),L".bmp")!=0)
            throw std::runtime_error("Screenshot output must be a .bmp file");
        if(game.empty())game=chooseGame(nullptr,bin);
        if(game.empty())return 0;
        doc.open(game,scene);
        WNDCLASSW cls{};
        cls.lpfnWndProc=procedure;cls.hInstance=GetModuleHandleW(nullptr);
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.lpszClassName=L"StandaloneLevelEditor";
        cls.hIcon=LoadIconW(nullptr,IDI_APPLICATION);
        RegisterClassW(&cls);
        RECT desk{};SystemParametersInfoW(SPI_GETWORKAREA,0,&desk,0);
        dpi=GetDpiForSystem();
        int width=std::min<int>(desk.right-desk.left,px(1540)),height=std::min<int>(desk.bottom-desk.top,px(940));
        if(!CreateWindowExW(0,cls.lpszClassName,L"Level Editor",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
            (desk.right+desk.left-width)/2,(desk.bottom+desk.top-height)/2,width,height,nullptr,nullptr,cls.hInstance,this))
            throw std::runtime_error("Could not create editor window");
        BOOL dark=TRUE;DwmSetWindowAttribute(window,20,&dark,sizeof(dark));
        log=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|WS_VSCROLL,
            0,0,1,1,window,nullptr,cls.hInstance,nullptr);
        fonts();
        Hooks hooks{[this]{schedule();},[this](auto& s){message(s);}};
        viewport.create(window,doc,hooks);
        inspector.create(window,doc,hooks);
        browser.create(window,doc,hooks,[this]{viewport.focusSelection();},[this]{return viewport.placement();});
        ready=true;
        layout();update();
        viewport.setSnap(distances[snap],float(angles[angle]));
        for(int i=0;i<5;++i)viewport.overlay(i,layersOn[i]);
        message("Scene loaded. Press F5 to play current edits.");
        ShowWindow(window,SW_SHOW);setTool(0);
        SetTimer(window,1,100,nullptr);
        if(!screenshot.empty())SetTimer(window,2,900,nullptr);
        MSG msg{};
        while(GetMessageW(&msg,nullptr,0,0)>0) {
            if(shortcut(msg))continue;
            if (msg.message==WM_KEYDOWN && msg.wParam==VK_TAB && IsChild(inspector.hwnd(),msg.hwnd)
                && IsDialogMessageW(inspector.hwnd(),&msg)) continue;
            TranslateMessage(&msg);DispatchMessageW(&msg);
        }
        return int(msg.wParam);
    }
};
}
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX init{sizeof(init),ICC_WIN95_CLASSES|ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&init);
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int argc=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    int code=2;
    try{editor::App app;code=app.run(argc,argv);}
    catch(const std::exception& e){
        if(!wcsstr(GetCommandLineW(),L"--screenshot"))
            MessageBoxW(nullptr,editor::wide(e.what()).c_str(),L"Level Editor",MB_OK|MB_ICONERROR);
        else OutputDebugStringW(editor::wide(e.what()).c_str());
    }
    LocalFree(argv);CoUninitialize();return code;
}
