#pragma once
#include "menu_language.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <string_view>
#pragma warning(push)
#pragma warning(disable: 4996 4099 5054)
#include "SKSEMenuFramework.h"
#pragma warning(pop)

namespace wingflight::menu {
namespace ui = ImGuiMCP;
namespace draw = ImGuiMCP::ImDrawListManager;
using Color = ui::ImVec4;
using Point = ui::ImVec2;

// Optional presentation API. A reduced framework can still draw the native controls.
inline bool styled{},fontLookup{};
inline std::atomic_bool preferChinese{};
// The host can switch fonts without restarting. Check the current font once per panel.
inline thread_local bool chinese{};
inline thread_local bool hasChineseFont{};
inline const char* tr(const char* english){return translate(english,chinese);}
inline bool supportsPanel(HMODULE module) {
    for(const auto name : {
        "igGetFontSize","igGetFont","ImFont_FindGlyphNoFallback","igGetContentRegionAvail","igCalcTextSize","igGetStyleColorVec4",
        "igPushStyleColor_Vec4","igPopStyleColor","igPushStyleVar_Vec2","igPushStyleVar_Float","igPopStyleVar",
        "igGetCursorScreenPos","igGetCursorPosX","igGetWindowDrawList","igGetColorU32_Vec4",
        "ImDrawList_AddLine","ImDrawList_AddQuadFilled","ImDrawList_AddText_Vec2",
        "igGetItemRectMin","igGetItemRectMax","igGetID_Str","igTempInputIsActive","igIsItemActive",
        "igIsItemVisible","igAlignTextToFramePadding","igSetNextItemWidth","igDummy",
        "igBeginChild_Str","igEndChild","igBeginTooltip","igEndTooltip","igPushTextWrapPos","igPopTextWrapPos"})
        if(!GetProcAddress(module,name))return false;
    return true;
}

inline bool wantsHelp(){
    return ui::IsItemHovered(ui::ImGuiHoveredFlags_AllowWhenDisabled | (styled?ui::ImGuiHoveredFlags_DelayShort:0));
}
inline void tooltip(const char* text,const char* key,const char* initial){
    text=tr(text);initial=tr(initial);
    if(!styled){
        if(initial)ui::SetTooltip(tr("%s%sDefault: %s%s%s"),text?text:"",text?"\n":"",initial,key?"\n":"",key?key:"");
        else if(text)ui::SetTooltip("%s",text);
        return;
    }
    if(ui::BeginTooltip()){
        ui::PushTextWrapPos(ui::GetFontSize()*21);
        if(text)ui::Text("%s",text);
        if(text && (initial||key))ui::Separator();
        if(initial){
            ui::PushStyleColor(ui::ImGuiCol_Text,*ui::GetStyleColorVec4(ui::ImGuiCol_CheckMark));
            ui::Text(tr("Default: %s"),initial);
            ui::PopStyleColor();
        }
        if(key)ui::Text("%s",key);
        ui::PopTextWrapPos();
        ui::EndTooltip();
    }
}
inline void help(const char* text,const char* initial=nullptr){
    if((text||initial)&&wantsHelp())tooltip(text,nullptr,initial);
}

class Panel {
    using C = ui::ImGuiCol_;
    using V = ui::ImGuiStyleVar_;
    Color text{},ice{},gold{},muted{};
    float em{},left{};
    static const char* displayUnit(const char* unit){
        const std::string_view s=unit;
        // Not every framework font includes Latin-1 math symbols.
        if(s==" deg" && ui::ImFontManger::FindGlyphNoFallback(ui::GetFont(),0xb0))return "\xC2\xB0";
        if(s==" m/s^2" && ui::ImFontManger::FindGlyphNoFallback(ui::GetFont(),0xb2))return " m/s\xC2\xB2";
        if((s=="x" || s=="x/s") && ui::ImFontManger::FindGlyphNoFallback(ui::GetFont(),0xd7))
            return s=="x"?"\xC3\x97":"\xC3\x97/s";
        return unit;
    }
    int colors{},vars{};
    static Color tint(Color c,float opacity){c.w*=opacity;return c;}
    static float width(){return ui::GetContentRegionAvail().x;}
    static float measure(const char* s){return ui::CalcTextSize(s).x;}
    void color(C index,Color c){ui::PushStyleColor(index,c);++colors;}
    void style(V index,float f){ui::PushStyleVar(index,f);++vars;}
    void style(V index,Point p){ui::PushStyleVar(index,p);++vars;}
    static void diamond(Point p,float radius,Color c) {
        draw::AddQuadFilled(ui::GetWindowDrawList(),{p.x,p.y-radius},{p.x+radius,p.y},
            {p.x,p.y+radius},{p.x-radius,p.y},ui::GetColorU32(c));
    }
    static void rule(float x,float end,float y,Color c,float thickness=1.f) {
        if(end>x)draw::AddLine(ui::GetWindowDrawList(),{x,y},{end,y},ui::GetColorU32(c),thickness);
    }
public:
    explicit Panel(const char* title) {
        ui::PushID(title);
        auto* font=fontLookup?ui::GetFont():nullptr;
        // Vanilla fonts_cn.swf supports traditional characters but lacks common simplified ones.
        hasChineseFont=font && ui::ImFontManger::FindGlyphNoFallback(font,0x7B80)
                            && ui::ImFontManger::FindGlyphNoFallback(font,0x8BED)
                            && ui::ImFontManger::FindGlyphNoFallback(font,0x952E)
                            && ui::ImFontManger::FindGlyphNoFallback(font,0x98DE);
        chinese=preferChinese.load() && hasChineseFont;
        title=tr(title);
        if(!styled){ui::Text("%s",title);return;}
        em=ui::GetFontSize();
        left=ui::GetCursorPosX();
        text=*ui::GetStyleColorVec4(C::ImGuiCol_Text);
        const bool dark=text.x+text.y+text.z>1.5f;
        ice=dark?Color{.63f,.84f,.94f,1}:Color{.08f,.32f,.45f,1};
        gold=dark?Color{.94f,.81f,.55f,1}:Color{.54f,.32f,.07f,1};
        muted=tint(text,.74f);
        style(V::ImGuiStyleVar_FramePadding,{.42f*em,.16f*em});
        style(V::ImGuiStyleVar_ItemSpacing,{.40f*em,.16f*em});
        style(V::ImGuiStyleVar_FrameRounding,2.f);
        style(V::ImGuiStyleVar_FrameBorderSize,1.f);
        style(V::ImGuiStyleVar_GrabMinSize,.5f*em);
        color(C::ImGuiCol_CheckMark,gold);
        color(C::ImGuiCol_Border,tint(ice,.28f));
        color(C::ImGuiCol_Separator,tint(ice,.32f));
        color(C::ImGuiCol_Button,tint(ice,.07f));
        color(C::ImGuiCol_ButtonHovered,tint(ice,.22f));
        color(C::ImGuiCol_ButtonActive,tint(ice,.32f));
        color(C::ImGuiCol_FrameBg,tint(ice,.06f));
        color(C::ImGuiCol_FrameBgHovered,tint(ice,.15f));
        color(C::ImGuiCol_FrameBgActive,tint(ice,.23f));
        ui::AlignTextToFramePadding();
        ui::TextWrapped("%s",title);
    }
    Panel(const Panel&)=delete;
    ~Panel(){
        if(colors)ui::PopStyleColor(colors);
        if(vars)ui::PopStyleVar(vars);
        ui::PopID();
    }
    bool save(const char* label,const char* tip,bool edited=false) const {
        label=tr(label);
        if(!styled)return ui::Button(label);
        const float w=std::min(width(),std::max(measure(label),measure(tr("Apply and Save *")))+1.15f*em);
        if(ui::GetItemRectMax().x+em*.45f+w<=ui::GetCursorScreenPos().x+width())
            ui::SameLine(left+width()-w);
        const auto accent=edited?gold:ice;
        ui::PushStyleColor(C::ImGuiCol_Button,tint(accent,edited?.19f:.12f));
        ui::PushStyleColor(C::ImGuiCol_Border,tint(accent,.7f));
        ui::PushStyleColor(C::ImGuiCol_Text,accent);
        const bool pressed=ui::Button((std::string(label)+"###save").c_str(),{w,0});
        ui::PopStyleColor(3);
        help(tip);
        return pressed;
    }
    void note(const char* message,bool highlight=false) const {
        if(!message || !*message)return;
        if(styled)ui::PushStyleColor(C::ImGuiCol_Text,highlight?gold:muted);
        ui::TextWrapped("%s",tr(message));
        if(styled)ui::PopStyleColor();
    }
    void group(const char* name) const {
        name=tr(name);
        if(!styled){ui::Separator();ui::Text("%s",name);return;}
        ui::Dummy({0,em*.16f});
        const auto p=ui::GetCursorScreenPos();
        const auto y=p.y+em*.5f;
        ui::PushStyleColor(C::ImGuiCol_Text,gold);
        ui::TextWrapped("%s",name);
        ui::PopStyleColor();
        const float x=p.x+measure(name)+em*.55f;
        if(x+em*.5f<p.x+width()){
            diamond({x,y},em*.084f,gold);
            rule(x+em*.2f,p.x+width(),y,tint(gold,.35f));
        }
    }
    void tabs(std::initializer_list<const char*> labels,int& active) const {
        float widest=0;
        if(styled)for(auto label:labels)widest=std::max(widest,measure(tr(label)));
        const int count=static_cast<int>(labels.size());
        const float gap=.14f*em;
        int cols=count;
        if(styled && width()/count<widest+em)cols=count==4 && width()*.5f>=widest+em?2:1;
        const float w=styled?std::floor((width()-gap*(cols-1))/cols):0;
        if(styled)ui::PushStyleVar(V::ImGuiStyleVar_FrameBorderSize,0.f);
        int index=0;
        for(const auto label:labels){
            if(styled && index%cols)ui::SameLine(0,gap);
            bool selected=index==active;
            if(styled){
                ui::PushStyleColor(C::ImGuiCol_Text,selected?ice:muted);
                ui::PushStyleColor(C::ImGuiCol_Button,tint(ice,selected?.16f:.04f));
            }
            if(ui::Button(tr(label),{w,0}))active=index;
            if(styled){
                ui::PopStyleColor(2);
                const auto a=ui::GetItemRectMin(),b=ui::GetItemRectMax();
                rule(a.x,b.x,b.y-1,selected?ice:tint(ice,.25f),selected?2.f:1.f);
            }
            ++index;
        }
        if(styled)ui::PopStyleVar();
    }
    void nextTo(const char* label) const {
        label=tr(label);
        if(styled && ui::GetItemRectMax().x+measure(label)+1.3f*em<=ui::GetCursorScreenPos().x+width())
            ui::SameLine();
    }
    bool choice(const char* label,bool selected=false) const {
        label=tr(label);
        if(!styled)return ui::Button(label);
        const bool longName=measure(label)+em>width();
        if(selected)ui::PushStyleColor(C::ImGuiCol_Text,gold);
        const bool clicked=ui::Button(label,{longName?width():0,0});
        if(selected)ui::PopStyleColor();
        if(longName)help(label);
        return clicked;
    }
    bool binding(const char* label,const char* name,const char* initial,bool& unbind) const {
        label=tr(label);name=tr(name);
        const float gap=.4f*em;
        const float clearWidth=styled?measure(tr("Unbind"))+em:0;
        const float action=styled?std::max(measure(tr("Cycle Mode"))+gap,width()*.36f):0;
        const float button=styled?width()-clearWidth-action-gap:0;
        const bool inlineRow=styled && button>std::max(measure(name),measure(tr("Unbound")))+em;
        if(inlineRow)ui::AlignTextToFramePadding();
        ui::TextWrapped("%s",label);
        if(inlineRow)ui::SameLine(ui::GetCursorPosX()+action);
        const bool pressed=ui::Button((std::string(name)+"###bind").c_str(),{inlineRow?button:0,0});
        help("Select to change this binding.",initial);
        if(inlineRow)ui::SameLine(0,gap);
        else nextTo("Unbind");
        unbind=ui::Button(tr("Unbind"),{clearWidth,0});
        return pressed;
    }
    bool check(const char* name,bool& value,bool initialValue,const char* tip) const {
        name=tr(name);
        const auto initial=initialValue?"On":"Off";
        if(!styled || measure(name)+2*em<=width()){
            const bool changed=ui::Checkbox(name,&value);help(tip,initial);return changed;
        }
        ui::PushID(name);
        const bool changed=ui::Checkbox("##check",&value);help(tip,initial);
        ui::SameLine();ui::TextWrapped("%s",name);help(tip,initial);
        ui::PopID();
        return changed;
    }
    bool combo(const char* name,int& index,const char* const* items,int count,const char* initial,const char* tip) const {
        ui::PushID(name);
        ui::TextWrapped("%s",tr(name));help(tip,initial);
        if(styled)ui::SetNextItemWidth(-1);
        const bool changed=ui::Combo("##choice",&index,items,count);
        help(tip,initial);ui::PopID();
        return changed;
    }
    // Keep ImGui's slider as the hit target, including focus, navigation and Ctrl-click input.
    // Only its normal drawing is replaced. The input editor uses the host's native rendering.
    bool slider(const char* label,float& value,float initial,float low,float high,const char* unit="",const char* tip=nullptr,
                const char* key=nullptr,int precision=2) const {
        label=tr(label);unit=tr(unit);
        const char* format=precision==3?"%.3f":precision==0?"%.0f":"%.2f";
        const auto explain=[&]{
            if(!wantsHelp())return;
            char number[64];
            std::snprintf(number,sizeof(number),"%.*f",precision,initial);
            // Keep the slider's precision but omit trailing zeros in the tooltip.
            auto n=std::string_view(number).size();
            if(precision>0){
                while(n && number[n-1]=='0')--n;
                if(n && number[n-1]=='.')--n;
            }
            std::snprintf(number+n,sizeof(number)-n,"%s",styled?displayUnit(unit):unit);
            tooltip(tip,key,number);
        };
        auto control=[&](const char* id){return ui::SliderFloat(id,&value,low,high,format);};
        if(!styled){
            const bool changed=control(*unit?(std::string(label)+" ("+unit+")").c_str():label);
            explain();return changed;
        }
        ui::PushID(key?key:label);
        const float available=width(),labelWidth=available*.36f;
        const bool stacked=measure(label)+em*.35f>labelWidth || available<em*17;
        if(!stacked)ui::AlignTextToFramePadding();
        ui::TextWrapped("%s",label);explain();
        if(!stacked)ui::SameLine(ui::GetCursorPosX()+labelWidth);
        const float space=width();
        const float reserve=std::max(4.6f*em,measure(precision==3?"-180.000 deg":"00.00 m/s^2")+.4f*em);
        const bool fits=space>reserve+3*em;
        const char* id="##value";
        const auto item=ui::GetID(id);
        const bool custom=fits && !ui::TempInputIsActive(item);
        if(custom){
            constexpr Color clear{};
            ui::PushStyleColor(C::ImGuiCol_Text,clear);
            ui::PushStyleColor(C::ImGuiCol_FrameBg,clear);
            ui::PushStyleColor(C::ImGuiCol_FrameBgHovered,tint(ice,.055f));
            ui::PushStyleColor(C::ImGuiCol_FrameBgActive,tint(ice,.08f));
            ui::PushStyleColor(C::ImGuiCol_SliderGrab,clear);
            ui::PushStyleColor(C::ImGuiCol_SliderGrabActive,clear);
            ui::PushStyleVar(V::ImGuiStyleVar_FrameBorderSize,0.f);
        }
        ui::SetNextItemWidth(fits?space-reserve:space);
        const bool changed=control(id);
        if(custom){ui::PopStyleVar();ui::PopStyleColor(6);}
        if(ui::IsItemVisible() && fits){
            const auto a=ui::GetItemRectMin(),b=ui::GetItemRectMax();
            const bool hot=ui::IsItemHovered()||ui::IsItemActive();
            if(custom && !ui::TempInputIsActive(item)){
                const float grab=.5f*em;
                const float start=a.x+grab*.5f+2,end=b.x-grab*.5f-2,y=std::floor((a.y+b.y)*.5f);
                const float ratio=std::isfinite(value)?std::clamp((value-low)/(high-low),0.f,1.f):0.f;
                const float x=std::lerp(start,end,ratio);
                rule(start,end,y,tint(ice,.28f),2.f);
                rule(start,x,y,hot?gold:ice,2.f);
                diamond({x,y},em*(hot?.26f:.205f),hot?gold:ice);
            }
            char number[64];
            std::snprintf(number,sizeof(number),"%.*f%s",precision,value,displayUnit(unit));
            if(measure(number)>reserve)std::snprintf(number,sizeof(number),"%.2g%s",value,displayUnit(unit));
            draw::AddText(ui::GetWindowDrawList(),{a.x+space-measure(number),(a.y+b.y-em)*.5f},
                ui::GetColorU32(hot?gold:ice),number);
        }
        if(!ui::IsItemActive())explain();
        if(!fits && *unit)note(unit);
        ui::PopID();
        return changed;
    }
};

// Keep the heading and actions reachable while long sections scroll. If the host
// has very little vertical room, use its existing scrollbar instead of nesting one.
struct Body {
    bool child{},visible{true};
    explicit Body(const char* id) {
        child=styled && ui::GetContentRegionAvail().y>=ui::GetFontSize()*4;
        if(child)visible=ui::BeginChild(id);
    }
    Body(const Body&)=delete;
    ~Body(){if(child)ui::EndChild();}
};
}
