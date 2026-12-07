// Offline preview of the port's menus: renders sample states over a captured game frame to PNG, with the same code
// the loader uses in game (loader/src/menu). Build: build.bat. Run: menu_preview.exe <background.png> <out dir>
#include "menu_canvas.h"
#include "menu_pages.h"

#include <windows.h>
#include <wincodec.h>

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using namespace menuui;

static bool load_png(const std::wstring &path, std::vector<uint8_t> &px, int &w, int &h)
{
    IWICImagingFactory *f = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) return false;
    IWICBitmapDecoder *d = nullptr;
    IWICBitmapFrameDecode *fr = nullptr;
    IWICFormatConverter *cv = nullptr;
    bool ok = SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &d)) &&
              SUCCEEDED(d->GetFrame(0, &fr)) && SUCCEEDED(f->CreateFormatConverter(&cv)) &&
              SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                       WICBitmapPaletteTypeCustom));
    if (ok) {
        UINT uw, uh;
        cv->GetSize(&uw, &uh);
        w = uw; h = uh;
        px.resize((size_t)w * h * 4);
        ok = SUCCEEDED(cv->CopyPixels(nullptr, w * 4, (UINT)px.size(), px.data()));
    }
    if (cv) cv->Release();
    if (fr) fr->Release();
    if (d) d->Release();
    f->Release();
    return ok;
}

static OptionRow section(const wchar_t *s) { OptionRow r; r.kind = OptionRow::Section; r.label = s; return r; }
static OptionRow toggle(const wchar_t *l, bool v, bool def, const wchar_t *d)
{
    OptionRow r; r.kind = OptionRow::Toggle; r.label = l; r.index = v; r.def_index = def; r.desc = d; return r;
}
static OptionRow choice(const wchar_t *l, std::vector<std::wstring> c, int i, int def, const wchar_t *d,
                        std::vector<std::wstring> cd = {})
{
    OptionRow r; r.kind = OptionRow::Choice; r.label = l; r.choices = c; r.index = i; r.def_index = def; r.desc = d;
    r.choice_desc = cd; return r;
}
static OptionRow slider(const wchar_t *l, float v, float lo, float hi, float def, const wchar_t *t, const wchar_t *d)
{
    OptionRow r; r.kind = OptionRow::Slider; r.label = l; r.value = v; r.vmin = lo; r.vmax = hi; r.def_value = def;
    r.value_text = t; r.desc = d; return r;
}
static OptionRow action(const wchar_t *l, const wchar_t *t, const wchar_t *d)
{
    OptionRow r; r.kind = OptionRow::Action; r.label = l; r.value_text = t; r.desc = d; return r;
}

static MenuState sample()
{
    MenuState s;
    s.items = {
        {L"继续游戏", L"回到游戏", false, false, false},
        {L"任务", L"待办清单与任务列表（游戏原页面）", true, false, true},
        {L"地图", L"城市地图（游戏原页面）", true},
        {L"状态与奖励", L"英雄点数、升级与奖励（游戏原页面）", true},
        {L"保存 / 读取", L"保存或读取进度（游戏原页面）", true},
        {L"选项", L"游戏、画面、声音、键盘鼠标与手柄设置", true},
        {L"返回标题画面", L"未保存的进度会丢失", false, false, true},
        {L"退出游戏", L"关闭游戏，回到启动器", false, true},
    };
    s.chapter = L"第 3 章";
    s.district = L"下西区";
    s.version = L"简体中文版 V0.4";
    s.goals = {{L"去号角日报找詹姆森谈谈", 0, 1}, {L"在商店购买 2 级摆荡升级", 0, 1}, {L"再获得 3000 英雄点数", 1250, 3000}};
    s.hero_points = L"1,250";
    s.play_time = L"02:41:07";
    s.completion = L"7.71%";

    OptionTab game{L"游戏"};
    game.rows = {
        section(L"游戏"),
        choice(L"摆荡方式", {L"标准摆荡", L"简易摆荡"}, 0, 0, L"游戏自带的两种摆荡方式。这是游戏自己的选项，和进度一起存进存档。",
               {L"游戏原本的摆荡手感。", L"更容易上手的摆荡方式。"}),
        toggle(L"分数显示", true, true, L"在画面上显示英雄点数等分数。游戏自己的选项。"),
        toggle(L"小地图", true, true, L"在画面右下角显示小地图。"),
        section(L"视角"),
        toggle(L"视角上下反转", false, false, L"手柄右摇杆往上推时镜头向下。只影响手柄；鼠标的上下反转在「键盘鼠标」页。"),
        toggle(L"视角左右反转", false, false, L"手柄右摇杆往右推时镜头向左。"),
        section(L"语言"),
        choice(L"游戏语言", {L"English", L"简体中文"}, 1, 1, L"游戏的文字与字幕语言。配音始终是英文。"),
    };
    game.rows.back().restart = true;

    OptionTab video{L"画面"};
    video.rows = {
        choice(L"显示模式", {L"窗口", L"全屏"}, 1, 0, L"窗口：可以拖动和缩放的窗口。全屏：无边框全屏，铺满显示器。游戏中按 Alt+Enter 也能切换。"),
        choice(L"内部渲染分辨率", {L"跟随输出", L"1280×960", L"1920×1440", L"2880×2160"}, 2, 0,
               L"游戏画面的渲染分辨率（Xbox 原版 640×480）。越高越清晰，也越吃显卡。"),
        choice(L"帧率", {L"30 帧", L"60 帧"}, 1, 0, L"零售版锁 30 帧。60 帧是引擎自带的模式，不插帧。",
               {L"和 Xbox 原版相同。", L"引擎自带的 59.94 Hz 模式，动作更顺。"}),
        toggle(L"16:9 宽屏", true, false, L"使用游戏自带的宽屏模式；HUD 与菜单保持在画面中间的 4:3 区域。"),
        toggle(L"抗锯齿（FXAA）", true, true, L"在最终画面上做后处理抗锯齿，几乎不影响性能。"),
        choice(L"各向异性过滤", {L"关", L"2×", L"4×", L"8×", L"16×"}, 3, 3, L"斜看的地面与墙面贴图更清晰、移动时较少闪烁。关＝与 Xbox 相同。"),
        slider(L"亮度", 1.0f, 0.5f, 2.0f, 1.0f, L"1.00", L"画面输出的伽玛值。1.00＝原版。"),
    };
    video.rows[3].restart = true;

    OptionTab audio{L"声音"};
    audio.rows = {
        slider(L"主音量", 1.0f, 0, 1, 1, L"100%", L"游戏的整体音量。"),
        slider(L"游戏音效", 0.8f, 0, 1, 0.8f, L"80%", L"音效与语音的音量。游戏自己的选项。"),
        slider(L"音乐", 0.7f, 0, 1, 0.8f, L"70%", L"背景音乐的音量。游戏自己的选项。"),
        choice(L"音频模式", {L"单声道", L"立体声"}, 1, 1, L"游戏自己的声音输出模式。"),
        choice(L"扬声器", {L"立体声", L"5.1 环绕"}, 0, 0, L"立体声：耳机、音箱、电视都能听到全部声音（建议）。5.1：只有真的接了 5.1 环绕音箱时才选。"),
        toggle(L"混响", true, true, L"按游戏的设定重现 Xbox 的房间混响效果。"),
        slider(L"混响强度", 1.0f, 0, 2, 1, L"100%", L"混响的音量。100%＝原版。"),
    };
    audio.rows[4].restart = true;

    OptionTab kbm{L"键盘鼠标"};
    kbm.rows = {
        section(L"鼠标镜头"),
        toggle(L"鼠标镜头", true, true, L"用鼠标直接转动镜头：移多少转多少，没有加速和死区，30 帧和 60 帧一样。按住 Alt 可暂时放开鼠标。"),
        slider(L"鼠标灵敏度", 3.0f, 0.5f, 10.0f, 3.0f, L"3.0", L"镜头跟着鼠标转动的速度，数值越大转得越快。"),
        toggle(L"鼠标上下反转", false, false, L"打开后，鼠标往上移时镜头向下（飞行游戏的习惯）。"),
        choice(L"镜头自动回正", {L"关", L"奔跑久了慢慢回正", L"原版"}, 1, 1,
               L"用鼠标转过镜头之后，游戏要不要把镜头拉回主角身后。用手柄时始终是原版行为。",
               {L"除非按视角复位键，否则镜头一直停在你转到的方向。",
                L"一段时间没动鼠标、又一直在跑或摆荡时，镜头才慢慢转回身后。",
                L"和 Xbox 原版一样，一松手就自动回正。"}),
        section(L"蛛丝"),
        toggle(L"右键射蛛丝", true, true, L"鼠标右键朝准星方向直接射出蛛丝；准星对到人时打中那个人。"),
        choice(L"准星", {L"用鼠标时显示", L"总是显示", L"不显示"}, 0, 0, L"画面中间的小准星，标出右键蛛丝会射向哪里。"),
        toggle(L"游戏原页面用鼠标", true, true, L"游戏自己的菜单也能用鼠标点。"),
        section(L"镜头"),
        choice(L"镜头构图", {L"原版", L"抬高", L"越肩"}, 1, 1, L"跑动、摆荡、爬墙时镜头怎么取景。"),
        slider(L"镜头距离", 1.0f, 0.8f, 1.5f, 1.0f, L"100%", L"100%＝原版距离。贴墙时会自动拉近。"),
        section(L"按键"),
        choice(L"按键提示", {L"自动", L"键盘", L"Xbox", L"PS"}, 0, 0, L"游戏里的按键图示。"),
        action(L"键盘按键设置", L"24 项", L"每个动作可绑定两个按键（含鼠标键、滚轮）。"),
        action(L"手柄按键设置", L"16 项", L"改每个动作用手柄上的哪个键。"),
    };

    OptionTab pad{L"手柄"};
    {
        OptionRow st; st.kind = OptionRow::Status; st.label = L"手柄"; st.value_text = L"Xbox 手柄 · 已连接"; st.light = 1;
        st.desc = L"Xbox / XInput 与 PS4 / PS5 手柄（USB 或蓝牙），插上就能用。";
        pad.rows = {st, toggle(L"1P 手柄振动", true, true, L"游戏自己的振动开关。PS 手柄暂不支持振动。"),
                    action(L"手柄按键设置", L"16 项", L"改每个动作用手柄上的哪个键。Xbox 与 PS 手柄共用一套设置。")};
    }
    s.tabs = {game, video, audio, kbm, pad};
    return s;
}

// the game's own pause pages redrawn as one page (labels from loc/text/globaltext.csv)
static MenuState progress_sample()
{
    MenuState s = sample();
    s.page = Page::Progress;
    s.prog_tabs = {L"任务", L"状态与奖励", L"保存 / 读取"};
    s.todo_title = L"待办清单";
    s.todo_note = L"完成本章所需的任务列表";
    s.goals = {{L"学习基础操作", 1, 1},
               {L"去号角日报找詹姆森谈谈", 0, 1},
               {L"在商店购买 2 级摆荡升级", 0, 1},
               {L"再获得 3000 英雄点数", 1250, 3000}};
    // the labels are the game's (globaltext 77..881); which lines each group has and the values are made up
    StatGroup now{L"当前状态"};
    now.lines = {{L"英雄点数", L"1,250"}, {L"游戏时间", L"02:41:07"}, {L"游戏完成度", L"7.71%"},
                 {L"已完成的挑战", L"3"}, {L"最大缠绕数", L"2"}, {L"摆荡速度等级", L"1"}};
    StatGroup fight{L"战斗升级"};
    fight.lines = {{L"力量升级", L"已获得", 1}, {L"2 级力量升级", L"未获得", 2}, {L"蜘蛛反射升级", L"已获得", 1}};
    StatGroup move{L"移动升级"};
    move.lines = {{L"墙面冲刺时长升级 1", L"已获得", 1}, {L"墙面冲刺时长升级 2", L"未获得", 2},
                  {L"墙面冲刺时长升级 3", L"未获得", 2}};
    StatGroup bonus{L"奖励"};
    bonus.lines = {{L"见习英雄", L"已获得", 1}, {L"英雄", L"未获得", 2}, {L"孩子们的朋友", L"未获得", 2},
                   {L"小偷克星", L"未获得", 2}, {L"击败惊悚", L"未获得", 2}, {L"摄影狂人", L"未获得", 2},
                   {L"求知者", L"已获得", 1}, {L"速度狂人", L"未获得", 2}};
    StatGroup stats{L"游戏统计"};
    stats.lines = {{L"击败的敌人", L"87"}, {L"跳跃次数", L"1,204"}, {L"夺下的武器", L"12"}, {L"被击中次数", L"64"},
                   {L"最长蛛丝甩绕", L"3"}, {L"重摔落地次数", L"9"}, {L"攀爬距离", L"812 M"}, {L"移动距离", L"21,640 M"},
                   {L"走过的步数", L"5,310"}, {L"摆荡次数", L"942"}, {L"墙面冲刺距离", L"1,306 M"},
                   {L"最长墙面冲刺", L"86 M"}, {L"最长连击", L"14"}, {L"最快速度", L"96 KPH"}, {L"最大落差", L"212 M"},
                   {L"闪避攻击总数", L"31"}, {L"闪避子弹总数", L"7"}, {L"送出的披萨", L"2"}, {L"救下的路人", L"23"}};
    s.groups = {now, fight, move, bonus, stats};
    s.slots = {{L"PETER", L"剧情进度：第 3 章 · 游戏完成度 7.71%", L"04 12 2026 - 21:14:52"},
               {L"玩家 1", L"剧情进度：第 1 章 · 游戏完成度 0.40%", L"02 12 2026 - 19:03:10"},
               {L"", L"", L""}};
    return s;
}

static MenuState title_sample()
{
    MenuState s;
    s.page = Page::Title;
    // as in game (sm2_menu.cpp build_title): the game's START loads the save, or starts a new game
    s.items = {
        {L"开始游戏", L"读取存档，回到城市", false, false, false},
        {L"选项", L"画面、声音与操作", true},
        {L"退出游戏", L"关闭游戏", false, true, true},
    };
    s.version = L"简体中文版 · PC 移植 0.4";
    s.credit = L"简体中文版由月海汉化组发布　禁止盗卖";
    s.title_backdrop = true;
    return s;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 3) { fwprintf(stderr, L"usage: menu_preview <background.png> <out dir> [title background.png]\n"); return 2; }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::vector<uint8_t> bg, tbg;
    int bw = 0, bh = 0, tw = 0, th = 0;
    if (!load_png(argv[1], bg, bw, bh)) { fwprintf(stderr, L"cannot read %s\n", argv[1]); return 1; }
    if (argc > 3 && !load_png(argv[3], tbg, tw, th)) { fwprintf(stderr, L"cannot read %s\n", argv[3]); return 1; }
    std::wstring out = argv[2];
    CreateDirectoryW(out.c_str(), nullptr);

    {
    Canvas c; // released before CoUninitialize

    // aim: optional pick of a hit box; the cursor then rests on its centre (+dx, +dy in layout units)
    using Aim = std::function<Box(const HitMap &)>;
    auto render = [&](const wchar_t *name, int w, int h, MenuState s, float mx, float my, Aim aim = nullptr,
                      float dx = 0, float dy = 0) {
        c.init(w, h);
        if (s.page == Page::Title && !tbg.empty()) {
            c.set_backdrop(tbg.data(), tw, th, tw * 4, 28);
            c.set_image(tbg.data(), tw, th, tw * 4);
        } else {
            c.set_backdrop(bg.data(), bw, bh, bw * 4, 28);
        }
        s.mouse_x = mx * c.u();
        s.mouse_y = my * c.u();
        HitMap hit;
        draw(c, s, hit);
        if (aim) {
            Box b = aim(hit);
            s.mouse_x = b.x + b.w / 2 + dx * c.u();
            s.mouse_y = b.y + b.h / 2 + dy * c.u();
            hit = HitMap();
            draw(c, s, hit);
        }
        std::wstring p = out + L"\\" + name + L".png";
        bool ok = c.save_png(p);
        wprintf(L"%s %s\n", ok ? L"ok  " : L"FAIL", p.c_str());
    };

    MenuState s = sample();
    s.hover = 0;
    render(L"1_pause", 1920, 1080, s, 0, 0, [](const HitMap &m) { return m.items[0]; }, -40, 6);
    s.hover = 7;
    render(L"2_pause_quit", 1920, 1080, s, 0, 0, [](const HitMap &m) { return m.items[7]; }, -60, 8);
    s.hover = 5;
    s.device = Device::Gamepad;
    render(L"3_pause_pad", 1920, 1080, s, -1, -1);
    s.device = Device::KeyboardMouse;

    s.page = Page::Options;
    s.tab = 3;
    s.row = 4;
    render(L"4_options_mouse", 1920, 1080, s, 0, 0, [](const HitMap &m) { return m.right[4]; }, 2, 4);
    s.tab = 1;
    s.row = 2;
    render(L"5_options_video", 1920, 1080, s, 0, 0, [](const HitMap &m) { return m.right[2]; }, 2, 4);
    // the long controls tab: from the top (pointer away), then the last row chosen with the keyboard
    s.tab = 3;
    s.row = -1;
    s.scroll = 0;
    render(L"5b_options_long_top", 1920, 1080, s, 1500, 980);
    s.row = (int)s.tabs[3].rows.size() - 1;
    render(L"5c_options_long_end", 1920, 1080, s, 1500, 980);
    s.row = 2;
    s.scroll = 0;

    s.page = Page::Confirm;
    s.under = Page::Pause;
    s.hover = 6;
    s.confirm_title = L"返回标题画面？";
    s.confirm_body = L"上次存档之后的进度会丢失。";
    s.confirm_ok = L"返回标题画面";
    s.confirm_cancel = L"取消";
    s.confirm_hover = 1;
    render(L"6_confirm", 1920, 1080, s, 0, 0, [](const HitMap &m) { return m.cancel; }, 30, 6);

    s.page = Page::Pause;
    s.hover = 2;
    render(L"7_pause_4x3", 1440, 1080, s, 0, 0, [](const HitMap &m) { return m.items[2]; }, -20, 6);

    // what the game gives the port today (sm2_menu.cpp): no goals, chapter or district; the three numbers; 7 items
    MenuState g = sample();
    g.items = {
        {L"继续游戏", L"回到游戏", false, false, false},
        {L"任务", L"当前目标与任务列表（游戏原页面）", true, false, true},
        {L"地图", L"城市地图（游戏原页面）", true},
        {L"状态与奖励", L"游戏进度统计与奖励（游戏原页面）", true},
        {L"保存 / 读取", L"保存或读取进度（游戏原页面）", true},
        {L"选项", L"画面、声音与操作；游戏自带的选项也从这里进入", true},
        {L"退出游戏", L"关闭游戏（上次存档之后的进度会丢失）", false, true, true},
    };
    g.chapter.clear();
    g.district.clear();
    g.goals.clear();
    g.hero_points = L"0";
    g.play_time = L"00:00:14";
    g.completion = L"7.72%";
    g.hover = 2;
    render(L"8_pause_ingame", 1920, 1080, g, 0, 0, [](const HitMap &m) { return m.items[2]; }, -40, 6);

    // batch 1: the game's pause pages as tabs of one page, the title
    MenuState p = progress_sample();
    p.prog_tab = 0;
    render(L"9_progress_missions", 1920, 1080, p, 1500, 980);
    p.prog_tab = 1;
    p.group = 4;
    p.group_hover = 4;
    p.line_scroll = 0;
    render(L"10_progress_stats", 1920, 1080, p, 0, 0, [](const HitMap &m) { return m.groups[4]; }, -60, 6);
    p.prog_tab = 2;
    p.slot = 0;
    p.slot_button = 0;
    p.group_hover = -1;
    p.save_note = L"保存成功";
    render(L"11_progress_saves", 1920, 1080, p, 0, 0, [](const HitMap &m) { return m.slot_save; }, 10, 6);
    p.page = Page::Confirm;
    p.under = Page::Progress;
    p.confirm_title = L"覆盖存档位 1 的存档？";
    p.confirm_body = L"存档位 1 里的「PETER · 第 3 章」会被现在的进度替换，无法恢复。";
    p.confirm_ok = L"覆盖";
    p.confirm_cancel = L"取消";
    p.confirm_danger = true;
    p.confirm_hover = 1;
    render(L"11b_progress_overwrite", 1920, 1080, p, 0, 0, [](const HitMap &m) { return m.cancel; }, 20, 6);
    p = progress_sample();
    p.prog_tab = 1;
    p.group = 3;
    p.device = Device::Gamepad;
    render(L"10b_progress_stats_pad", 1920, 1080, p, -1, -1);
    p.prog_tab = 0;
    render(L"9b_progress_missions_4x3", 1440, 1080, p, -1, -1);

    MenuState t = title_sample();
    t.hover = 0;
    render(L"12_title", 1920, 1080, t, 0, 0, [](const HitMap &m) { return m.items[0]; }, -40, 6);
    t.hover = 1;
    t.device = Device::Gamepad;
    render(L"12b_title_pad", 1920, 1080, t, -1, -1);
    t.device = Device::KeyboardMouse;
    t.hover = 0;
    render(L"12c_title_4x3", 1440, 1080, t, -1, -1);

    // batch 2: the game's shop, results and message boxes redrawn (texts as the game has them: globaltext 59-75, 99-106)
    MenuState sh;
    sh.page = Page::Shop;
    sh.shop_title = L"升级商店";
    sh.shop_points_label = L"当前英雄点数";
    sh.shop_points = 500;
    sh.shop_help = L"在上方选择物品以查看说明，满足条件即可购买。";
    struct SI { const wchar_t *cat, *name, *state, *desc; int cost, status; };
    const SI items[] = {
        {L"英雄升级", L"摆荡速度 1 级", L"未获得", L"提高你的摆荡速度", 50, 0},
        {L"英雄升级", L"摆荡速度 2 级", L"未获得", L"提高你的摆荡速度", 400, 0},
        {L"移动升级", L"冲刺速度 1 级", L"已获得", L"提高你的冲刺速度", 100, 1},
        {L"战斗升级", L"闪避", L"已获得", L"在敌人出手前闪开攻击", 150, 1},
        {L"战斗升级", L"反击翻身踢", L"未获得", L"闪避之后立刻用翻身踢反击", 300, 0},
        {L"战斗升级", L"反击蛛丝猛摔", L"未获得", L"闪避之后用蛛丝把敌人甩到地上", 800, 2},
        {L"战斗升级", L"空中蹬踢", L"未获得", L"在空中连续蹬踢敌人", 600, 2},
        {L"战斗升级", L"炮弹踢", L"未开放", L"完成更多剧情后才能购买", 1000, 3},
        {L"战斗升级", L"腾空膝击", L"未开放", L"完成更多剧情后才能购买", 1200, 3},
        {L"移动升级", L"墙面冲刺", L"未获得", L"在墙面上快速冲刺", 250, 0},
        {L"英雄升级", L"生命上限 1 级", L"未获得", L"提高生命上限", 500, 0},
        {L"战斗升级", L"蛛丝重锤", L"未开放", L"完成更多剧情后才能购买", 2000, 3},
    };
    for (const SI &i : items) sh.shop_items.push_back({i.cat, i.name, i.state, i.desc, i.cost, i.status});
    sh.shop_sel = 0;
    render(L"13_shop", 1920, 1080, sh, 0, 0, [](const HitMap &m) { return m.buy; }, 10, 6);
    sh.shop_asking = true;
    sh.shop_question = L"购买此升级？";
    sh.shop_answers = {L"是", L"否"};
    sh.shop_answer = 0;
    sh.device = Device::Gamepad;
    render(L"13b_shop_buy_pad", 1920, 1080, sh, -1, -1);
    sh.shop_asking = false;
    sh.device = Device::KeyboardMouse;
    sh.shop_sel = 5;
    render(L"13c_shop_short", 1920, 1080, sh, 0, 0, [](const HitMap &m) { return m.shop_tiles[5]; }, 30, 30);
    sh.shop_sel = 2;
    render(L"13d_shop_4x3", 1440, 1080, sh, -1, -1);

    MenuState r;
    r.page = Page::Result;
    r.result_kind = 0;
    r.result_title = L"任务完成";
    r.result_subtitle = L"在号角日报找詹姆森谈谈";
    r.result_lines = {{L"任务统计", L"", 3}, {L"通关时间", L"00:42", 0}, {L"击败敌人", L"12", 0},
                      {L"英雄点数", L"", 3},  {L"任务奖励", L"250", 0}};
    r.result_total_label = L"累计获得英雄点数";
    r.result_total_value = L"250";
    r.result_choices = {L"继续"};
    r.result_sel = 0;
    render(L"14_result", 1920, 1080, r, 0, 0, [](const HitMap &m) { return m.answers[0]; }, 10, 6);
    r.result_kind = 1;
    r.result_title = L"竞速结果";
    r.result_subtitle.clear();
    r.result_lines = {{L"最佳时间", L"0:30.0", 0}, {L"你的时间", L"0:22.0", 2}};
    r.result_total_label.clear();
    r.result_banner = L"新纪录！";
    r.device = Device::Gamepad;
    render(L"14b_race_pad", 1920, 1080, r, -1, -1);
    r.result_kind = 2;
    r.result_title = L"任务失败";
    r.result_banner.clear();
    r.result_lines.clear();
    r.result_subtitle = L"市民被困在火场里";
    r.result_choices = {L"重试任务", L"重新开始本章"};
    r.result_sel = 0;
    r.device = Device::KeyboardMouse;
    render(L"14c_failed", 1920, 1080, r, 0, 0, [](const HitMap &m) { return m.answers[0]; }, 60, 6);

    MenuState mb;
    mb.page = Page::Message;
    mb.msg_text = L"本章的所有进度都将丢失。确定吗？";
    mb.msg_answers = {L"是", L"否"};
    mb.msg_sel = 1;
    render(L"15_choice", 1920, 1080, mb, 0, 0, [](const HitMap &m) { return m.answers[1]; }, 10, 6);
    mb.msg_text = L"无法读取《蜘蛛侠2》存档。按 A 继续。";
    mb.msg_answers = {L"确定"};
    mb.msg_sel = 0;
    mb.device = Device::Gamepad;
    render(L"15b_prompt_pad", 1920, 1080, mb, -1, -1);
    mb.msg_text = L"正在检查存档空间，请稍候……";
    mb.msg_answers.clear();
    mb.busy_phase = 0.3f;
    render(L"15c_busy", 1920, 1080, mb, -1, -1);

    // the name-entry box alone (transparent), at the scale of a 1017-line window: composite it over a capture of the
    // game's page at (282 + kNameX0 * k, kNameY0 * k) (work/nameentry/compose.py)
    auto name = [&](const wchar_t *file, NameState n) {
        n.k = 1017 / 480.0f;
        c.init((int)std::ceil((kNameX1 - kNameX0) * n.k), (int)std::ceil((kNameY1 - kNameY0) * n.k));
        NameHit hit;
        draw_name(c, n, hit);
        std::wstring p = out + L"\\" + file + L".png";
        bool ok = c.save_png(p);
        wprintf(L"%s %s caret=%d %.1f,%.1f\n", ok ? L"ok  " : L"FAIL", p.c_str(), hit.caret, hit.caret_x, hit.caret_y);
    };
    NameState n;
    n.text = L"玩家 1";
    n.selected = true;
    n.length = 8;
    name(L"name_1_default", n);
    n.text = L"PETER";
    n.selected = false;
    n.length = 5;
    n.hover = 0;
    name(L"name_2_typed", n);
    n.text.clear();
    n.length = 0;
    n.hover = 1;
    name(L"name_3_empty", n);
    n.text = L"SPIDEY";
    n.length = 6;
    n.hover = -1;
    n.notice = 1;
    name(L"name_4_invalid", n);
    n.text = L"PETERPARKR";
    n.length = 10;
    n.notice = 2;
    name(L"name_5_full", n);
    n.text = L"PLAYER 1";
    n.selected = true;
    n.length = 8;
    n.notice = 0;
    n.english = true;
    n.bar_l = 110;
    n.bar_r = 530;
    name(L"name_6_english", n);

    // batch 3: PC subtitle styles, tutorial card (KBM & gamepad), loading screen (ZH & EN)
    auto save_c = [&](const wchar_t *file) {
        std::wstring p = out + L"\\" + file + L".png";
        bool ok = c.save_png(p);
        wprintf(L"%s %s\n", ok ? L"ok  " : L"FAIL", p.c_str());
    };
    {
        c.init(1920, 1080);
        c.set_image(bg.data(), bw, bh, bw * 4);
        SubtitleState ss;
        ss.lines = {L"咱们先从基础说起，要是连墙都吸不住，", L"那还算什么爬墙好手？方法很简单：走着瞧。"};
        ss.full_frame = true;
        ss.bg = 1; ss.size = 1; ss.pos = 1;
        draw_subtitles(c, ss); save_c(L"16_sub_translucent");
        ss.bg = 2; ss.size = 2; ss.pos = 2;
        draw_subtitles(c, ss); save_c(L"16b_sub_dark_large");
        ss.bg = 0; ss.size = 0; ss.pos = 0;
        draw_subtitles(c, ss); save_c(L"16c_sub_outline");

        TutorialCardState tc;
        tc.full_frame = true;
        tc.tokens = {
            {TutorialToken::Text, L"朝墙移动时按住"},
            {TutorialToken::Key, L"Ctrl"},
            {TutorialToken::Text, L"即可吸附在墙上；摆荡时按"},
            {TutorialToken::Mouse, L"", 1},
            {TutorialToken::Text, L"朝准星方向发射蛛丝。"},
        };
        draw_tutorial_card(c, tc); save_c(L"17_tutorial_kbm");

        tc.tokens = {
            {TutorialToken::Text, L"朝墙移动时按住"},
            {TutorialToken::PadShoulder, L"RT"},
            {TutorialToken::Text, L"即可吸附在墙上；按"},
            {TutorialToken::PadFace, L"A"},
            {TutorialToken::Text, L"蓄力跳跃，按"},
            {TutorialToken::PadFace, L"B"},
            {TutorialToken::Text, L"闪避攻击。"},
        };
        draw_tutorial_card(c, tc); save_c(L"17b_tutorial_pad");

        LoadingUiState ls;
        ls.caption = L"加载中……";
        ls.subtitle = L"曼哈顿 · 下西区";
        ls.phase = 0.25f;
        draw_loading_screen(c, ls); save_c(L"18_loading_zh");

        ls.english = true;
        ls.caption = L"LOADING...";
        ls.subtitle = L"MANHATTAN · LOWER WEST SIDE";
        ls.progress = 0.62f;
        ls.phase = 0.6f;
        draw_loading_screen(c, ls); save_c(L"18b_loading_en");
    }
    }
    CoUninitialize();
    return 0;
}
