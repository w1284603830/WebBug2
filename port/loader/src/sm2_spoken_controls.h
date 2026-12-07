#pragma once
#include "sm2_control_text.h"
#include <vector>

namespace sm2control {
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
