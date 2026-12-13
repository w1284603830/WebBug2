// The launcher's setup, without its UI: read the player's own disc image (XDVDFS, as a redump full-disc image or a
// plain xiso), copy its files out, check the World build, and apply a language patch (made by
// l10n/tools/langpatch.py; the format is described there). Everything checks SHA-256 before and after.
#pragma once
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "ui_lang.h"

namespace setup {

// Spider-Man 2 (World) default.xbe: the build the port's address tables and the Chinese patch fit
constexpr const char *kWorldXbeSha256 = "e8353bf6d975b281a77c5f41f49bb9a05e9e82db93bfa8ba73af0c424a4313af";

struct Progress {
    std::atomic<uint64_t> done{0}, total{0};
    std::atomic<bool> cancel{false};
};

class Sha256 {
public:
    Sha256()
    {
        ok_ = BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
              BCryptCreateHash(alg_, &h_, nullptr, 0, nullptr, 0, 0) >= 0;
    }
    ~Sha256()
    {
        if (h_) BCryptDestroyHash(h_);
        if (alg_) BCryptCloseAlgorithmProvider(alg_, 0);
    }
    Sha256(const Sha256 &) = delete;
    Sha256 &operator=(const Sha256 &) = delete;
    void add(const void *p, size_t n)
    {
        const unsigned char *b = static_cast<const unsigned char *>(p);
        while (ok_ && n) {
            ULONG k = (ULONG)std::min<size_t>(n, 1u << 30);
            ok_ = BCryptHashData(h_, (PUCHAR)b, k, 0) >= 0;
            b += k;
            n -= k;
        }
    }
    std::string hex()
    {
        unsigned char d[32] = {};
        if (!ok_ || BCryptFinishHash(h_, d, 32, 0) < 0) return "";
        ok_ = false;
        char s[65];
        for (int i = 0; i < 32; i++) sprintf_s(s + 2 * i, 3, "%02x", d[i]);
        return s;
    }

private:
    BCRYPT_ALG_HANDLE alg_ = nullptr;
    BCRYPT_HASH_HANDLE h_ = nullptr;
    bool ok_ = false;
};

// A file with 64-bit positioned reads (the full-disc image is 7.8 GB).
class File {
public:
    File(const std::wstring &path, bool create = false)
    {
        h_ = create ? CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)
                    : CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    }
    ~File() { close(); }
    File(const File &) = delete;
    File &operator=(const File &) = delete;
    void close()
    {
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
    }
    bool ok() const { return h_ != INVALID_HANDLE_VALUE; }
    uint64_t size() const
    {
        LARGE_INTEGER s = {};
        return GetFileSizeEx(h_, &s) ? (uint64_t)s.QuadPart : 0;
    }
    bool read_at(uint64_t off, void *buf, uint32_t n) const
    {
        OVERLAPPED o = {};
        o.Offset = (DWORD)off;
        o.OffsetHigh = (DWORD)(off >> 32);
        DWORD got = 0;
        return ReadFile(h_, buf, n, &got, &o) && got == n;
    }
    bool write(const void *p, uint32_t n)
    {
        DWORD put = 0;
        return WriteFile(h_, p, n, &put, nullptr) && put == n;
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

inline bool exists(const std::wstring &p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
inline bool is_dir(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
inline bool make_dirs(const std::wstring &p)
{
    if (p.empty() || is_dir(p)) return true;
    size_t cut = p.find_last_of(L"\\/");
    if (cut != std::wstring::npos && cut > 2 && !make_dirs(p.substr(0, cut))) return false;
    return CreateDirectoryW(p.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}
inline std::wstring from_utf8(const std::string &s)
{
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
inline std::string to_utf8(const std::wstring &w)
{
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

// SHA-256 of a whole file ("" when it cannot be read); adds the bytes read to pr.done.
inline std::string file_sha256(const std::wstring &path, Progress *pr = nullptr)
{
    File f(path);
    if (!f.ok()) return "";
    Sha256 h;
    std::vector<unsigned char> buf(4 << 20);
    uint64_t size = f.size();
    for (uint64_t off = 0; off < size;) {
        uint32_t n = (uint32_t)std::min<uint64_t>(buf.size(), size - off);
        if (!f.read_at(off, buf.data(), n)) return "";
        h.add(buf.data(), n);
        off += n;
        if (pr) {
            pr->done += n;
            if (pr->cancel) return "";
        }
    }
    return h.hex();
}

// ---------------------------------------------------------------- XDVDFS (the Xbox disc's file system)
struct XEntry {
    std::wstring path;   // relative, '\' separated
    uint32_t sector = 0, size = 0;
    bool dir = false;
};

struct Xiso {
    std::wstring iso;
    uint64_t base = 0;   // where the game partition starts in the image
    std::vector<XEntry> entries;
    uint64_t bytes = 0;  // all files
    const XEntry *find(const std::wstring &rel) const
    {
        for (const XEntry &e : entries)
            if (!e.dir && !_wcsicmp(e.path.c_str(), rel.c_str())) return &e;
        return nullptr;
    }
};

namespace detail {
constexpr uint32_t kSector = 2048;
inline bool xiso_walk(const File &f, uint64_t base, uint32_t sector, uint32_t size, const std::wstring &prefix,
                      std::vector<XEntry> &out, int depth)
{
    if (size == 0) return true;
    if (depth > 32 || size > (64u << 20) || out.size() > 200000) return false;
    std::vector<unsigned char> d(size);
    if (!f.read_at(base + (uint64_t)sector * kSector, d.data(), size)) return false;
    std::vector<uint32_t> stack{0};
    std::vector<bool> seen(size / 4 + 1, false);
    while (!stack.empty()) {
        uint32_t off = stack.back();
        stack.pop_back();
        if (off + 14 > size || seen[off / 4]) continue;
        seen[off / 4] = true;
        uint16_t left, right;
        uint32_t sec, sz;
        memcpy(&left, &d[off], 2);
        memcpy(&right, &d[off + 2], 2);
        if (left == 0xFFFF && right == 0xFFFF) continue;   // padding
        memcpy(&sec, &d[off + 4], 4);
        memcpy(&sz, &d[off + 8], 4);
        uint8_t attr = d[off + 12], nlen = d[off + 13];
        if (off + 14 + nlen > size || nlen == 0) return false;
        std::wstring name;
        for (int i = 0; i < nlen; i++) name += (wchar_t)d[off + 14 + i]; // Latin-1
        // a name may not leave the folder it is in
        if (name == L"." || name == L".." || name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) return false;
        if (left) stack.push_back(left * 4u);
        if (right) stack.push_back(right * 4u);
        XEntry e;
        e.path = prefix.empty() ? name : prefix + L"\\" + name;
        e.sector = sec;
        e.size = sz;
        e.dir = (attr & 0x10) != 0;
        out.push_back(e);
        if (e.dir && !xiso_walk(f, base, sec, sz, e.path, out, depth + 1)) return false;
    }
    return true;
}
} // namespace detail

inline bool xiso_open(const std::wstring &iso, Xiso &x, std::wstring &err)
{
    File f(iso);
    if (!f.ok()) { err = T(L"无法打开这个文件", L"Can't open this file"); return false; }
    static const uint64_t kBases[] = {0x18300000, 0xFD90000, 0x2080000, 0}; // XGD2 (this game), XGD1, XGD3, xiso
    char magic[20];
    bool found = false;
    for (uint64_t b : kBases)
        if (f.read_at(b + 32 * detail::kSector, magic, 20) && !memcmp(magic, "MICROSOFT*XBOX*MEDIA", 20)) {
            x.base = b;
            found = true;
            break;
        }
    if (!found) { err = T(L"不是 Xbox 光盘镜像（找不到 XDVDFS）", L"Not an Xbox disc image (no XDVDFS found)"); return false; }
    uint32_t root[2];
    if (!f.read_at(x.base + 32 * detail::kSector + 20, root, 8)) { err = T(L"镜像读取失败", L"Couldn't read the image"); return false; }
    x.iso = iso;
    x.entries.clear();
    if (!detail::xiso_walk(f, x.base, root[0], root[1], L"", x.entries, 0)) { err = T(L"镜像的目录损坏", L"The image's directory is damaged"); return false; }
    std::sort(x.entries.begin(), x.entries.end(), [](const XEntry &a, const XEntry &b) { return a.path < b.path; });
    x.bytes = 0;
    uint64_t end = f.size();
    for (const XEntry &e : x.entries)
        if (!e.dir) {
            if (x.base + (uint64_t)e.sector * detail::kSector + e.size > end) { err = T(L"镜像不完整（文件超出镜像大小）", L"The image is incomplete (files run past its end)"); return false; }
            x.bytes += e.size;
        }
    return true;
}

// SHA-256 of one file inside the image.
inline std::string xiso_sha256(const Xiso &x, const XEntry &e)
{
    File f(x.iso);
    if (!f.ok()) return "";
    Sha256 h;
    std::vector<unsigned char> buf(1 << 20);
    for (uint32_t off = 0; off < e.size;) {
        uint32_t n = std::min<uint32_t>((uint32_t)buf.size(), e.size - off);
        if (!f.read_at(x.base + (uint64_t)e.sector * detail::kSector + off, buf.data(), n)) return "";
        h.add(buf.data(), n);
        off += n;
    }
    return h.hex();
}

// Copy every file of the image into out (created). pr.total should be x.bytes.
inline bool xiso_extract(const Xiso &x, const std::wstring &out, Progress &pr, std::wstring &err)
{
    File f(x.iso);
    if (!f.ok() || !make_dirs(out)) { err = T(L"无法建立资料夹 ", L"Can't create the folder ") + out; return false; }
    std::vector<unsigned char> buf(4 << 20);
    for (const XEntry &e : x.entries) {
        std::wstring dst = out + L"\\" + e.path;
        if (e.dir) {
            if (!make_dirs(dst)) { err = T(L"无法建立资料夹 ", L"Can't create the folder ") + dst; return false; }
            continue;
        }
        size_t cut = dst.find_last_of(L'\\');
        if (!make_dirs(dst.substr(0, cut))) { err = T(L"无法建立资料夹", L"Can't create a folder"); return false; }
        File o(dst, true);
        if (!o.ok()) { err = T(L"无法写入 ", L"Can't write ") + dst; return false; }
        for (uint32_t off = 0; off < e.size;) {
            if (pr.cancel) { err = T(L"已取消", L"Cancelled"); return false; }
            uint32_t n = std::min<uint32_t>((uint32_t)buf.size(), e.size - off);
            if (!f.read_at(x.base + (uint64_t)e.sector * detail::kSector + off, buf.data(), n)) { err = T(L"读取镜像失败", L"Reading the image failed"); return false; }
            if (!o.write(buf.data(), n)) { err = T(L"写入失败（磁盘空间不足？）", L"Write failed (disk full?)"); return false; }
            off += n;
            pr.done += n;
        }
    }
    return true;
}

// ---------------------------------------------------------------- an extracted copy (a folder with default.xbe)
struct FolderFile {
    std::wstring path;   // relative, '\' separated
    uint64_t size = 0;
};

// The files and folders under root (relative paths, folders before what they hold). Links are left out: a disc
// has none. False when a folder can't be read or it goes deeper than a disc can.
inline bool folder_list(const std::wstring &root, const std::wstring &rel, std::vector<FolderFile> &files,
                        std::vector<std::wstring> &dirs, uint64_t &bytes, int depth = 0)
{
    if (depth > 32) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(((rel.empty() ? root : root + L"\\" + rel) + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    do {
        std::wstring name = fd.cFileName, path = rel.empty() ? name : rel + L"\\" + name;
        if (name == L"." || name == L".." || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            dirs.push_back(path);
            ok = folder_list(root, path, files, dirs, bytes, depth + 1);
        } else {
            uint64_t size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            files.push_back({path, size});
            bytes += size;
        }
    } while (ok && FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

// Copy every file folder_list found under src into out (created). pr.total should be their bytes.
inline bool folder_copy(const std::wstring &src, const std::vector<FolderFile> &files, const std::vector<std::wstring> &dirs,
                        const std::wstring &out, Progress &pr, std::wstring &err)
{
    if (!make_dirs(out)) { err = T(L"无法建立资料夹 ", L"Can't create the folder ") + out; return false; }
    for (const std::wstring &d : dirs)
        if (!make_dirs(out + L"\\" + d)) { err = T(L"无法建立资料夹 ", L"Can't create the folder ") + out + L"\\" + d; return false; }
    std::vector<unsigned char> buf(4 << 20);
    for (const FolderFile &e : files) {
        File in(src + L"\\" + e.path), o(out + L"\\" + e.path, true);
        if (!in.ok()) { err = T(L"无法读取 ", L"Can't read ") + src + L"\\" + e.path; return false; }
        if (!o.ok()) { err = T(L"无法写入 ", L"Can't write ") + out + L"\\" + e.path; return false; }
        for (uint64_t off = 0; off < e.size;) {
            if (pr.cancel) { err = T(L"已取消", L"Cancelled"); return false; }
            uint32_t n = (uint32_t)std::min<uint64_t>(buf.size(), e.size - off);
            if (!in.read_at(off, buf.data(), n)) { err = T(L"无法读取 ", L"Can't read ") + src + L"\\" + e.path; return false; }
            if (!o.write(buf.data(), n)) { err = T(L"写入失败（磁盘空间不足？）", L"Write failed (disk full?)"); return false; }
            off += n;
            pr.done += n;
        }
    }
    return true;
}

// ---------------------------------------------------------------- language patch (l10n/tools/langpatch.py)
struct LpOp {
    uint8_t kind = 0;      // 0 COPY, 1 DATA (offset into the patch), 2 COPY with ASCII lowercase
    uint64_t at = 0, len = 0;
};
struct LpFile {
    std::string out, source;
    uint64_t source_size = 0, size = 0;
    std::string source_sha256, sha256;
    std::vector<LpOp> ops;
};
struct LangPatch {
    std::vector<unsigned char> blob;
    std::string meta;
    std::vector<LpFile> files;
    std::string field(const char *key) const // a string field of the JSON meta
    {
        std::string k = std::string("\"") + key + "\"";
        size_t p = meta.find(k);
        if (p == std::string::npos) return "";
        p = meta.find(':', p + k.size());
        size_t a = p == std::string::npos ? p : meta.find('"', p);
        size_t b = a == std::string::npos ? a : meta.find('"', a + 1);
        return a == std::string::npos || b == std::string::npos ? "" : meta.substr(a + 1, b - a - 1);
    }
    uint64_t work() const // bytes read and written by apply (progress total)
    {
        uint64_t t = 0;
        for (const LpFile &f : files) t += f.source_size + f.size;
        return t;
    }
};

inline bool lp_read(const std::wstring &path, LangPatch &p, std::wstring &err, uint64_t max_size = 256u << 20)
{
    File f(path);
    if (!f.ok()) { err = T(L"找不到语言补丁 ", L"Language patch not found: ") + path; return false; }
    uint64_t size = f.size();
    if (size < 16 || size > max_size) { err = T(L"语言补丁大小不对", L"The language patch has the wrong size"); return false; }
    p.blob.resize((size_t)size);
    if (!f.read_at(0, p.blob.data(), (uint32_t)size)) { err = T(L"语言补丁读取失败", L"Couldn't read the language patch"); return false; }
    size_t pos = 0;
    bool bad = false;
    auto take = [&](size_t n) -> const unsigned char * {
        if (bad || n > p.blob.size() - pos) { bad = true; return nullptr; }
        const unsigned char *q = &p.blob[pos];
        pos += n;
        return q;
    };
    auto u = [&](size_t n) -> uint64_t {
        const unsigned char *q = take(n);
        uint64_t v = 0;
        for (size_t i = 0; q && i < n; i++) v |= (uint64_t)q[i] << (8 * i);
        return v;
    };
    auto str = [&](size_t n) -> std::string {
        const unsigned char *q = take(n);
        return q ? std::string((const char *)q, n) : std::string();
    };
    auto hex = [&]() -> std::string {
        const unsigned char *q = take(32);
        char s[65] = "";
        for (int i = 0; q && i < 32; i++) sprintf_s(s + 2 * i, 3, "%02x", q[i]);
        return s;
    };
    if (str(8) != "SM2LPAT1") { err = T(L"不是语言补丁", L"Not a language patch"); return false; }
    p.meta = str((size_t)u(4));
    uint64_t nf = u(4);
    p.files.clear();
    for (uint64_t i = 0; i < nf && !bad && i < 64; i++) {
        LpFile lf;
        lf.out = str((size_t)u(2));
        lf.source = str((size_t)u(2));
        lf.source_size = u(8);
        lf.source_sha256 = hex();
        lf.size = u(8);
        lf.sha256 = hex();
        uint64_t nops = u(4), total = 0;
        for (uint64_t k = 0; k < nops && !bad; k++) {
            LpOp op;
            op.kind = (uint8_t)u(1);
            if (op.kind == 0 || op.kind == 2) {
                op.at = u(8);
                op.len = u(8);
                if (op.at + op.len > lf.source_size || op.at + op.len < op.at) bad = true;
            } else if (op.kind == 1) {
                op.len = u(8);
                op.at = pos;
                if (op.len > size) bad = true;
                else take((size_t)op.len);
            } else bad = true;
            if (op.len > lf.size - total) bad = true;
            total += op.len;
            lf.ops.push_back(op);
        }
        // the output path stays inside the language folder
        if (total != lf.size || lf.out.empty() || lf.out.find("..") != std::string::npos || lf.out.find(':') != std::string::npos ||
            lf.out[0] == '/' || lf.out[0] == '\\' || (lf.source.empty() && lf.source_size) ||
            lf.source.find("..") != std::string::npos || lf.source.find(':') != std::string::npos)
            bad = true;
        p.files.push_back(lf);
    }
    if (bad || pos != p.blob.size()) { err = T(L"语言补丁损坏", L"The language patch is damaged"); return false; }
    return true;
}

inline std::wstring lp_path(const std::wstring &dir, const std::string &rel)
{
    std::wstring w = from_utf8(rel);
    std::replace(w.begin(), w.end(), L'/', L'\\');
    return dir + L"\\" + w;
}

// Make out_dir (created) from game_dir's files. pr.total should be p.work().
inline bool lp_apply(const LangPatch &p, const std::wstring &game_dir, const std::wstring &out_dir, Progress &pr,
                     std::wstring &err, bool replace = true)
{
    std::vector<unsigned char> buf(4 << 20);
    for (const LpFile &lf : p.files) {
        std::wstring src_path = lf.source.empty() ? L"" : lp_path(game_dir, lf.source);
        File src(src_path.empty() ? L"NUL" : src_path);
        if (!lf.source.empty()) {
            if (!src.ok() || src.size() != lf.source_size) { err = T(L"游戏文件不对：", L"Wrong game file: ") + from_utf8(lf.source); return false; }
            std::string h = file_sha256(src_path, &pr);
            if (pr.cancel) { err = T(L"已取消", L"Cancelled"); return false; }
            if (h != lf.source_sha256) { err = T(L"游戏文件不是 World 版原档：", L"Game file is not the unmodified World version: ") + from_utf8(lf.source); return false; }
        }
        std::wstring dst = lp_path(out_dir, lf.out), tmp = dst + L".tmp";
        if (!make_dirs(dst.substr(0, dst.find_last_of(L'\\')))) { err = T(L"无法建立资料夹", L"Can't create a folder"); return false; }
        Sha256 h;
        {
            File o(tmp, true);
            if (!o.ok()) { err = T(L"无法写入 ", L"Can't write ") + tmp; return false; }
            for (const LpOp &op : lf.ops) {
                for (uint64_t k = 0; k < op.len;) {
                    if (pr.cancel) { err = T(L"已取消", L"Cancelled"); return false; }
                    uint32_t n = (uint32_t)std::min<uint64_t>(buf.size(), op.len - k);
                    const unsigned char *data;
                    if (op.kind == 0 || op.kind == 2) {
                        if (!src.read_at(op.at + k, buf.data(), n)) { err = T(L"读取游戏文件失败", L"Reading a game file failed"); return false; }
                        if (op.kind == 2) {
                            for (uint32_t j = 0; j < n; ++j)
                                if (buf[j] >= 'A' && buf[j] <= 'Z') buf[j] += 'a' - 'A';
                        }
                        data = buf.data();
                    } else data = &p.blob[(size_t)(op.at + k)];
                    if (!o.write(data, n)) { err = T(L"写入失败（磁盘空间不足？）", L"Write failed (disk full?)"); return false; }
                    h.add(data, n);
                    k += n;
                    pr.done += n;
                }
            }
        }
        if (h.hex() != lf.sha256) {
            DeleteFileW(tmp.c_str());
            err = T(L"生成的文件校验不符：", L"A built file failed its check: ") + from_utf8(lf.out);
            return false;
        }
        if (!MoveFileExW(tmp.c_str(), dst.c_str(), replace ? MOVEFILE_REPLACE_EXISTING : 0)) {
            DeleteFileW(tmp.c_str());
            err = T(L"无法写入 ", L"Can't write ") + dst;
            return false;
        }
    }
    return true;
}

// Keep custom caption tables. Builds without the patch can still run the English game.
inline bool english_needed(const std::wstring &dir)
{
    return !exists(dir + L"\\lang\\en\\SUBS_EN.bin") && exists(dir + L"\\patches\\en.sm2p");
}

// Also used by direct launches after updating a pre-caption installation.
inline bool ensure_english_captions(const std::wstring &dir, const std::wstring &game, Progress &pr, std::wstring &err)
{
    if (!english_needed(dir)) return true;
    LangPatch p;
    if (!lp_read(dir + L"\\patches\\en.sm2p", p, err, 4u << 20)) return false;
    if (p.field("language") != "en" || p.field("base_xbe_sha256") != kWorldXbeSha256 ||
        p.files.size() != 1 || p.files[0].out != "SUBS_EN.bin" || p.files[0].source != "data/packs/amalga_xb.pak" ||
        !p.files[0].size || p.files[0].size > (4u << 20)) {
        err = T(L"英文字幕补丁不匹配", L"Unexpected English caption patch");
        return false;
    }
    if (file_sha256(game + L"\\default.xbe") != kWorldXbeSha256) {
        err = T(L"英文字幕需要 World 版游戏原档", L"English captions require the original World game");
        return false;
    }
    pr.done = 0;
    pr.total = p.work();
    return lp_apply(p, game, dir + L"\\lang\\en", pr, err, false);
}

// The installed language folder's version and XBE hash (manifest.json), "" when absent.
inline std::string manifest_field(const std::wstring &lang_dir, const char *key)
{
    File f(lang_dir + L"\\manifest.json");
    if (!f.ok()) return "";
    uint64_t n = std::min<uint64_t>(f.size(), 1 << 16);
    std::string s((size_t)n, '\0');
    if (!f.read_at(0, s.data(), (uint32_t)n)) return "";
    LangPatch tmp;
    tmp.meta = s;
    return tmp.field(key);
}

} // namespace setup
