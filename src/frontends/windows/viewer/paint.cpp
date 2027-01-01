#include "app.hpp"
#include <algorithm>
#include <cmath>
#include <cwchar>

namespace mica::win2 {
namespace {
Color opacity(Color c,float amount) {
    c.a*=amount;
    return c;
}
Color blend(Color a,Color b,float t) {
    return {a.r+(b.r-a.r)*t,a.g+(b.g-a.g)*t,a.b+(b.b-a.b)*t,a.a};
}
float textSpan(const Text& text,float size) {
    float width=0;
    for (wchar_t c:text)
        width+=(c==L' '?.32f:c<128?.62f:1.f)*size;
    return width;
}
void shadow(Canvas& canvas,Rect r,float radius,bool floating) {
    const float spread=floating?3.f:1.f;
    auto soft=inset(r,-spread);
    soft.top+=spread;
    soft.bottom+=spread;
    canvas.fill(soft,rgb(0x071732,floating?.055f:.025f),radius+spread);
    r.top+=spread;
    r.bottom+=spread;
    canvas.fill(r,rgb(0x08152a,floating?.085f:.05f),radius);
}
void divider(Canvas& canvas,float x,float y,Color color) {
    canvas.line(x,y-9,x,y+9,color);
}
} // namespace

void App::hit(Rect r,int cmd,Text label,size_t id) {
    if (width(r)<=0 || height(r)<=0 || (blocking() && cmd!=Cancel)) return;
    hits.push_back({r,cmd,id,std::move(label)});
}

int App::findHit(float x,float y) const {
    for (size_t i=hits.size();i-- > 0;)
        if (contains(hits[i].rect,x,y)) return int(i);
    return -1;
}

void App::button(Rect r,int cmd,Icon icon,const Text& hint,const Text& text,
                 bool primary,bool enabled,bool flat) {
    enabled=enabled && (!blocking() || cmd==Cancel);
    const bool hot=enabled && hover==int(hits.size());
    const bool pressed=hot && down==hover;
    const float radius=primary?height(r)*.5f:flat && previewing?height(r)*.5f:7.f;
    if (primary) {
        auto fill=enabled?colors.primary:blend(colors.bar,colors.muted,.38f);
        if (pressed) fill=blend(fill,rgb(0x000000),.12f);
        else if (hot) fill=blend(fill,colors.onPrimary,.09f);
        if (!contrast && enabled) shadow(canvas,r,radius,false);
        if (!contrast && enabled)
            canvas.gradient(r,blend(fill,colors.accent,.38f),fill,radius);
        else canvas.fill(r,fill,radius);
    } else if (!flat) {
        if (!contrast) shadow(canvas,r,radius,false);
        canvas.fill(r,pressed?colors.selected:hot?blend(colors.button,colors.selected,.54f):colors.button,radius);
        canvas.stroke(inset(r,.4f),hot?colors.accent:colors.edge,radius,.8f);
    } else if (hot) {
        canvas.fill(r,opacity(colors.ink,pressed?.16f:.08f),radius);
        if (contrast) canvas.stroke(inset(r,.5f),colors.ink,radius);
    }
    if (contrast && (primary || !enabled)) canvas.stroke(inset(r,.5f),colors.ink,radius);
    const auto ink=enabled?(primary?colors.onPrimary:colors.ink):contrast?colors.muted:
                   opacity(primary?colors.onPrimary:colors.muted,.62f);
    const float cy=(r.top+r.bottom)*.5f;
    const float size=std::min(16.f,height(r)-6);
    const float font=height(r)>=28?13.f:12.f;
    const unsigned variant=(previewing && icon==Icon::more)?1u:0u;
    if (text.empty()) {
        canvas.icon(icon,(r.left+r.right-size)*.5f,cy-size*.5f,size,ink,variant);
    } else {
        const float gap=6;
        const float edge=std::max(5.f,(width(r)-size-gap-textSpan(text,font))*.5f);
        const bool trailing=icon==Icon::down;
        const float left=trailing?r.left+edge:r.left+edge+size+gap;
        const float right=trailing?r.right-edge-size-gap:r.right-edge;
        canvas.icon(icon,trailing?r.right-edge-size:r.left+edge,cy-size*.5f,size,ink,variant);
        canvas.text(text,{left-2,r.top,right+2,r.bottom},font,ink,primary,Align::center);
    }
    if (enabled) hit(r,cmd,hint);
}

void App::toolbar() {
    if (page==Page::home) {
        button(box(w-42,10,28,28),More,Icon::more,L"更多操作",{},false,true,true);
        return;
    }
    const float span=w-side;
    const bool compact=span<460;
    const bool editing=archive() && filtering && !busy();
    const bool source=page==Page::create || encode();
    const bool multiple=encode() && sources.size()>1;
    const bool browse=archive() || multiple;
    canvas.fill(box(side,0,span,48),colors.bar);
    canvas.line(side,47.5f,w,47.5f,colors.edge);

    Text action;
    Icon symbol=Icon::upload;
    if (archive()) {
        const size_t n=index.selectedCount();
        action=n?L"提取 "+std::to_wstring(n)+L" 项":L"全部提取";
        symbol=Icon::download;
    } else if (page==Page::image) {
        action=L"预览";
        symbol=Icon::search;
    } else if (encode()) {
        action=multiple?L"创建 "+std::to_wstring(sources.size())+L" 个 GSC":L"创建 GSC";
    } else action=L"创建 GSA";
    if (editing && index.selectedCount() && (compact || textSpan(action,13)>66)) action=L"提取所选";
    const float primaryWidth=editing && compact ? 84.f : std::max(84.f,textSpan(action,13)+46);
    float right=w-(editing && compact?8:14);
    button(box(right-primaryWidth,10,primaryWidth,28),Primary,symbol,action,action,true,!source || !sources.empty());
    right-=primaryWidth+(editing && compact?6:12);
    auto tool=[&](int cmd,Icon type,const Text& tip) {
        button(box(right-28,10,28,28),cmd,type,tip);
        right-=editing && compact?32:36;
    };
    if (editing) {
        tool(More,Icon::more,L"更多操作");
        tool(Search,Icon::close,L"关闭搜索 · Esc");
        if (!compact) {
            button(box(side+13,10,28,28),Back,Icon::back,L"后退",{},false,index.canBack());
            button(box(side+49,10,28,28),Forward,Icon::forward,L"前进",{},false,index.canForward());
        }
        const float editLeft=side+(compact?12.f:88.f),editRight=w-(compact?172.f:212.f);
        canvas.stroke({editLeft-4,9,editRight+4,39},colors.accent,6,1);
        return;
    }

    if (source && side>0) tool(Settings,Icon::settings,L"速度与资源设置");
    else tool(More,Icon::more,L"更多操作");
    if (source) tool(AddMenu,Icon::add,encode()?L"添加图片或文件夹":L"添加文件或文件夹");
    else if (archive()) tool(Search,Icon::search,L"搜索当前文件夹 · Ctrl+F");
    else tool(Information,Icon::info,L"文件信息 · Ctrl+I");

    float left=side+14;
    if ((source || archive()) && w>=670) {
        button(box(left,10,28,28),Sidebar,Icon::sidebar,side>0?L"隐藏侧栏":L"显示侧栏",{},false,true,true);
        left+=36;
    }
    if (browse) {
        button(box(left,10,28,28),Back,Icon::back,multiple?L"上一张":L"后退",
               {},false,multiple || review || index.canBack());
        button(box(left+36,10,28,28),Forward,Icon::forward,multiple?L"下一张":L"前进",
               {},false,multiple || (!review && index.canForward()));
        left+=78;
    } else if (page==Page::image) {
        button(box(left,10,28,28),CloseDoc,Icon::back,L"关闭文档 · Ctrl+W");
        left+=39;
    }
    const float room=right-left;
    if (room>=24) canvas.text(shortName(title(),room,16),box(left,0,room,48),16,colors.ink,true);
}

Text App::resultText(float room,float size) const {
    if (elapsed.empty() || message.size()<elapsed.size() ||
        message.compare(message.size()-elapsed.size(),elapsed.size(),elapsed)!=0)
        return shortName(message,room,size);
    const auto detail=message.substr(0,message.size()-elapsed.size());
    const float available=room-textSpan(elapsed,size);
    if (available<8*size) return detail.substr(0,detail.find(L" · "))+elapsed;
    return shortName(detail,available,size)+elapsed;
}

void App::footer() {
    const float y=h-36;
    canvas.fill(box(side,y,w-side,36),colors.bar);
    canvas.line(side,y,w,y,colors.edge);
    float right=w-14;
    if (encode() || page==Page::create) {
        const auto label=encode()?(pixels?L"仅保留像素":L"保留原件"):(fast?L"快速":L"标准");
        const float span=encode()?110.f:78.f;
        button(box(right-span,y+5,span,26),Speed,Icon::down,encode()?L"保留模式":L"编码速度",label);
        right-=span+10;
    }
    if (!lastSaved.empty()) {
        button(box(right-27,y+5,27,26),Reveal,Icon::open,L"在资源管理器中显示");
        right-=35;
    }
    if (archive() && index.selectedCount()) {
        button(box(right-26,y+5,26,26),Clear,Icon::close,L"清空勾选",{},false,true,true);
        right-=31;
        const float span=review?68.f:94.f;
        button(box(right-span,y+5,span,26),review?EndReview:Review,review?Icon::back:Icon::list,
               review?L"返回原目录":L"复核已勾选的文件和目录",review?L"返回":L"查看已选",false,true,true);
        right-=span+8;
    }
    const float room=right-side-16;
    const Color color=failed && !contrast?rgb(dark?0xffaaa0:0xb42922):colors.muted;
    const bool ready=encode() && active.width && message.rfind(L"就绪",0)==0;
    if (room>0) canvas.text(ready?shortName(summary(),room,12):resultText(room,12),box(side+16,y,room,36),12,color);
}

void App::drawMeter() {
    const float left=previewing?0:side;
    const float start=previewing?24:side+16;
    const float bar=hasLanes()?72.f:54.f;
    const float y=h-bar;
    canvas.fill(box(left,y,w-left,bar),colors.bar);
    canvas.line(left,y,w,y,colors.edge);
    const float room=w-start-96;
    const bool both=!lanes[0].status.empty() && !lanes[1].status.empty();
    // Stable columns while active counts and phases change.
    const bool stack=both && room<744;
    const float labelHeight=stack?18:hasLanes()?24:32;
    const float timer=textSpan(elapsed,12)+6;
    const float labelRoom=room-timer-12;
    Text label=message;
    if (event && !stopping && event->determinate && textSpan(label,13)>labelRoom) {
        // Drop the path before shortening the count or hiding the percentage.
        if (!event->name.empty()) {
            const auto path=wide(event->name);
            if (label.size()>path.size()+2) label.resize(label.size()-path.size()-2);
        }
        if (textSpan(label,13)>labelRoom)
            label=wide(event->label)+L"  "+std::to_wstring(event->percent)+L"%";
    }
    canvas.text(shortName(label,labelRoom,13),box(start,y+2,labelRoom,labelHeight),13,colors.ink);
    canvas.text(elapsed,box(start+room-timer,y+2,timer,labelHeight),12,colors.muted,false,Align::right);
    const float column=both && !stack?(room-24)*.5f:room;
    for (size_t i=0;i<lanes.size();++i) {
        const auto& line=lanes[i];
        if (line.status.empty()) continue;
        const float x=start+(both&&!stack&&i?column+24:0);
        const float cy=y+(stack?(i?45:28):38);
        const Color tint=contrast?colors.ink:i?rgb(dark?0x47e1c0:0x00856d):colors.accent;
        if (line.active) canvas.fill(box(x,cy-3,6,6),tint,3);
        else canvas.stroke(box(x+.5f,cy-2.5f,5,5),colors.muted,2.5f);
        const float label=std::max(stack || i?132.f:82.f,textSpan(line.status,12)+4);
        const float available=column-20-label;
        const float size=std::clamp(available/textSpan(line.details,1),10.f,12.f);
        canvas.text(line.status,box(x+12,cy-9,label,18),12,line.active?colors.ink:colors.muted,true);
        canvas.text(line.details,box(x+20+label,cy-9,available,18),size,colors.muted);
    }
    button(box(w-80,y+(bar-28)*.5f,66,28),Cancel,Icon::close,L"取消当前任务",L"取消",false,!stopping);
}

void App::photo(Rect bounds,bool immersive) {
    if (!active.width || !active.height || width(bounds)<=0 || height(bounds)<=0) return;
    // The bitmap is tagged 96 dpi. Convert its physical-pixel zoom to DIPs
    // exactly once, including after a monitor or scaling change.
    const float fit=std::min(width(bounds)/active.width,height(bounds)/active.height);
    actualScale=immersive && zoom>0?zoom:fit*scale;
    const float factor=actualScale/scale;
    const float dw=active.width*factor,dh=active.height*factor;
    const float limitX=std::max(0.f,(dw-width(bounds))*.5f);
    const float limitY=std::max(0.f,(dh-height(bounds))*.5f);
    panX=std::clamp(panX,-limitX,limitX);
    panY=std::clamp(panY,-limitY,limitY);
    float x=bounds.left+(width(bounds)-dw)*.5f+panX;
    float y=bounds.top+(height(bounds)-dh)*.5f+panY;
    const bool actual=std::abs(actualScale-1)<.0001f;
    if (actual) {
        x=std::round(x*scale)/scale;
        y=std::round(y*scale)/scale;
    }
    canvas.clip(bounds);
    try {
        canvas.picture(active,box(x,y,dw,dh),actual || actualScale>=3);
    } catch (...) {
        canvas.unclip();
        throw;
    }
    canvas.unclip();
}

void App::viewer() {
    const Rect bounds{0,0,w,h};
    canvas.fill(bounds,contrast?colors.background:dark?rgb(0x101318):rgb(0xe8edf4));
    if (active.width) photo(bounds,true);
    auto floating=[&](Rect r) {
        const float radius=height(r)*.5f;
        if (!contrast) shadow(canvas,r,radius,true);
        if (glass) {
            canvas.gradient(r,opacity(blend(colors.glass,colors.button,.6f),.91f),
                              opacity(colors.glass,.83f),radius);
        } else canvas.fill(r,colors.glass,radius);
        canvas.stroke(inset(r,.5f),contrast?colors.ink:rgb(0xffffff,dark?.19f:.77f),radius,.9f);
    };
    auto chip=[&](float x,float y,int cmd,Icon type,const Text& tip,bool enabled=true) {
        button(box(x,y,30,30),cmd,type,tip,{},false,enabled,true);
    };

    const bool member=archive() && pictureId<index.rows.size();
    const Text name=member?index.rows[pictureId].name:folderName(doc);
    const float span=std::min(w-128,std::max(109.f,textSpan(name,14)+53));
    floating(box(12,10,span,30));
    chip(13,10,LeavePreview,Icon::back,L"返回 · Esc");
    canvas.text(shortName(name,span-47),box(45,10,span-46,30),14,colors.ink,true);
    floating(box(w-94,10,82,30));
    chip(w-88,10,Information,Icon::info,L"文件信息 · Ctrl+I");
    divider(canvas,w-53,25,opacity(colors.muted,.35f));
    chip(w-48,10,More,Icon::more,L"更多操作");

    if (member && visible().size()>1) {
        floating(box(12,h*.5f-15,30,30));
        floating(box(w-42,h*.5f-15,30,30));
        chip(12,h*.5f-15,Previous,Icon::back,L"上一张 · ←");
        chip(w-42,h*.5f-15,Next,Icon::forward,L"下一张 · →");
    }
    if (busy()) return;
    const bool saved=event && event->state==gsc::TaskState::succeeded &&
                     event->published && !lastSaved.empty();
    const bool feedback=saved || failed || (event && (event->kind==gsc::TaskKind::verifyImage ||
                        event->kind==gsc::TaskKind::verifyArchive || event->state==gsc::TaskState::cancelled));
    if (!active.width) {
        const float span=std::min(w-112,480.f);
        floating(box((w-span)*.5f,h*.5f-48,span,36));
        canvas.text(resultText(span-24,13),box((w-span)*.5f+12,h*.5f-48,span-24,36),
                    13,colors.ink,false,Align::center);
        button(box(w*.5f-54,h*.5f+5,108,30),Retry,Icon::search,L"重新预览",L"重新预览");
    } else if (feedback) {
        const float span=std::clamp(textSpan(message,13)+(saved?58.f:26.f),130.f,w-48);
        const float left=(w-span)*.5f,room=span-(saved?52:24);
        floating(box(left,h-105,span,32));
        canvas.text(resultText(room,13),box(left+12,h-105,room,32),13,colors.ink,false,Align::center);
        if (saved) chip(left+span-34,h-104,Reveal,Icon::open,L"在资源管理器中显示");
    }

    const bool exact=member || header.hasOriginal();
    const Text label=exact?L"导出原件":L"导出 PNG";
    if (!active.width) {
        floating(box(w*.5f-65,h-60,130,44));
        button(box(w*.5f-57,h-53,114,30),Export,Icon::download,label,label,true);
        return;
    }
    Text kind=member?index.rows[pictureId].kind:exact?wide(header.extension.substr(1)):L"PNG";
    for (auto& c:kind) if (c>=L'a' && c<=L'z') c-=32;
    const float left=(w-336)*.5f,y=h-60;
    floating(box(left,y,336,44));
    chip(left+12,y+7,ZoomOut,Icon::zoomOut,L"缩小 · −",actualScale>.005f);
    const Rect amount=box(left+43,y+7,57,30);
    if (hover==int(hits.size())) canvas.fill(amount,opacity(colors.ink,.08f),15);
    wchar_t percent[24]{};
    std::swprintf(percent,24,actualScale<.01f?L"%.1f%%":L"%.0f%%",actualScale*100.);
    canvas.text(percent,amount,13,colors.ink,true,Align::center);
    const bool actual=zoom>0 && std::abs(actualScale-1)<.0001f;
    hit(amount,actual?Fit:OneToOne,actual?L"适应窗口 · 0":L"实际尺寸 · 1");
    chip(left+100,y+7,ZoomIn,Icon::zoomIn,L"放大 · +",actualScale<64);
    divider(canvas,left+141,y+22,opacity(colors.muted,.5f));
    canvas.text(kind,box(left+147,y+7,58,30),13,colors.ink,true,Align::center);
    button(box(left+210,y+7,114,30),Export,Icon::download,label,label,true);
}

void App::paint(HDC dc) {
    RECT client{};
    if (!GetClientRect(window,&client) || client.right<=0 || client.bottom<=0) return;
    canvas.begin(client.right,client.bottom,dpi);
    hits.clear();
    try {
        if (previewing) {
            viewer();
        } else if(single()) {
            singleImage();
        } else {
            canvas.fill({side,0,w,h},colors.background);
            if (side>0) {
                canvas.gradient(box(0,0,side,h),opacity(colors.sideTop,glass?.90f:1.f),
                                opacity(colors.sideBottom,glass?.84f:1.f));
                navigation();
            }
            toolbar();
            switch (page) {
                case Page::home: home(); break;
                case Page::archive: table(); break;
                case Page::image: imageInfo(); break;
                case Page::create: case Page::encode: compose(); break;
            }
            if (!busy()) footer();
            if (side>0) canvas.line(side-.5f,0,side-.5f,h,colors.edge);
        }
        if (busy()) drawMeter();
        if (keyboard>=0 && keyboard<int(hits.size())) {
            const Rect r=inset(hits[keyboard].rect,1.f);
            if (width(r)>2 && height(r)>2) {
                canvas.stroke(r,colors.background,6,3);
                canvas.stroke(r,contrast?colors.ink:colors.accent,6,1.6f);
            }
        }
    } catch (...) {
        canvas.finish(dc);
        throw;
    }
    canvas.finish(dc);
    accessibility.update(hits,scale,keyboard);
}
} // namespace mica::win2
