#include "OwnHud.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "GameSites.h"
#include "IniParse.h"
#include "OwnChatParse.h"

namespace ownhud {
namespace {

constexpr uintptr_t kUserFilesDir = 0xC92368;      // char[] "<Documents>\GTA San Andreas User Files" (same as ChatLogs.cpp)
constexpr DWORD kPollMs = 250;
constexpr DWORD kReadMax = 16384;                  // never read more than this per poll
constexpr int kMaxTexW = 512, kMaxTexH = 256;

struct Config {
    bool nametag = true, healthbar = true, bubble = true;
    float bubbleSec = 5.0f;                        // minimum time a bubble stays (a long text stays a bit longer)
    int fontPx = 13;
    int bubbleWidth = 300;                         // px: text wraps to this width
    char font[32] = "Arial";
    char name[64] = "";                            // empty = SA-MP's saved player name
    char sayWord[16] = "says", shoutWord[16] = "shouts";
    float nameOffX = 0.0f, nameOffY = 0.0f;
};
Config g_cfg;
void (*g_log)(const char*) = nullptr;

// ---- own name ----
char g_name[64] = "";
bool g_nameTried = false;

void ResolveName() {
    if (g_nameTried) return;
    g_nameTried = true;
    if (g_cfg.name[0]) { strncpy_s(g_name, g_cfg.name, _TRUNCATE); }
    else {
        HKEY k = nullptr;
        if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\SAMP", 0, KEY_READ, &k) == ERROR_SUCCESS) {
            DWORD type = 0, size = sizeof g_name - 1;
            char buf[64] = {};
            if (RegQueryValueExA(k, "PlayerName", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &size) == ERROR_SUCCESS && type == REG_SZ)
                strncpy_s(g_name, buf, _TRUNCATE);
            RegCloseKey(k);
        }
    }
    if (g_name[0]) gamesites::Logf(g_log, "ownhud: own name '%s'", g_name);
    else gamesites::Logf(g_log, "ownhud: no player name (set [ownhud] Name=) -- nametag and chat bubble stay off");
}

// ---- text -> D3D texture (GDI draws it, no D3DX) ----
struct TextTex {
    IDirect3DTexture9* tex = nullptr;
    IDirect3DDevice9* dev = nullptr;
    int w = 0, h = 0, tw = 0, th = 0;              // used size, texture size (power of two)
    std::string key;
    void release() { if (tex) { tex->Release(); tex = nullptr; } w = h = 0; key.clear(); }
};
TextTex g_nameTex, g_bubbleTex;

int Pow2(int v) { int p = 4; while (p < v) p <<= 1; return p; }

// Draws `text` white on black with GDI, wraps at maxW (0 = one line), turns the brightness into alpha.
bool BuildText(IDirect3DDevice9* dev, const std::string& text, int maxW, TextTex& out) {
    out.release();
    if (text.empty()) return false;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    HFONT font = CreateFontA(-g_cfg.fontPx, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, g_cfg.font);
    HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
    UINT fmt = DT_NOPREFIX | DT_CENTER | (maxW > 0 ? DT_WORDBREAK : DT_SINGLELINE);
    RECT rc = {0, 0, maxW > 0 ? maxW : kMaxTexW - 4, 0};
    DrawTextA(dc, text.c_str(), -1, &rc, fmt | DT_CALCRECT);
    const int w = std::min(static_cast<int>(rc.right) + 3, kMaxTexW), h = std::min(static_cast<int>(rc.bottom) + 3, kMaxTexH);
    bool ok = false;
    if (w > 3 && h > 3) {
        const int tw = Pow2(w), th = Pow2(h);
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = tw;
        bi.bmiHeader.biHeight = -th;               // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bmp && bits) {
            HGDIOBJ oldBmp = SelectObject(dc, bmp);
            std::memset(bits, 0, static_cast<size_t>(tw) * th * 4);
            SetTextColor(dc, RGB(255, 255, 255));
            SetBkMode(dc, TRANSPARENT);
            RECT draw = {1, 1, w - 2, h - 2};
            DrawTextA(dc, text.c_str(), -1, &draw, fmt);
            GdiFlush();
            IDirect3DTexture9* t = nullptr;
            if (SUCCEEDED(dev->CreateTexture(tw, th, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr)) && t) {
                D3DLOCKED_RECT lr{};
                if (SUCCEEDED(t->LockRect(0, &lr, nullptr, 0)) && lr.pBits) {
                    const uint32_t* src = static_cast<const uint32_t*>(bits);
                    for (int y = 0; y < th; ++y) {
                        uint32_t* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch);
                        for (int x = 0; x < tw; ++x) {
                            const uint32_t p = src[y * tw + x];
                            const uint32_t a = std::max({p & 0xFFu, (p >> 8) & 0xFFu, (p >> 16) & 0xFFu});
                            row[x] = (a << 24) | 0x00FFFFFFu;
                        }
                    }
                    t->UnlockRect(0);
                    out.tex = t; out.dev = dev; out.w = w; out.h = h; out.tw = tw; out.th = th;
                    ok = true;
                } else t->Release();
            }
            SelectObject(dc, oldBmp);
            DeleteObject(bmp);
        }
    }
    if (oldFont) SelectObject(dc, oldFont);
    if (font) DeleteObject(font);
    DeleteDC(dc);
    return ok;
}

// rebuilds when the text or the device changed
bool EnsureText(IDirect3DDevice9* dev, const std::string& text, int maxW, TextTex& t) {
    if (t.tex && t.dev == dev && t.key == text) return true;
    if (!BuildText(dev, text, maxW, t)) { t.release(); return false; }
    t.key = text;
    return true;
}

// ---- chat bubble state ----
struct Bubble { std::string text; DWORD start = 0, dur = 0; bool active = false; } g_bubble;

char g_path[MAX_PATH] = "";
uint64_t g_pos = 0;
bool g_posValid = false, g_warnedNoFile = false;
DWORD g_lastPoll = 0;

bool BuildPath() {
    if (g_path[0]) return true;
    char user[MAX_PATH] = {};
    if (!SafeCopy(reinterpret_cast<const void*>(kUserFilesDir), user, sizeof user - 1) || !user[0]) return false;
    _snprintf_s(g_path, sizeof g_path, _TRUNCATE, "%s\\SAMP\\chatlog.txt", user);
    return true;
}

void SetBubble(ownchat::Kind kind, const char* text) {
    std::string s = text;
    if (s.size() > 160) { s.resize(157); s += "..."; }
    if (kind == ownchat::Kind::Shout) s = "> " + std::string(g_cfg.shoutWord) + ": " + s;
    g_bubble.text = s;
    g_bubble.start = GetTickCount();
    g_bubble.dur = static_cast<DWORD>(g_cfg.bubbleSec * 1000.0f) + static_cast<DWORD>(s.size()) * 30u;
    g_bubble.active = true;
}

void HandleLine(const char* line) {
    ownchat::Words w;
    w.say = g_cfg.sayWord;
    w.shout = g_cfg.shoutWord;
    char text[300];
    const ownchat::Kind k = ownchat::Parse(line, g_name, w, text, sizeof text);
    if (k != ownchat::Kind::None) SetBubble(k, text);
}

void PollChat() {
    if (!g_cfg.bubble || !g_name[0] || !BuildPath()) return;
    HANDLE f = CreateFileA(g_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        if (!g_warnedNoFile) { g_warnedNoFile = true; gamesites::Logf(g_log, "ownhud: %s not found yet (chat bubble waits for it)", g_path); }
        return;
    }
    LARGE_INTEGER sz{};
    if (GetFileSizeEx(f, &sz)) {
        const uint64_t size = static_cast<uint64_t>(sz.QuadPart);
        if (!g_posValid) { g_pos = size; g_posValid = true; }         // start at "now": old lines are not bubbled
        else if (size < g_pos) g_pos = 0;                             // file was recreated
        if (size > g_pos) {
            uint64_t from = g_pos;
            if (size - from > kReadMax) from = size - kReadMax;       // a burst: only the newest part matters
            LARGE_INTEGER at{};
            at.QuadPart = static_cast<LONGLONG>(from);
            static char buf[kReadMax + 1];
            DWORD got = 0;
            if (SetFilePointerEx(f, at, nullptr, FILE_BEGIN) && ReadFile(f, buf, static_cast<DWORD>(size - from), &got, nullptr) && got) {
                buf[got] = '\0';
                const char* lineStart = buf;
                const char* last = nullptr;                           // end of the last COMPLETE line
                for (const char* p = buf; p < buf + got; ++p) {
                    if (*p != '\n') continue;
                    const size_t n = static_cast<size_t>(p - lineStart);
                    if (n > 0 && n < 500) {
                        char line[512];
                        std::memcpy(line, lineStart, n);
                        line[n] = '\0';
                        HandleLine(line);
                    }
                    lineStart = p + 1;
                    last = p + 1;
                }
                g_pos = from + (last ? static_cast<uint64_t>(last - buf) : got);   // keep a half-written last line for next time
                if (!last && got >= kReadMax) g_pos = size;                         // no newline in a huge chunk: skip it
            }
        }
    }
    CloseHandle(f);
}

// ---- drawing ----
struct V { float x, y, z, rhw; DWORD c; float u, v; };
constexpr DWORD kFvfTex = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

// Saves what the 2D text draw touches and puts it back.
struct Guard {
    static constexpr D3DRENDERSTATETYPE kRS[11] = {
        D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_CULLMODE,
        D3DRS_LIGHTING, D3DRS_FOGENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_SCISSORTESTENABLE};
    static constexpr D3DTEXTURESTAGESTATETYPE kTSS[8] = {
        D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2,
        D3DTSS_TEXCOORDINDEX, D3DTSS_TEXTURETRANSFORMFLAGS};
    static constexpr D3DSAMPLERSTATETYPE kSS[5] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER, D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV};
    IDirect3DDevice9* d;
    bool ok = false;
    DWORD rs[11]{}, tss[8]{}, ss[5]{}, colorOp1 = 0, fvf = 0;
    IDirect3DBaseTexture9* tex = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;

    explicit Guard(IDirect3DDevice9* dev) : d(dev) {
        for (int i = 0; i < 11; ++i) if (FAILED(d->GetRenderState(kRS[i], &rs[i]))) return;
        for (int i = 0; i < 8; ++i) if (FAILED(d->GetTextureStageState(0, kTSS[i], &tss[i]))) return;
        for (int i = 0; i < 5; ++i) if (FAILED(d->GetSamplerState(0, kSS[i], &ss[i]))) return;
        if (FAILED(d->GetTextureStageState(1, D3DTSS_COLOROP, &colorOp1)) || FAILED(d->GetFVF(&fvf))) return;
        if (FAILED(d->GetTexture(0, &tex))) { tex = nullptr; return; }
        d->GetVertexShader(&vs);
        d->GetPixelShader(&ps);
        ok = true;
        d->SetVertexShader(nullptr);
        d->SetPixelShader(nullptr);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetRenderState(D3DRS_ZENABLE, FALSE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_FOGENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        d->SetFVF(kFvfTex);
    }
    ~Guard() {
        if (!ok) { if (tex) tex->Release(); return; }
        for (int i = 0; i < 11; ++i) d->SetRenderState(kRS[i], rs[i]);
        for (int i = 0; i < 8; ++i) d->SetTextureStageState(0, kTSS[i], tss[i]);
        d->SetTextureStageState(1, D3DTSS_COLOROP, colorOp1);
        for (int i = 0; i < 5; ++i) d->SetSamplerState(0, kSS[i], ss[i]);
        d->SetTexture(0, tex); if (tex) tex->Release();
        d->SetFVF(fvf);
        d->SetVertexShader(vs); if (vs) vs->Release();
        d->SetPixelShader(ps); if (ps) ps->Release();
    }
};

// One textured quad, top-left at (x, y), whole text size, colour rgb with alpha a.
void Quad(IDirect3DDevice9* dev, const TextTex& t, float x, float y, DWORD rgb, DWORD a) {
    x = std::floor(x) - 0.5f;                      // whole pixels (+ D3D9 half-pixel shift): crisp text
    y = std::floor(y) - 0.5f;
    const float u1 = static_cast<float>(t.w) / static_cast<float>(t.tw), v1 = static_cast<float>(t.h) / static_cast<float>(t.th);
    const DWORD c = (a << 24) | (rgb & 0xFFFFFFu);
    const float x2 = x + static_cast<float>(t.w), y2 = y + static_cast<float>(t.h);
    const V q[4] = {{x, y, 0, 1, c, 0, 0}, {x2, y, 0, 1, c, u1, 0}, {x, y2, 0, 1, c, 0, v1}, {x2, y2, 0, 1, c, u1, v1}};
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
}

void DrawText(IDirect3DDevice9* dev, const TextTex& t, float cx, float bottom, DWORD alpha, float s) {
    const float x = cx - static_cast<float>(t.w) * 0.5f, y = bottom - static_cast<float>(t.h);
    dev->SetTexture(0, t.tex);
    Quad(dev, t, x + 1.0f * s, y + 1.0f * s, 0x000000, (alpha * 230u) / 255u);   // black shadow
    Quad(dev, t, x, y, 0xFFFFFF, alpha);
}

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }

void LoadConfig(const char* ini) {
    g_cfg.nametag = GetPrivateProfileIntA("ownhud", "Nametag", 1, ini) != 0;
    g_cfg.healthbar = GetPrivateProfileIntA("ownhud", "HealthBar", 1, ini) != 0;
    g_cfg.bubble = GetPrivateProfileIntA("ownhud", "ChatBubble", 1, ini) != 0;
    g_cfg.fontPx = std::max(8, std::min(32, static_cast<int>(GetPrivateProfileIntA("ownhud", "FontSize", 13, ini))));
    g_cfg.bubbleWidth = std::max(120, std::min(480, static_cast<int>(GetPrivateProfileIntA("ownhud", "BubbleWidth", 300, ini))));
    g_cfg.nameOffX = static_cast<float>(static_cast<int>(GetPrivateProfileIntA("ownhud", "OffsetX", 0, ini)));
    g_cfg.nameOffY = static_cast<float>(static_cast<int>(GetPrivateProfileIntA("ownhud", "OffsetY", 0, ini)));
    char b[64] = {};
    GetPrivateProfileStringA("ownhud", "BubbleSeconds", "", b, sizeof b, ini);
    float f = 5.0f;
    if (b[0] && iniparse::ParseFloatIn(b, 1.0f, 30.0f, f)) g_cfg.bubbleSec = f;
    GetPrivateProfileStringA("ownhud", "Font", "Arial", g_cfg.font, sizeof g_cfg.font, ini);
    GetPrivateProfileStringA("ownhud", "Name", "", g_cfg.name, sizeof g_cfg.name, ini);
    GetPrivateProfileStringA("ownhud", "SayWord", "says", g_cfg.sayWord, sizeof g_cfg.sayWord, ini);
    GetPrivateProfileStringA("ownhud", "ShoutWord", "shouts", g_cfg.shoutWord, sizeof g_cfg.shoutWord, ini);
    if (!g_cfg.sayWord[0]) strncpy_s(g_cfg.sayWord, "says", _TRUNCATE);
    if (!g_cfg.shoutWord[0]) strncpy_s(g_cfg.shoutWord, "shouts", _TRUNCATE);
}

bool WantBar() { return g_cfg.healthbar; }
bool WantLabels() { return g_cfg.nametag || g_cfg.bubble; }

void Tick() {
    if (!g_cfg.bubble) return;
    ResolveName();
    const DWORD now = GetTickCount();
    if (now - g_lastPoll < kPollMs) return;
    g_lastPoll = now;
    PollChat();
}

void DrawLabels(IDirect3DDevice9* dev, float cx, float nameY, float s, DWORD alpha) {
    if (!dev || alpha == 0) return;
    ResolveName();
    if (!g_name[0]) return;
    const bool wantName = g_cfg.nametag;
    bool wantBubble = false;
    DWORD bubbleAlpha = alpha;
    if (g_cfg.bubble && g_bubble.active) {
        const DWORD age = GetTickCount() - g_bubble.start;
        if (age >= g_bubble.dur) g_bubble.active = false;
        else {
            wantBubble = true;
            if (g_bubble.dur - age < 1000) bubbleAlpha = alpha * (g_bubble.dur - age) / 1000u;   // fade out over the last second
        }
    }
    if (!wantName && !wantBubble) return;

    const bool nameOk = wantName && EnsureText(dev, g_name, 0, g_nameTex);
    const bool bubOk = wantBubble && EnsureText(dev, g_bubble.text, g_cfg.bubbleWidth, g_bubbleTex);
    if (!nameOk && !bubOk) return;

    Guard guard(dev);
    if (!guard.ok) return;
    const float x = cx + g_cfg.nameOffX * s;
    float y = nameY + g_cfg.nameOffY * s;           // bottom edge of the nametag line
    if (nameOk) {
        DrawText(dev, g_nameTex, x, y + static_cast<float>(g_nameTex.h) * 0.5f, alpha, s);
        y -= static_cast<float>(g_nameTex.h) * 0.5f + 4.0f * s;
    }
    if (bubOk) DrawText(dev, g_bubbleTex, x, y, bubbleAlpha, s);
}

}  // namespace ownhud
