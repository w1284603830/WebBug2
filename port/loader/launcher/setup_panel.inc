// 文件 > 游戏文件与简体中文版: the first-run setup. Choose the player's own disc image (ISO) or a folder with the
// game's files, check that it is Spider-Man 2 (World), copy the image's files to game\, and build the language
// folders from patches\*.sm2p. The work runs on a thread (gamesetup.h); this file draws it.
// Included by launcher.cpp after pad_panel.inc.

bool g_setup_open = false;
Spring *g_setup_p;
double g_setup_t = 0;
bool g_setup_first = false; // opened by itself (no game found): a finished install also picks 简体中文

enum SetupJob { kSetupIdle, kSetupRunning, kSetupOk, kSetupFailed };
std::atomic<int> g_sj{kSetupIdle};
setup::Progress g_sjp;
std::mutex g_sj_mx;
std::wstring g_sj_stage, g_sj_err;   // guarded by g_sj_mx
std::wstring g_sj_game;              // a chosen folder to remember as game_path ("" = game\ beside the program)
bool g_sj_set_game = false, g_sj_lang_done = false;
std::atomic<bool> g_sj_in_lang{false}; // the job has reached the language patches (--prepare's progress)
double g_sj_end = 0;

struct LangState {
    bool patch = false;             // patches\zh-Hans.sm2p readable
    std::string patch_ver, patch_xbe;
    std::string inst_ver, inst_xbe; // lang\zh-Hans\manifest.json
};
LangState g_ls;

std::wstring patch_file() { return g_dir + L"\\patches\\zh-Hans.sm2p"; }
std::wstring lang_dir() { return g_dir + L"\\lang\\zh-Hans"; }

void lang_refresh()
{
    g_ls = LangState();
    setup::LangPatch p;
    std::wstring err;
    if (setup::lp_read(patch_file(), p, err)) {
        g_ls.patch = true;
        g_ls.patch_ver = p.field("version");
        g_ls.patch_xbe = p.field("xbe_sha256");
    }
    g_ls.inst_ver = setup::manifest_field(lang_dir(), "version");
    g_ls.inst_xbe = setup::manifest_field(lang_dir(), "xbe_sha256");
}

bool lang_current() { return !g_ls.inst_xbe.empty() && (g_ls.inst_xbe == g_ls.patch_xbe || !g_ls.patch); }

void sj_stage(const std::wstring &s)
{
    std::lock_guard<std::mutex> l(g_sj_mx);
    g_sj_stage = s;
}

void sj_fail(const std::wstring &e)
{
    {
        std::lock_guard<std::mutex> l(g_sj_mx);
        g_sj_err = e;
    }
    g_sj = kSetupFailed;
}

// a folder of ours (game.partial, zh-Hans.partial / .old): to the Recycle Bin, no questions
bool recycle(const std::wstring &dir)
{
    if (!setup::exists(dir)) return true;
    std::wstring from = dir + L'\0';
    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NO_UI;
    return SHFileOperationW(&op) == 0 && !setup::exists(dir);
}

// On upgrade either language may already be installed.
bool sj_install_languages(const std::wstring &game_dir, bool build_zh)
{
    std::wstring err;
    if (setup::english_needed(g_dir)) {
        sj_stage(T(L"正在生成英文字幕…", L"Building English captions…"));
        g_sj_in_lang = true;
        if (!setup::ensure_english_captions(g_dir, game_dir, g_sjp, err)) { sj_fail(err); return false; }
    }
    if (!build_zh) return true;
    sj_stage(T(L"正在读取语言补丁…", L"Reading the language patch…"));
    setup::LangPatch p;
    if (!setup::lp_read(patch_file(), p, err)) { sj_fail(err); return false; }
    std::wstring part = lang_dir() + L".partial", old = lang_dir() + L".old";
    if (!recycle(part) || !recycle(old)) { sj_fail(T(L"无法清理上次未完成的 lang\\zh-Hans", L"Can't clean up the unfinished lang\\zh-Hans from last time")); return false; }
    g_sjp.done = 0;
    g_sjp.total = p.work();
    g_sj_in_lang = true;
    sj_stage(T(L"正在生成简体中文版（校验原档、写入补丁）…", L"Building the Simplified Chinese version (checking originals, writing the patch)…"));
    if (!setup::lp_apply(p, game_dir, part, g_sjp, err)) {
        recycle(part);
        sj_fail(err);
        return false;
    }
    if (setup::exists(lang_dir()) && !MoveFileExW(lang_dir().c_str(), old.c_str(), 0)) {
        sj_fail(T(L"lang\\zh-Hans 正在使用中（游戏还开着？）", L"lang\\zh-Hans is in use (is the game still open?)"));
        return false;
    }
    if (!MoveFileExW(part.c_str(), lang_dir().c_str(), 0)) { sj_fail(T(L"无法写入 lang\\zh-Hans", L"Can't write lang\\zh-Hans")); return false; }
    recycle(old);
    g_sj_lang_done = true;
    return true;
}

bool world_xbe(const std::wstring &dir) { return setup::file_sha256(dir + L"\\default.xbe") == setup::kWorldXbeSha256; }

// Why the player's disc image is not Spider-Man 2 (World), or "" (x is then open)
std::wstring iso_problem(const std::wstring &iso, setup::Xiso &x)
{
    std::wstring err;
    if (!setup::xiso_open(iso, x, err)) return err;
    const setup::XEntry *xbe = x.find(L"default.xbe");
    if (!xbe) return T(L"镜像里没有 default.xbe", L"No default.xbe in the image");
    if (setup::xiso_sha256(x, *xbe) != setup::kWorldXbeSha256)
        return T(L"这不是 Spider-Man 2（World）的光盘：需要 World 版（区域代码 7，带英文语音）", L"This is not the Spider-Man 2 (World) disc: the World version is needed (region code 7, English voices)");
    return L"";
}

// Why the player's folder does not hold Spider-Man 2 (World), or ""
std::wstring folder_problem(const std::wstring &dir)
{
    if (!setup::exists(dir + L"\\default.xbe")) return T(L"这个资料夹里没有 default.xbe", L"No default.xbe in this folder");
    if (!world_xbe(dir)) return T(L"这个 default.xbe 不是 Spider-Man 2（World）", L"This default.xbe is not Spider-Man 2 (World)");
    return L"";
}

// game\ beside the program: kept when it already holds the World build, else fill(part, err) writes bytes into
// game.partial, which becomes game\ once its default.xbe checks out. Then lang\zh-Hans.
template <class F> void sj_make_game(uint64_t bytes, const wchar_t *stage, F fill)
{
    std::wstring game = g_dir + L"\\game", part = game + L".partial", err;
    if (setup::exists(game)) {
        if (!world_xbe(game)) { sj_fail(T(L"已有一个 game 资料夹，里面不是 World 版：请先把它改名或移走", L"There is already a game folder that is not the World version: rename or move it first")); return; }
    } else {
        ULARGE_INTEGER free = {};
        if (GetDiskFreeSpaceExW(g_dir.c_str(), &free, nullptr, nullptr) && free.QuadPart < bytes + (400ull << 20)) {
            sj_fail(T(L"磁盘空间不足：需要约 ", L"Not enough disk space: needs about ") + std::to_wstring((bytes + (400ull << 20)) >> 20) + L" MB");
            return;
        }
        if (!recycle(part)) { sj_fail(T(L"无法清理上次未完成的 game.partial", L"Can't clean up the unfinished game.partial from last time")); return; }
        g_sjp.done = 0;
        g_sjp.total = bytes;
        sj_stage(stage);
        if (!fill(part, err)) {
            recycle(part);
            sj_fail(err);
            return;
        }
        if (!world_xbe(part)) { recycle(part); sj_fail(T(L"解出的 default.xbe 校验不符", L"The extracted default.xbe failed its check")); return; }
        if (!MoveFileExW(part.c_str(), game.c_str(), 0)) { sj_fail(T(L"无法把 game.partial 改名为 game", L"Can't rename game.partial to game")); return; }
    }
    g_sj_game.clear();
    g_sj_set_game = true;
    if (!sj_install_languages(game, setup::exists(patch_file()))) return;
    g_sj = kSetupOk;
}

void sj_run_iso(std::wstring iso)
{
    sj_stage(T(L"正在读取光盘镜像…", L"Reading the disc image…"));
    setup::Xiso x;
    std::wstring err = iso_problem(iso, x);
    if (!err.empty()) { sj_fail(err); return; }
    sj_make_game(x.bytes, T(L"正在解出游戏文件…", L"Extracting the game files…"),
                 [&](const std::wstring &part, std::wstring &e) { return setup::xiso_extract(x, part, g_sjp, e); });
}

// An extracted folder copied to game\ like a disc image (--prepare: the game then plays without the player's copy;
// the window's 选择资料夹 uses the folder where it is instead, sj_run_folder)
void sj_run_copy(std::wstring dir)
{
    sj_stage(T(L"正在校验 default.xbe…", L"Checking default.xbe…"));
    std::wstring err = folder_problem(dir);
    if (!err.empty()) { sj_fail(err); return; }
    std::vector<setup::FolderFile> files;
    std::vector<std::wstring> dirs;
    uint64_t bytes = 0;
    if (!setup::folder_list(dir, L"", files, dirs, bytes)) { sj_fail(T(L"无法读取这个资料夹 ", L"Can't read the folder ") + dir); return; }
    sj_make_game(bytes, T(L"正在复制游戏文件…", L"Copying the game files…"),
                 [&](const std::wstring &part, std::wstring &e) { return setup::folder_copy(dir, files, dirs, part, g_sjp, e); });
}

void sj_run_folder(std::wstring dir)
{
    sj_stage(T(L"正在校验 default.xbe…", L"Checking default.xbe…"));
    std::wstring err = folder_problem(dir);
    if (!err.empty()) { sj_fail(err); return; }
    g_sj_game = dir;
    g_sj_set_game = true;
    if (!sj_install_languages(dir, setup::exists(patch_file()))) return;
    g_sj = kSetupOk;
}

void sj_run_lang(std::wstring game_dir)
{
    if (sj_install_languages(game_dir, true)) g_sj = kSetupOk;
}

template <class F> void sj_start(F fn, std::wstring arg)
{
    if (g_sj == kSetupRunning) return;
    {
        std::lock_guard<std::mutex> l(g_sj_mx);
        g_sj_err.clear();
        g_sj_stage.clear();
    }
    g_sjp.done = 0;
    g_sjp.total = 0;
    g_sjp.cancel = false;
    g_sj_set_game = g_sj_lang_done = false;
    g_sj_in_lang = false;
    g_sj = kSetupRunning;
    std::thread(fn, arg).detach();
}

// the job finished (UI thread): take its results
void sj_finish()
{
    static int seen = kSetupIdle;
    int s = g_sj;
    if (s == seen) return;
    seen = s;
    if (s != kSetupOk && s != kSetupFailed) return;
    g_sj_end = g_time;
    if (g_sj_set_game) {
        g_set.game_path = setup::to_utf8(g_sj_game);
        check_files();
    }
    lang_refresh();
    if (g_sj_lang_done && (g_setup_first || g_set.game_language != "zh-Hans")) g_set.game_language = "zh-Hans";
    if (g_sj_set_game || g_sj_lang_done) changed();
    save_settings();
    if (s == kSetupOk) toast(g_sj_lang_done ? T(L"简体中文版已就绪", L"Simplified Chinese ready") : T(L"游戏文件已就绪", L"Game files ready"));
    else {
        std::lock_guard<std::mutex> l(g_sj_mx);
        toast(g_sj_err, false);
    }
}

std::wstring pick(bool folder)
{
    IFileOpenDialog *d = nullptr;
    std::wstring out;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
    DWORD o = 0;
    d->GetOptions(&o);
    d->SetOptions(o | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
    if (folder) d->SetTitle(T(L"选择放着 default.xbe 的游戏资料夹", L"Choose the game folder that holds default.xbe"));
    else {
        COMDLG_FILTERSPEC f[] = {{T(L"Xbox 光盘镜像 (*.iso, *.xiso)", L"Xbox disc images (*.iso, *.xiso)"), L"*.iso;*.xiso"}, {T(L"所有文件", L"All files"), L"*.*"}};
        d->SetFileTypes(2, f);
        d->SetTitle(T(L"选择 Spider-Man 2（World）的光盘镜像", L"Choose the Spider-Man 2 (World) disc image"));
    }
    IShellItem *it = nullptr;
    if (SUCCEEDED(d->Show(g_hwnd)) && SUCCEEDED(d->GetResult(&it))) {
        PWSTR p = nullptr;
        if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
            out = p;
            CoTaskMemFree(p);
        }
        it->Release();
    }
    d->Release();
    return out;
}

void setup_open(bool first = false)
{
    if (g_keys_open || g_padp_open) return;
    g_setup_open = true;
    g_setup_first = first;
    g_setup_t = g_time;
    lang_refresh();
}

void setup_close()
{
    if (g_sj == kSetupRunning) return; // cancel first
    g_setup_open = false;
}

void setup_pick_iso()
{
    if (g_sj == kSetupRunning || g_dry) return;
    std::wstring p = pick(false);
    if (!p.empty()) sj_start(sj_run_iso, p);
}

void setup_pick_folder()
{
    if (g_sj == kSetupRunning || g_dry) return;
    std::wstring p = pick(true);
    if (!p.empty()) sj_start(sj_run_folder, p);
}

void setup_install()
{
    if (g_sj == kSetupRunning || g_dry || g_xbe != kXbeOk || !g_ls.patch) return;
    std::wstring dir = g_xbe_path.substr(0, g_xbe_path.find_last_of(L"\\/"));
    sj_start(sj_run_lang, dir);
}

bool setup_on_key(WPARAM wp)
{
    if (!g_setup_open) return false;
    if (wp == VK_ESCAPE) {
        if (g_sj == kSetupRunning) g_sjp.cancel = true;
        else setup_close();
        return true;
    }
    return wp != VK_TAB && wp != VK_PRIOR && wp != VK_NEXT; // the panel takes the other keys
}

std::wstring setup_hint()
{
    if (g_sj == kSetupRunning) return T(L"可以随时取消：已写入的部分会移到资源回收筒，下次重新开始。", L"You can cancel at any time: what was written goes to the Recycle Bin and the next run starts over.");
    if (g_xbe != kXbeOk)
        return T(L"需要你自己的 Spider-Man 2（World）光盘：可选整盘 ISO（约 7.8 GB）或解出的资料夹。游戏文件会复制到启动器旁的 game 资料夹（约 1.6 GB）。", L"Needs your own Spider-Man 2 (World) disc: a full ISO (about 7.8 GB) or an extracted folder. The files are copied to “game” next to the launcher (about 1.6 GB).");
    return T(L"简体中文版由语言补丁在本机生成：只用到你自己的游戏文件，补丁里不含游戏资料。", L"Built on this PC from the language patch, using only your own game files; the patch holds no game data.");
}

std::wstring mb(uint64_t b)
{
    wchar_t s[32];
    if (b >= (1ull << 30)) swprintf_s(s, L"%.2f GB", b / 1073741824.0);
    else swprintf_s(s, L"%.0f MB", b / 1048576.0);
    return s;
}

void paint_button(D2D1_RECT_F r, const std::wstring &label, bool primary, bool enabled, int kind)
{
    bool hv = enabled && inside(r, g_mx, g_my);
    float sa = g_alpha;
    if (!enabled) g_alpha *= 0.4f;
    if (primary) {
        fill_rr(r, 10, mix(C.fg, C.muted, hv ? 0.18f : 0.0f));
        text(label, r, fmt(12.5f, 700), C.bg, 1);
    } else {
        fill_rr(r, 10, hv ? C.surface2 : C.surface);
        stroke_rr(r, 10, C.hair_s);
        text(label, r, fmt(12.5f, 600), C.fg, 1);
    }
    g_alpha = sa;
    if (enabled && g_setup_open) hit(r, kind);
}

void paint_setup(float p)
{
    sj_finish();
    if (p <= 0.005f) return;
    float sa = g_alpha;
    g_alpha *= p;
    float dy = (1 - p) * 10;
    float since = (float)(g_time - g_setup_t);
    bool busy = g_sj == kSetupRunning;
    text(T(L"游戏文件与简体中文版", L"Game files & Simplified Chinese"), rect(X0, ROW_Y - 8 + dy, 400, 26), fmt(17, 700), C.fg);
    text(T(L"只需要做一次。用你自己的光盘镜像，本程序不含任何游戏资料。", L"Only needed once. Uses your own disc image; this program contains no game data."), rect(X0, ROW_Y + 18 + dy, 460, 18), fmt(11.5f), C.muted);
    paint_button(rect(X1 - 78, ROW_Y - 4 + dy, 78, 32), T(L"完成", L"Done"), true, !busy, 40);

    auto card = [&](int i, float y, float h, const wchar_t *title, const std::wstring &status, D2D1_COLOR_F dot,
                    const std::wstring &detail) {
        float e = settle(since - 0.05f - i * 0.06f, 16);
        float ga = g_alpha;
        g_alpha *= e;
        float off = dy + (1 - e) * 8;
        D2D1_RECT_F r = rect(X0, y + off, X1 - X0, h);
        fill_rr(r, 14, C.surface);
        stroke_rr(r, 14, C.hair);
        ring(X0 + 26, y + off + 28, 11, C.hair_s, 1.4f);
        text(std::to_wstring(i + 1), rect(X0 + 15, y + off + 17, 22, 22), fmt(12, 700, kNum), C.fg, 1);
        text(title, rect(X0 + 48, y + off + 15, 300, 26), fmt(14.5f, 700), C.fg);
        circle(X0 + 54, y + off + 55, 3.6f, dot);
        text(status, rect(X0 + 64, y + off + 44, X1 - X0 - 90, 22), fmt(12.5f, 600), C.fg);
        text(detail, rect(X0 + 48, y + off + 66, X1 - X0 - 70, 20), fmt(11.5f), C.muted);
        g_alpha = ga;
        return off;
    };
    // 1 the game's files
    std::wstring st, detail;
    D2D1_COLOR_F dot;
    switch ((int)g_xbe) {
    case kXbeOk: st = T(L"已找到 Spider-Man 2（World）· 已校验", L"Spider-Man 2 (World) found · verified"); dot = kGreen; detail = g_xbe_path; break;
    case kXbeChecking: st = T(L"正在校验 default.xbe…", L"Checking default.xbe…"); dot = rgba(214, 160, 40); detail = g_xbe_path; break;
    case kXbeUnknown: st = T(L"找到的 default.xbe 不是 World 版", L"The default.xbe found is not the World version"); dot = kAccent; detail = g_xbe_path; break;
    default: st = T(L"还没有游戏文件", L"No game files yet"); dot = kAccent; detail = T(L"选择光盘镜像（ISO）会把游戏文件复制到 ", L"Choosing a disc image (ISO) copies the game files to ") + g_dir + L"\\game"; break;
    }
    float y1 = ROW_Y + 56, h1 = 132;
    float off = card(0, y1, h1, T(L"游戏文件", L"Game files"), st, dot, detail);
    bool need_game = g_xbe != kXbeOk;
    paint_button(rect(X1 - 16 - 120 - 10 - 120, y1 + off + h1 - 46, 120, 32), T(L"选择 ISO…", L"Choose ISO…"), need_game, !busy && !g_dry, 41);
    paint_button(rect(X1 - 16 - 120, y1 + off + h1 - 46, 120, 32), T(L"选择资料夹…", L"Choose folder…"), false, !busy && !g_dry, 42);

    // 2 Simplified Chinese
    std::wstring ver = setup::from_utf8(g_ls.patch_ver), inst = setup::from_utf8(g_ls.inst_ver);
    if (!g_ls.patch && g_ls.inst_xbe.empty()) { st = T(L"缺少语言补丁 patches\\zh-Hans.sm2p", L"Missing language patch patches\\zh-Hans.sm2p"); dot = kAccent; }
    else if (lang_current()) { st = T(L"已安装 ", L"Installed ") + inst; dot = kGreen; }
    else if (!g_ls.inst_xbe.empty()) { st = T(L"可更新到 ", L"Update available: ") + ver + T(L"（已安装 ", L" (installed ") + inst + T(L"）", L")"); dot = rgba(214, 160, 40); }
    else { st = T(L"未安装 · 语言补丁 ", L"Not installed · language patch ") + ver; dot = rgba(214, 160, 40); }
    detail = T(L"生成到 ", L"Builds into ") + lang_dir() + T(L"，约 310 MB", L", about 310 MB");
    float y2 = y1 + h1 + 14, h2 = 132;
    off = card(1, y2, h2, T(L"简体中文版", L"Simplified Chinese"), st, dot, detail);
    bool can = !busy && !g_dry && g_xbe == kXbeOk && g_ls.patch;
    paint_button(rect(X1 - 16 - 120, y2 + off + h2 - 46, 120, 32), lang_current() ? T(L"重新生成", L"Rebuild") : T(L"安装", L"Install"),
                 !lang_current(), can, 43);

    // the job
    float y3 = y2 + h2 + 18;
    int s = g_sj;
    if (s != kSetupIdle && !(s != kSetupRunning && g_time - g_sj_end > 6)) {
        std::wstring stage, err;
        {
            std::lock_guard<std::mutex> l(g_sj_mx);
            stage = g_sj_stage;
            err = g_sj_err;
        }
        uint64_t done = g_sjp.done, total = g_sjp.total;
        float frac = total ? (float)((double)done / (double)total) : 0.0f;
        std::wstring line = s == kSetupRunning ? stage : s == kSetupOk ? std::wstring(T(L"完成", L"Done")) : T(L"没有完成：", L"Not finished: ") + err;
        if (s == kSetupRunning && total) line += L"  " + std::to_wstring((int)(frac * 100)) + L"% · " + mb(done) + L" / " + mb(total);
        text(line, rect(X0, y3, X1 - X0 - 110, 20), fmt(12, 600), s == kSetupFailed ? kAccent : C.fg);
        D2D1_RECT_F bar = rect(X0, y3 + 28, X1 - X0 - 110, 6);
        fill_rr(bar, 3, C.surface2);
        float shown = s == kSetupOk ? 1.0f : frac;
        if (shown > 0) fill_rr(rect(bar.left, bar.top, (bar.right - bar.left) * shown, 6), 3, s == kSetupFailed ? kAccent : kGreen);
        if (s == kSetupRunning) {
            D2D1_RECT_F cb = rect(X1 - 96, y3 + 6, 96, 32);
            bool hv = inside(cb, g_mx, g_my);
            fill_rr(cb, 10, hv ? C.surface2 : C.surface);
            stroke_rr(cb, 10, C.hair_s);
            text(g_sjp.cancel ? T(L"正在取消…", L"Cancelling…") : T(L"取消", L"Cancel"), cb, fmt(12.5f, 600), C.fg, 1);
            if (g_setup_open) hit(cb, 44);
            g_anim = true;
        }
    }
    g_alpha = sa;
}

// --setup-job iso|folder|lang PATH [--setup-log FILE]: the panel's work without the window (tests): the same job
// functions, then what the panel keeps of their result (game_path, 简体中文) in sm2.ini. Exit code 0 = done.
int setup_job_cli(const std::wstring &kind, const std::wstring &arg, const std::wstring &log)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_sj = kSetupRunning;
    ULONGLONG t0 = GetTickCount64();
    if (kind == L"iso") sj_run_iso(arg);
    else if (kind == L"folder") sj_run_folder(arg);
    else sj_run_lang(arg);
    bool ok = g_sj == kSetupOk;
    if (ok) {
        if (g_sj_set_game) g_set.game_path = setup::to_utf8(g_sj_game);
        if (g_sj_lang_done) g_set.game_language = "zh-Hans";
        save_settings();
    }
    FILE *f = nullptr;
    if (!log.empty() && !_wfopen_s(&f, log.c_str(), L"w, ccs=UTF-8") && f) {
        fwprintf(f, L"%s %s: %s%s, game_path=%s, lang=%d, %.1f s\n", kind.c_str(), arg.c_str(), ok ? L"ok" : L"failed ",
                 ok ? L"" : g_sj_err.c_str(), setup::from_utf8(g_set.game_path).c_str(), g_sj_lang_done ? 1 : 0,
                 (GetTickCount64() - t0) / 1000.0);
        fclose(f);
    }
    CoUninitialize();
    return ok ? 0 : 1;
}

// ---------------------------------------------------------------- RecompLauncher's setup step
// --prepare [--game=PATH] [--setup-log FILE]: recomplauncher.json's prepare. No window and no questions: the player's
// disc image or extracted folder is copied to game\ (kept when game\ already holds the World build, so the run after an
// update needs no copy), then missing English captions and missing or outdated Chinese files are built. Prints
// "progress <0-1> <text>" lines on stdout (UTF-8), "wrong-input game <why>" for a copy that is not Spider-Man 2
// (World), and the reason last when it fails. sm2.ini is left alone. Exit code 0 = ready to play.
HANDLE g_rl_out = nullptr;
FILE *g_rl_log = nullptr;

void rl_say(const std::wstring &line)
{
    if (!g_rl_out) { // RecompLauncher's pipe; started by hand from a console, that console
        g_rl_out = GetStdHandle(STD_OUTPUT_HANDLE);
        if ((!g_rl_out || g_rl_out == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS))
            g_rl_out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (!g_rl_out) g_rl_out = INVALID_HANDLE_VALUE;
    }
    DWORD put = 0;
    if (g_rl_out != INVALID_HANDLE_VALUE) {
        if (GetFileType(g_rl_out) == FILE_TYPE_CHAR) {
            std::wstring l = line + L"\r\n";
            WriteConsoleW(g_rl_out, l.c_str(), (DWORD)l.size(), &put, nullptr);
        } else {
            std::string u = setup::to_utf8(line) + "\n";
            WriteFile(g_rl_out, u.data(), (DWORD)u.size(), &put, nullptr);
        }
    }
    if (g_rl_log) {
        fwprintf(g_rl_log, L"%s\n", line.c_str());
        fflush(g_rl_log);
    }
}

void rl_progress(double f, const std::wstring &text) // "progress 0.42 text"; 0 and 1 as they are ("progress 1 Already built")
{
    wchar_t n[16];
    swprintf_s(n, L"%g", std::round(std::clamp(f, 0.0, 1.0) * 1000) / 1000);
    rl_say(L"progress " + std::wstring(n) + L" " + text);
}

int prepare_run(const std::wstring &copy)
{
    rl_progress(0, T(L"正在检查游戏文件…", L"Checking the game files…"));
    // a run that was stopped (Cancel ends the whole process) leaves these behind
    std::wstring game = g_dir + L"\\game";
    for (const std::wstring &d : {game + L".partial", lang_dir() + L".partial", lang_dir() + L".old"})
        if (!recycle(d)) { rl_say(T(L"无法清理上次未完成的 ", L"Can't clean up the unfinished ") + d); return 1; }
    bool have = world_xbe(game), folder = !copy.empty() && setup::is_dir(copy);
    if (!copy.empty() && setup::exists(copy)) { // the window checks every pick too, even when game\ is kept
        setup::Xiso x;
        std::wstring why = folder ? folder_problem(copy) : iso_problem(copy, x);
        if (!why.empty()) { rl_say(L"wrong-input game " + why); return 1; }
    } else if (!have) {
        if (!copy.empty()) rl_say(L"wrong-input game " + std::wstring(T(L"找不到这个文件：", L"Can't find it: ")) + copy);
        else rl_say(T(L"game 资料夹里没有游戏文件：请重新选择你的 Spider-Man 2（World）光盘镜像或游戏资料夹。", L"There are no game files in the game folder: choose your Spider-Man 2 (World) disc image or game folder again."));
        return 1;
    }
    lang_refresh();
    const bool need_zh = g_ls.patch && !lang_current();
    if (have && !need_zh && !setup::english_needed(g_dir)) {
        rl_progress(1, L"Already built");
        return 0;
    }

    const double share = have ? 0.0 : 0.8; // the part of the bar copying the game files takes
    g_sj = kSetupRunning;
    g_sj_set_game = g_sj_lang_done = false;
    g_sj_in_lang = false;
    std::thread job([&] {
        if (have) {
            if (sj_install_languages(game, need_zh)) g_sj = kSetupOk;
        } else if (folder) sj_run_copy(copy);
        else sj_run_iso(copy);
    });
    std::wstring said;
    double said_f = -1;
    ULONGLONG said_t = 0;
    while (WaitForSingleObject((HANDLE)job.native_handle(), 500) == WAIT_TIMEOUT) {
        std::wstring stage;
        {
            std::lock_guard<std::mutex> l(g_sj_mx);
            stage = g_sj_stage;
        }
        uint64_t done = g_sjp.done, total = g_sjp.total;
        double part = total ? (double)done / (double)total : 0.0, f = g_sj_in_lang ? share + (1 - share) * part : share * part;
        ULONGLONG now = GetTickCount64();
        if (!stage.empty() && (stage != said || f - said_f >= 0.01 || now - said_t >= 15000)) {
            rl_progress(std::min(f, 0.99), total ? stage + L"  " + mb(done) + L" / " + mb(total) : stage);
            said = stage;
            said_f = f;
            said_t = now;
        }
    }
    job.join();
    if (g_sj != kSetupOk) {
        std::wstring err;
        {
            std::lock_guard<std::mutex> l(g_sj_mx);
            err = g_sj_err;
        }
        rl_say(T(L"没有完成：", L"Not finished: ") + err);
        return 1;
    }
    rl_progress(1, g_sj_lang_done ? T(L"简体中文版已就绪", L"Simplified Chinese ready") : T(L"游戏文件已就绪", L"Game files ready"));
    return 0;
}

int prepare_cli(const std::wstring &copy, const std::wstring &log)
{
    if (!log.empty()) _wfopen_s(&g_rl_log, log.c_str(), L"w, ccs=UTF-8");
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int rc = prepare_run(copy);
    CoUninitialize();
    if (g_rl_log) fclose(g_rl_log);
    return rc;
}
