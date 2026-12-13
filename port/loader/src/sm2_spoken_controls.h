#pragma once
#include "sm2_control_text.h"
#include <vector>

namespace sm2control {
// English captions arrive as a single phrase before layout. Only NATUT voice
// entries go through this function. A normal "jump" or "stick" stays verbatim.
template<class Label> std::wstring spoken_english(const std::wstring &text, Label label)
{
    struct Term { const wchar_t *words; int action; const char *tag; };
    static constexpr Term terms[] = {
        {L"left thumb stick",MoveStick,nullptr}, {L"right thumb stick",LookStick,nullptr},
        {L"left thumbstick",MoveStick,nullptr}, {L"right thumbstick",LookStick,nullptr},
        {L"left analog stick",MoveStick,nullptr}, {L"right analog stick",LookStick,nullptr},
        {L"left stick",MoveStick,nullptr}, {L"right stick",LookStick,nullptr},
        {L"control stick",MoveStick,nullptr}, {L"C stick",LookStick,nullptr},
        {L"swing trigger",0,"~swing"}, {L"sprint trigger",0,"~modifier"},
        {L"swing button",0,"~swing"}, {L"sprint button",0,"~modifier"},
        {L"jump button",0,"~jump"}, {L"grab button",0,"~counter"},
        {L"attack button",0,"~attack"}, {L"web button",0,"~web"}
    };
    std::wstring result;
    auto letter = [](wchar_t ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); };
    for (size_t i = 0; i < text.size();) {
        const size_t start = i;
        if (!i || !letter(text[i-1])) {
            // A coordinated list only says "buttons" once.
            constexpr wchar_t group[] = L"attack, web, and jump buttons";
            constexpr size_t count = sizeof group / sizeof *group - 1;
            if (i + count <= text.size() && !letter(text[i+count]) && !_wcsnicmp(text.c_str()+i,group,count)) {
                auto attack = label(0,"~attack"), web = label(0,"~web"), jump = label(0,"~jump");
                if (!attack.empty() && !web.empty() && !jump.empty()) {
                    result += L"[" + attack + L"], [" + web + L"], and [" + jump + L"]";
                    i += count;
                    continue;
                }
            }
            for (const auto &t : terms) {
                const size_t n = std::wcslen(t.words);
                if (i+n > text.size() || letter(text[i+n]) || _wcsnicmp(text.c_str()+i,t.words,n)) continue;
                auto key = label(t.action,t.tag);
                if (!key.empty()) {
                    result += L"[" + key + L"]";
                    i += n;
                }
                break;
            }
        }
        if (i == start) result += text[i++];
    }
    return result;
}

// Caption files may wrap inside a control name. Preserve every other native line break and
// keep a replacement keycap together if the original break fell inside the matched phrase.
template<class Label> std::vector<std::wstring> spoken_lines(const std::vector<std::wstring> &lines, Label label)
{
    struct Term { const wchar_t *text; int action; const char *tag; };
    static constexpr Term terms[]={
        {L"右模拟摇杆",LookStick,nullptr},{L"左模拟摇杆",MoveStick,nullptr},{L"C 摇杆",LookStick,nullptr},
        {L"控制摇杆",MoveStick,nullptr},{L"左摇杆",MoveStick,nullptr},{L"右摇杆",LookStick,nullptr},
        {L"摆荡扳机键",0,"~swing"},{L"冲刺扳机键",0,"~modifier"},{L"摆荡键",0,"~swing"},
        {L"跳跃键",0,"~jump"},{L"抓取键",0,"~counter"},{L"攻击键",0,"~attack"},{L"蛛丝键",0,"~web"},
        {L"冲刺键",0,"~modifier"}
    };
    std::wstring flat;
    std::vector<size_t> breaks;
    for (const auto &line:lines) { flat+=line; breaks.push_back(flat.size()); }
    bool changed=false;
    for (const auto &term:terms) {
        const size_t len=std::wcslen(term.text);
        size_t pos=0;
        while ((pos=flat.find(term.text,pos))!=flat.npos) {
            std::wstring key=label(term.action,term.tag);
            if (key.empty()) { pos+=len; continue; }
            key=L"【"+key+L"】";
            for (auto &end:breaks) {
                if (end>=pos+len) end=end-len+key.size();
                else if (end>pos) end=pos+key.size();
            }
            flat.replace(pos,len,key);
            pos+=key.size(); changed=true;
        }
    }
    if (!changed) return lines;
    std::vector<std::wstring> out;
    size_t prev=0;
    for (auto end:breaks) { if (end>prev) out.emplace_back(flat.substr(prev,end-prev)); prev=end; }
    return out;
}
}
