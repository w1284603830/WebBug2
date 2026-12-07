// 文件 page tools: save backups, the update check (GitHub releases), the issue report.
// Included by launcher.cpp after setup_panel.inc (uses its recycle()).

#ifndef SM2_REPO_W
#define SM2_REPO_W L"" // owner/repo on GitHub (CMake SM2_UPDATE_REPO; CI sets it to the repository it builds)
#endif

bool game_running() { return g_game || FindWindowW(L"SM2LoaderWindow", nullptr); }

std::wstring stamp() // local time as 20261207-153012
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t b[32];
    swprintf(b, 32, L"%04d%02d%02d-%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return b;
}

// ================================================================ save backups
// savedata\ (the Xbox hard disk: Partition1\UDATA holds the saves) is copied whole to backups\savedata-<time>\.
std::wstring saves_dir() { return g_dir + L"\\savedata"; }
std::wstring backups_dir() { return g_dir + L"\\backups"; }

bool copy_tree(const std::wstring &from, const std::wstring &to, int *files)
{
    if (!CreateDirectoryW(to.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((from + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return true;
    bool ok = true;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ok = copy_tree(from + L"\\" + n, to + L"\\" + n, files);
        else if ((ok = CopyFileW((from + L"\\" + n).c_str(), (to + L"\\" + n).c_str(), TRUE) != 0)) (*files)++;
    } while (ok && FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

bool looks_like_saves(const std::wstring &d) { return setup::is_dir(d + L"\\Partition1"); }

struct BackupInfo {
    int count = 0;
    std::wstring newest; // folder name
};
BackupInfo g_bk;
double g_bk_at = -10;

const BackupInfo &backups()
{
    if (g_time - g_bk_at < 1.0 && g_bk_at >= 0) return g_bk; // painted every frame: look once a second
    g_bk_at = g_time;
    g_bk = BackupInfo();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((backups_dir() + L"\\savedata-*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return g_bk;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        std::wstring n = fd.cFileName;
        if (n.size() > 7 && n.compare(n.size() - 8, 8, L".partial") == 0) continue;
        g_bk.count++;
        if (n > g_bk.newest) g_bk.newest = n;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return g_bk;
}

std::wstring backup_label(const std::wstring &name) // savedata-20261207-153012[-…] -> 12-07 15:30
{
    if (name.size() < 24) return name;
    return name.substr(13, 2) + L"-" + name.substr(15, 2) + L" " + name.substr(18, 2) + L":" + name.substr(20, 2);
}

std::wstring backups_sub()
{
    const BackupInfo &b = backups();
    if (!b.count) return T(L"复制 savedata 到 backups 文件夹", L"Copies savedata to the backups folder");
    if (g_ui_en) return std::to_wstring(b.count) + (b.count == 1 ? L" backup · latest " : L" backups · latest ") + backup_label(b.newest);
    return L"共 " + std::to_wstring(b.count) + L" 份备份 · 最近 " + backup_label(b.newest);
}

// copies savedata\ to backups\savedata-<time><suffix>\; "" on failure
std::wstring backup_to(const std::wstring &suffix, int *files)
{
    std::wstring name = L"savedata-" + stamp() + suffix, dst = backups_dir() + L"\\" + name, part = dst + L".partial";
    *files = 0;
    if (!setup::make_dirs(backups_dir()) || !recycle(part)) return L"";
    if (!copy_tree(saves_dir(), part, files) || !MoveFileExW(part.c_str(), dst.c_str(), 0)) {
        recycle(part);
        return L"";
    }
    g_bk_at = -10;
    return name;
}

void backup_saves()
{
    if (g_dry) { toast(T(L"已备份存档", L"Saves backed up")); return; }
    if (game_running()) { toast(T(L"请先退出游戏再备份存档", L"Quit the game before backing up saves"), false); return; }
    if (!looks_like_saves(saves_dir())) { toast(T(L"还没有存档", L"No saves yet"), false); return; }
    int files = 0;
    std::wstring name = backup_to(L"", &files);
    if (name.empty()) toast(T(L"备份失败：无法写入 backups 文件夹", L"Backup failed: can't write to the backups folder"), false);
    else toast(T(L"已备份存档（", L"Saves backed up (") + std::to_wstring(files) + T(L" 个文件）", L" files)"));
}

std::wstring pick_backup()
{
    IFileOpenDialog *d = nullptr;
    std::wstring out;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
    DWORD o = 0;
    d->GetOptions(&o);
    d->SetOptions(o | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_PICKFOLDERS);
    d->SetTitle(T(L"选择要还原的存档备份（backups 里的 savedata-日期 文件夹）", L"Choose the backup to restore (a savedata-date folder in backups)"));
    IShellItem *start = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(backups_dir().c_str(), nullptr, IID_PPV_ARGS(&start)))) {
        d->SetFolder(start);
        start->Release();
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

// The chosen backup replaces savedata\; the current saves are backed up first (…-before-restore) and the old
// folder goes to the Recycle Bin.
std::wstring restore_from(const std::wstring &src) // "" = done, else what went wrong
{
    if (!looks_like_saves(src)) return T(L"这个文件夹不是存档备份（里面没有 Partition1）", L"This folder is not a save backup (no Partition1 inside)");
    std::wstring part = saves_dir() + L".partial", old = saves_dir() + L".old";
    int files = 0;
    if (!recycle(part) || !recycle(old) || !copy_tree(src, part, &files)) { recycle(part); return T(L"还原失败：无法复制备份", L"Restore failed: can't copy the backup"); }
    if (looks_like_saves(saves_dir())) {
        int n = 0;
        if (backup_to(L"-before-restore", &n).empty()) { recycle(part); return T(L"还原失败：无法先备份现在的存档", L"Restore failed: can't back up the current saves first"); }
    }
    // swap by renaming (nothing is lost if a step fails), then the old folder goes to the Recycle Bin
    if (setup::exists(saves_dir()) && !MoveFileExW(saves_dir().c_str(), old.c_str(), 0)) {
        recycle(part);
        return T(L"还原失败：savedata 正在使用中", L"Restore failed: savedata is in use");
    }
    if (!MoveFileExW(part.c_str(), saves_dir().c_str(), 0)) {
        MoveFileExW(old.c_str(), saves_dir().c_str(), 0);
        return T(L"还原失败：无法写入 savedata", L"Restore failed: can't write savedata");
    }
    recycle(old);
    return L"";
}

void restore_saves()
{
    if (g_dry) { toast(T(L"已还原存档", L"Saves restored")); return; }
    if (game_running()) { toast(T(L"请先退出游戏再还原存档", L"Quit the game before restoring saves"), false); return; }
    if (backups().count == 0) { toast(T(L"还没有存档备份", L"No save backups yet"), false); return; }
    std::wstring src = pick_backup();
    if (src.empty()) return;
    std::wstring err = restore_from(src);
    if (err.empty()) toast(T(L"已还原存档（原来的存档已另存一份备份）", L"Saves restored (the previous saves were backed up)"));
    else toast(err, false);
}

// ================================================================ update check
// GET https://api.github.com/repos/<owner/repo>/releases/latest on a thread: at most once a day by itself (when
// 自动检查更新 is on) or when the row is pressed. Only the version number is read; downloading is the player's choice
// (the row opens the release page).
enum UpState { kUpIdle, kUpChecking, kUpLatest, kUpNew, kUpNoRelease, kUpFail };
std::atomic<int> g_up{kUpIdle};
std::mutex g_up_mx;
std::wstring g_up_tag;     // guarded by g_up_mx
bool g_up_manual = false;  // pressed (a toast tells the result)
int g_up_seen = kUpIdle;   // the state up_poll() last handled

std::wstring g_repo = SM2_REPO_W; // --files-job update OWNER/REPO replaces it (tests)
bool up_available() { return !g_repo.empty(); }

// Started by RecompLauncher (it sets RECOMPLAUNCHER=1 for every program it starts): it installs and updates this
// copy itself, so the launcher never checks, and the row says who keeps it up to date.
bool up_managed()
{
    static const bool managed = [] {
        wchar_t v[4] = {};
        return GetEnvironmentVariableW(L"RECOMPLAUNCHER", v, 4) == 1 && v[0] == L'1';
    }();
    return managed;
}

int ver_cmp(const std::wstring &a, const std::wstring &b) // "v1.2.3" against "1.2.4": <0, 0, >0
{
    int va[3] = {}, vb[3] = {};
    swscanf_s(a.c_str() + (a.size() && (a[0] == L'v' || a[0] == L'V')), L"%d.%d.%d", &va[0], &va[1], &va[2]);
    swscanf_s(b.c_str() + (b.size() && (b[0] == L'v' || b[0] == L'V')), L"%d.%d.%d", &vb[0], &vb[1], &vb[2]);
    for (int i = 0; i < 3; i++)
        if (va[i] != vb[i]) return va[i] < vb[i] ? -1 : 1;
    return 0;
}

bool http_get(const wchar_t *host, const std::wstring &path, std::string &body, DWORD &status)
{
    const wchar_t *ua = L"WebBug2-Launcher/" SM2_VERSION_W;
    HINTERNET s = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0); // before 8.1
    if (!s) return false;
    WinHttpSetTimeouts(s, 6000, 6000, 8000, 8000);
    bool ok = false;
    HINTERNET c = WinHttpConnect(s, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         WINHTTP_FLAG_SECURE) : nullptr;
    if (r && WinHttpAddRequestHeaders(r, L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28", (DWORD)-1L,
                                      WINHTTP_ADDREQ_FLAG_ADD) &&
        WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD len = sizeof status;
        ok = WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                 &status, &len, WINHTTP_NO_HEADER_INDEX) != 0;
        for (DWORD avail = 0; ok && WinHttpQueryDataAvailable(r, &avail) && avail && body.size() < (1u << 20);) {
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(r, chunk.data(), avail, &got)) { ok = false; break; }
            body.append(chunk.data(), got);
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}

std::string json_string(const std::string &j, const char *key) // the first "key": "value" (no escapes in a tag)
{
    std::string k = std::string("\"") + key + "\"";
    size_t p = j.find(k);
    if (p == std::string::npos) return "";
    p = j.find_first_not_of(" \t\r\n", p + k.size());
    if (p == std::string::npos || j[p] != ':') return "";
    p = j.find_first_not_of(" \t\r\n", p + 1);
    if (p == std::string::npos || j[p] != '"') return "";
    size_t e = j.find('"', p + 1);
    return e == std::string::npos ? "" : j.substr(p + 1, e - p - 1);
}

void up_thread()
{
    std::string body;
    DWORD status = 0;
    int st = kUpFail;
    std::wstring tag;
    if (http_get(L"api.github.com", L"/repos/" + g_repo + L"/releases/latest", body, status)) {
        if (status == 404) st = kUpNoRelease;
        else if (status == 200) {
            tag = setup::from_utf8(json_string(body, "tag_name"));
            if (tag.size() > 1 && tag.size() < 40) st = ver_cmp(tag, SM2_VERSION_W) > 0 ? kUpNew : kUpLatest;
        }
    }
    {
        std::lock_guard<std::mutex> l(g_up_mx);
        g_up_tag = tag;
    }
    g_up = st;
}

void up_start(bool manual)
{
    if (!up_available() || up_managed() || g_up == kUpChecking) return;
    g_up_manual = manual;
    g_up = kUpChecking;
    g_up_seen = kUpChecking;
    std::thread(up_thread).detach();
}

std::wstring release_page() { return L"https://github.com/" + g_repo + L"/releases/latest"; }

// main thread, every loop: takes a finished check's result. True when something changed (draw a frame).
bool up_poll()
{
    int st = g_up;
    if (st == g_up_seen || st == kUpChecking) return false;
    g_up_seen = st;
    std::wstring tag;
    {
        std::lock_guard<std::mutex> l(g_up_mx);
        tag = g_up_tag;
    }
    if (st == kUpLatest || st == kUpNew || st == kUpNoRelease) {
        g_set.update_last = (long long)time(nullptr);
        g_set.update_latest = setup::to_utf8(tag);
        if (!game_running()) save_settings(); // else the game owns sm2.ini now; the check runs again another day
    }
    if (st == kUpNew) toast(T(L"有新版本 ", L"New version ") + tag + T(L"（文件 › 检查更新）", L" (Files › Check for updates)"));
    else if (g_up_manual) {
        if (st == kUpLatest) toast(T(L"已是最新版本", L"Up to date"));
        else if (st == kUpNoRelease) toast(T(L"GitHub 上还没有发布版本", L"No release on GitHub yet"), false);
        else toast(T(L"无法连接 GitHub", L"Can't reach GitHub"), false);
    }
    return true;
}

std::wstring cached_new_tag() // a newer version found by an earlier check
{
    std::wstring t = setup::from_utf8(g_set.update_latest);
    return !t.empty() && ver_cmp(t, SM2_VERSION_W) > 0 ? t : L"";
}

std::wstring update_sub()
{
    if (up_managed()) return T(L"由 RecompLauncher 保持最新 · 当前 v" SM2_VERSION_W, L"RecompLauncher keeps this up to date · this is v" SM2_VERSION_W);
    if (!up_available()) return T(L"这个版本没有设定 GitHub 仓库（自行编译）", L"No GitHub repository set for this build (self-built)");
    std::wstring tag;
    {
        std::lock_guard<std::mutex> l(g_up_mx);
        tag = g_up_tag;
    }
    switch ((int)g_up) {
    case kUpChecking: return T(L"正在连接 GitHub…", L"Contacting GitHub…");
    case kUpLatest: return T(L"已是最新版本 · v" SM2_VERSION_W, L"Up to date · v" SM2_VERSION_W);
    case kUpNew: return T(L"有新版本 ", L"New version ") + tag + T(L" · 按下打开下载页", L" · press to open the download page");
    case kUpNoRelease: return T(L"GitHub 上还没有发布版本 · 当前 v" SM2_VERSION_W, L"No release on GitHub yet · this is v" SM2_VERSION_W);
    case kUpFail: return T(L"无法连接 GitHub（离线或被限制）· 按下重试", L"Can't reach GitHub (offline or blocked) · press to retry");
    }
    std::wstring t = cached_new_tag();
    if (!t.empty()) return T(L"有新版本 ", L"New version ") + t + T(L" · 按下打开下载页", L" · press to open the download page");
    std::wstring s = T(L"当前版本 v" SM2_VERSION_W, L"This is v" SM2_VERSION_W);
    if (g_set.update_last > 0) {
        time_t tt = (time_t)g_set.update_last;
        tm lt;
        if (!localtime_s(&lt, &tt)) {
            wchar_t b[48];
            swprintf(b, 48, T(L" · 上次检查 %d-%02d-%02d", L" · last checked %d-%02d-%02d"), lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
            s += b;
        }
    }
    return s;
}

void update_action()
{
    if (up_managed()) { toast(T(L"由 RecompLauncher 保持最新", L"RecompLauncher keeps this up to date")); return; }
    bool newer = g_up == kUpNew || (g_up == kUpIdle && !cached_new_tag().empty());
    if (newer) {
        if (!g_dry) ShellExecuteW(g_hwnd, L"open", release_page().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        toast(T(L"已打开下载页", L"Opened the download page"));
    } else if (!g_dry) up_start(true);
}

// ================================================================ issue report
// reports\WebBug2-report-<time>.zip: info.txt (versions, Windows, GPU, the game's state), sm2.ini, sm2.log,
// sm2.prev.log, sm2_crash.dmp. Paths in the text files are shortened to <port>, <game> and <home>, game_path is
// hidden. Explorer shows the zip, and the GitHub issue page opens for it to be attached.
struct ZipWriter { // stored entries (no compression), UTF-8 names
    FILE *f = nullptr;
    struct E {
        std::string name;
        uint32_t crc, size, off;
    };
    std::vector<E> es;
    uint16_t time_ = 0, date_ = 0;
    static uint32_t crc32(const std::string &d)
    {
        static uint32_t t[256];
        if (!t[1])
            for (uint32_t i = 0; i < 256; i++) {
                uint32_t c = i;
                for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                t[i] = c;
            }
        uint32_t c = 0xFFFFFFFFu;
        for (unsigned char b : d) c = t[(c ^ b) & 0xFF] ^ (c >> 8);
        return c ^ 0xFFFFFFFFu;
    }
    void u16(uint16_t v) { fwrite(&v, 2, 1, f); }
    void u32(uint32_t v) { fwrite(&v, 4, 1, f); }
    bool open(const std::wstring &path)
    {
        SYSTEMTIME t;
        GetLocalTime(&t);
        time_ = (uint16_t)((t.wHour << 11) | (t.wMinute << 5) | (t.wSecond / 2));
        date_ = (uint16_t)(((t.wYear - 1980) << 9) | (t.wMonth << 5) | t.wDay);
        return !_wfopen_s(&f, path.c_str(), L"wb") && f;
    }
    void add(const std::string &name, const std::string &data)
    {
        E e{name, crc32(data), (uint32_t)data.size(), (uint32_t)ftell(f)};
        u32(0x04034b50); u16(20); u16(0x0800); u16(0); u16(time_); u16(date_);
        u32(e.crc); u32(e.size); u32(e.size); u16((uint16_t)name.size()); u16(0);
        fwrite(name.data(), 1, name.size(), f);
        fwrite(data.data(), 1, data.size(), f);
        es.push_back(e);
    }
    bool close()
    {
        uint32_t cd = (uint32_t)ftell(f);
        for (const E &e : es) {
            u32(0x02014b50); u16(20); u16(20); u16(0x0800); u16(0); u16(time_); u16(date_);
            u32(e.crc); u32(e.size); u32(e.size); u16((uint16_t)e.name.size()); u16(0); u16(0); u16(0); u16(0); u32(0); u32(e.off);
            fwrite(e.name.data(), 1, e.name.size(), f);
        }
        uint32_t end = (uint32_t)ftell(f);
        u32(0x06054b50); u16(0); u16(0); u16((uint16_t)es.size()); u16((uint16_t)es.size()); u32(end - cd); u32(cd); u16(0);
        bool ok = !ferror(f);
        fclose(f);
        return ok;
    }
};

std::string read_all(const std::wstring &p, size_t limit, bool tail = true) // the last (or first) `limit` bytes
{
    std::string s;
    FILE *f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"rb") || !f) return s;
    _fseeki64(f, 0, SEEK_END);
    long long n = _ftelli64(f);
    long long from = tail && n > (long long)limit ? n - (long long)limit : 0;
    _fseeki64(f, from, SEEK_SET);
    s.resize((size_t)std::min<long long>(n - from, (long long)limit));
    s.resize(fread(s.data(), 1, s.size(), f));
    fclose(f);
    return s;
}

// replaces every `from` (ASCII case-insensitive, either slash) with `to`
void replace_path(std::string &s, const std::string &from, const std::string &to)
{
    if (from.size() < 3) return;
    auto eq = [](char a, char b) {
        if (a == '/') a = '\\';
        if (b == '/') b = '\\';
        return (a >= 'A' && a <= 'Z' ? a + 32 : a) == (b >= 'A' && b <= 'Z' ? b + 32 : b);
    };
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        size_t k = 0;
        while (k < from.size() && i + k < s.size() && eq(s[i + k], from[k])) k++;
        if (k == from.size()) { out += to; i += k; }
        else out += s[i++];
    }
    s.swap(out);
}

std::string game_dir_utf8()
{
    std::wstring x = g_xbe_path;
    size_t sl = x.find_last_of(L"\\/");
    return sl == std::wstring::npos ? "" : setup::to_utf8(x.substr(0, sl));
}

void scrub(std::string &s)
{
    wchar_t home[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH);
    std::string g = game_dir_utf8();
    if (g.size() > 3) replace_path(s, g, "<game>");   // before <port>: the game is often inside the port folder
    replace_path(s, setup::to_utf8(g_dir), "<port>");
    replace_path(s, setup::to_utf8(home), "<home>");
    wchar_t user[256] = L"";
    DWORD n = 256;
    if (GetUserNameW(user, &n) && wcslen(user) >= 3) replace_path(s, "\\" + setup::to_utf8(user) + "\\", "\\<user>\\");
}

std::string system_info()
{
    std::string s = "WebBug2 launcher " + setup::to_utf8(SM2_VERSION_W) + "\n";
    typedef LONG(WINAPI * PFN_RtlGetVersion)(OSVERSIONINFOW *);
    OSVERSIONINFOW v = {sizeof v};
    if (auto f = (PFN_RtlGetVersion)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")) f(&v);
    char b[256];
    snprintf(b, sizeof b, "Windows %lu.%lu build %lu\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    s += b;
    wchar_t cpu[128] = L"";
    DWORD cb = sizeof cpu;
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString",
                      RRF_RT_REG_SZ, nullptr, cpu, &cb))
        s += "CPU: " + setup::to_utf8(cpu) + "\n";
    MEMORYSTATUSEX m = {sizeof m};
    if (GlobalMemoryStatusEx(&m)) { snprintf(b, sizeof b, "RAM: %.1f GB\n", m.ullTotalPhys / 1073741824.0); s += b; }
    DISPLAY_DEVICEW dd = {sizeof dd};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++, dd = {sizeof dd})
        if (dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)
            s += std::string("GPU: ") + setup::to_utf8(dd.DeviceString) + (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE ? " (primary)\n" : "\n");
    snprintf(b, sizeof b, "Display: %dx%d\n", g_mon.desk_w, g_mon.desk_h);
    s += b;
    const char *xs[] = {"checking", "Spider-Man 2 (World)", "unsupported default.xbe", "missing"};
    s += std::string("Game: ") + xs[std::clamp((int)g_xbe, 0, 3)] + (g_set.game_path.empty() ? "" : " (game_path set)") + "\n";
    s += "Language patch: " + (g_ls.patch ? g_ls.patch_ver : std::string("none")) +
         ", installed: " + (g_ls.inst_ver.empty() ? std::string("none") : g_ls.inst_ver) + "\n";
    s += "game_language: " + g_set.game_language + "\n";
    for (const wchar_t *f : {L"sm2.exe", L"sm2rt.dll"}) {
        std::string h = setup::file_sha256(g_dir + L"\\" + f);
        s += setup::to_utf8(f) + ": " + (h.empty() ? std::string("missing") : h.substr(0, 16)) + "\n";
    }
    return s;
}

std::wstring write_report(std::wstring &err) // the zip's path ("" and err on failure)
{
    std::wstring dir = g_dir + L"\\reports", zip = dir + L"\\WebBug2-report-" + stamp() + L".zip";
    ZipWriter z;
    if (!setup::make_dirs(dir) || !z.open(zip)) { err = T(L"无法写入 reports 文件夹", L"Can't write to the reports folder"); return L""; }
    lang_refresh();
    std::string info = system_info();
    scrub(info);
    z.add("info.txt", info);
    std::string ini = read_all(ini_path(), 1 << 20, false);
    if (!ini.empty()) { // game_path is the player's folder: only whether it is set
        std::string out, line;
        for (size_t p = 0; p <= ini.size(); p++) {
            if (p < ini.size() && ini[p] != '\n') { line += ini[p]; continue; }
            std::string v;
            if (sm2ini::game_path_line(line.c_str(), v)) line = v.empty() ? "game_path =" : "game_path = <set>";
            out += line + (p < ini.size() ? "\n" : "");
            line.clear();
        }
        scrub(out);
        z.add("sm2.ini", out);
    }
    for (const wchar_t *name : {L"sm2.log", L"sm2.prev.log"}) {
        std::string log = read_all(g_dir + L"\\" + name, 8u << 20); // the end of a long log
        if (log.empty()) continue;
        scrub(log);
        z.add(setup::to_utf8(name), log);
    }
    std::wstring dmp = g_dir + L"\\sm2_crash.dmp";
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (GetFileAttributesExW(dmp.c_str(), GetFileExInfoStandard, &a) && !a.nFileSizeHigh && a.nFileSizeLow < (256u << 20))
        z.add("sm2_crash.dmp", read_all(dmp, a.nFileSizeLow, false));
    if (!z.close()) { err = T(L"问题报告写入失败", L"Couldn't write the problem report"); return L""; }
    return zip;
}

void make_report()
{
    if (g_dry) { toast(T(L"已生成问题报告", L"Problem report made")); return; }
    std::wstring err, zip = write_report(err);
    if (zip.empty()) { toast(err, false); return; }
    ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + zip + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    if (up_available()) {
        std::wstring url = L"https://github.com/" + g_repo + L"/issues/new?template=bug_report.yml";
        ShellExecuteW(g_hwnd, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        toast(T(L"已生成问题报告：把压缩包拖进 GitHub 问题页", L"Problem report made: drag the zip into the GitHub issue page"));
    } else toast(T(L"已生成问题报告（reports 文件夹）", L"Problem report made (reports folder)"));
}

// --files-job backup|restore|report|update ARG [--setup-log FILE]: the page's tools without the window (tests).
// restore ARG = the backup folder; update ARG = owner/repo to ask ("-" = the built-in one). Exit code 0 = done.
int files_job_cli(const std::wstring &kind, const std::wstring &arg, const std::wstring &log)
{
    std::wstring out;
    bool ok = false;
    if (kind == L"backup") {
        int files = 0;
        out = looks_like_saves(saves_dir()) ? backup_to(L"", &files) : L"";
        ok = !out.empty();
        out = ok ? out + L", " + std::to_wstring(files) + L" files" : L"no saves or cannot write backups";
    } else if (kind == L"restore") {
        out = restore_from(arg);
        ok = out.empty();
    } else if (kind == L"report") {
        std::wstring err;
        out = write_report(err);
        ok = !out.empty();
        if (!ok) out = err;
    } else if (kind == L"update") {
        if (arg != L"-") g_repo = arg;
        if (up_available() && !up_managed()) up_thread();
        const wchar_t *st[] = {L"idle", L"checking", L"latest", L"new", L"no-release", L"failed"};
        out = up_managed() ? std::wstring(L"managed by RecompLauncher (RECOMPLAUNCHER=1): not checked")
                           : std::wstring(st[std::clamp((int)g_up, 0, 5)]) + L" " + g_up_tag + L" (this build v" SM2_VERSION_W L", repo " + g_repo + L")";
        ok = up_managed() || g_up == kUpLatest || g_up == kUpNew || g_up == kUpNoRelease;
    }
    FILE *f = nullptr;
    if (!log.empty() && !_wfopen_s(&f, log.c_str(), L"w, ccs=UTF-8") && f) {
        fwprintf(f, L"%s: %s %s\n", kind.c_str(), ok ? L"ok" : L"failed", out.c_str());
        fclose(f);
    }
    return ok ? 0 : 1;
}
