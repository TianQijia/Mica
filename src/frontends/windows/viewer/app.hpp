#pragma once
#include "canvas.hpp"
#include "catalog.hpp"
#include "worker.hpp"
#include "accessibility.hpp"
#include "gsc_viewer.hpp"
#include <commctrl.h>
#include <array>
#include <chrono>
#include <optional>

namespace mica::win2 {
namespace fs=std::filesystem;
using Path=fs::path;
using Paths=std::vector<Path>;
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;

enum Command {
    Back=101, Forward, Primary, Verify, Cancel, Preview, LeavePreview, Search, CloseDoc,
    Gallery, List, Compact, Clear, Previous, Next, Toggle, SelectAll, Enter,
    Open, NewArchive, NewImages, AddFiles, AddFolder, AddMenu, More, Settings, Sidebar,
    Information, Export, Fit, OneToOne, ZoomIn, ZoomOut, Speed, Preserve, Pixels,
    Fast, Standard, Auto, CPU, CUDA, Reveal, Remove, Review, EndReview, ToParent,
    NavFolder, FileRow, MarkRow, QueueRow, RemoveSource, OpenQueue, ShowDoc,
    BudgetSmall, BudgetNormal, BudgetLarge, SelectNone, ChooseDestination, Retry, ChooseSpeed
};
enum class Page { home, archive, image, create, encode };
enum class Work { idle, open, scan, image, verify, save };
enum class Layout { list, compact, gallery };
enum class Popup { main, add, options, details, mode, speed };
struct Hit {
    Rect rect;
    int command;
    size_t id;
    Text tip;
    bool checked=false,partial=false;
};
struct Source {Path path; uint64_t bytes; bool directory;};
struct WorkLine {
    Text status, details;
    bool active=false;
};
struct Colors {
    Color background,bar,sideTop,sideBottom,ink,muted,edge,accent,primary,onPrimary,selected,nav,glass,button;
};
Text wide(const std::string& s);
Text bytes(uint64_t size);
Text shortName(const Text& name,float space,float font=14);
Text folderName(const Path& path);
bool imageFile(const Path& path);

class App {
    HWND window=nullptr, status=nullptr, progress=nullptr, search=nullptr, tooltip=nullptr;
    HFONT font=nullptr;
    HBRUSH barBrush=nullptr;
    HANDLE pressure=nullptr;
    UINT dpi=96;
    float scale=1,w=0,h=0,side=0;
    Colors colors{};
    bool dark=false,contrast=false,glass=false,showSide=true;
    Canvas canvas;
    Accessibility accessibility;
    Worker worker;
    uint64_t ticket=0;
    Work job=Work::idle;
    bool stopping=false,closing=false,marquee=false;
    std::optional<gsc::ProgressEvent> event;
    std::array<WorkLine,2> lanes{};
    Text progressCaption;
    uint64_t clockTicket=0;
    Clock::time_point started{};
    Work clockJob=Work::idle;
    long long shownTenths=-1;
    Text elapsed;
    bool hasLanes() const { return !lanes[0].status.empty() || !lanes[1].status.empty(); }
    gsc::Usage lastUsage{};
    gsc::Backend backend=gsc::Backend::automatic;
    size_t limit=256u<<20;
    Text message;
    bool failed=false;
    Page page=Page::home;
    Layout layout=Layout::list;
    Path doc,output,lastSaved;
    Catalog index;
    gsc::Inspection header;
    BY_HANDLE_FILE_INFORMATION imageFileInfo{};
    bool verified=false,previewing=false,originalVerified=false;
    bool fast=false,pixels=false,filtering=false,review=false;
    std::vector<Source> sources;
    std::vector<size_t> marked;
    size_t focus=0,pictureId=Catalog::root;
    float scroll=0,navScroll=0,maxScroll=0,maxNav=0;
    float cellHeight=36;
    int columns=1;
    bool showFocus=false;
    Surface active;
    float zoom=0,panX=0,panY=0,actualScale=1;
    bool panning=false;
    float panStartX=0,panStartY=0;
    Clock::time_point touched=Clock::now();
    std::vector<Hit> hits;
    int hover=-1,keyboard=-1,down=-1;
    Text tip;
    bool dragging=false;
    int progressValue=-1;
    bool busy() const {return job!=Work::idle;}
    bool blocking() const {return busy()&&job!=Work::image;}
    bool archive() const {return page==Page::archive;}
    bool encode() const {return page==Page::encode;}
    bool single() const {return encode() && sources.size()==1;}
    const std::vector<size_t>& visible() const {return review?marked:index.visible;}
    size_t current() const;
    Text title() const;
    Text summary() const;
    Text currentName() const;
    bool canPixelPack() const;
    void updateTitle();
    void setMessage(Text value={},bool error=false);
    void error(std::exception_ptr ex);
    void queue(Work type,Text label,Worker::Work fn);
    void poll();
    void stopWork();
    void resetImage();
    void reset(Page next=Page::home);
    void load(Paths paths,bool append=false);
    void openFile(Path file);
    void collect(Paths paths);
    void openPreview();
    void nextImage(int step);
    void leavePreview();
    void zoomTo(float value);
    void createOutput(bool exportOne=false);
    void verify();
    void navigate(size_t id);
    void refresh(bool resetScroll=true);
    void ensureVisible();
    void focusAt(size_t pos);
    void toggle(size_t id);
    void choose(bool folders,bool add);
    void menu(Popup type,float x=-1,float y=-1);
    void info();
    void command(int cmd,size_t id=Catalog::root);
    void onKey(UINT key);
    void click(float x,float y,bool twice);
    void move(float x,float y);
    void wheel(float x,float y,int delta);
    void setTip(Text value);
    void controls();
    void theme();
    void resize();
    void syncProgress();
    void updateElapsed(bool progressChanged);
    Text resultText(float room,float size) const;
    void redraw(){ InvalidateRect(window,nullptr,FALSE); }
    void hit(Rect r,int command,Text label,size_t id=Catalog::root);
    void button(Rect r,int command,Icon icon,const Text& hint,const Text& text={},bool primary=false,
                bool enabled=true,bool flat=false);
    void paint(HDC dc);
    void toolbar();
    void navigation();
    void footer();
    void table();
    void compose();
    void singleImage();
    void viewer();
    void home();
    void imageInfo();
    void photo(Rect bounds,bool immersive);
    void emptyDrop(Rect r,const Text& text);
    void drawMeter();
    int findHit(float x,float y) const;
    void adjustControls();
    LRESULT handle(UINT msg,WPARAM wp,LPARAM lp);
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
public:
    ~App();
    int run(HINSTANCE instance,int show);
};
} // namespace mica::win2
