// Stage TT's US menu font and ToolTipFace. Keep both text measurement
// and the entire animation (including the pad gate) in the original.
#include "tt_boundary.h"
#include "tt/page_help.h"
#include "gt4r/menu/font.h"
#include "gt4r/menu/text_layout.h"
#include "gt4r/menu/text_table.h"
#include <algorithm>
#include <cstring>

namespace ttcheck {
using gt3r::diff::Arg;
using gt3r::ee::F;
using gt4r::FormatError;
namespace menu=gt4r::menu;

int page_help(Boundary& check,gt3r::Volume& volume) {
    auto& ref=check.ref;
    constexpr u32 face=0x89000,root=0x8a000,pad=0x8b000,table=0x8c000;
    constexpr u32 text=0x8d020,pad_buttons=0x8f000;
    const u32 renderer=ref.r32(0x586ef4);
    // TTsystem.fnt survives the transition from the menu to Tsukuba.
    constexpr u32 hn14=0x1fa8b40;
    if(std::memcmp(ref.host_ptr(ref.r32(hn14),6),"hn_14",6)!=0)
        throw FormatError("page-help requires the US TTsystem font in memory");
    ref.w32(renderer+0x2c,hn14);
    const auto file=tt::require(volume,"font/TTsystem.fnt");
    const auto fonts=menu::read_fonts(file);
    const auto kana=menu::KanjiFont::parse(tt::require(volume,"font/jp_menu.kf"));
    const auto font=std::find_if(fonts.fonts.begin(),fonts.fonts.end(),[](const auto& f){return f.name=="hn_14";});
    if(font==fonts.fonts.end())throw FormatError("Missing TTsystem font");
    menu::TextStyle style;
    style.font=&*font;
    style.kanji=kana.face_for_height(font->kanji_height);
    style.spacing=menu::read_font_spacing(file).at(font->name);
    style.scale_x=style.scale_y=1.15f;
    style.one_line=style.last_by_width=true;
    ref.w32(renderer+0x3c,F(style.scale_x).bits);
    ref.w32(renderer+0x40,F(style.scale_y).bits);
    const auto arcade=menu::TextTable::parse(tt::require(volume,"projects-tt/arcade/US/rtext.rt2"));
    const auto* page=arcade.page("TTArcadeProject::GameRoot");
    if(!page)throw FormatError("Missing Arcade game text");
    const auto stage=[&](const string& s) {
        if(s.size()>0x1000)throw FormatError("Help sentence too long");
        std::memcpy(ref.host_ptr(text,s.size()+1),s.c_str(),s.size()+1);
        ref.w32(text-16,u32(s.size()));
        ref.w32(text-8,2);
    };
    const auto measure=[&](const string& s) {
        stage(s);
        const auto w=ref.call(0x45f568,{Arg::ptr(renderer),Arg::ptr(text)}).f0;
        const F width(menu::layout_menu_text(s,style,0,0).width);
        check.difference("text width",++check.step,0,width.bits,w);
    };
    for(const auto& [key,s]:*page)if(key.starts_with("TOOLTIP|"))measure(s);
    for(const char* s:{"a","a■","■","■■","■a","a■a","■ a","a ■b"})measure(s);
    const unsigned widths=check.step;
    check.step=0;
    std::memset(ref.host_ptr(face,0x5000),0,0x5000);
    ref.w32(root+0x6e8,3);
    ref.w32(root+0x10,pad);
    ref.w32(pad+4,table);
    ref.w32(table+0x20c,pad_buttons);
    int holding=-1;
    ref.hle(pad_buttons,[&](Ee& e){e.set_v0(int(e.g32(5))==holding?0x400:0);},"L3");
    ref.hle(0x1f6e28,[](Ee&){},"Font already bound");
    ref.hle(0x1f9bd8,[](Ee& e){e.w32(e.g32(4),text);},"Tool tip string");
    ref.hle(0x205e20,[](Ee& e){
        e.w32(e.g32(5),F(640).bits);
        e.w32(e.g32(6),F(34).bits);
    },"Face rectangle");
    const std::vector<Arg> tick{Arg::ptr(face),Arg::ptr(root),Arg::integer(1)};
    unsigned cases=0;
    for(int locale:{1,0,8,9,10})
    for(int half:{0,1})for(int action:{0,1,2})for(bool short_line:{false,true}) {
        if(locale!=1 && (half || action!=1 || short_line))continue;
        const string& s=page->at(short_line?"1On1":"TOOLTIP|Race1On1");
        stage(s);
        ref.w32(face+0x138,action);
        ref.w32(face+0x140,half);
        ref.w32(0x586a68,locale);
        ref.call(0x1fa340,{Arg::ptr(face)});
        tt::menu_draw::PageHelp line;
        const float tw=menu::layout_menu_text(s,style,0,0).width;
        line.start(tw,640,34,F(float(style.spacing.wide_advance))*F(style.scale_x),action,half,locale);
        ++cases;
        for(int frame=0;frame<(short_line?90:980);++frame) {
            holding=frame%149<23?(frame/149)%2:-1;
            ref.call(0x1faa78,tick);
            if(frame)line.step(holding>=0);
            ++check.step;
            const auto word=[&](const char* name,u32 offset,u32 value){
                check.difference(name,cases,offset,value,ref.r32(face+offset));
            };
            word("centered",0x144,line.fits);
            check.difference("state",cases,0x148,line.state,ref.r8(face+0x148));
            word("measured",0x14c,line.text_size.bits);
            word("target x",0x158,line.target_x.bits);
            word("target y",0x15c,line.target_y.bits);
            word("x",0x168,line.shown_x.bits);
            word("y",0x174,line.shown_y.bits);
            word("advance",0x178,line.cell.bits);
            word("language",0x17c,line.rate.bits);
            word("wait",0x180,line.wait);
        }
    }
    std::cout<<"widths="<<widths<<" cases="<<cases<<" frames="<<check.step
             <<" differences="<<check.failed.size()<<'\n';
    return check.failed.empty()?0:1;
}
} // namespace ttcheck

