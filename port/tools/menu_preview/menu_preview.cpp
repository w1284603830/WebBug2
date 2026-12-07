// Offline preview of the port's menus: renders sample states over a captured game frame to PNG, with the same code
// the loader uses in game (loader/src/menu). Build: build.bat.
// Run: menu_preview.exe [--en] <background.png> <out dir> [title background.png]
// --en renders the English set (what a player with game_language = en sees). The pause items and the option rows are
// sm2_menu.cpp's own (build, build_title, build_tabs); goals, stats, shop items and results are made-up samples (in
// game they come from the game's text on the player's disc).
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

static bool g_en = false;
static const wchar_t *Z(const wchar_t *zh, const wchar_t *en) { return g_en ? en : zh; }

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
static OptionRow status(const wchar_t *l, const wchar_t *t, int light, const wchar_t *d)
{
    OptionRow r; r.kind = OptionRow::Status; r.label = l; r.value_text = t; r.light = light; r.desc = d; return r;
}

// the options as sm2_menu.cpp build_tabs makes them in game (with the game's own options), default values
static std::vector<OptionTab> sample_tabs()
{
    OptionTab game{Z(L"游戏", L"Game")};
    game.rows = {
        section(Z(L"语言", L"Language")),
        choice(Z(L"游戏语言", L"Game language"), {L"English", L"简体中文"}, g_en ? 0 : 1, 1,
               Z(L"游戏的文字与字幕语言。配音始终是英文。", L"The language of the game's text and subtitles. The voices are always English."),
               {Z(L"Xbox 原版的英文。", L"The original English."), Z(L"简体中文版（需要 lang\\zh-Hans）。", L"Simplified Chinese (needs lang\\zh-Hans).")}),
        section(Z(L"字幕", L"Subtitles")),
        choice(Z(L"字幕底框", L"Subtitle backdrop"), {Z(L"无", L"Off"), Z(L"半透明", L"Translucent"), Z(L"深色", L"Dark")}, 1, 1,
               Z(L"简体中文字幕的背景样式。", L"Backdrop style behind Chinese subtitles."),
               {Z(L"透明无底框，仅保留深色描边与阴影。", L"No box; dark outline and drop shadow only."),
                Z(L"柔和的半透明深蓝底条（建议）。", L"Soft translucent navy backdrop (recommended)."),
                Z(L"高对比影院深色底框。", L"High-contrast dark cinema box.")}),
        choice(Z(L"字幕大小", L"Subtitle size"), {Z(L"小", L"Small"), Z(L"标准", L"Standard"), Z(L"大", L"Large")}, 1, 1,
               Z(L"调整简体中文字幕的字号。", L"Font size of Chinese subtitles.")),
        choice(Z(L"字幕位置", L"Subtitle position"), {Z(L"偏低", L"Low"), Z(L"标准", L"Standard"), Z(L"偏高", L"High")}, 1, 1,
               Z(L"字幕距画面底部的高度。出现教学卡时会自动上移避让。", L"Vertical height of subtitles; automatically lifts above the tutorial box.")),
        section(Z(L"读取", L"Loading")),
        toggle(Z(L"快速读取", L"Fast loading"), true, true,
               Z(L"一块数据到了就读下一块，不再每块固定等 30 毫秒。关＝原版。",
                 L"Read the next chunk as soon as one arrives instead of waiting 30 ms each time. Off = the original.")),
        toggle(Z(L"显示分数", L"Show score"), true, true, L""),
    };

    OptionTab video{Z(L"画面", L"Display")};
    video.rows = {
        choice(Z(L"显示模式", L"Display mode"), {Z(L"窗口", L"Window"), Z(L"全屏", L"Fullscreen")}, 1, 0,
               Z(L"游戏中按 Alt+Enter 也能切换。", L"Alt+Enter also switches it in the game."),
               {Z(L"可以拖动和缩放的窗口。", L"A window you can move and resize."), Z(L"无边框全屏，铺满显示器。", L"Borderless, filling the display.")}),
        choice(Z(L"内部渲染分辨率", L"Render resolution"),
               {Z(L"跟随输出", L"Follow the output"), L"1×", L"1.5×", L"2×", L"2.25×", L"3×", L"4×"}, 5, 5,
               Z(L"游戏画面的渲染分辨率（Xbox 原版 640×480）。越高越清晰，也越吃显卡。跟随输出＝和窗口或显示器一样大。",
                 L"The size the game's picture is rendered at (the Xbox: 640x480). Higher is sharper and needs more of the graphics card. "
                 L"Follow the output = the size of the window or display.")),
        choice(Z(L"帧率", L"Frame rate"), {Z(L"30 帧", L"30 fps"), Z(L"60 帧", L"60 fps")}, 1, 0,
               Z(L"零售版锁 30 帧。60 帧是引擎自带的模式，不插帧。", L"The retail game runs at 30 fps. 60 is the engine's own mode, not interpolation."),
               {Z(L"和 Xbox 原版相同。", L"As on the Xbox."), Z(L"引擎自带的 59.94 Hz 模式，动作更顺。", L"The engine's own 59.94 Hz mode: smoother motion.")}),
        choice(Z(L"画面比例", L"Aspect ratio"), {L"4:3", L"16:9"}, 1, 1,
               Z(L"16:9 用游戏自带的宽屏模式：视野更宽，菜单与 HUD 保持原来的形状。",
                 L"16:9 uses the game's own widescreen mode: a wider view, menus and HUD keep their shape.")),
        choice(Z(L"抗锯齿", L"Anti-aliasing"), {Z(L"关", L"Off"), L"FXAA", L"SMAA"}, 2, 2,
               Z(L"在最终画面上做后处理抗锯齿。", L"Post-process anti-aliasing on the final picture."),
               {Z(L"不抗锯齿。", L"No anti-aliasing."),
                Z(L"柔化所有高对比边缘，画面稍软。", L"Softens every high-contrast edge; the picture is a little softer."),
                Z(L"按边缘形状混合，边缘更平、文字与贴图保持清晰。", L"Blends along the shape of each edge: smoother edges, text and textures stay sharp.")}),
        toggle(Z(L"运动模糊", L"Motion blur"), true, true,
               Z(L"游戏自带的全屏运动模糊（高速移动和部分剧情时出现）。开＝原版。",
                 L"The game's own full-screen motion blur (at high speed and in some story scenes). On = the original.")),
        choice(Z(L"各向异性过滤", L"Anisotropic filtering"), {Z(L"关", L"Off"), L"2×", L"4×", L"8×", L"16×"}, 3, 3,
               Z(L"斜看的地面与墙面贴图更清晰、移动时较少闪烁。关＝与 Xbox 相同。",
                 L"Ground and walls seen at a slant look sharper and shimmer less. Off = as on the Xbox.")),
        slider(Z(L"亮度", L"Brightness"), 1.0f, 0.5f, 2.0f, 1.0f, L"1.00", Z(L"画面输出的伽马值。1.00＝原版。", L"The output gamma. 1.00 = the original.")),
        section(Z(L"HUD（仅 16:9）", L"HUD (16:9 only)")),
        slider(Z(L"HUD 位置", L"HUD position"), 1.0f, 0, 1, 1.0f, L"100%",
               Z(L"16:9 时血量、小地图等 HUD 离画面边缘多近。0%＝原版位置（中间 4:3 范围），100%＝贴齐画面边缘。4:3 时不起作用。",
                 L"How close the HUD (health, minimap...) sits to the screen edges in 16:9. 0% = its original place (the 4:3 area "
                 L"in the middle), 100% = at the edges. No effect in 4:3.")),
        slider(Z(L"HUD 大小", L"HUD size"), 1.0f, 0.7f, 1.3f, 1.0f, L"100%",
               Z(L"16:9 时血量、小地图等 HUD 的大小。100%＝原版大小。4:3 时不起作用。",
                 L"The size of the HUD (health, minimap...) in 16:9. 100% = the original size. No effect in 4:3.")),
        toggle(Z(L"显示 HUD", L"Show HUD"), true, true,
               Z(L"关：16:9 时隐藏血量、小地图、计数与目标标记；锁定框、教学、提示与字幕照常显示。4:3 时不起作用。",
                 L"Off: in 16:9, hides health, the minimap, counters and objective markers; lock-on, tutorials, prompts and "
                 L"subtitles still show. No effect in 4:3.")),
    };

    OptionTab audio{Z(L"声音", L"Sound")};
    audio.rows = {
        slider(Z(L"主音量", L"Master volume"), 1.0f, 0, 1, 1, L"100%", Z(L"游戏的整体音量。", L"The game's overall volume.")),
        toggle(Z(L"混响", L"Reverb"), true, true, Z(L"按游戏的设定重现 Xbox 的房间混响效果。", L"The Xbox's room reverb, as the game sets it.")),
        slider(Z(L"混响强度", L"Reverb level"), 1.0f, 0, 2, 1, L"100%", Z(L"混响的音量。100%＝原版。", L"100% = the original.")),
        choice(Z(L"扬声器", L"Speakers"), {Z(L"立体声", L"Stereo"), L"5.1"}, 0, 0,
               Z(L"耳机、音箱、电视选立体声。", L"Headphones, speakers and TVs: stereo."),
               {Z(L"耳机、音箱、电视都能听到全部声音（建议）。", L"Every sound on any device (recommended)."),
                Z(L"只有真的接了 5.1 环绕音箱时才选。", L"Only with real 5.1 surround speakers.")}),
        slider(Z(L"游戏音效", L"Game sounds"), 8, 0, 10, 10, L"80%", L""),
        slider(Z(L"音乐", L"Music"), 7, 0, 10, 10, L"70%", L""),
        status(Z(L"原版音讯模式", L"Game audio mode"), Z(L"立体声", L"Stereo"), 0, L""),
    };

    OptionTab controls{Z(L"操作", L"Controls")};
    controls.rows = {
        action(Z(L"键盘与鼠标按键", L"Keyboard & mouse bindings"), Z(L"修改", L"Edit"),
               Z(L"设置每个动作的主键和备用键。", L"Choose a primary and secondary input for each action.")),
        action(Z(L"手柄按键", L"Controller bindings"), Z(L"修改", L"Edit"),
               Z(L"将动作分配给手柄上的实体按键。", L"Assign actions to your controller buttons.")),
        action(Z(L"操作示意", L"Control guide"), Z(L"查看", L"View"), L""),
        choice(Z(L"摆荡模式", L"Swing mode"), {Z(L"标准", L"Standard"), Z(L"简易", L"Easy")}, 0, 0, L"",
               {Z(L"手动起跳，可接双蛛丝和蓄力弹射。", L"Jump manually, attach two webs and charge slingshots."),
                Z(L"按摆荡键起荡，放开时自动起跳。", L"Hold swing to attach. Release to jump automatically.")}),
        choice(Z(L"原版手柄配置", L"Game controller layout"), {L"A", L"B", L"C", L"D"}, 0, 0, L""),
        toggle(Z(L"手柄振动", L"Controller vibration"), true, true, L""),
        toggle(Z(L"手柄镜头上下反转", L"Invert controller look vertically"), false, false, L""),
        toggle(Z(L"手柄镜头左右反转", L"Invert controller look horizontally"), false, false, L""),
        section(Z(L"鼠标", L"Mouse")),
        toggle(Z(L"鼠标镜头", L"Mouse camera"), true, false,
               Z(L"游戏窗口在前台时由鼠标转动镜头（隐藏光标）。按住 Alt 可暂时放开鼠标。",
                 L"The mouse turns the camera while the game is in front (the pointer is hidden). Hold Alt to let the mouse go.")),
        slider(Z(L"鼠标灵敏度", L"Mouse sensitivity"), 1.0f, 0.1f, 6.0f, 1.0f, L"1.00×",
               Z(L"1 倍时每 1000 个鼠标计数转约 46°。", L"At 1x, 1000 mouse counts turn about 46 degrees.")),
        toggle(Z(L"鼠标上下反转", L"Invert mouse"), false, false, Z(L"打开后，鼠标往上移时镜头向下。", L"Moving the mouse up looks down.")),
        choice(Z(L"镜头自动回正", L"Camera recentring"),
               {Z(L"关", L"Off"), Z(L"奔跑久了慢慢回正", L"Slowly, after running"), Z(L"原版", L"Original")}, 1, 1,
               Z(L"用鼠标转过镜头之后，游戏要不要把镜头拉回主角身后。右摇杆始终是原版行为。",
                 L"Whether the game swings the camera back behind Spider-Man after the mouse turned it. The right stick always works as on the Xbox."),
               {Z(L"镜头一直停在你转到的方向。", L"The camera stays where you turned it."),
                Z(L"一段时间没动鼠标、又一直在跑或摆荡时，镜头才慢慢转回身后。",
                  L"Only after the mouse rested a while and Spider-Man keeps running or swinging does the camera turn back slowly."),
                Z(L"和 Xbox 原版一样，一松手就自动回正。", L"As on the Xbox: it recentres as soon as you let go.")}),
        toggle(Z(L"准星", L"Crosshair"), true, true,
               Z(L"鼠标转动镜头时，画面中央显示准星；对准能射蛛丝的目标时变红。",
                 L"While the mouse turns the camera, a crosshair in the middle of the picture; it turns red on something the web can hit.")),
        choice(Z(L"蛛丝瞄准", L"Web aim"), {Z(L"准星", L"Crosshair"), Z(L"原版", L"Original")}, 0, 0,
               Z(L"鼠标转动镜头时，射蛛丝键（默认右键或 F）射出的蛛丝射向哪里。手柄与右摇杆始终是原版行为。",
                 L"While the mouse turns the camera, where the web key (right button or F by default) shoots. The controller and the right stick always work as on the Xbox."),
               {Z(L"射向准星对准的目标；没有目标就朝准星方向空射。", L"At what the crosshair points at; with nothing there, straight along it."),
                Z(L"和 Xbox 原版一样，由游戏自动挑选目标。", L"As on the Xbox: the game picks the target.")}),
        toggle(Z(L"游戏原页面用鼠标", L"Mouse on the game's pages"), true, true,
               Z(L"任务、存档、游戏选项等游戏原来的页面，以及开始画面，也能用鼠标点选。",
                 L"The game's own pages (missions, save, the game's options) and the start screens work with the mouse too.")),
        section(Z(L"镜头", L"Camera")),
        choice(Z(L"镜头构图", L"Camera framing"), {Z(L"原版", L"Original"), Z(L"抬高", L"Raised"), Z(L"越肩", L"Over the shoulder")}, 1, 1,
               Z(L"跑动、摆荡、爬墙时镜头怎么取景。剧情和战斗锁定始终用原版镜头。",
                 L"How the camera frames Spider-Man while running, swinging and crawling. Cutscenes and lock-on keep the original camera."),
               {Z(L"和 Xbox 原版一样，镜头看主角腰部，准星落在主角身上。", L"As on the Xbox: the camera looks at the waist and the crosshair sits on Spider-Man."),
                Z(L"镜头看向主角头顶上方，主角在画面下方，准星指向前方。", L"The camera looks above Spider-Man's head; he is low in the picture and the crosshair points ahead."),
                Z(L"在抬高的基础上往右偏，主角在画面左边，准星最不会被挡住。", L"Raised, then moved to the right: Spider-Man on the left, the crosshair clear of him.")}),
        slider(Z(L"镜头距离", L"Camera distance"), 1.0f, 0.8f, 1.5f, 1.0f, L"100%",
               Z(L"100% 为当前构图的预设距离。贴墙时会自动拉近。", L"100% uses the preset distance. The camera moves in near walls.")),
        slider(Z(L"视野", L"Field of view"), 90, 75, 110, 90, L"90°", Z(L"按 4:3 等效水平角度调整。", L"Horizontal degrees at 4:3.")),
        section(Z(L"按键与手柄", L"Keys and controllers")),
        choice(Z(L"按键提示", L"Button prompts"), {Z(L"自动", L"Auto"), Z(L"键盘鼠标", L"Keyboard and mouse"), L"PlayStation", L"Xbox", Z(L"原版", L"Original")},
               0, 0, Z(L"游戏提示里的按键图示显示成哪种设备的按键。", L"Which device the buttons in the game's prompts show."),
               {Z(L"跟着你最后用的设备切换：键盘鼠标显示你绑定的键，PS 与 Xbox 手柄显示各自的按钮。",
                  L"Follows the device you used last: your bound keys, or the PlayStation or Xbox buttons."),
                Z(L"显示当前的键盘和鼠标绑定。", L"Show your current keyboard and mouse bindings."),
                Z(L"一直显示 PS 手柄的按钮。", L"Always PlayStation buttons."),
                Z(L"一直显示现代 Xbox 手柄的按钮。", L"Always modern Xbox buttons."),
                Z(L"保留游戏原来的初代 Xbox 按钮图示。", L"The game's own original Xbox buttons.")}),
        status(Z(L"手柄", L"Controller"), Z(L"Xbox 手柄 · 已连接", L"Xbox controller connected"), 1,
               Z(L"Xbox、PlayStation、Switch Pro 等手柄（USB 或蓝牙），插上就能用。",
                 L"Xbox, PlayStation, Switch Pro and other controllers (USB or Bluetooth) work as soon as they are plugged in.")),
    };
    return {game, video, audio, controls};
}
enum { kTabGame, kTabVideo, kTabAudio, kTabControls };
const int kRowAA = 4, kRowRecenter = 12; // in the display and controls tabs

static MenuState sample()
{
    MenuState s;
    s.english = g_en;
    // sm2_menu.cpp build: the seven pause items
    s.items = {
        {Z(L"继续游戏", L"Resume"), Z(L"回到游戏", L"Back to the game"), false, false, false},
        {Z(L"任务", L"Missions"), Z(L"本章的待办清单", L"This chapter's to-do list"), true, false, true},
        {Z(L"地图", L"Map"), Z(L"城市地图（游戏原页面）", L"The city map (the game's page)"), true},
        {Z(L"状态与奖励", L"Stats"), Z(L"当前状态、升级、奖励与游戏统计", L"Status, upgrades, awards and game stats"), true},
        {Z(L"保存 / 读取", L"Save / Load"), Z(L"保存或读取进度", L"Save or load your progress"), true},
        {Z(L"选项", L"Options"), Z(L"画面、声音与操作；游戏自带的选项也从这里进入", L"Display, sound and controls; the game's own options too"), true},
        {Z(L"退出游戏", L"Quit game"), Z(L"关闭游戏（上次存档之后的进度会丢失）", L"Close the game (progress since the last save is lost)"), false, true, true},
    };
    // made-up progress (in game: the game's own text)
    s.chapter = Z(L"第 3 章", L"Chapter 3");
    s.district = Z(L"下西区", L"Lower West Side");
    s.version = Z(L"简体中文版 · PC 移植 0.4", L"PC port 0.4");
    s.goals = {{Z(L"去报社找主编谈谈", L"Talk to the editor at the newspaper"), 0, 1},
               {Z(L"在商店购买 2 级摆荡升级", L"Buy the level 2 swing upgrade in the shop"), 0, 1},
               {Z(L"再获得 3000 英雄点数", L"Earn 3000 more hero points"), 1250, 3000}};
    s.hero_points = L"1,250";
    s.play_time = L"02:41:07";
    s.completion = L"7.71%";
    s.tabs = sample_tabs();
    return s;
}

// the game's pause pages redrawn as one page; every label and value here is a made-up sample
static MenuState progress_sample()
{
    MenuState s = sample();
    s.page = Page::Progress;
    s.prog_tabs = {Z(L"任务", L"Missions"), Z(L"状态与奖励", L"Stats"), Z(L"保存 / 读取", L"Save / Load")};
    s.todo_title = Z(L"待办清单", L"To-do list");
    s.todo_note = Z(L"完成本章所需的任务列表", L"What this chapter asks of you");
    s.goals = {{Z(L"学习基础操作", L"Learn the basics"), 1, 1},
               {Z(L"去报社找主编谈谈", L"Talk to the editor at the newspaper"), 0, 1},
               {Z(L"在商店购买 2 级摆荡升级", L"Buy the level 2 swing upgrade in the shop"), 0, 1},
               {Z(L"再获得 3000 英雄点数", L"Earn 3000 more hero points"), 1250, 3000}};
    const wchar_t *got = Z(L"已获得", L"Yes"), *not_yet = Z(L"未获得", L"Not yet");
    StatGroup now{Z(L"当前状态", L"Right now")};
    now.lines = {{Z(L"英雄点数", L"Hero points"), L"1,250"}, {Z(L"游戏时间", L"Time played"), L"02:41:07"},
                 {Z(L"游戏完成度", L"Completion"), L"7.71%"}, {Z(L"已完成的挑战", L"Challenges done"), L"3"},
                 {Z(L"最大缠绕数", L"Most webbed at once"), L"2"}, {Z(L"摆荡速度等级", L"Swing speed level"), L"1"}};
    StatGroup fight{Z(L"战斗升级", L"Fighting")};
    fight.lines = {{Z(L"力量升级", L"Strength"), got, 1}, {Z(L"2 级力量升级", L"Strength, level 2"), not_yet, 2},
                   {Z(L"蜘蛛反射升级", L"Reflexes"), got, 1}};
    StatGroup move{Z(L"移动升级", L"Moving")};
    move.lines = {{Z(L"墙面冲刺时长升级 1", L"Longer wall run 1"), got, 1}, {Z(L"墙面冲刺时长升级 2", L"Longer wall run 2"), not_yet, 2},
                  {Z(L"墙面冲刺时长升级 3", L"Longer wall run 3"), not_yet, 2}};
    StatGroup bonus{Z(L"奖励", L"Awards")};
    bonus.lines = {{Z(L"见习英雄", L"New in town"), got, 1}, {Z(L"英雄", L"Local hero"), not_yet, 2},
                   {Z(L"孩子们的朋友", L"Balloon rescuer"), not_yet, 2}, {Z(L"小偷克星", L"Purse returner"), not_yet, 2},
                   {Z(L"击败惊悚", L"Boss down"), not_yet, 2}, {Z(L"摄影狂人", L"Photo walk"), not_yet, 2},
                   {Z(L"求知者", L"Curious"), got, 1}, {Z(L"速度狂人", L"In a hurry"), not_yet, 2}};
    StatGroup stats{Z(L"游戏统计", L"Numbers")};
    stats.lines = {{Z(L"击败的敌人", L"Enemies beaten"), L"87"}, {Z(L"跳跃次数", L"Jumps"), L"1,204"},
                   {Z(L"夺下的武器", L"Weapons taken"), L"12"}, {Z(L"被击中次数", L"Times hit"), L"64"},
                   {Z(L"最长蛛丝甩绕", L"Longest web spin"), L"3"}, {Z(L"重摔落地次数", L"Hard landings"), L"9"},
                   {Z(L"攀爬距离", L"Distance climbed"), L"812 M"}, {Z(L"移动距离", L"Distance moved"), L"21,640 M"},
                   {Z(L"走过的步数", L"Steps"), L"5,310"}, {Z(L"摆荡次数", L"Swings"), L"942"},
                   {Z(L"墙面冲刺距离", L"Wall run distance"), L"1,306 M"}, {Z(L"最长墙面冲刺", L"Longest wall run"), L"86 M"},
                   {Z(L"最长连击", L"Longest combo"), L"14"}, {Z(L"最快速度", L"Top speed"), L"96 KPH"},
                   {Z(L"最大落差", L"Longest drop"), L"212 M"}, {Z(L"闪避攻击总数", L"Attacks dodged"), L"31"},
                   {Z(L"闪避子弹总数", L"Bullets dodged"), L"7"}, {Z(L"送出的披萨", L"Pizzas delivered"), L"2"},
                   {Z(L"救下的路人", L"People saved"), L"23"}};
    s.groups = {now, fight, move, bonus, stats};
    s.slots = {{L"PETER", Z(L"剧情进度：第 3 章 · 游戏完成度 7.71%", L"Story: chapter 3 · 7.71% complete"), L"04 12 2026 - 21:14:52"},
               {Z(L"玩家 1", L"PLAYER 1"), Z(L"剧情进度：第 1 章 · 游戏完成度 0.40%", L"Story: chapter 1 · 0.40% complete"), L"02 12 2026 - 19:03:10"},
               {L"", L"", L""}};
    return s;
}

static MenuState title_sample()
{
    MenuState s;
    s.page = Page::Title;
    s.english = g_en;
    // sm2_menu.cpp build_title: the game's START loads the save, or starts a new game
    s.items = {
        {Z(L"开始游戏", L"Start"), Z(L"读取存档，回到城市", L"Load your save and go back to the city"), false, false, false},
        {Z(L"选项", L"Options"), Z(L"画面、声音与操作", L"Display, sound and controls"), true},
        {Z(L"退出游戏", L"Quit game"), Z(L"关闭游戏", L"Close the game"), false, true, true},
    };
    s.version = Z(L"简体中文版 · PC 移植 0.4", L"PC port 0.4");
    if (!g_en) s.credit = L"简体中文版由月海汉化组发布　禁止盗卖";
    s.title_backdrop = true;
    return s;
}

int wmain(int argc, wchar_t **argv)
{
    std::vector<std::wstring> args;
    for (int i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--en")) g_en = true;
        else args.push_back(argv[i]);
    }
    if (args.size() < 2) { fwprintf(stderr, L"usage: menu_preview [--en] <background.png> <out dir> [title background.png]\n"); return 2; }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::vector<uint8_t> bg, tbg;
    int bw = 0, bh = 0, tw = 0, th = 0;
    if (!load_png(args[0], bg, bw, bh)) { fwprintf(stderr, L"cannot read %s\n", args[0].c_str()); return 1; }
    if (args.size() > 2 && !load_png(args[2], tbg, tw, th)) { fwprintf(stderr, L"cannot read %s\n", args[2].c_str()); return 1; }
    std::wstring out = args[1];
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
    const int quit = (int)s.items.size() - 1;
    s.hover = 0;
    render(L"1_pause", 1920, 1080, s, 0, 0, [](const HitMap &m) { return m.items[0]; }, -40, 6);
    s.hover = quit;
    render(L"2_pause_quit", 1920, 1080, s, 0, 0, [quit](const HitMap &m) { return m.items[quit]; }, -60, 8);
    s.hover = 5;
    s.device = Device::Gamepad;
    render(L"3_pause_pad", 1920, 1080, s, -1, -1);
    s.device = Device::KeyboardMouse;

    s.page = Page::Options;
    s.tab = kTabControls;
    s.row = kRowRecenter;
    render(L"4_options_mouse", 1920, 1080, s, 0, 0, [](const HitMap &m) { return m.right[kRowRecenter]; }, 2, 4);
    s.tab = kTabVideo;
    s.row = kRowAA;
    render(L"5_options_video", 1920, 1080, s, 0, 0, [](const HitMap &m) { return m.right[kRowAA]; }, 2, 4);
    // the long controls tab: from the top (pointer away), then the last row chosen with the keyboard
    s.tab = kTabControls;
    s.row = -1;
    s.scroll = 0;
    render(L"5b_options_long_top", 1920, 1080, s, 1500, 980);
    s.row = (int)s.tabs[kTabControls].rows.size() - 1;
    render(L"5c_options_long_end", 1920, 1080, s, 1500, 980);
    s.row = 2;
    s.scroll = 0;

    // sm2_menu.cpp: quitting from the pause menu asks first
    s.page = Page::Confirm;
    s.under = Page::Pause;
    s.hover = quit;
    s.confirm_title = Z(L"退出游戏？", L"Quit the game?");
    s.confirm_body = Z(L"上次存档之后的进度会丢失。", L"Progress since the last save will be lost.");
    s.confirm_ok = Z(L"退出游戏", L"Quit");
    s.confirm_cancel = Z(L"取消", L"Cancel");
    s.confirm_danger = true;
    s.confirm_hover = 1;
    render(L"6_confirm", 1920, 1080, s, 0, 0, [](const HitMap &m) { return m.cancel; }, 30, 6);
    s.confirm_danger = false;

    s.page = Page::Pause;
    s.hover = 2;
    render(L"7_pause_4x3", 1440, 1080, s, 0, 0, [](const HitMap &m) { return m.items[2]; }, -20, 6);

    // before the game shows its own goals (a new save): no goals, chapter or district
    MenuState g = sample();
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
    p.save_note = Z(L"已保存", L"Saved");
    render(L"11_progress_saves", 1920, 1080, p, 0, 0, [](const HitMap &m) { return m.slot_save; }, 10, 6);
    p.page = Page::Confirm;
    p.under = Page::Progress;
    p.confirm_title = Z(L"覆盖存档位 1 的存档？", L"Overwrite the save in slot 1?");
    p.confirm_body = Z(L"存档位 1 里的「PETER · 第 3 章」会被现在的进度替换，无法恢复。",
                       L"“PETER · chapter 3” in slot 1 will be replaced by your current progress. This can't be undone.");
    p.confirm_ok = Z(L"覆盖", L"Overwrite");
    p.confirm_cancel = Z(L"取消", L"Cancel");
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

    // batch 2: the game's shop, results and message boxes redrawn (sample texts; in game they are the game's own)
    MenuState sh;
    sh.english = g_en;
    sh.page = Page::Shop;
    sh.shop_title = Z(L"升级商店", L"Upgrade shop");
    sh.shop_points_label = Z(L"当前英雄点数", L"Hero points");
    sh.shop_points = 500;
    sh.shop_help = Z(L"在上方选择物品以查看说明，满足条件即可购买。", L"Pick an item above to read about it; buy it once you meet the conditions.");
    struct SI { const wchar_t *cat, *name, *state, *desc; int cost, status; };
    const wchar_t *hero = Z(L"英雄升级", L"Hero"), *moving = Z(L"移动升级", L"Moving"), *fighting = Z(L"战斗升级", L"Fighting");
    const wchar_t *no = Z(L"未获得", L"Not bought"), *yes = Z(L"已获得", L"Bought"), *closed = Z(L"未开放", L"Locked");
    const wchar_t *later = Z(L"完成更多剧情后才能购买", L"Opens later in the story");
    const SI items[] = {
        {hero, Z(L"摆荡速度 1 级", L"Swing speed 1"), no, Z(L"提高你的摆荡速度", L"Swing faster"), 50, 0},
        {hero, Z(L"摆荡速度 2 级", L"Swing speed 2"), no, Z(L"提高你的摆荡速度", L"Swing faster"), 400, 0},
        {moving, Z(L"冲刺速度 1 级", L"Sprint speed 1"), yes, Z(L"提高你的冲刺速度", L"Sprint faster"), 100, 1},
        {fighting, Z(L"闪避", L"Dodge"), yes, Z(L"在敌人出手前闪开攻击", L"Get out of the way before a hit lands"), 150, 1},
        {fighting, Z(L"反击翻身踢", L"Flip kick counter"), no, Z(L"闪避之后立刻用翻身踢反击", L"Answer a dodge with a flip kick"), 300, 0},
        {fighting, Z(L"反击蛛丝猛摔", L"Web slam counter"), no, Z(L"闪避之后用蛛丝把敌人甩到地上", L"Answer a dodge by slamming the enemy down with a web"), 800, 2},
        {fighting, Z(L"空中蹬踢", L"Air kicks"), no, Z(L"在空中连续蹬踢敌人", L"Kick again and again in the air"), 600, 2},
        {fighting, Z(L"炮弹踢", L"Cannon kick"), closed, later, 1000, 3},
        {fighting, Z(L"腾空膝击", L"Jumping knee"), closed, later, 1200, 3},
        {moving, Z(L"墙面冲刺", L"Wall run"), no, Z(L"在墙面上快速冲刺", L"Run fast along walls"), 250, 0},
        {hero, Z(L"生命上限 1 级", L"More health 1"), no, Z(L"提高生命上限", L"Raise your health limit"), 500, 0},
        {fighting, Z(L"蛛丝重锤", L"Web hammer"), closed, later, 2000, 3},
    };
    for (const SI &i : items) sh.shop_items.push_back({i.cat, i.name, i.state, i.desc, i.cost, i.status});
    sh.shop_sel = 0;
    render(L"13_shop", 1920, 1080, sh, 0, 0, [](const HitMap &m) { return m.buy; }, 10, 6);
    sh.shop_asking = true;
    sh.shop_question = Z(L"购买此升级？", L"Buy this upgrade?");
    sh.shop_answers = {Z(L"是", L"Yes"), Z(L"否", L"No")};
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
    r.english = g_en;
    r.page = Page::Result;
    r.result_kind = 0;
    r.result_title = Z(L"任务完成", L"Mission complete");
    r.result_subtitle = Z(L"去报社找主编谈谈", L"Talk to the editor at the newspaper");
    r.result_lines = {{Z(L"任务统计", L"This mission"), L"", 3}, {Z(L"通关时间", L"Time"), L"00:42", 0},
                      {Z(L"击败敌人", L"Enemies beaten"), L"12", 0}, {Z(L"英雄点数", L"Hero points"), L"", 3},
                      {Z(L"任务奖励", L"Reward"), L"250", 0}};
    r.result_total_label = Z(L"累计获得英雄点数", L"Hero points earned");
    r.result_total_value = L"250";
    r.result_choices = {Z(L"继续", L"Continue")};
    r.result_sel = 0;
    render(L"14_result", 1920, 1080, r, 0, 0, [](const HitMap &m) { return m.answers[0]; }, 10, 6);
    r.result_kind = 1;
    r.result_title = Z(L"竞速结果", L"Race result");
    r.result_subtitle.clear();
    r.result_lines = {{Z(L"最佳时间", L"Best time"), L"0:30.0", 0}, {Z(L"你的时间", L"Your time"), L"0:22.0", 2}};
    r.result_total_label.clear();
    r.result_banner = Z(L"新纪录！", L"New record!");
    r.device = Device::Gamepad;
    render(L"14b_race_pad", 1920, 1080, r, -1, -1);
    r.result_kind = 2;
    r.result_title = Z(L"任务失败", L"Mission failed");
    r.result_banner.clear();
    r.result_lines.clear();
    r.result_subtitle = Z(L"市民被困在火场里", L"The people in the fire were not saved");
    r.result_choices = {Z(L"重试任务", L"Try again"), Z(L"重新开始本章", L"Restart the chapter")};
    r.result_sel = 0;
    r.device = Device::KeyboardMouse;
    render(L"14c_failed", 1920, 1080, r, 0, 0, [](const HitMap &m) { return m.answers[0]; }, 60, 6);

    MenuState mb;
    mb.english = g_en;
    mb.page = Page::Message;
    mb.msg_text = Z(L"本章的所有进度都将丢失。确定吗？", L"All progress in this chapter will be lost. Are you sure?");
    mb.msg_answers = {Z(L"是", L"Yes"), Z(L"否", L"No")};
    mb.msg_sel = 1;
    render(L"15_choice", 1920, 1080, mb, 0, 0, [](const HitMap &m) { return m.answers[1]; }, 10, 6);
    mb.msg_text = Z(L"无法读取《蜘蛛侠2》存档。按 A 继续。", L"The save could not be read. Press A to continue.");
    mb.msg_answers = {Z(L"确定", L"OK")};
    mb.msg_sel = 0;
    mb.device = Device::Gamepad;
    render(L"15b_prompt_pad", 1920, 1080, mb, -1, -1);
    mb.msg_text = Z(L"正在检查存档空间，请稍候……", L"Checking for save space, please wait...");
    mb.msg_answers.clear();
    mb.busy_phase = 0.3f;
    render(L"15c_busy", 1920, 1080, mb, -1, -1);

    // the name-entry page (the whole frame): at boot (no save / start) and from the pause screen (start / cancel),
    // with the keyboard and mouse and with a controller; the caret drawn where the game would blink it
    auto name = [&](const wchar_t *file, NameState n, int w = 1920, int h = 1080) {
        n.english = g_en || n.english;
        if (n.pad_keys.empty()) n.pad_keys = {L"A", L"X", L"Y", L"B"};
        c.init(w, h);
        NameHit hit;
        draw_name(c, n, hit);
        if (hit.caret) {
            c.begin();
            c.fill_rect(hit.caret_x, hit.caret_y, hit.caret_w, hit.caret_h, rgb(0xFFD62A));
            c.end();
        }
        std::wstring p = out + L"\\" + file + L".png";
        bool ok = c.save_png(p);
        wprintf(L"%s %s caret=%d %.1f,%.1f\n", ok ? L"ok  " : L"FAIL", p.c_str(), hit.caret, hit.caret_x, hit.caret_y);
    };
    const uint64_t boot_mask = (1ull << 40) - 1, pause_mask = ((1ull << 38) - 1) | (1ull << 39) | (1ull << 40);
    NameState n;
    n.grid_mask = boot_mask;
    n.back = true;
    n.text = Z(L"玩家 1", L"PLAYER 1");
    n.selected = true;
    n.length = 8;
    name(L"name_1_default", n);
    n.text = L"PETER";
    n.selected = false;
    n.length = 5;
    n.hover = kNameStart;
    name(L"name_2_typed", n);
    n.text.clear();
    n.length = 0;
    n.hover = kNameNoSave;
    name(L"name_3_empty", n);
    n.text = L"SPIDEY";
    n.length = 6;
    n.hover = 15;
    n.notice = 1;
    name(L"name_4_invalid", n);
    n.text = L"PETERPARKR";
    n.length = 10;
    n.hover = -1;
    n.notice = 2;
    name(L"name_5_full", n, 1440, 1080);
    n.notice = 0;
    n.text = L"MJ";
    n.length = 2;
    n.pad = true;
    n.grid_selection = 7;
    name(L"name_6_pad", n);
    n.ps = true;
    n.grid_mask = pause_mask;
    n.grid_selection = kNameStart;
    name(L"name_7_pause_ps", n);
    if (!g_en) {
        n = NameState();
        n.grid_mask = boot_mask;
        n.back = true;
        n.text = L"PLAYER 1";
        n.selected = true;
        n.length = 8;
        n.english = true;
        name(L"name_8_english", n);
    }

    // batch 3: PC subtitle styles (the Chinese version's), tutorial card (KBM & gamepad), loading screen
    auto save_c = [&](const wchar_t *file) {
        std::wstring p = out + L"\\" + file + L".png";
        bool ok = c.save_png(p);
        wprintf(L"%s %s\n", ok ? L"ok  " : L"FAIL", p.c_str());
    };
    {
        c.init(1920, 1080);
        c.set_image(bg.data(), bw, bh, bw * 4);
        if (!g_en) { // subtitles exist only in the Chinese version
            SubtitleState ss;
            ss.lines = {L"咱们先从基础说起，要是连墙都吸不住，", L"那还算什么爬墙好手？方法很简单：走着瞧。"};
            ss.full_frame = true;
            ss.bg = 1; ss.size = 1; ss.pos = 1;
            draw_subtitles(c, ss); save_c(L"16_sub_translucent");
            ss.bg = 2; ss.size = 2; ss.pos = 2;
            draw_subtitles(c, ss); save_c(L"16b_sub_dark_large");
            ss.bg = 0; ss.size = 0; ss.pos = 0;
            draw_subtitles(c, ss); save_c(L"16c_sub_outline");
        }

        TutorialCardState tc;
        tc.full_frame = true;
        tc.english = g_en;
        if (g_en)
            tc.tokens = {
                {TutorialToken::Text, L"Hold"},
                {TutorialToken::Key, L"Ctrl"},
                {TutorialToken::Text, L"while moving toward a wall to stick to it; while swinging, press"},
                {TutorialToken::Mouse, L"", 1},
                {TutorialToken::Text, L"to shoot a web toward the crosshair."},
            };
        else
            tc.tokens = {
                {TutorialToken::Text, L"朝墙移动时按住"},
                {TutorialToken::Key, L"Ctrl"},
                {TutorialToken::Text, L"即可吸附在墙上；摆荡时按"},
                {TutorialToken::Mouse, L"", 1},
                {TutorialToken::Text, L"朝准星方向发射蛛丝。"},
            };
        draw_tutorial_card(c, tc); save_c(L"17_tutorial_kbm");

        if (g_en)
            tc.tokens = {
                {TutorialToken::Text, L"Hold"},
                {TutorialToken::PadShoulder, L"RT"},
                {TutorialToken::Text, L"while moving toward a wall to stick to it; press"},
                {TutorialToken::PadFace, L"A"},
                {TutorialToken::Text, L"to charge a jump and"},
                {TutorialToken::PadFace, L"B"},
                {TutorialToken::Text, L"to dodge an attack."},
            };
        else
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
        ls.english = g_en;
        ls.caption = Z(L"加载中……", L"LOADING...");
        ls.subtitle = Z(L"曼哈顿 · 下西区", L"MANHATTAN · LOWER WEST SIDE");
        ls.phase = 0.25f;
        draw_loading_screen(c, ls); save_c(g_en ? L"18_loading_en" : L"18_loading_zh");
    }
    }
    CoUninitialize();
    return 0;
}
