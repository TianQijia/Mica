#include "app.hpp"
#include <algorithm>

namespace mica::win2 {
namespace {
constexpr float top=48, body=80, bottom=36;
Rect clipped(Rect r, Rect bounds) {
    return {std::max(r.left,bounds.left),std::max(r.top,bounds.top),
            std::min(r.right,bounds.right),std::min(r.bottom,bounds.bottom)};
}
Color translucent(Color c,float opacity) {
    c.a*=opacity;
    return c;
}
void thumb(Canvas& canvas,Rect bounds,float offset,float maximum,Color color) {
    const float span=height(bounds)-6;
    if (maximum<=0 || span<=18) return;
    const float length=std::max(18.f,span*height(bounds)/(height(bounds)+maximum));
    const float y=bounds.top+3+(span-length)*offset/maximum;
    canvas.fill(box(bounds.right-5,y,3,length),translucent(color,.48f),1.5f);
}
void drawMark(Canvas& canvas,const Colors& colors,float x,float y,bool checked,bool partial,bool hot) {
    const auto mark=box(x-8,y-8,16,16);
    if (checked || partial) {
        canvas.fill(mark,colors.primary,8);
        canvas.icon(checked?Icon::check:Icon::minus,x-6.3f,y-6.3f,12.6f,colors.onPrimary,1);
    } else {
        canvas.stroke(inset(mark,.5f),hot?colors.accent:translucent(colors.muted,.48f),8,1.15f);
    }
}
} // namespace

void App::emptyDrop(Rect r,const Text& text) {
    if (height(r)<32 || width(r)<64) return;
    const bool hot=dragging || hover==int(hits.size());
    const auto ink=hot?colors.accent:colors.muted;
    if (hot) canvas.fill(r,translucent(colors.selected,.50f),16);
    canvas.stroke(r,hot?ink:translucent(ink,.42f),16,1,true);
    const float mid=(r.top+r.bottom)*.5f;
    const float size=height(r)<76?0:std::clamp(height(r)*.31f,24.f,50.f);
    if (size>0) canvas.icon(Icon::drop,(r.left+r.right-size)*.5f,mid-size*.5f-14,size,ink);
    canvas.text(text,box(r.left+8,mid+size*.5f-12,width(r)-16,24),13,ink,false,Align::center);
    if (!blocking()) hit(r,page==Page::home?Open:AddMenu,text);
}

void App::home() {
    maxScroll=maxNav=scroll=navScroll=0;
    const float span=std::min(444.f,w-48);
    const float left=(w-span)*.5f;
    const float available=h-top-bottom;
    const float drop=std::max(48.f,std::min({available*.42f,166.f,available-112}));
    const float y=top+std::max(0.f,(available-drop-112)*.5f);
    canvas.text(L"Mica",box(left,y,span,38),27,colors.ink,true,Align::center);
    emptyDrop(box(left,y+52,span,drop),L"拖入归档、图片或文件夹");
    const float gap=10, cell=std::min(118.f,(span-gap*2)/3);
    const float x=(w-cell*3-gap*2)*.5f, row=y+drop+70;
    button(box(x,row,cell,34),Open,Icon::open,L"打开文件",L"打开",true,!blocking());
    button(box(x+cell+gap,row,cell,34),NewArchive,Icon::archive,L"新建 GSA 归档",L"新建归档",false,!blocking());
    button(box(x+2*(cell+gap),row,cell,34),NewImages,Icon::image,L"创建 GSC 图片",L"编码图片",false,!blocking());
}

void App::navigation() {
    if (side<=0) { maxNav=0;return; }
    canvas.text(L"Mica",box(15,0,side-84,top),16,colors.ink,true);
    button(box(side-70,10,28,28),Open,Icon::open,L"打开文件",{},false,!blocking(),true);
    button(box(side-37,10,28,28),More,Icon::more,L"更多操作",{},false,!blocking(),true);
    const bool queue=encode(), create=page==Page::create;
    const float step=queue?32.f:28.f;
    const Rect area{0,top,side,h-8};
    const size_t count=archive()?index.folders.size()+1:queue?sources.size():create?sources.size()+1:1;
    maxNav=std::max(0.f,float(count)*step+4-height(area));
    navScroll=std::clamp(navScroll,0.f,maxNav);
    canvas.clip(area);
    for (size_t pos=size_t(navScroll/step);pos<count;++pos) {
        const float y=top+2+pos*step-navScroll, cy=y+step*.5f;
        if (y>=area.bottom) break;
        Rect row=box(8,y,side-16,step);
        bool activeRow=false, remove=false;
        size_t id=Catalog::root;
        int action=0;
        Icon icon=Icon::archive;
        float pad=14;
        Text text,full;
        if (archive()) {
            action=NavFolder;
            if (pos==0) {
                text=folderName(doc);
                full=doc.wstring();
                pad=27;
            } else {
                id=index.folders[pos-1];
                const auto& item=index.rows[id];
                const auto depth=std::count(item.path.begin(),item.path.end(),'/');
                pad=36+std::min(30.f,depth*12.f);
                icon=Icon::folder;
                text=item.name;
                full=wide(item.path);
            }
            activeRow=!review && id==index.folder;
        } else if (create && pos==0) {
            text=L"全部文件";
            activeRow=!showFocus;
        } else if (queue || create) {
            id=queue?pos:pos-1;
            const auto& item=sources[id];
            text=folderName(item.path);
            full=item.path.wstring();
            icon=item.directory?Icon::folder:imageFile(item.path)?Icon::image:Icon::file;
            pad=queue?18:30;
            activeRow=queue && id==focus;
            if (queue) {action=QueueRow;remove=true;}
            else {action=FileRow;activeRow=showFocus && focus==id;}
        } else {
            text=folderName(doc);
            full=doc.wstring();
            icon=Icon::image;
            activeRow=true;
        }
        const bool hot=action && !blocking() &&
                       (hover==int(hits.size()) || (remove && hover==int(hits.size())+1));
        if (activeRow) canvas.fill(row,colors.nav,8);
        else if (hot) canvas.fill(row,translucent(colors.nav,.43f),8);
        if (activeRow && contrast) canvas.stroke(inset(row,.5f),colors.ink,8);
        if (archive() && pos==0 && count>1) canvas.icon(Icon::down,12,cy-6,12,colors.muted);
        const float size=queue?22:19;
        canvas.icon(icon,pad,cy-size*.5f,size,colors.ink,unsigned(pos));
        const float start=pad+size+7, space=side-start-(remove?32:14);
        canvas.text(shortName(text,space,13),box(start,y,space,step),13,colors.ink,activeRow);
        if (action && !blocking()) hit(clipped(row,area),action,full,id);
        if (remove) {
            const auto r=box(side-32,cy-12,24,24);
            const bool over=hover==int(hits.size());
            canvas.icon(Icon::minus,r.left+4,r.top+4,16,over?colors.ink:colors.muted);
            const auto target=clipped(r,area);
            if (!blocking() && height(target)>0) hit(target,RemoveSource,L"移出队列 · "+text,id);
        }
    }
    canvas.unclip();
    thumb(canvas,area,navScroll,maxNav,colors.muted);
}

void App::table() {
    const auto& ids=visible();
    const bool grid=layout==Layout::gallery, compact=layout==Layout::compact;
    const float span=w-side;
    const bool stored=span>=430, sizes=span>=286;
    const float col=std::clamp(span*.23f,96.f,128.f);
    const float originalX=w-(sizes?col:0)-(stored?col:0);
    const float storedX=w-col;
    const Rect area{side,grid?top+6:body,w,h-bottom};
    columns=grid?std::max(1,int((span-12)/118)):1;
    cellHeight=grid?110.f:compact?28.f:36.f;
    const float cell=(span-12)/columns;
    const size_t rows=(ids.size()+columns-1)/columns;
    maxScroll=std::max(0.f,rows*cellHeight-height(area));
    scroll=std::clamp(scroll,0.f,maxScroll);
    if (!grid) {
        canvas.text(L"名称",{side+42,top,originalX-8,body},13,colors.muted,true);
        if (sizes) {
            canvas.line(originalX,top+8,originalX,body-8,colors.edge);
            canvas.text(L"原始大小",box(originalX+12,top,col-18,32),13,colors.muted,true);
        }
        if (stored) {
            canvas.line(storedX,top+8,storedX,body-8,colors.edge);
            canvas.text(col>=115?L"存储大小 · 分摊":L"存储大小",box(storedX+12,top,col-16,32),13,colors.muted,true);
        }
        canvas.line(side+10,body-.5f,w-10,body-.5f,colors.edge);
    }
    if (ids.empty()) {
        canvas.text(review?L"没有已选项目":filtering?L"没有匹配的项目":L"文件夹为空",
                    area,14,colors.muted,false,Align::center);
        return;
    }
    canvas.clip(area);
    const size_t first=size_t(scroll/cellHeight)*columns;
    for (size_t pos=first;pos<ids.size();++pos) {
        const auto id=ids[pos];
        const auto& item=index.rows[id];
        const float y=area.top+(pos/columns)*cellHeight-scroll;
        if (y>=area.bottom) break;
        const Rect row=box(side+6+(pos%columns)*cell,y,cell,cellHeight);
        const Rect panel=grid?inset(row,3):inset(row,.5f);
        const float cx=(row.left+row.right)*.5f,cy=y+cellHeight*.5f;
        const bool selected=index.checked(id),partial=index.partial(id);
        const bool markHot=!blocking() && hover==int(hits.size())+1;
        const bool hot=!blocking() && (hover==int(hits.size()) || markHot);
        if (selected) canvas.fill(panel,colors.selected,8);
        else if (hot) canvas.fill(panel,translucent(colors.selected,.46f),8);
        if (pos==focus && showFocus) canvas.stroke(inset(panel,.75f),colors.accent,8,1.25f);
        const Icon icon=item.directory?Icon::folder:item.image?Icon::image:Icon::file;
        const float mx=row.left+16,my=grid?y+18:cy;
        drawMark(canvas,colors,mx,my,selected,partial,markHot);
        const auto name=review?wide(item.path):item.name;
        if (grid) {
            canvas.icon(icon,cx-23,y+12,46,colors.ink,unsigned(id));
            canvas.text(shortName(name,cell-14,13),box(row.left+7,y+60,cell-14,21),
                        13,colors.ink,false,Align::center);
            canvas.text(bytes(item.size),box(row.left+7,y+81,cell-14,20),
                        12,colors.muted,false,Align::center);
        } else {
            const float size=compact?18.f:22.f,fontSize=compact?13.f:14.f;
            const float start=side+48+size+14;
            canvas.icon(icon,side+49,cy-size*.5f,size,colors.ink,unsigned(id));
            const auto room=originalX-start-12;
            canvas.text(shortName(name,room,fontSize),box(start,y,room,cellHeight),fontSize,colors.ink);
            if (sizes) canvas.text(bytes(item.size),box(originalX+12,y,col-16,cellHeight),fontSize,colors.ink);
            if (stored) canvas.text(bytes(item.stored),box(storedX+12,y,col-18,cellHeight),fontSize,colors.ink);
            canvas.line(side+10,row.bottom-.5f,w-10,row.bottom-.5f,colors.edge);
        }
        if (!blocking()) {
            auto tip=wide(item.path)+L"  ·  "+bytes(item.size)+L"  ·  存储分摊 "+bytes(item.stored);
            hit(clipped(row,area),FileRow,std::move(tip),id);
            const Rect checkRect=clipped(box(mx-13,my-13,26,26),area);
            if (height(checkRect)>0 && width(checkRect)>0) {
                hit(checkRect,MarkRow,(selected?L"取消选择 · ":L"选择提取 · ")+index.rows[id].name,id);
                hits.back().checked=selected;
                hits.back().partial=index.partial(id);
            }
        }
    }
    canvas.unclip();
    thumb(canvas,area,scroll,maxScroll,colors.muted);
}

void App::compose() {
    columns=1;
    cellHeight=38;
    maxScroll=0;
    const Rect content{side,top,w,h-bottom};
    if (sources.empty()) {
        scroll=0;
        emptyDrop(inset(content,16),encode()?L"拖入图片或文件夹":L"拖入文件或文件夹");
        return;
    }
    if (encode()) {
        scroll=0;
        // Keep the preview centered when the detailed work meter is visible.
        const float pad=hasLanes()?44.f:16.f;
        const Rect area{side+12,top+pad,w-12,h-bottom-pad};
        if (active.width) {
            photo(area,false);
        } else if (!busy()) {
            const float x=(area.left+area.right)*.5f,y=(area.top+area.bottom)*.5f;
            canvas.icon(Icon::image,x-24,y-48,48,colors.ink,unsigned(focus));
            button(box(x-57,y+14,114,30),Retry,Icon::search,L"重新预览",L"重新预览");
        }
        if (dragging) canvas.stroke(inset(content,8),colors.accent,14,1.5f,true);
        return;
    }

    const float sizeX=w-std::clamp((w-side)*.35f,130.f,188.f);
    canvas.text(L"名称",{side+42,top,sizeX-10,body},13,colors.muted,true);
    canvas.line(sizeX,top+8,sizeX,body-8,colors.edge);
    canvas.text(L"大小",{sizeX+12,top,w-44,body},13,colors.muted,true);
    canvas.line(side+10,body-.5f,w-10,body-.5f,colors.edge);
    const Rect area{side,body,w,h-bottom};
    maxScroll=std::max(0.f,sources.size()*cellHeight-height(area));
    scroll=std::clamp(scroll,0.f,maxScroll);
    canvas.clip(area);
    for (size_t id=size_t(scroll/cellHeight);id<sources.size();++id) {
        const float y=body+id*cellHeight-scroll;
        if (y>=area.bottom) break;
        const auto& item=sources[id];
        const Rect r=box(side+6,y,w-side-12,cellHeight);
        const bool hot=hover==int(hits.size()) || hover==int(hits.size())+1;
        if (showFocus && id==focus) {
            canvas.fill(inset(r,.5f),colors.selected,8);
            if (contrast) canvas.stroke(inset(r,1),colors.ink,8);
        } else if (hot && !blocking()) canvas.fill(inset(r,.5f),translucent(colors.selected,.46f),8);
        const auto icon=item.directory?Icon::folder:imageFile(item.path)?Icon::image:Icon::file;
        canvas.icon(icon,side+25,y+7,24,colors.ink,unsigned(id));
        const auto name=folderName(item.path);
        const auto room=sizeX-side-68;
        canvas.text(shortName(name,room),box(side+60,y,room,cellHeight),14,colors.ink);
        canvas.text(bytes(item.bytes),{sizeX+12,y,w-48,r.bottom},14,colors.ink);
        if (!blocking()) hit(clipped(r,area),FileRow,item.path.wstring(),id);
        const Rect remove=box(w-46,y+4,30,30);
        canvas.icon(Icon::minus,remove.left+6,remove.top+6,18,
                    hover==int(hits.size())?colors.ink:translucent(colors.muted,.72f));
        const auto target=clipped(remove,area);
        if (!blocking() && height(target)>0) hit(target,RemoveSource,L"移出清单 · "+name,id);
        canvas.line(side+10,r.bottom-.5f,w-10,r.bottom-.5f,colors.edge);
    }
    canvas.unclip();
    const auto y=body+cellHeight*sources.size()+20;
    const float room=area.bottom-y-16;
    if (room>=48) emptyDrop(box(side+14,y,w-side-28,std::min(164.f,room)),L"拖入文件或文件夹");
    else if (dragging) canvas.stroke(inset(area,6),colors.accent,12,1.5f,true);
    thumb(canvas,area,scroll,maxScroll,colors.muted);
}

void App::imageInfo() {
    maxScroll=scroll=0;
    const bool exact=header.hasOriginal();
    const float span=std::min(430.f,w-side-36);
    const float cx=(side+w)*.5f,x=cx-span*.5f;
    const float available=h-top-bottom;
    const bool roomy=available>=292;
    const float step=roomy?38.f:available<230?26.f:30.f;
    const float font=roomy?22.f:18.f;
    const float lines=2.f+(exact?1:0)+(header.width && header.height?1:0);
    const float icon=std::max(0.f,std::min({available*.20f,78.f,available-72-step*lines}));
    float y=top+std::max(4.f,(available-icon-64-step*lines)*.5f);
    canvas.icon(Icon::image,cx-icon*.5f,y,icon,colors.ink);
    y+=icon+6;
    const auto name=folderName(doc);
    canvas.text(shortName(name,span,font),box(x,y,span,30),font,colors.ink,true,Align::center);
    y+=30;
    Text format=L"GSC1  ·  ";
    if (exact) {
        auto ext=wide(header.extension.substr(1));
        for (auto& c:ext) if (c>=L'a' && c<=L'z') c-=32;
        format+=ext+L" 原件";
    } else format+=L"像素帧";
    canvas.text(format,box(x,y,span,22),13,colors.muted,false,Align::center);
    y+=28;
    const auto panel=box(x,y,span,step*lines);
    canvas.fill(panel,colors.bar,10);
    canvas.stroke(panel,colors.edge,10);
    auto detail=[&](const Text& key,const Text& value) {
        if (y>panel.top) canvas.line(x+14,y,x+span-14,y,colors.edge);
        canvas.text(key,box(x+14,y,94,step),13,colors.muted);
        canvas.text(value,box(x+108,y,span-122,step),13,colors.ink,false,Align::right);
        y+=step;
    };
    if (header.width && header.height)
        detail(L"图片尺寸",std::to_wstring(header.width)+L" × "+std::to_wstring(header.height));
    if (exact) detail(L"原件大小",bytes(header.original));
    detail(L"存储大小",bytes(header.packed));
    detail(L"内容校验",verified?(exact?L"原件 SHA-256 校验通过":L"像素帧校验通过"):L"内容未校验");
}
} // namespace mica::win2

namespace mica::win2 {
// A single image is a compact presentation of the same queue and settings.
// Adding another source keeps the selection and switches to the sidebar.
void App::singleImage(){
    const auto& item=sources.front();
    const float span=std::min(566.f,w-48),left=(w-span)*.5f;
    const bool small=h<414;
    const float row=small?35.f:46.f;
    const auto bg=colors.sideBottom;
    canvas.gradient(box(0,0,w,h),colors.sideTop,bg);
    canvas.text(L"Mica",box(w*.5f-70,2,140,40),17,colors.ink,true,Align::center);
    button(box(w-48,9,30,28),More,Icon::more,L"更多操作",{},false,true,true);
    button(box(16,9,30,28),AddMenu,Icon::add,L"添加图片",{},false,true,true);
    const float cardY=h-2*row-(small?73.f:104.f);
    const float available=std::max(27.f,cardY-(small?104.f:132.f));
    const float ph=std::min(124.f,available);
    const float pw=active.width?std::min(218.f,ph*active.width/active.height):ph;
    const float shown=active.width?pw*active.height/active.width:ph;
    const float y=44+std::max(0.f,(available-shown)*.5f);
    auto image=box((w-pw)*.5f,y,pw,shown);
    if (active.width){
        for(int i=8;i>0;--i){
            auto frame=inset(image,-float(5+i));frame.top+=5;frame.bottom+=5;
            canvas.fill(frame,rgb(0x173756,.022f),3);
        }
        canvas.fill(inset(image,-5),colors.button,1);
        photo(image,false);
    } else if(!busy()) {
        button(box(w*.5f-54,y+shown*.5f-15,108,30),Retry,Icon::search,L"重新预览",L"重新预览");
    }
    const auto titleSize=small?18.f:24.f;
    const float ty=cardY-(small?52.f:73.f);
    canvas.text(shortName(folderName(item.path),span,titleSize),box(left,ty,span,small?26:34),
                titleSize,colors.ink,true,Align::center);
    Text detail=bytes(item.bytes);
    if(active.width) detail=std::to_wstring(active.width)+L" × "+std::to_wstring(active.height)+L"  ·  "+detail;
    canvas.text(detail,box(left,ty+(small?26:35),span,22),small?13:15,colors.muted,false,Align::center);
    const auto panel=box(left,cardY,span,2*row);
    canvas.fill(panel,translucent(colors.button,contrast?1:.65f),11);
    canvas.stroke(inset(panel,.5f),translucent(colors.button,.96f),11);
    canvas.line(left+17,cardY+row,w-left-17,cardY+row,colors.edge);
    for(int i=0;i<2;++i){
        const auto cmd=i?ChooseSpeed:Speed;
        const auto line=box(left+3,cardY+row*i+2,span-6,row-4);
        if(!blocking() && hover==int(hits.size()))canvas.fill(line,translucent(colors.nav,.42f),8);
        const Text label=i?L"速度":L"模式";
        const Text value=i?(fast?L"快速":L"标准"):(pixels?L"仅保留像素":L"保留原件");
        canvas.text(label,box(left+16,line.top,80,height(line)),15,colors.ink,true);
        canvas.text(value,box(line.right-176,line.top,134,height(line)),15,colors.muted,false,Align::right);
        canvas.icon(Icon::down,line.right-33,line.top+height(line)*.5f-8,16,colors.muted);
        hit(line,cmd,label+L" · "+value);
    }
    if(!busy()){
        const auto path=output.empty()?item.path.parent_path():output.parent_path();
        const auto dir=folderName(path);
        const float padding=small?12:22;
        button(box(left,h-34-padding,132,34),ChooseDestination,Icon::open,path.wstring(),
               dir.empty()?L"保存位置":shortName(dir,88));
        button(box(w-left-128,h-34-padding,128,34),Primary,Icon::upload,L"创建 GSC",L"创建 GSC",true);
        if(failed || !lastSaved.empty() || message.rfind(L"已取消",0)==0){
            if(small){
                canvas.text(resultText(span-274,12),box(left+137,h-34-padding,span-274,34),
                            12,colors.ink,false,Align::center);
            }else {
                canvas.text(resultText(span,12),box(left,cardY+2*row+2,span,32),
                            12,colors.ink,false,Align::center);
            }
        }
    }
    if(dragging)canvas.stroke(inset(box(0,0,w,h),10),colors.accent,12,2,true);
}
} // namespace mica::win2
