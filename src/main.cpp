// LeviXray - mod Levi Launcher: xray ore (outline ore tembus tembok, warna sesuai ore, netherite RGB).
// Signature, offset, dan teknik render berasal dari proyek open-source BedrockTools (MIT), Minecraft Bedrock 1.26.6x arm64.
#include "signatures.hpp"

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>

#include <GLES3/gl3.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <csignal>
#include <csetjmp>
#include <sys/syscall.h>
#include <cstring>
#include <ucontext.h>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <link.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

#ifndef R_AARCH64_GLOB_DAT
#define R_AARCH64_GLOB_DAT 1025
#endif
#ifndef R_AARCH64_JUMP_SLOT
#define R_AARCH64_JUMP_SLOT 1026
#endif

namespace {

// ============================== offset (1.26.6x) ==============================
// offset diperbarui ke 1.26.71 (nilai lama 1.26.6x ada di komentar)
constexpr size_t kActorStateVector = 0x230;   // lama 0x228
constexpr size_t kActorRotation = 0x240;      // lama 0x238
constexpr size_t kActorDimension = 0x1E0;
constexpr size_t kDimensionBlockSource = 208;
constexpr size_t kLevelRendererPlayer = 0x440; // lama 0x430
constexpr size_t kCamPos = 0x61C;              // lama 0x614
constexpr size_t kSelectionBoxMaterial = 0x1090;     // baru: dipakai BedrockTools untuk garis tembus tembok
constexpr size_t kSelectionOverlayMaterial = 0x1030; // lama 0x10A0 (tidak dipakai lagi)
constexpr size_t kScreenColorHolder = 0x30;
constexpr size_t kScreenTessellator = 0xB0;
constexpr size_t kShaderColorDirty = 0x10;
constexpr size_t kMaterialGroupOffset = 32;
constexpr size_t kVtMaterialGroupGetMaterial = 2;
constexpr size_t kBlockType = 0x68;
constexpr size_t kBlockTypeNameInfo = 0x88;
constexpr size_t kNameInfoFullName = 0x40;
constexpr size_t kHashedStringStr = 0x8;

struct Vec3 { float x, y, z; };
struct BlockPos { int x, y, z; };
struct Box { Vec3 mn, mx; };

// pointer masuk akal? (buang tag byte atas Android, tolak null / nilai kecil / di luar ruang alamat)
inline bool okPtr(uintptr_t p) {
    const uintptr_t a = p & 0x00FFFFFFFFFFFFFFULL;
    return a >= 0x10000 && a < 0x0001000000000000ULL && (a & 3) == 0;
}

// ============================== ore ==============================
enum Ore : int { OCoal = 0, OIron, OCopper, OGold, ORedstone, OLapis, ODiamond, OEmerald, OQuartz, ODebris, OreCount };

// ============================== config ==============================
struct Config {
    bool master = true;         // toggle dari Mod Menu
    bool active = true;         // toggle dari keybind
    bool show[OreCount] = {true, true, true, true, true, true, true, true, true, true};
    bool rainbowDebris = true;  // netherite (ancient debris) warna RGB berputar
    bool useQuads = false;      // pita solid (coba-coba); mati = garis (terbukti tembus tembok)
    int blockRange = 48;        // radius horizontal scan
    int verticalRange = 32;     // radius vertikal scan
    int lineWidth = 3;          // ketebalan outline (px)
    int scanBudgetMs = 2;       // jatah waktu scan per frame (ms)
    int maxTargets = 400;       // maksimal ore yang digambar per frame
    int rainbowSpeed = 40;      // kecepatan RGB
    int keybind = 0;
    uint32_t color[OreCount] = {
        0xFF4A4A4A,   // coal
        0xFFD8AF93,   // iron
        0xFFE77C56,   // copper
        0xFFFCEE4B,   // gold
        0xFFFF1A1A,   // redstone
        0xFF3B5BDB,   // lapis
        0xFF5DECF5,   // diamond
        0xFF17DD62,   // emerald
        0xFFEDE6DD,   // nether quartz
        0xFFFFFFFF,   // ancient debris (diganti RGB)
    };
} g;

bool enabled() { return g.master && g.active; }

struct OreInfo { const char* key; const char* label; };
const OreInfo kOres[OreCount] = {
    {"Coal", "Coal"}, {"Iron", "Iron"}, {"Copper", "Copper"}, {"Gold", "Gold (+Nether Gold)"}, {"Redstone", "Redstone"},
    {"Lapis", "Lapis"}, {"Diamond", "Diamond"}, {"Emerald", "Emerald"}, {"Quartz", "Nether Quartz"},
    {"Debris", "Netherite (Ancient Debris)"},
};

struct IntOpt { const char* key; const char* label; int* p; int mn, mx; };
const IntOpt kInts[] = {
    {"lineWidth", "Ketebalan outline", &g.lineWidth, 1, 12},
    {"blockRange", "Jarak scan horizontal", &g.blockRange, 8, 200},
    {"verticalRange", "Jarak scan vertikal", &g.verticalRange, 4, 100},
    {"maxTargets", "Maks ore digambar", &g.maxTargets, 50, 1000},
    {"scanBudgetMs", "Jatah scan (ms/frame)", &g.scanBudgetMs, 1, 30},
    {"rainbowSpeed", "Kecepatan RGB netherite", &g.rainbowSpeed, 5, 200},
};

std::string g_configPath;
std::mutex g_cfgMutex;
std::atomic_bool s_cfgDirty{false};

std::string colorToHex(uint32_t c) {
    char b[12];
    snprintf(b, sizeof(b), "#%08X", c);
    return b;
}

void saveConfigNow() {
    std::lock_guard lk(g_cfgMutex);
    if (g_configPath.empty()) return;
    nlohmann::json j;
    j["masterEnabled"] = g.master;
    j["keybindActive"] = g.active;
    j["keybind"] = g.keybind;
    j["rainbowDebris"] = g.rainbowDebris;
    j["useQuads"] = g.useQuads;
    for (int i = 0; i < OreCount; ++i) {
        j[std::string("show") + kOres[i].key] = g.show[i];
        j[std::string("color") + kOres[i].key] = colorToHex(g.color[i]);
    }
    for (auto& o : kInts) j[o.key] = *o.p;
    try {
        std::filesystem::path p(g_configPath);
        std::filesystem::create_directories(p.parent_path());
        std::ofstream(p, std::ios::trunc) << j.dump(2);
    } catch (...) {}
}
void saveConfig() { s_cfgDirty = true; }   // ditunda (debounce) supaya geser slider tidak bikin lag

void loadConfig() {
    std::lock_guard lk(g_cfgMutex);
    try {
        std::ifstream in(g_configPath);
        if (!in) return;
        nlohmann::json j;
        in >> j;
        g.master = j.value("masterEnabled", g.master);
        g.active = j.value("keybindActive", g.active);
        g.keybind = j.value("keybind", g.keybind);
        g.rainbowDebris = j.value("rainbowDebris", g.rainbowDebris);
        g.useQuads = j.value("useQuads", g.useQuads);
        for (int i = 0; i < OreCount; ++i) {
            g.show[i] = j.value(std::string("show") + kOres[i].key, g.show[i]);
            std::string ck = std::string("color") + kOres[i].key;
            if (j.contains(ck) && j[ck].is_string()) {
                std::string s = j[ck].get<std::string>();
                if (s.size() > 1 && s[0] == '#') g.color[i] = (uint32_t)std::stoul(s.substr(1), nullptr, 16);
            }
        }
        for (auto& o : kInts) *o.p = std::clamp(j.value(o.key, *o.p), o.mn, o.mx);
    } catch (...) {}
}

// ============================== fungsi game ==============================
typedef void (*Tess_begin_t)(void*, void*, int, int, int);
typedef void (*Tess_color_t)(void*, float, float, float, float);
typedef void (*Tess_vertex_t)(void*, float, float, float);
typedef void (*RenderMesh_t)(void*, void*, void*, char*);
typedef void* (*GetBlock_t)(void*, const BlockPos&);

Tess_begin_t s_begin = nullptr;
Tess_color_t s_color = nullptr;
Tess_vertex_t s_vertex = nullptr;
RenderMesh_t s_renderMesh = nullptr;
GetBlock_t s_getBlock = nullptr;
uintptr_t s_matGroup = 0;

void (*s_renderLevelOrig)(void*, void*, void*) = nullptr;
void (*s_tickOrig)(void*) = nullptr;

void* g_player = nullptr;
Vec3 g_playerPos{0, 0, 0};
uintptr_t g_addr[9] = {};

// ============================== jejak tahap + penangkap crash + pelindung ==============================
// Menulis tahap terakhir ke trace.txt (folder config mod). Kalau game crash, baris terakhir = lokasi masalah.
// PELINDUNG: kalau kode mod sendiri kena SIGSEGV/SIGBUS (pointer salah, offset geser, dsb), kita lompat balik
// (siglongjmp) dan mematikan mod, jadi game TIDAK ikut crash. Lokasinya dicatat di trace.txt.
int g_traceFd = -1;
struct sigaction g_oldSig[4];
const int kSigs[4] = {SIGSEGV, SIGBUS, SIGILL, SIGABRT};
const char* volatile g_stage = "init";
std::atomic_bool s_dead{false};            // true = mod dimatikan karena fault

void trace(const char* msg) {
    if (g_traceFd < 0) return;
    char buf[200];
    int n = snprintf(buf, sizeof(buf), "%s\n", msg);
    if (n > 0) (void)!write(g_traceFd, buf, (size_t)n);
}
void traceOnce(bool& flag, const char* msg) { if (!flag) { flag = true; trace(msg); } }

struct FaultGuard { sigjmp_buf buf; std::atomic<pid_t> tid{0}; };
FaultGuard g_gTick, g_gRender;
inline pid_t selfTid() { return (pid_t)syscall(SYS_gettid); }

// jalankan fn(arg); false kalau fn kena fault (dan kita sudah lompat balik)
bool runGuarded(FaultGuard& gd, void (*fn)(void*), void* arg) {
    gd.tid.store(selfTid());
    if (sigsetjmp(gd.buf, 0) == 0) {
        fn(arg);
        gd.tid.store(0);
        return true;
    }
    gd.tid.store(0);
    return false;
}

void crashHandler(int sig, siginfo_t* info, void* uc) {
    char buf[320];
    uintptr_t pc = 0, lr = 0;
#if defined(__aarch64__)
    auto* ctx = static_cast<ucontext_t*>(uc);
    pc = (uintptr_t)ctx->uc_mcontext.pc;
    lr = (uintptr_t)ctx->uc_mcontext.regs[30];
#endif
    auto where = [](uintptr_t a, char* out, size_t cap) {
        Dl_info di;
        if (a && dladdr((void*)a, &di) && di.dli_fname)
            snprintf(out, cap, "%s+0x%lx", std::strrchr(di.dli_fname, '/') ? std::strrchr(di.dli_fname, '/') + 1 : di.dli_fname,
                     (unsigned long)(a - (uintptr_t)di.dli_fbase));
        else snprintf(out, cap, "?");
    };
    char w1[96], w2[96];
    where(pc, w1, sizeof(w1));
    where(lr, w2, sizeof(w2));

    if (sig == SIGSEGV || sig == SIGBUS) {
        const pid_t t = selfTid();
        FaultGuard* gd = g_gTick.tid.load() == t ? &g_gTick : (g_gRender.tid.load() == t ? &g_gRender : nullptr);
        if (gd) {
            int n = snprintf(buf, sizeof(buf), "FAULT di kode mod (ditahan, game tidak crash) stage=%s sig=%d fault=%p pc=%s lr=%s -> mod dimatikan\n",
                             g_stage, sig, info ? info->si_addr : nullptr, w1, w2);
            if (g_traceFd >= 0 && n > 0) (void)!write(g_traceFd, buf, (size_t)n);
            s_dead.store(true);
            gd->tid.store(0);
            siglongjmp(gd->buf, 1);
        }
    }
    int n = snprintf(buf, sizeof(buf), "CRASH sig=%d fault=%p pc=%s lr=%s stage=%s\n", sig, info ? info->si_addr : nullptr, w1, w2, g_stage);
    if (g_traceFd >= 0 && n > 0) (void)!write(g_traceFd, buf, (size_t)n);
    for (int i = 0; i < 4; ++i)                       // kembalikan handler asli lalu biarkan crash berjalan normal
        if (kSigs[i] == sig) sigaction(sig, &g_oldSig[i], nullptr);
}

void installHandler(int i) {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crashHandler;
    sa.sa_flags = SA_SIGINFO | SA_NODEFER | SA_ONSTACK;   // NODEFER: sinyal tidak terblokir setelah siglongjmp
    sigemptyset(&sa.sa_mask);
    sigaction(kSigs[i], &sa, &g_oldSig[i]);
}

// game bisa memasang handler-nya sendiri SETELAH mod load -> pasang ulang kalau tertimpa
void ensureCrashHandlers() {
    for (int i = 0; i < 4; ++i) {
        struct sigaction cur;
        if (sigaction(kSigs[i], nullptr, &cur) != 0) continue;
        if ((cur.sa_flags & SA_SIGINFO) && cur.sa_sigaction == crashHandler) continue;
        installHandler(i);
    }
}

void installCrashLogger() {
    if (g_configPath.empty() || g_traceFd >= 0) return;
    try {
        auto p = std::filesystem::path(g_configPath).parent_path();
        std::filesystem::create_directories(p);
        g_traceFd = open((p / "trace.txt").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    } catch (...) {}
    for (int i = 0; i < 4; ++i) installHandler(i);
    trace("trace dimulai (LeviXray, target 1.26.71)");
}

std::atomic<long long> s_lastTickMs{0};   // kapan tick pemain terakhir (deteksi keluar world / loading)
long long s_worldSince = 0;               // kapan world mulai stabil
bool s_tFirstTick = false, s_tFirstRender = false, s_tWarm = false, s_tScan = false, s_tDraw = false;
long long nowMsSteady() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ============================== material ==============================
struct HashedStr {
    uint64_t hash;
    std::string str;
    mutable const HashedStr* last;
    explicit HashedStr(const char* s) : str(s), last(nullptr) {
        uint64_t h = 0xCBF29CE484222325ULL;
        for (char c : str) h = (uint64_t)(unsigned char)c ^ (0x100000001B3ULL * h);
        hash = str.empty() ? 0 : h;
    }
};
struct MatPtr {
    void* d[2]{nullptr, nullptr};
    MatPtr() = default;
    MatPtr(const MatPtr&) = delete;
    MatPtr& operator=(const MatPtr&) = delete;
    MatPtr(MatPtr&& o) noexcept : d{o.d[0], o.d[1]} { o.d[0] = o.d[1] = nullptr; }
    MatPtr& operator=(MatPtr&& o) noexcept { d[0] = o.d[0]; d[1] = o.d[1]; o.d[0] = o.d[1] = nullptr; return *this; }
    explicit operator bool() const { return d[0] != nullptr; }
};
MatPtr s_mat;

typedef void (*GetMaterial_t)(MatPtr*, void*, const HashedStr*);
GetMaterial_t s_getMatFn = nullptr;

uintptr_t resolveADRP(uint32_t* insns, size_t count, uint32_t reg) {
    for (size_t i = 0; i < count; i++) {
        uint32_t insn = insns[i];
        if ((insn & 0x1F) != reg) continue;
        if ((insn & 0x9F000000) == 0x90000000) {
            uintptr_t page = ((uintptr_t)&insns[i] & ~0xFFFULL)
                + ((int64_t)((uint64_t)(((insn >> 3) & 0x1FFFFC) | ((insn >> 29) & 3)) << 43) >> 31);
            for (size_t j = i + 1; j < count; j++) {
                uint32_t add = insns[j];
                if ((add & 0xFF000000) == 0x91000000 && ((add >> 5) & 0x1F) == reg && (add & 0x1F) == reg) {
                    uint32_t imm12 = (add >> 10) & 0xFFF;
                    if (add & 0x400000) imm12 <<= 12;
                    return page + imm12;
                }
                if ((add & 0x1F) == reg) break;
            }
        }
    }
    return 0;
}

MatPtr getMaterial(const char* name) {
    MatPtr out;
    if (!s_matGroup || !s_getMatFn) return out;
    HashedStr hs(name);
    s_getMatFn(&out, (void*)s_matGroup, &hs);   // 1.26.71: fungsi (MaterialPtr* out, group, nama), sama seperti BedrockTools
    return out;
}

std::byte* g_scHolder = nullptr;   // dipakai untuk memulihkan warna shader kalau terjadi fault
float g_scSaved[4]{};

class ScopedShaderColor {
public:
    explicit ScopedShaderColor(void* screenContext) {
        if (!screenContext) return;
        mHolder = *reinterpret_cast<std::byte**>(static_cast<std::byte*>(screenContext) + kScreenColorHolder);
        if (!okPtr((uintptr_t)mHolder)) { mHolder = nullptr; return; }
        std::memcpy(mSaved, mHolder, sizeof(mSaved));
        std::memcpy(g_scSaved, mSaved, sizeof(g_scSaved));
        g_scHolder = mHolder;
        const float white[4] = {1, 1, 1, 1};
        std::memcpy(mHolder, white, sizeof(white));
        mHolder[kShaderColorDirty] = std::byte{1};
    }
    ~ScopedShaderColor() {
        if (!mHolder) return;
        std::memcpy(mHolder, mSaved, sizeof(mSaved));
        mHolder[kShaderColorDirty] = std::byte{1};
        g_scHolder = nullptr;
    }
    explicit operator bool() const { return mHolder != nullptr; }
    ScopedShaderColor(const ScopedShaderColor&) = delete;
    ScopedShaderColor& operator=(const ScopedShaderColor&) = delete;
private:
    std::byte* mHolder = nullptr;
    float mSaved[4]{};
};

// ============================== hook GL: tembus tembok + tebal ==============================
// Game menunda draw call ke GL, jadi flag per-frame tidak bisa dipakai.
// Solusi: semua draw garis (GL_LINES/LINE_STRIP/LINE_LOOP) digambar tanpa depth test selagi ESP aktif.
// Semua jalur draw di-hook: glDrawElements/glDrawArrays (import) dan varian instanced (eglGetProcAddress).
std::atomic_bool s_overrideLines{false};
float s_hwWidth = 1.f;       // lebar garis hardware
float s_hwMax = 1.f;
std::atomic<unsigned> s_cntLines{0}, s_cntOther{0};
std::atomic<unsigned> s_cntApi[6]{};   // draw garis per jalur: elems, arrays, elemsInst, arraysInst, elemsInstOES, arraysInstOES
bool s_patchElements = false, s_patchArrays = false, s_patchEgl = false;
bool s_hookedInst[4] = {false, false, false, false};

typedef void (*DrawElements_t)(GLenum, GLsizei, GLenum, const void*);
typedef void (*DrawArrays_t)(GLenum, GLint, GLsizei);
typedef void (*DrawElementsInst_t)(GLenum, GLsizei, GLenum, const void*, GLsizei);
typedef void (*DrawArraysInst_t)(GLenum, GLint, GLsizei, GLsizei);

DrawElements_t s_glDrawElementsOrig = nullptr;
DrawArrays_t s_glDrawArraysOrig = nullptr;
DrawElementsInst_t s_glDrawElementsInstOrig = nullptr, s_glDrawElementsInstOesOrig = nullptr;
DrawArraysInst_t s_glDrawArraysInstOrig = nullptr, s_glDrawArraysInstOesOrig = nullptr;
void* (*s_eglGpaOrig)(const char*) = nullptr;

inline bool isLineMode(GLenum m) { return m == GL_LINES || m == 2 /*LINE_LOOP*/ || m == 3 /*LINE_STRIP*/; }

struct GlOverride {
    GLboolean depth = GL_FALSE;
    GLfloat prevWidth = 1.f;
    bool widthSet = false;
    GlOverride() {
        depth = glIsEnabled(GL_DEPTH_TEST);
        if (depth) glDisable(GL_DEPTH_TEST);
        if (s_hwWidth > 1.f) {
            glGetFloatv(GL_LINE_WIDTH, &prevWidth);
            glLineWidth(s_hwWidth);
            widthSet = true;
        }
    }
    ~GlOverride() {
        if (widthSet) glLineWidth(prevWidth);
        if (depth) glEnable(GL_DEPTH_TEST);
    }
};

#define ESP_COUNT(api, mode) do { if (isLineMode(mode)) { s_cntLines.fetch_add(1, std::memory_order_relaxed); \
    s_cntApi[api].fetch_add(1, std::memory_order_relaxed); } else s_cntOther.fetch_add(1, std::memory_order_relaxed); } while (0)

void hkDrawElements(GLenum mode, GLsizei count, GLenum type, const void* idx) {
    ESP_COUNT(0, mode);
    if (isLineMode(mode) && s_overrideLines.load(std::memory_order_relaxed)) {
        GlOverride o; s_glDrawElementsOrig(mode, count, type, idx);
    } else s_glDrawElementsOrig(mode, count, type, idx);
}
void hkDrawArrays(GLenum mode, GLint first, GLsizei count) {
    ESP_COUNT(1, mode);
    if (isLineMode(mode) && s_overrideLines.load(std::memory_order_relaxed)) {
        GlOverride o; s_glDrawArraysOrig(mode, first, count);
    } else s_glDrawArraysOrig(mode, first, count);
}
void hkDrawElementsInst(GLenum mode, GLsizei count, GLenum type, const void* idx, GLsizei n) {
    ESP_COUNT(2, mode);
    if (isLineMode(mode) && s_overrideLines.load(std::memory_order_relaxed)) {
        GlOverride o; s_glDrawElementsInstOrig(mode, count, type, idx, n);
    } else s_glDrawElementsInstOrig(mode, count, type, idx, n);
}
void hkDrawElementsInstOes(GLenum mode, GLsizei count, GLenum type, const void* idx, GLsizei n) {
    ESP_COUNT(4, mode);
    if (isLineMode(mode) && s_overrideLines.load(std::memory_order_relaxed)) {
        GlOverride o; s_glDrawElementsInstOesOrig(mode, count, type, idx, n);
    } else s_glDrawElementsInstOesOrig(mode, count, type, idx, n);
}
void hkDrawArraysInst(GLenum mode, GLint first, GLsizei count, GLsizei n) {
    ESP_COUNT(3, mode);
    if (isLineMode(mode) && s_overrideLines.load(std::memory_order_relaxed)) {
        GlOverride o; s_glDrawArraysInstOrig(mode, first, count, n);
    } else s_glDrawArraysInstOrig(mode, first, count, n);
}
void hkDrawArraysInstOes(GLenum mode, GLint first, GLsizei count, GLsizei n) {
    ESP_COUNT(5, mode);
    if (isLineMode(mode) && s_overrideLines.load(std::memory_order_relaxed)) {
        GlOverride o; s_glDrawArraysInstOesOrig(mode, first, count, n);
    } else s_glDrawArraysInstOesOrig(mode, first, count, n);
}

// game memuat fungsi GL ekstensi/instanced lewat eglGetProcAddress -> kita ganti pointer yang dikembalikan
void* hkEglGetProcAddress(const char* name) {
    void* p = s_eglGpaOrig ? s_eglGpaOrig(name) : nullptr;
    if (!p || !name) return p;
    if (!std::strcmp(name, "glDrawElementsInstanced")) {
        if (!s_glDrawElementsInstOrig) s_glDrawElementsInstOrig = (DrawElementsInst_t)p;
        s_hookedInst[0] = true; return (void*)hkDrawElementsInst;
    }
    if (!std::strcmp(name, "glDrawArraysInstanced")) {
        if (!s_glDrawArraysInstOrig) s_glDrawArraysInstOrig = (DrawArraysInst_t)p;
        s_hookedInst[1] = true; return (void*)hkDrawArraysInst;
    }
    if (!std::strcmp(name, "glDrawElementsInstancedOES") || !std::strcmp(name, "glDrawElementsInstancedEXT")) {
        if (!s_glDrawElementsInstOesOrig) s_glDrawElementsInstOesOrig = (DrawElementsInst_t)p;
        s_hookedInst[2] = true; return (void*)hkDrawElementsInstOes;
    }
    if (!std::strcmp(name, "glDrawArraysInstancedOES") || !std::strcmp(name, "glDrawArraysInstancedEXT")) {
        if (!s_glDrawArraysInstOesOrig) s_glDrawArraysInstOesOrig = (DrawArraysInst_t)p;
        s_hookedInst[3] = true; return (void*)hkDrawArraysInstOes;
    }
    return p;
}

struct PatchCtx { const char* lib; const char* sym; void* detour; void** orig; bool done; };

int phdrCb(dl_phdr_info* info, size_t, void* data) {
    auto* c = static_cast<PatchCtx*>(data);
    if (c->done || !info->dlpi_name || !std::strstr(info->dlpi_name, c->lib)) return 0;
    const uintptr_t base = info->dlpi_addr;
    const ElfW(Dyn)* dyn = nullptr;
    for (int i = 0; i < info->dlpi_phnum; i++)
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) { dyn = (const ElfW(Dyn)*)(base + info->dlpi_phdr[i].p_vaddr); break; }
    if (!dyn) return 0;
    auto fix = [&](uintptr_t p) { return p < base ? base + p : p; };
    const ElfW(Sym)* symtab = nullptr;
    const char* strtab = nullptr;
    const ElfW(Rela)* jmprel = nullptr; size_t pltsz = 0;
    const ElfW(Rela)* rela = nullptr; size_t relasz = 0;
    for (; dyn->d_tag != DT_NULL; ++dyn) {
        switch (dyn->d_tag) {
            case DT_SYMTAB: symtab = (const ElfW(Sym)*)fix(dyn->d_un.d_ptr); break;
            case DT_STRTAB: strtab = (const char*)fix(dyn->d_un.d_ptr); break;
            case DT_JMPREL: jmprel = (const ElfW(Rela)*)fix(dyn->d_un.d_ptr); break;
            case DT_PLTRELSZ: pltsz = dyn->d_un.d_val; break;
            case DT_RELA: rela = (const ElfW(Rela)*)fix(dyn->d_un.d_ptr); break;
            case DT_RELASZ: relasz = dyn->d_un.d_val; break;
            default: break;
        }
    }
    if (!symtab || !strtab) return 0;
    auto scan = [&](const ElfW(Rela)* r, size_t bytes) {
        if (!r) return;
        for (size_t i = 0; i < bytes / sizeof(ElfW(Rela)) && !c->done; ++i) {
            uint32_t type = ELF64_R_TYPE(r[i].r_info);
            if (type != R_AARCH64_JUMP_SLOT && type != R_AARCH64_GLOB_DAT) continue;
            uint32_t si = ELF64_R_SYM(r[i].r_info);
            if (!si || std::strcmp(strtab + symtab[si].st_name, c->sym) != 0) continue;
            void** slot = (void**)(base + r[i].r_offset);
            const long ps = sysconf(_SC_PAGESIZE);
            void* page = (void*)((uintptr_t)slot & ~((uintptr_t)ps - 1));
            if (mprotect(page, ps, PROT_READ | PROT_WRITE) != 0) continue;
            *c->orig = *slot;
            *slot = c->detour;
            mprotect(page, ps, PROT_READ);
            c->done = true;
        }
    };
    scan(jmprel, pltsz);
    scan(rela, relasz);
    return 0;
}

bool patchImport(const char* lib, const char* sym, void* detour, void** orig) {
    PatchCtx c{lib, sym, detour, orig, false};
    dl_iterate_phdr(phdrCb, &c);
    return c.done;
}

// ============================== gambar ==============================
struct CatBuf { std::vector<float> lines, qo, qf; };

// parameter render per frame
struct Rc {
    Vec3 fwd{0, 0, 1};
    float kpx = 0.0013f;   // ~ukuran 1 px di jarak 1 blok (fov 70, tinggi 1080)
    float widthPx = 3.f;
    bool quads = true;
    bool fill = false;
    int copies = 1;
    float hw = 1.f;
};

inline Vec3 cross3(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float dot3(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 add3(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 mul3(Vec3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline void pushV(std::vector<float>& v, Vec3 p) { v.push_back(p.x); v.push_back(p.y); v.push_back(p.z); }

// quad dua sisi (aman walau culling aktif)
void pushQuad2(std::vector<float>& v, Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3) {
    pushV(v, p0); pushV(v, p1); pushV(v, p2); pushV(v, p3);
    pushV(v, p3); pushV(v, p2); pushV(v, p1); pushV(v, p0);
}

// a, c relatif terhadap kamera. Pita selalu menghadap kamera dan lebarnya konstan dalam piksel layar.
void emitSeg(CatBuf& b, Vec3 a, Vec3 c, const Rc& rc) {
    Vec3 n = cross3(a, c);   // normal bidang (kamera, a, c) -> tegak lurus garis di layar
    float nl = std::sqrt(dot3(n, n));
    if (!rc.quads && (rc.copies <= 1 || nl < 1e-6f)) {
        pushV(b.lines, a); pushV(b.lines, c);
        return;
    }
    if (nl < 1e-6f) return;
    n = mul3(n, 1.f / nl);
    float za = std::max(0.3f, std::sqrt(dot3(a, a))), zc = std::max(0.3f, std::sqrt(dot3(c, c)));   // jarak ke kamera
    if (rc.quads) {
        float ha = 0.5f * rc.widthPx * rc.kpx * za, hc = 0.5f * rc.widthPx * rc.kpx * zc;
        pushQuad2(b.qo, add3(a, mul3(n, -ha)), add3(a, mul3(n, ha)), add3(c, mul3(n, hc)), add3(c, mul3(n, -hc)));
    } else {
        for (int i = 0; i < rc.copies; ++i) {
            float o = (i - (rc.copies - 1) * 0.5f) * rc.hw * rc.kpx;   // jarak antar garis = konstan di layar
            pushV(b.lines, add3(a, mul3(n, o * za)));
            pushV(b.lines, add3(c, mul3(n, o * zc)));
        }
    }
}

void emitBox(CatBuf& b, const Box& bx, Vec3 cam, const Rc& rc) {
    Vec3 mn{bx.mn.x - cam.x, bx.mn.y - cam.y, bx.mn.z - cam.z};
    Vec3 mx{bx.mx.x - cam.x, bx.mx.y - cam.y, bx.mx.z - cam.z};
    auto L = [&](Vec3 a, Vec3 c) { emitSeg(b, a, c, rc); };
    L({mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}); L({mx.x, mn.y, mn.z}, {mx.x, mn.y, mx.z});
    L({mx.x, mn.y, mx.z}, {mn.x, mn.y, mx.z}); L({mn.x, mn.y, mx.z}, {mn.x, mn.y, mn.z});
    L({mn.x, mx.y, mn.z}, {mx.x, mx.y, mn.z}); L({mx.x, mx.y, mn.z}, {mx.x, mx.y, mx.z});
    L({mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z}); L({mn.x, mx.y, mx.z}, {mn.x, mx.y, mn.z});
    L({mn.x, mn.y, mn.z}, {mn.x, mx.y, mn.z}); L({mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z});
    L({mx.x, mn.y, mx.z}, {mx.x, mx.y, mx.z}); L({mn.x, mn.y, mx.z}, {mn.x, mx.y, mx.z});

    if (rc.quads && rc.fill) {
        // hanya sisi yang menghadap kamera (kamera di titik 0)
        auto F = [&](Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3) { pushQuad2(b.qf, p0, p1, p2, p3); };
        if (mx.x < 0) F({mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z}, {mx.x, mx.y, mx.z}, {mx.x, mn.y, mx.z});
        if (mn.x > 0) F({mn.x, mn.y, mn.z}, {mn.x, mn.y, mx.z}, {mn.x, mx.y, mx.z}, {mn.x, mx.y, mn.z});
        if (mx.y < 0) F({mn.x, mx.y, mn.z}, {mn.x, mx.y, mx.z}, {mx.x, mx.y, mx.z}, {mx.x, mx.y, mn.z});
        if (mn.y > 0) F({mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}, {mx.x, mn.y, mx.z}, {mn.x, mn.y, mx.z});
        if (mx.z < 0) F({mn.x, mn.y, mx.z}, {mx.x, mn.y, mx.z}, {mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z});
        if (mn.z > 0) F({mn.x, mn.y, mn.z}, {mn.x, mx.y, mn.z}, {mx.x, mx.y, mn.z}, {mx.x, mn.y, mn.z});
    }
}


// ============================== scan ore ==============================
struct Found { BlockPos pos; int8_t ore; };    // ore = indeks Ore + 1
struct ChunkOff { int cx, cz; };
struct CacheSlot { const void* p; int8_t ore; };
CacheSlot s_cache[8192];

std::vector<ChunkOff> s_chunks;
int s_chunksR = -1;
std::vector<Found> s_shown, s_building;
void* s_region = nullptr;
bool s_scanActive = false;
BlockPos s_origin{0, 0, 0};
int s_yMin = 0, s_yMax = 0, s_rxz = 0;
size_t s_chunkIdx = 0;
int s_local = 0;
std::chrono::steady_clock::time_point s_nextScan{};

bool endsWith(const std::string& s, const char* suf) {
    size_t n = std::strlen(suf);
    return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}
bool has(const std::string& s, const char* sub) { return s.find(sub) != std::string::npos; }

int8_t classifyName(std::string s) {
    if (s.rfind("minecraft:", 0) == 0) s.erase(0, 10);
    if (s == "ancient_debris") return ODebris + 1;
    if (!endsWith(s, "_ore")) return 0;
    if (has(s, "coal")) return OCoal + 1;
    if (has(s, "iron")) return OIron + 1;
    if (has(s, "copper")) return OCopper + 1;
    if (has(s, "gold")) return OGold + 1;          // gold_ore, deepslate_gold_ore, nether_gold_ore
    if (has(s, "redstone")) return ORedstone + 1;  // termasuk lit_
    if (has(s, "lapis")) return OLapis + 1;
    if (has(s, "diamond")) return ODiamond + 1;
    if (has(s, "emerald")) return OEmerald + 1;
    if (has(s, "quartz")) return OQuartz + 1;
    return 0;
}

int8_t classifySlow(const void* block) {
    auto base = reinterpret_cast<uintptr_t>(block);
    auto type = *reinterpret_cast<uintptr_t*>(base + kBlockType);
    if (!okPtr(type)) return 0;
    auto* name = reinterpret_cast<const std::string*>(type + kBlockTypeNameInfo + kNameInfoFullName + kHashedStringStr);
    return classifyName(*name);
}

inline int8_t classify(const void* block) {
    if (!block) return 0;
    auto k = (uintptr_t)block;
    CacheSlot& slot = s_cache[((k >> 4) ^ (k >> 15)) & 8191];
    if (slot.p == block) return slot.ore;
    int8_t ore = classifySlow(block);
    slot.p = block;
    slot.ore = ore;
    return ore;
}

void resetScan() {
    s_shown.clear();
    s_building.clear();
    s_scanActive = false;
    s_chunkIdx = 0;
    s_local = 0;
    s_nextScan = {};
}

// urutan chunk dari yang terdekat ke terjauh
void ensureChunks(int rxz) {
    const int rc = rxz / 16 + 2;
    if (rc == s_chunksR && !s_chunks.empty()) return;
    s_chunksR = rc;
    s_chunks.clear();
    for (int cz = -rc; cz <= rc; ++cz)
        for (int cx = -rc; cx <= rc; ++cx)
            if (cx * cx + cz * cz <= rc * rc) s_chunks.push_back({cx, cz});
    std::sort(s_chunks.begin(), s_chunks.end(), [](const ChunkOff& a, const ChunkOff& b) {
        return a.cx * a.cx + a.cz * a.cz < b.cx * b.cx + b.cz * b.cz;
    });
    s_scanActive = false;
}

void stepScan(void* region, const BlockPos& center, int rxz, int ry, long budgetUs) {
    using clk = std::chrono::steady_clock;
    if (region != s_region) { resetScan(); s_region = region; }
    const auto t0 = clk::now();
    if (!s_scanActive) {
        if (t0 < s_nextScan) return;       // jeda antar siklus scan -> hemat CPU
        ensureChunks(rxz);
        s_origin = center;
        s_rxz = rxz;
        s_yMin = std::max(-64, center.y - ry);
        s_yMax = std::min(319, center.y + ry);
        s_chunkIdx = 0;
        s_local = 0;
        s_building.clear();
        s_scanActive = true;
    }
    const int H = s_yMax - s_yMin + 1;
    if (H <= 0) { s_scanActive = false; return; }
    const int perChunk = H * 256;
    const int pcx = s_origin.x >> 4, pcz = s_origin.z >> 4;
    const long r2 = (long)s_rxz * s_rxz;
    const auto budget = std::chrono::microseconds(budgetUs);
    unsigned n = 0;
    bool out = false;
    while (!out && s_chunkIdx < s_chunks.size()) {
        const ChunkOff& co = s_chunks[s_chunkIdx];
        const int baseX = (pcx + co.cx) * 16, baseZ = (pcz + co.cz) * 16;
        while (s_local < perChunk) {
            const int i = s_local++;
            const int wx = baseX + (i & 15), wz = baseZ + ((i >> 4) & 15);
            const long dx = wx - s_origin.x, dz = wz - s_origin.z;
            if (dx * dx + dz * dz <= r2) {
                BlockPos bp{wx, s_yMin + (i >> 8), wz};
                int8_t ore = classify(s_getBlock(region, bp));
                if (ore) s_building.push_back({bp, ore});
            }
            if ((++n & 255) == 0 && clk::now() - t0 > budget) { out = true; break; }
        }
        if (!out) { ++s_chunkIdx; s_local = 0; }
    }
    if (!out && s_chunkIdx >= s_chunks.size()) {
        s_shown.swap(s_building);
        s_building.clear();
        s_scanActive = false;
        s_nextScan = clk::now() + std::chrono::milliseconds(1500);
    }
}

// ============================== render ==============================
bool s_glInit = false;
std::chrono::steady_clock::time_point s_lastFrame{}, s_lastStatus{}, s_lastCfgWrite{};
CatBuf s_bufs[OreCount];
MatPtr s_matUi;

void hsvToRgb(float h, float& r, float& g2, float& b) {
    h -= std::floor(h);
    float x = h * 6.f;
    int i = (int)x;
    float f = x - i, q = 1.f - f;
    switch (i % 6) {
        case 0: r = 1; g2 = f; b = 0; break;
        case 1: r = q; g2 = 1; b = 0; break;
        case 2: r = 0; g2 = 1; b = f; break;
        case 3: r = 0; g2 = q; b = 1; break;
        case 4: r = f; g2 = 0; b = 1; break;
        default: r = 1; g2 = 0; b = q; break;
    }
}

void writeStatus() {
    if (g_configPath.empty()) return;
    try {
        auto p = std::filesystem::path(g_configPath).parent_path() / "status.txt";
        std::ofstream o(p, std::ios::trunc);
        o << "patch glDrawElements: " << s_patchElements << "\n"
          << "patch glDrawArrays: " << s_patchArrays << "\n"
          << "patch eglGetProcAddress: " << s_patchEgl << "\n"
          << "hwLineWidthMax: " << s_hwMax << "\n"
          << "line draws: " << s_cntLines.load() << " other: " << s_cntOther.load() << "\n"
          << "mode quad: " << g.useQuads << " ui_fill_color: " << (bool)s_matUi << "\n"
          << "ore ditemukan: " << (s_shown.size() + s_building.size()) << "\n"
          << "sig ok: tick=" << (g_addr[0] != 0) << " renderLevel=" << (g_addr[1] != 0)
          << " tess=" << (g_addr[2] && g_addr[3] && g_addr[4]) << " mesh=" << (g_addr[5] != 0)
          << " getBlock=" << (g_addr[7] != 0) << " getMaterial=" << (g_addr[8] != 0) << "\n"
          << "mod dimatikan karena fault: " << s_dead.load() << "\n";
    } catch (...) {}
}

void renderBody(void* self, void* screenContext) {
    using clk = std::chrono::steady_clock;
    g_stage = "render:awal";

    if (!enabled() || !g_player) { s_overrideLines.store(false); return; }
    traceOnce(s_tFirstRender, "renderLevel pertama");
    {
        // tunggu world stabil: tick pemain harus masih berjalan, lalu tahan 4 detik sebelum scan/gambar
        const long long t = nowMsSteady();
        const long long gap = t - s_lastTickMs.load(std::memory_order_relaxed);
        if (gap > 700) {
            // tick macet (lag / loading / pause): berhenti menggambar sementara, tapi hasil scan JANGAN dibuang
            s_overrideLines.store(false);
            if (gap > 3000) { s_worldSince = 0; resetScan(); }   // benar-benar keluar world -> mulai dari awal
            return;
        }
        if (s_worldSince == 0) s_worldSince = t;
        if (t - s_worldSince < 4000) { s_overrideLines.store(false); return; }
        traceOnce(s_tWarm, "world stabil, mulai scan dan gambar");
    }
    if (!s_begin || !s_color || !s_vertex || !s_renderMesh || !s_getBlock) return;
    if (!okPtr((uintptr_t)screenContext) || !okPtr((uintptr_t)self)) return;

    const auto now = clk::now();
    const long dtRaw = s_lastFrame.time_since_epoch().count() == 0 ? 16
        : (long)std::chrono::duration_cast<std::chrono::milliseconds>(now - s_lastFrame).count();
    s_lastFrame = now;
    static float s_dtEma = 16.f;
    s_dtEma = s_dtEma * 0.92f + (float)std::min(dtRaw, 200L) * 0.08f;
    const long dtMs = (long)s_dtEma;      // hanya untuk jatah waktu scan, TIDAK dipakai untuk jumlah ore yang digambar

    if (s_cfgDirty && now - s_lastCfgWrite > std::chrono::seconds(1)) {
        s_cfgDirty = false;
        s_lastCfgWrite = now;
        saveConfigNow();
    }
    if (now - s_lastStatus > std::chrono::seconds(5)) { s_lastStatus = now; writeStatus(); }

    uintptr_t tessPtr = *(uintptr_t*)((uintptr_t)screenContext + kScreenTessellator);
    if (!okPtr(tessPtr)) return;
    void* tess = (void*)tessPtr;

    uintptr_t lrp = *(uintptr_t*)((uintptr_t)self + kLevelRendererPlayer);
    if (!okPtr(lrp)) return;
    Vec3 cam{*(float*)(lrp + kCamPos), *(float*)(lrp + kCamPos + 4), *(float*)(lrp + kCamPos + 8)};

    // material garis: sama seperti BedrockTools 1.26.71 (selection box material milik LevelRendererPlayer)
    void* matLines = nullptr;
    {
        std::byte* sel = reinterpret_cast<std::byte*>(lrp) + kSelectionBoxMaterial;
        if (*reinterpret_cast<void**>(sel)) matLines = sel;
    }
    if (!matLines) {
        if (!s_mat && s_matGroup) s_mat = getMaterial("selection_box");   // cadangan
        if (s_mat) matLines = (void*)&s_mat;
    }
    if (!s_matUi && s_matGroup && g.useQuads) s_matUi = getMaterial("ui_fill_color");
    if (!matLines) return;

    if (!s_glInit) {
        GLfloat r[2] = {1.f, 1.f};
        glGetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, r);
        s_hwMax = r[1] >= 1.f ? r[1] : 1.f;
        s_glInit = true;
        writeStatus();
    }

    ScopedShaderColor shaderColor(screenContext);
    if (!shaderColor) return;

    const bool quads = g.useQuads && (bool)s_matUi;
    Rc rc;
    rc.quads = quads;
    rc.fill = false;                         // xray ore: hanya outline
    rc.widthPx = (float)g.lineWidth;
    if (quads) {
        s_hwWidth = 1.f;
        s_overrideLines.store(false, std::memory_order_relaxed);
    } else {
        rc.hw = std::clamp((float)g.lineWidth, 1.f, std::min(s_hwMax, 8.f));
        rc.copies = std::clamp((int)std::ceil(g.lineWidth / rc.hw), 1, s_hwMax > 1.5f ? 3 : 5);
        s_hwWidth = rc.hw;
        s_overrideLines.store(true, std::memory_order_relaxed);   // garis digambar tanpa depth test = tembus tembok
    }

    for (auto& b : s_bufs) { b.lines.clear(); b.qo.clear(); b.qf.clear(); }

    uintptr_t dim = *(uintptr_t*)((uintptr_t)g_player + kActorDimension);
    if (!okPtr(dim)) return;
    uintptr_t region = *(uintptr_t*)(dim + kDimensionBlockSource);
    if (!okPtr(region)) return;

    bool anyOn = false;
    for (int i = 0; i < OreCount; ++i) anyOn = anyOn || g.show[i];
    if (!anyOn) { resetScan(); return; }

    const int rxz = std::clamp(g.blockRange, 8, 200), ry = std::clamp(g.verticalRange, 4, 100);
    BlockPos c{(int)std::floor(g_playerPos.x), (int)std::floor(g_playerPos.y), (int)std::floor(g_playerPos.z)};
    long budgetUs = std::clamp(g.scanBudgetMs, 1, 30) * 1000L;
    if (dtMs > 40) budgetUs = std::max(400L, budgetUs / 4);
    else if (dtMs > 28) budgetUs = std::max(600L, budgetUs / 2);
    traceOnce(s_tScan, "scan pertama");
    g_stage = "render:scan";
    stepScan((void*)region, c, rxz, ry, budgetUs);

    const float maxD = (float)rxz + 16.f;
    const float maxD2 = maxD * maxD * 1.5f;
    const size_t want = (size_t)std::clamp(g.maxTargets, 50, 1000);   // jumlah tetap, tidak ikut FPS
    constexpr float e = 0.003f;
    struct Cand { const Found* f; float d2; };
    static std::vector<Cand> cands;
    cands.clear();
    auto collect = [&](const std::vector<Found>& list) {
        for (const Found& f : list) {
            const int ore = f.ore - 1;
            if (ore < 0 || ore >= OreCount || !g.show[ore]) continue;
            float dx = f.pos.x + 0.5f - cam.x, dy = f.pos.y + 0.5f - cam.y, dz = f.pos.z + 0.5f - cam.z;
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > maxD2) continue;
            cands.push_back({&f, d2});
        }
    };
    collect(s_shown);
    if (s_shown.empty()) collect(s_building);   // scan pertama; setelah itu hasil lama tetap tampil sampai scan baru selesai
    if (cands.size() > want) {                   // ambil yang paling dekat -> pilihan stabil antar frame
        std::nth_element(cands.begin(), cands.begin() + want, cands.end(),
                         [](const Cand& x, const Cand& y) { return x.d2 < y.d2; });
        cands.resize(want);
    }
    for (const Cand& cd : cands) {
        const Found& f = *cd.f;
        float x = (float)f.pos.x, y = (float)f.pos.y, z = (float)f.pos.z;
        Box bx{{x - e, y - e, z - e}, {x + 1 + e, y + 1 + e, z + 1 + e}};
        emitBox(s_bufs[f.ore - 1], bx, cam, rc);
    }

    g_stage = "render:gambar";
    traceOnce(s_tDraw, "kirim gambar pertama ke game");
    // warna RGB netherite (berputar terus)
    const float hue = (float)std::fmod(std::chrono::duration<double>(now.time_since_epoch()).count() * (g.rainbowSpeed / 100.0), 1.0);

    constexpr size_t kBatch = 1024;   // maks vertex per draw (BedrockTools juga membatasi 1024)
    for (int i = 0; i < OreCount; ++i) {
        CatBuf& cb = s_bufs[i];
        float r, gg, b, a = 1.f;
        if (i == ODebris && g.rainbowDebris) hsvToRgb(hue, r, gg, b);
        else {
            uint32_t col = g.color[i];
            r = ((col >> 16) & 0xFF) / 255.f; gg = ((col >> 8) & 0xFF) / 255.f; b = (col & 0xFF) / 255.f;
            a = ((col >> 24) & 0xFF) / 255.f;
        }
        const std::vector<float>& src = quads ? cb.qo : cb.lines;
        const size_t total = src.size() / 3;
        if (!total) continue;
        void* mat = quads ? (void*)&s_matUi : matLines;
        const int mode = quads ? 1 /*QuadList*/ : 4 /*LineList*/;
        const float* p = src.data();
        for (size_t off = 0; off < total; off += kBatch) {
            const size_t cnt = std::min(kBatch, total - off);
            s_begin(tess, nullptr, mode, (int)cnt, 0);
            s_color(tess, r, gg, b, a);
            for (size_t k = 0; k < cnt; ++k) {
                const float* q = p + (off + k) * 3;
                s_vertex(tess, q[0], q[1], q[2]);
            }
            char pad[0x58];
            std::memset(pad, 0, sizeof(pad));
            s_renderMesh(screenContext, tess, mat, pad);
        }
    }
}

struct RenderArgs { void* self; void* sc; };
void renderThunk(void* p) { auto* a = static_cast<RenderArgs*>(p); renderBody(a->self, a->sc); }

// dipanggil setelah fault: pulihkan state game yang mungkin sempat kita ubah
void onFault(const char* where) {
    s_overrideLines.store(false);
    if (g_scHolder) {                              // kembalikan warna shader
        std::memcpy(g_scHolder, g_scSaved, sizeof(g_scSaved));
        g_scHolder[kShaderColorDirty] = std::byte{1};
        g_scHolder = nullptr;
    }
    char m[120];
    snprintf(m, sizeof(m), "mod dimatikan setelah fault di %s (stage=%s)", where, g_stage);
    trace(m);
}

void renderLevelHook(void* self, void* screenContext, void* a3) {
    if (s_renderLevelOrig) s_renderLevelOrig(self, screenContext, a3);
    if (s_dead.load(std::memory_order_relaxed)) return;
    static long long s_lastHandlerCheck = 0;
    const long long t = nowMsSteady();
    if (t - s_lastHandlerCheck > 1000) { s_lastHandlerCheck = t; ensureCrashHandlers(); }
    RenderArgs ra{self, screenContext};
    if (!runGuarded(g_gRender, renderThunk, &ra)) onFault("render");
}

void tickBody(void* actor) {
    g_stage = "tick";
    if (!okPtr((uintptr_t)actor)) return;
    uintptr_t svc = *(uintptr_t*)((uintptr_t)actor + kActorStateVector);
    if (okPtr(svc)) {
        Vec3 v = *(Vec3*)svc;
        if (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) {
            g_playerPos = v;
            g_player = actor;      // hanya dianggap pemain kalau posisinya masuk akal
        }
    }
}

void tickHook(void* actor) {
    if (s_tickOrig) s_tickOrig(actor);
    if (s_dead.load(std::memory_order_relaxed)) return;
    traceOnce(s_tFirstTick, "tick pertama");
    s_lastTickMs.store(nowMsSteady(), std::memory_order_relaxed);
    if (!runGuarded(g_gTick, tickBody, actor)) onFault("tick");
}

// ============================== menu ==============================
void registerMenu(const std::string& modId) {
    using pl::modmenu::ConfigType;
    pl::modmenu::ModuleBuilder b("levixray.Xray", "Xray Ore");
    b.description("Outline ore tembus tembok, warna sesuai ore. Netherite (ancient debris) warna RGB")
        .modId(modId)
        .defaultEnabled(g.master)
        .hideInHudEditor(true)
        .onToggle([](std::string_view, bool on) { g.master = on; if (!on) s_overrideLines.store(false); saveConfig(); })
        .onKeybind([](std::string_view, std::string_view key, bool down) {
            if (down && key == "keybind") { g.active = !g.active; saveConfig(); }
        })
        .onConfigChanged([](std::string_view, std::string_view key, std::string_view value) {
            std::string k(key), v(value);
            try {
                for (int i = 0; i < OreCount; ++i) {
                    if (k == std::string("show") + kOres[i].key) g.show[i] = (v == "true");
                    else if (k == std::string("color") + kOres[i].key && v.size() > 1 && v[0] == '#')
                        g.color[i] = (uint32_t)std::stoul(v.substr(1), nullptr, 16);
                }
                for (auto& o : kInts) if (k == o.key) *o.p = std::clamp(std::stoi(v), o.mn, o.mx);
                if (k == "rainbowDebris") g.rainbowDebris = (v == "true");
                if (k == "useQuads") g.useQuads = (v == "true");
                if (k == "keybind") g.keybind = std::stoi(v);
            } catch (...) {}
            saveConfig();
        });
    b.config("keybind", "Tombol toggle", ConfigType::Keybind, std::to_string(g.keybind));
    for (int i = 0; i < OreCount; ++i)
        b.config(std::string("show") + kOres[i].key, kOres[i].label, ConfigType::Toggle, g.show[i] ? "true" : "false");
    b.config("rainbowDebris", "Netherite warna RGB", ConfigType::Toggle, g.rainbowDebris ? "true" : "false");
    for (auto& o : kInts) b.config(o.key, o.label, ConfigType::SliderInt, std::to_string(*o.p), std::to_string(o.mn), std::to_string(o.mx));
    b.config("useQuads", "Garis solid (coba-coba, matikan kalau outline hilang)", ConfigType::Toggle, g.useQuads ? "true" : "false");
    for (int i = 0; i < OreCount; ++i)
        b.config(std::string("color") + kOres[i].key, std::string("Warna ") + kOres[i].label, ConfigType::Color, colorToHex(g.color[i]));
    (void)b.registerModule();
}

// ============================== runtime ==============================
std::atomic_bool s_enabledFlag{false}, s_resolved{false}, s_installed{false};
std::mutex s_mutex;
thread_local bool s_inDlopen = false;
void* (*s_dlopenOrig)(const char*, int) = nullptr;
std::string s_modId;

bool launcherContext() {
    int fd = open("/proc/self/cmdline", O_RDONLY);
    if (fd < 0) return false;
    char cmd[256]{};
    ssize_t n = read(fd, cmd, sizeof(cmd) - 1);
    close(fd);
    if (n <= 0) return false;
    return !std::strcmp(cmd, "org.levimc.launcher") || !std::strcmp(cmd, "org.levimc.launcher:minecraft") ||
           !std::strcmp(cmd, "com.mojang.minecraftpe");
}

bool resolveSigs() {
    std::lock_guard lk(s_mutex);
    if (s_resolved) return true;
    struct Guard { bool prev; Guard() : prev(s_inDlopen) { s_inDlopen = true; } ~Guard() { s_inDlopen = prev; } } guard;
    const char* pats[9] = {sig::NormalTick, sig::RenderLevel, sig::TessellatorBegin, sig::TessellatorColor,
                           sig::TessellatorVertex, sig::MeshHelpersRenderMeshImmediately2, sig::RenderMaterialGroupCommon,
                           sig::BlockSourceGetBlock, sig::RenderMaterialGroupGetMaterial};
    const int adj[9] = {0, 0, 0, 0, sig::kAdjTessellatorVertex, 0, 0, 0, 0};
    std::vector<std::string> v(pats, pats + 9);
    auto res = pl::memory::resolveSignatures(v, "libminecraftpe.so");
    bool any = false;
    for (int i = 0; i < 9; ++i) {
        auto it = res.find(v[i]);
        g_addr[i] = (it != res.end() && it->second) ? (uintptr_t)((intptr_t)it->second + adj[i]) : 0;
        any = any || g_addr[i];
    }
    s_resolved = any;
    return any;
}

bool installAll() {
    std::lock_guard lk(s_mutex);
    if (s_installed) return true;
    if (!s_resolved) return false;
    {
        char m[160];
        snprintf(m, sizeof(m), "installAll: sig tick=%d render=%d tess=%d mesh=%d matgrp=%d getBlock=%d getMat=%d", g_addr[0] != 0, g_addr[1] != 0,
                 g_addr[2] && g_addr[3] && g_addr[4], g_addr[5] != 0, g_addr[6] != 0, g_addr[7] != 0, g_addr[8] != 0);
        trace(m);
    }
    s_begin = (Tess_begin_t)g_addr[2];
    s_color = (Tess_color_t)g_addr[3];
    s_vertex = (Tess_vertex_t)g_addr[4];
    s_renderMesh = (RenderMesh_t)g_addr[5];
    s_getBlock = (GetBlock_t)g_addr[7];
    s_getMatFn = (GetMaterial_t)g_addr[8];
    if (g_addr[6]) {
        uintptr_t grp = resolveADRP(reinterpret_cast<uint32_t*>(g_addr[6]), 2, 0);
        if (grp) s_matGroup = grp + kMaterialGroupOffset;
    }
    if (g_addr[0]) pl::memory::hook((void*)g_addr[0], (void*)tickHook, (void**)&s_tickOrig);
    if (g_addr[1]) pl::memory::hook((void*)g_addr[1], (void*)renderLevelHook, (void**)&s_renderLevelOrig);
    trace("hook tick dan renderLevel terpasang");
    s_patchElements = patchImport("libminecraftpe.so", "glDrawElements", (void*)hkDrawElements, (void**)&s_glDrawElementsOrig);
    s_patchArrays = patchImport("libminecraftpe.so", "glDrawArrays", (void*)hkDrawArrays, (void**)&s_glDrawArraysOrig);
    s_patchEgl = patchImport("libminecraftpe.so", "eglGetProcAddress", (void*)hkEglGetProcAddress, (void**)&s_eglGpaOrig);
    { char m[100]; snprintf(m, sizeof(m), "patch GL: elements=%d arrays=%d egl=%d", s_patchElements, s_patchArrays, s_patchEgl); trace(m); }
    if (!s_glDrawElementsOrig) s_glDrawElementsOrig = glDrawElements;
    if (!s_glDrawArraysOrig) s_glDrawArraysOrig = glDrawArrays;
    loadConfig();
    trace("mendaftarkan menu");
    registerMenu(s_modId);
    trace("menu terdaftar, install selesai");
    s_installed = true;
    return true;
}

void* dlopenDetour(const char* name, int flags) {
    void* h = s_dlopenOrig ? s_dlopenOrig(name, flags) : nullptr;
    if (h && name && std::strstr(name, "libminecraftpe.so") && !s_inDlopen) {
        if (resolveSigs() && s_enabledFlag) installAll();
    }
    return h;
}

} // namespace

class LeviXrayMod {
public:
    static LeviXrayMod& instance() { static LeviXrayMod m; return m; }

    bool load(pl::mod::ModContext& ctx) {
        s_modId = ctx.id();
        g_configPath = (ctx.configDir() / "config.json").string();
        installCrashLogger();
        if (!launcherContext()) return true;
        void* mc = dlopen("libminecraftpe.so", RTLD_NOW | RTLD_NOLOAD);
        if (mc) { resolveSigs(); dlclose(mc); return true; }
        void* libdl = dlopen("libdl.so", RTLD_NOW | RTLD_NOLOAD);
        if (!libdl) libdl = dlopen("libdl.so", RTLD_NOW);
        if (libdl) {
            void* sym = dlsym(libdl, "dlopen");
            if (sym) pl::memory::hook(sym, (void*)dlopenDetour, (void**)&s_dlopenOrig);
        }
        return true;
    }
    bool enable(pl::mod::ModContext&) {
        s_enabledFlag = true;
        if (!launcherContext()) return true;
        if (!s_resolved) {
            void* mc = dlopen("libminecraftpe.so", RTLD_NOW | RTLD_NOLOAD);
            if (!mc) return true;
            resolveSigs();
            dlclose(mc);
        }
        installAll();
        return true;
    }
    bool disable(pl::mod::ModContext&) { s_enabledFlag = false; s_overrideLines.store(false); saveConfigNow(); return true; }
    bool unload(pl::mod::ModContext&) { s_enabledFlag = false; s_overrideLines.store(false); saveConfigNow(); return true; }
};

PL_REGISTER_MOD(LeviXrayMod, LeviXrayMod::instance())
