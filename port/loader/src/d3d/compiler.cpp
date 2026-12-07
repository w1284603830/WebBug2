// The HLSL compiler, found at run time (Windows 8 and newer): Windows 8.1 and 10 include d3dcompiler_47.dll, Windows
// 8.0 does not, so linking it stopped the port before it started there. Loading it lets the port also take an older
// d3dcompiler (46, or 43 from the DirectX End-User Runtime of June 2010; the port compiles vs_3_0 / ps_3_0, which
// they all support) and say what is missing instead of Windows' "DLL not found".
#include "d3d/compiler.h"

#include "common.h"
#include "perf.h"
#include <algorithm>
#include <array>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace xd3d {
namespace {

pD3DCompile g_compile;
const char *g_name;
std::string compiler_id;
std::wstring cache_dir;
using Words = std::vector<DWORD>;
using Program = std::shared_ptr<const Words>;
constexpr size_t max_program = 64 * 1024, max_entries = 768, max_bytes = 16 * 1024 * 1024;
std::mutex cache_lock;
std::unordered_map<std::string,Program> programs;
size_t cache_bytes;
struct Write { std::string key; Program code; };
std::deque<Write> pending;
bool writer_active;

std::string checksum(const std::string &key, const Words &code)
{
    std::string record = key;
    record.append(reinterpret_cast<const char *>(code.data()),code.size()*4);
    return sha256_hex(record.data(),record.size());
}
bool valid_program(const Words &code)
{
    if (code.size() < 3 || (code.front() != 0xfffe0200 && code.front() != 0xffff0200)) return false;
    for (size_t i = 1; i < code.size();) {
        DWORD token = code[i++];
        if (token == 0xffff) return i == code.size();
        if (token & 0x80000000) return false;
        size_t length = (token & 0xffff) == 0xfffe ? (token >> 16) & 0x7fff : (token >> 24) & 15;
        if (length > code.size()-i) return false;
        i += length;
    }
    return false;
}
void preload()
{
    cache_dir = g_cfg.port_dir + L"\\shader-cache-d3d9";
    WIN32_FIND_DATAW item{};
    HANDLE search = FindFirstFileW((cache_dir+L"\\*.bin").c_str(),&item);
    if (search == INVALID_HANDLE_VALUE) return;
    size_t rejected = 0;
    do {
        if (programs.size() >= max_entries || cache_bytes >= max_bytes) break;
        const std::wstring name = item.cFileName;
        if ((item.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) ||
            name.size()!=68 || name.find_first_not_of(L"0123456789abcdef")!=64) continue;
        DWORD size = item.nFileSizeLow;
        if (item.nFileSizeHigh || size <= 64 || size > 64+max_program || (size-64)%4) { ++rejected; continue; }
        FILE *f = _wfopen((cache_dir+L"\\"+name).c_str(),L"rb");
        if (!f) continue;
        std::array<char,64> sum{};
        auto code = std::make_shared<Words>((size-64)/4);
        bool ok = fread(sum.data(),1,64,f)==64 && fread(code->data(),4,code->size(),f)==code->size() && fgetc(f)==EOF;
        fclose(f);
        std::string key=narrow(name.substr(0,64));
        if (!ok || !valid_program(*code) || checksum(key,*code)!=std::string(sum.data(),sum.size())) { ++rejected; continue; }
        programs.emplace(key,code);
        cache_bytes += size-64;
    } while (FindNextFileW(search,&item));
    FindClose(search);
    logf("[shader-cache] preloaded %zu programs; discarded %zu invalid records",programs.size(),rejected);
}
void write_program(const Write &item)
{
    const std::string sum = checksum(item.key,*item.code);
    if (sum.size()!=64) return;
    CreateDirectoryW(cache_dir.c_str(),nullptr);
    const std::wstring path = cache_dir+L"\\"+widen(item.key)+L".bin";
    const std::wstring temp = path+L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
    FILE *f = _wfopen(temp.c_str(),L"wb");
    if (!f) return;
    bool ok = fwrite(sum.data(),1,64,f)==64 && fwrite(item.code->data(),4,item.code->size(),f)==item.code->size();
    if (fclose(f)==0 && ok && MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING)) return;
    DeleteFileW(temp.c_str());
}
DWORD WINAPI write_queue(void *)
{
    for (;;) {
        Write next;
        {
            std::lock_guard guard(cache_lock);
            if (pending.empty()) { writer_active=false; return 0; }
            next=std::move(pending.front());
            pending.pop_front();
        }
        write_program(next);
    }
}
void remember(const std::string &key, ID3DBlob *blob)
{
    size_t size = blob->GetBufferSize();
    if (key.size()!=64 || size>max_program || size%4) return;
    const auto *words = static_cast<const DWORD *>(blob->GetBufferPointer());
    auto code = std::make_shared<Words>(words,words+size/4);
    if (!valid_program(*code)) return;
    std::lock_guard guard(cache_lock);
    if (programs.size()>=max_entries || cache_bytes+size>max_bytes) return;
    auto &entry=programs[key];
    if (entry) cache_bytes-=entry->size()*4;
    entry=code;
    cache_bytes+=size;
    pending.push_back({key,code});
    if (!writer_active) {
        writer_active=QueueUserWorkItem(write_queue,nullptr,WT_EXECUTEDEFAULT)!=FALSE;
        if (!writer_active) pending.clear();
    }
}

} // namespace

bool compiler_load()
{
    if (g_compile) return true;
    for (const char *name : {"d3dcompiler_47.dll", "d3dcompiler_46.dll", "d3dcompiler_43.dll"}) {
        HMODULE m = LoadLibraryA(name);
        if (!m) continue;
        if ((g_compile = (pD3DCompile)GetProcAddress(m, "D3DCompile"))) {
            g_name = name;
            auto *base = reinterpret_cast<const BYTE *>(m);
            auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
            auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base+dos->e_lfanew);
            compiler_id = std::string(name)+"/"+std::to_string(nt->FileHeader.TimeDateStamp)+"/"+
                          std::to_string(nt->OptionalHeader.SizeOfImage)+"/"+std::to_string(nt->OptionalHeader.CheckSum);
            preload();
            logf("[d3d] HLSL compiler: %s", name);
            return true;
        }
    }
    return false;
}

HRESULT compile(LPCVOID src, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO *defines, ID3DInclude *include, LPCSTR entry,
                LPCSTR target, UINT flags1, UINT flags2, ID3DBlob **code, ID3DBlob **errors)
{
    if (!g_compile && !compiler_load()) return E_NOINTERFACE;
    return g_compile(src, size, name, defines, include, entry, target, flags1, flags2, code, errors);
}

HRESULT translated_shader(const std::string &source, bool pixel, const std::function<HRESULT(const DWORD *)> &create,
                          ID3DBlob **errors)
{
    const std::array<const char *,3> profiles = pixel ? std::array{"ps_2_0","ps_2_a","ps_2_b"} :
                                                        std::array{"vs_2_0","vs_2_a",(const char *)nullptr};
    constexpr UINT flags = D3DCOMPILE_OPTIMIZATION_LEVEL2;
    std::string spec = "sm2-d3d9-v1/main/"+compiler_id+"/"+std::to_string(flags);
    for (auto profile : profiles) if (profile) { spec += '/'; spec += profile; }
    spec += '\n';
    spec += source;
    const std::string key = sha256_hex(spec.data(),spec.size());
    Program cached;
    {
        std::lock_guard guard(cache_lock);
        auto it = programs.find(key);
        if (it!=programs.end()) cached=it->second;
    }
    if (cached && cached->front()==(pixel ? 0xffff0200u : 0xfffe0200u) && SUCCEEDED(create(cached->data()))) {
        perf::add_shader_hit();
        return S_OK;
    }
    perf::add_compile();
    HRESULT hr = E_FAIL;
    for (auto profile : profiles) {
        if (!profile) break;
        if (*errors) { (*errors)->Release(); *errors=nullptr; }
        ID3DBlob *code=nullptr;
        hr = compile(source.data(),source.size(),pixel ? "nv2a_psh" : "nv2a_vsh",nullptr,nullptr,
                     "main",profile,flags,0,&code,errors);
        if (SUCCEEDED(hr)) {
            hr=create(static_cast<const DWORD *>(code->GetBufferPointer()));
            if (SUCCEEDED(hr)) remember(key,code);
        }
        if (code) code->Release();
        if (SUCCEEDED(hr)) break;
    }
    return hr;
}

} // namespace xd3d
