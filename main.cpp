#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <psapi.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdint>
#include <cwchar>
#include <cstdarg>
#include "obf.h"

// ===================== memory ops =====================
typedef NTSTATUS(NTAPI* pNtSetSystemInformation)(ULONG, PVOID, ULONG);
enum { SystemMemoryListInformation = 0x50 };
enum { MemoryPurgeStandbyList = 4 };

static bool enable_priv(const wchar_t* name) {
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(),
            TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return false;
    LUID luid;
    if (!LookupPrivilegeValueW(NULL, name, &luid)) { CloseHandle(tok); return false; }
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    BOOL ok = AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), NULL, NULL);
    DWORD err = GetLastError();
    CloseHandle(tok);
    return ok && err == ERROR_SUCCESS;
}

static void mem_stats(ULONGLONG& total, ULONGLONG& used) {
    MEMORYSTATUSEX ms{}; ms.dwLength = sizeof(ms);
    GlobalMemoryStatusEx(&ms);
    total = ms.ullTotalPhys;
    used  = ms.ullTotalPhys - ms.ullAvailPhys;
}

static double gb_of(ULONGLONG b) { return b / 1073741824.0; }

static int trim_working_sets() {
    int count = 0;
    DWORD pids[2048], needed = 0;
    if (!EnumProcesses(pids, sizeof(pids), &needed)) return 0;
    DWORD n = needed / sizeof(DWORD);
    for (DWORD i = 0; i < n; i++) {
        if (!pids[i]) continue;
        HANDLE h = OpenProcess(PROCESS_SET_QUOTA | PROCESS_QUERY_LIMITED_INFORMATION,
                               FALSE, pids[i]);
        if (!h) continue;
        if (EmptyWorkingSet(h)) count++;
        CloseHandle(h);
    }
    return count;
}

static bool purge_standby() {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (!nt) return false;
    auto fn = (pNtSetSystemInformation)GetProcAddress(nt, "NtSetSystemInformation");
    if (!fn) return false;
    ULONG cmd = MemoryPurgeStandbyList;
    return fn(SystemMemoryListInformation, &cmd, sizeof(cmd)) >= 0;
}

static void flush_file_cache() {
    SetSystemFileCacheSize((SIZE_T)-1, (SIZE_T)-1, 0);
}

// ===================== GUI =====================
#define IDI_APP      101
#define WM_OPT_DONE  (WM_APP + 1)

// spec palette
static const COLORREF C_WINDOW = RGB(0x0D, 0x0F, 0x13);
static const COLORREF C_SURFACE = RGB(0x13, 0x16, 0x1C);
static const COLORREF C_WELL    = RGB(0x09, 0x0B, 0x0E);
static const COLORREF C_BORDER  = RGB(0x1E, 0x23, 0x2C);
static const COLORREF C_BORDER2 = RGB(0x2B, 0x32, 0x3F);
static const COLORREF C_TEXT    = RGB(0xF1, 0xF5, 0xF9);
static const COLORREF C_DIM     = RGB(0x8B, 0x95, 0xA5);
static const COLORREF C_FAINT   = RGB(0x52, 0x5B, 0x6B);
static const COLORREF C_CYAN    = RGB(0x38, 0xBD, 0xF8);
static const COLORREF C_BLUE    = RGB(0x25, 0x63, 0xEB);
static const COLORREF C_GREEN   = RGB(0x22, 0xC5, 0x5E);
static const COLORREF C_AMBER   = RGB(0xF5, 0x9E, 0x0B);
static const COLORREF C_RED     = RGB(0xB9, 0x1C, 0x1C);
static const COLORREF C_INK     = RGB(0x06, 0x12, 0x1C);

enum { HIT_NONE = 0, HIT_OPT, HIT_MIN, HIT_MAX, HIT_CLOSE, HIT_CLEAR };

static const int TITLE_H = 38;
static const int MARGIN  = 20;
static const int AY      = 334;   // activity header row top
static const int FOOT_H  = 30;
static const int BTN_W   = 46;

static HWND  g_hwnd = NULL;
static HFONT g_fTitle, g_fH1, g_fHero, g_fUnit, g_fLabel, g_fSmall,
             g_fStat, g_fHint, g_fSection, g_fBtn, g_fMono, g_fChip, g_fTiny;

static int    g_pct = 0;
static double g_usedGb = 0, g_totalGb = 0, g_freeGb = 0;
static double g_activeGb = 0, g_standbyGb = 0;
static bool   g_busy = false;
static int    g_procCount = 0, g_trimmed = 0;
static double g_freed = 0;
static bool   g_ranOnce = false;
static bool   g_tracking = false;
static int    g_hover = HIT_NONE, g_press = HIT_NONE;
static wchar_t g_status[96] = L"Ready";

struct LogRow {
    wchar_t time[12];
    wchar_t msg[96];
    wchar_t tag[24];
    COLORREF tagCol;
};
static LogRow g_log[64];
static int g_logCount = 0;

// ---------- drawing helpers ----------
static COLORREF mix(COLORREF a, COLORREF b, double t) {
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    int r = (int)(GetRValue(a) * (1 - t) + GetRValue(b) * t + 0.5);
    int g = (int)(GetGValue(a) * (1 - t) + GetGValue(b) * t + 0.5);
    int bl = (int)(GetBValue(a) * (1 - t) + GetBValue(b) * t + 0.5);
    return RGB(r, g, bl);
}

static void fill_round(HDC dc, const RECT& r, int rad, COLORREF c) {
    HRGN rgn = CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, rad * 2, rad * 2);
    HBRUSH br = CreateSolidBrush(c);
    FillRgn(dc, rgn, br);
    DeleteObject(br);
    DeleteObject(rgn);
}

static void panel(HDC dc, const RECT& r, int rad, COLORREF fill, COLORREF border) {
    HRGN o = CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, rad * 2, rad * 2);
    HBRUSH b = CreateSolidBrush(border);
    FillRgn(dc, o, b);
    DeleteObject(b);
    DeleteObject(o);
    RECT i{ r.left + 1, r.top + 1, r.right - 1, r.bottom - 1 };
    if (i.right > i.left && i.bottom > i.top)
        fill_round(dc, i, rad > 1 ? rad - 1 : 1, fill);
}

static void hline(HDC dc, int x1, int x2, int y, COLORREF c) {
    RECT r{ x1, y, x2, y + 1 };
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

static void put(HDC dc, const wchar_t* s, int x, int y, int w, int h,
                HFONT f, COLORREF c, UINT fmt) {
    RECT r{ x, y, x + w, y + h };
    SelectObject(dc, f);
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s, -1, &r, fmt);
}

static int text_w(HDC dc, HFONT f, const wchar_t* s) {
    SIZE sz{};
    SelectObject(dc, f);
    GetTextExtentPoint32W(dc, s, (int)wcslen(s), &sz);
    return sz.cx;
}

static void grad_round(HDC dc, const RECT& r, int rad, COLORREF c1, COLORREF c2) {
    HRGN rgn = CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, rad * 2, rad * 2);
    int saved = SaveDC(dc);
    SelectClipRgn(dc, rgn);
    int span = r.right - r.left - 1;
    if (span < 1) span = 1;
    for (int x = r.left; x < r.right; x++) {
        HPEN pen = CreatePen(PS_SOLID, 1, mix(c1, c2, (double)(x - r.left) / span));
        HGDIOBJ op = SelectObject(dc, pen);
        MoveToEx(dc, x, r.top, NULL);
        LineTo(dc, x, r.bottom);
        SelectObject(dc, op);
        DeleteObject(pen);
    }
    RestoreDC(dc, saved);
    DeleteObject(rgn);
}

static void dot(HDC dc, int cx, int cy, int rad, COLORREF c) {
    HRGN r = CreateEllipticRgn(cx - rad, cy - rad, cx + rad + 1, cy + rad + 1);
    HBRUSH b = CreateSolidBrush(c);
    FillRgn(dc, r, b);
    DeleteObject(b);
    DeleteObject(r);
}

static void logo(HDC dc, int x, int y, int s) {
    RECT r{ x, y, x + s, y + s };
    panel(dc, r, 4, RGB(13, 17, 23), C_BORDER2);
    int bx = x + 3, bw = s - 6;
    fill_round(dc, RECT{ bx, y + 3, bx + (bw * 48) / 100, y + 5 }, 1, RGB(0x7D, 0xD3, 0xFC));
    fill_round(dc, RECT{ bx, y + 7, bx + (bw * 68) / 100, y + 9 }, 1, C_CYAN);
    fill_round(dc, RECT{ bx, y + 11, bx + (bw * 90) / 100, y + 13 }, 1, C_BLUE);
}

// ---------- state helpers ----------
static void push_log(const wchar_t* msg, const wchar_t* tag, COLORREF tagCol) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    if (g_logCount >= 64) {
        for (int i = 1; i < 64; i++) g_log[i - 1] = g_log[i];
        g_logCount = 63;
    }
    LogRow& r = g_log[g_logCount++];
    swprintf(r.time, 12, L"%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
    wcsncpy(r.msg, msg, 95);
    r.msg[95] = 0;
    if (tag) { wcsncpy(r.tag, tag, 23); r.tag[23] = 0; }
    else r.tag[0] = 0;
    r.tagCol = tagCol;
}

typedef NTSTATUS(NTAPI* pNtQuerySystemInformation)(ULONG, PVOID, ULONG, PULONG);

static double query_standby_gb() {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (!nt) return -1;
    auto fn = (pNtQuerySystemInformation)GetProcAddress(nt, "NtQuerySystemInformation");
    if (!fn) return -1;
    // SYSTEM_MEMORY_LIST_INFORMATION: standby pages live in PageCountByPriority[]
    struct MemList {
        ULONG_PTR ZeroPageCount, FreePageCount, ModifiedPageCount,
                  ModifiedNoWritePageCount, BadPageCount;
        ULONG_PTR PageCountByPriority[8];
        ULONG_PTR RepurposedPagesByPriority[8];
        ULONG_PTR ModifiedPageCountPageFile;
    } info{};
    ULONG ret = 0;
    if (fn(0x50, &info, sizeof(info), &ret) < 0) return -1;
    ULONG_PTR pages = 0;
    for (int i = 0; i < 8; i++) pages += info.PageCountByPriority[i];
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    return (double)pages * si.dwPageSize / 1073741824.0;
}

static void tick() {
    MEMORYSTATUSEX ms{}; ms.dwLength = sizeof(ms);
    GlobalMemoryStatusEx(&ms);
    g_totalGb = ms.ullTotalPhys / 1073741824.0;
    g_usedGb  = (ms.ullTotalPhys - ms.ullAvailPhys) / 1073741824.0;
    g_freeGb  = ms.ullAvailPhys / 1073741824.0;
    g_pct     = (int)ms.dwMemoryLoad;
    double sb = query_standby_gb();
    if (sb < 0 || sb > g_usedGb) sb = 0;
    g_standbyGb = sb;
    // ullAvailPhys already includes standby, so in-use is active; don't subtract standby again.
    g_activeGb = g_usedGb;
}

static void cols(int W, int& L, int& R) {
    int cw = W < 600 ? W : 600;
    int x0 = (W - cw) / 2;
    L = x0 + MARGIN;
    R = x0 + cw - MARGIN;
}

static RECT opt_rect(int W) {
    int L, R; cols(W, L, R);
    RECT r{ R - 138, 118, R, 162 };
    return r;
}

static RECT clear_rect(int W) {
    int L, R; cols(W, L, R);
    RECT r{ R - 48, AY + 1, R, AY + 21 };
    return r;
}

static RECT auto_rect(int W) {
    int L, R; cols(W, L, R);
    RECT r{ R - 48 - 6 - 96, AY + 1, R - 48 - 6, AY + 21 };
    return r;
}

static int hit_ui(HWND h, POINT p) {
    RECT c; GetClientRect(h, &c);
    int W = c.right;
    if (p.y < TITLE_H) {
        if (p.x >= W - BTN_W) return HIT_CLOSE;
        if (p.x >= W - 2 * BTN_W) return HIT_MAX;
        if (p.x >= W - 3 * BTN_W) return HIT_MIN;
        return HIT_NONE;
    }
    RECT br = opt_rect(W);
    if (PtInRect(&br, p)) return HIT_OPT;
    RECT cr = clear_rect(W);
    if (PtInRect(&cr, p)) return HIT_CLEAR;
    return HIT_NONE;
}

static void paint_titlebar(HDC dc, int W) {
    logo(dc, 12, (TITLE_H - 16) / 2, 16);
    put(dc, L"MemDuct 2.1", 36, 0, 220, TITLE_H, g_fTitle, C_DIM,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    const wchar_t* glyph[3] = { L"min", L"max", L"close" };
    int hitId[3] = { HIT_MIN, HIT_MAX, HIT_CLOSE };
    for (int i = 0; i < 3; i++) {
        int x0 = W - (3 - i) * BTN_W;
        int y0 = 1;
        RECT r{ x0, y0, x0 + BTN_W, TITLE_H };
        bool hot = g_hover == hitId[i];
        if (hot) {
            COLORREF bgc = (hitId[i] == HIT_CLOSE) ? C_RED : RGB(0x1B, 0x20, 0x29);
            HBRUSH b = CreateSolidBrush(bgc);
            FillRect(dc, &r, b);
            DeleteObject(b);
        }
        int cx = x0 + BTN_W / 2, cy = TITLE_H / 2;
        COLORREF gc = hot ? RGB(0xFF, 0xFF, 0xFF) : RGB(0x9C, 0xA7, 0xB8);
        HPEN pen = CreatePen(PS_SOLID, 1, gc);
        HGDIOBJ op = SelectObject(dc, pen);
        if (i == 0) {                       // minimize
            MoveToEx(dc, cx - 5, cy, NULL);
            LineTo(dc, cx + 5, cy);
        } else if (i == 1) {                // maximize / restore
            if (IsZoomed(g_hwnd)) {
                Rectangle(dc, cx - 3, cy - 5, cx + 5, cy + 3);
                MoveToEx(dc, cx - 5, cy - 3, NULL);
                LineTo(dc, cx - 5, cy + 5);
                LineTo(dc, cx + 3, cy + 5);
            } else {
                Rectangle(dc, cx - 5, cy - 5, cx + 5, cy + 5);
            }
        } else {                            // close
            MoveToEx(dc, cx - 5, cy - 5, NULL);
            LineTo(dc, cx + 5, cy + 6);
            MoveToEx(dc, cx + 5, cy - 5, NULL);
            LineTo(dc, cx - 5, cy + 6);
        }
        SelectObject(dc, op);
        DeleteObject(pen);
    }
    (void)glyph;
}

static void paint_chip(HDC dc, int right, int y, int h, const wchar_t* text, COLORREF col) {
    int tw = text_w(dc, g_fChip, text);
    int w = 10 + 6 + 6 + tw + 10;
    RECT r{ right - w, y, right, y + h };
    panel(dc, r, h / 2, mix(C_WINDOW, col, 0.13), mix(C_WINDOW, col, 0.32));
    dot(dc, r.left + 13, y + h / 2, 3, col);
    put(dc, text, r.left + 22, y, tw + 4, h, g_fChip, col,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

static void paint(HWND h) {
    PAINTSTRUCT ps;
    HDC dc0 = BeginPaint(h, &ps);
    RECT cr; GetClientRect(h, &cr);
    int W = cr.right, H = cr.bottom;

    HDC dc = CreateCompatibleDC(dc0);
    HBITMAP bm = CreateCompatibleBitmap(dc0, W, H);
    HGDIOBJ ob = SelectObject(dc, bm);

    HBRUSH bg = CreateSolidBrush(C_WINDOW);
    FillRect(dc, &cr, bg);
    DeleteObject(bg);

    int L, R; cols(W, L, R);
    wchar_t b[160];

    // ---- title bar ----
    paint_titlebar(dc, W);

    // ---- header ----
    int hy = TITLE_H + 10;
    put(dc, L"MemDuct", L, hy, 200, 26, g_fH1, C_TEXT,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    int nw = text_w(dc, g_fH1, L"MemDuct");
    put(dc, L"2.1", L + nw + 7, hy, 40, 26, g_fSmall, C_FAINT,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    if (g_pct >= 80)      paint_chip(dc, R, hy + 2, 22, L"HIGH PRESSURE", C_AMBER);
    else if (g_pct >= 60) paint_chip(dc, R, hy + 2, 22, L"ELEVATED", C_CYAN);
    else                  paint_chip(dc, R, hy + 2, 22, L"NORMAL", C_GREEN);
    hline(dc, 0, W, TITLE_H + 46, C_BORDER);

    // ---- hero ----
    int hy2 = 104;
    put(dc, L"MEMORY IN USE", L, hy2, 240, 14, g_fLabel, C_FAINT,
        DT_LEFT | DT_SINGLELINE);
    swprintf(b, 160, L"%.2f", g_usedGb);
    put(dc, b, L - 1, hy2 + 14, 260, 48, g_fHero, C_TEXT,
        DT_LEFT | DT_SINGLELINE);
    int hw = text_w(dc, g_fHero, b);
    put(dc, L"GB", L + hw + 1, hy2 + 14 + 28, 40, 18, g_fUnit, C_DIM,
        DT_LEFT | DT_SINGLELINE);

    swprintf(b, 160, L"of %.2f GB installed  \x00B7  %.2f GB available", g_totalGb, g_freeGb);
    put(dc, b, L, hy2 + 66, R - L - 140, 16, g_fSmall, C_DIM,
        DT_LEFT | DT_SINGLELINE);

    // optimize button
    RECT br = opt_rect(W);
    bool over = g_hover == HIT_OPT && !g_busy;
    bool down = g_press == HIT_OPT && !g_busy;
    if (g_busy) {
        panel(dc, br, 8, C_SURFACE, C_BORDER);
    } else {
        COLORREF c1 = C_CYAN, c2 = C_BLUE;
        if (down) { c1 = mix(c1, RGB(0, 0, 0), 0.18); c2 = mix(c2, RGB(0, 0, 0), 0.18); }
        else if (over) { c1 = mix(c1, RGB(255, 255, 255), 0.14); c2 = mix(c2, RGB(255, 255, 255), 0.14); }
        grad_round(dc, br, 8, c1, c2);
    }
    {
        const wchar_t* lbl = g_busy ? L"OPTIMIZING" : L"OPTIMIZE";
        int tw = text_w(dc, g_fBtn, lbl);
        int cw = 15 + 7 + tw;
        int sx = br.left + (br.right - br.left - cw) / 2;
        int cy = (br.top + br.bottom) / 2;
        COLORREF fg = g_busy ? C_DIM : C_INK;
        // little bar glyph
        HBRUSH gb = CreateSolidBrush(fg);
        RECT r1{ sx, cy + 1, sx + 3, cy + 6 };
        RECT r2{ sx + 4, cy - 2, sx + 7, cy + 6 };
        RECT r3{ sx + 8, cy - 5, sx + 11, cy + 6 };
        FillRect(dc, &r1, gb);
        FillRect(dc, &r2, gb);
        FillRect(dc, &r3, gb);
        DeleteObject(gb);
        put(dc, lbl, sx + 18, br.top, tw + 4, br.bottom - br.top, g_fBtn, fg,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    // ---- segmented memory bar ----
    const int by = 204, bh = 10;
    double total = g_totalGb > 0.01 ? g_totalGb : 0.01;
    double af = g_activeGb / total, sf = g_standbyGb / total;
    if (af < 0) af = 0;
    if (sf < 0) sf = 0;
    if (af + sf > 1.0) { double k = 1.0 / (af + sf); af *= k; sf *= k; }
    RECT trk{ L, by, R, by + bh };
    fill_round(dc, trk, bh / 2, C_BORDER);
    int aw = (int)((R - L) * af + 0.5);
    int sw = (int)((R - L) * sf + 0.5);
    {
        HRGN clip = CreateRoundRectRgn(L, by, R + 1, by + bh + 1, bh, bh);
        int saved = SaveDC(dc);
        SelectClipRgn(dc, clip);
        HBRUSH b1 = CreateSolidBrush(C_CYAN);
        HBRUSH b2 = CreateSolidBrush(C_BLUE);
        if (aw > 0) { RECT r{ L, by, L + aw, by + bh }; FillRect(dc, &r, b1); }
        if (sw > 0) { RECT r{ L + aw, by, L + aw + sw, by + bh }; FillRect(dc, &r, b2); }
        DeleteObject(b1); DeleteObject(b2);
        RestoreDC(dc, saved);
        DeleteObject(clip);
    }

    // legend
    {
        int ly = by + 20, cy = ly + 8, lx = L;
        struct { const wchar_t* t; COLORREF c; } items[3] = {
            { L"Active", C_CYAN }, { L"Standby", C_BLUE }, { L"Free", C_BORDER2 }
        };
        for (int i = 0; i < 3; i++) {
            fill_round(dc, RECT{ lx, cy - 4, lx + 9, cy + 5 }, 2, items[i].c);
            lx += 14;
            put(dc, items[i].t, lx, ly, 70, 16, g_fHint, C_DIM,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            lx += text_w(dc, g_fHint, items[i].t) + 14;
        }
        swprintf(b, 32, L"%d%% used", g_pct);
        put(dc, b, R - 120, ly, 120, 16, g_fLabel, C_TEXT,
            DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }

    // ---- stat grid ----
    {
        const int sy = 252, sh = 64, gap = 8;
        int cw = (R - L - 2 * gap) / 3;
        const wchar_t* labs[3] = { L"PROCESSES", L"TRIMMED", L"RECLAIMED" };
        wchar_t vals[3][32];
        const wchar_t* hints[3] = { L"system total", L"working sets", L"this pass" };
        if (g_ranOnce) {
            swprintf(vals[0], 32, L"%d", g_procCount);
            swprintf(vals[1], 32, L"%d", g_trimmed);
            if (g_freed > 0.001) swprintf(vals[2], 32, L"%.2f GB", g_freed);
            else wcsncpy(vals[2], L"0.00 GB", 31);
        } else {
            wcscpy(vals[0], L"\x2014");
            wcscpy(vals[1], L"\x2014");
            wcscpy(vals[2], L"\x2014");
        }
        for (int i = 0; i < 3; i++) {
            RECT cell{ L + i * (cw + gap), sy, L + i * (cw + gap) + cw, sy + sh };
            panel(dc, cell, 8, C_SURFACE, C_BORDER);
            put(dc, labs[i], cell.left + 12, sy + 9, cw - 24, 12, g_fLabel, C_FAINT,
                DT_LEFT | DT_SINGLELINE);
            COLORREF vc = (i == 2 && g_ranOnce && g_freed > 0.001) ? C_CYAN : C_TEXT;
            if (!g_ranOnce) vc = C_FAINT;
            put(dc, vals[i], cell.left + 12, sy + 22, cw - 24, 22, g_fStat, vc,
                DT_LEFT | DT_SINGLELINE);
            put(dc, hints[i], cell.left + 12, sy + 45, cw - 24, 13, g_fHint, C_DIM,
                DT_LEFT | DT_SINGLELINE);
        }
    }

    // ---- activity header ----
    put(dc, L"Activity Log", L, AY, 200, 22, g_fSection, C_TEXT,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    {
        RECT ar = auto_rect(W);
        panel(dc, ar, 10, C_SURFACE, C_BORDER);
        put(dc, L"Auto-trim: Off", ar.left, ar.top, ar.right - ar.left, ar.bottom - ar.top,
            g_fHint, C_DIM, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        RECT cr2 = clear_rect(W);
        bool chot = g_hover == HIT_CLEAR;
        bool cdown = g_press == HIT_CLEAR;
        COLORREF cf = cdown ? RGB(0x11, 0x15, 0x1B) : RGB(0x19, 0x1E, 0x27);
        panel(dc, cr2, 10, cf, chot ? C_BORDER2 : C_BORDER);
        put(dc, L"Clear", cr2.left, cr2.top, cr2.right - cr2.left, cr2.bottom - cr2.top,
            g_fHint, chot ? C_TEXT : C_DIM, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    // ---- log well ----
    {
        int wy = AY + 27;
        int fy = H - FOOT_H;
        int wh = fy - 12 - wy;
        if (wh < 40) wh = 40;
        RECT wr{ L, wy, R, wy + wh };
        panel(dc, wr, 8, C_WELL, C_BORDER);
        int rowH = 25;
        int visible = (wh - 18) / rowH;
        if (visible < 1) visible = 1;
        int first = g_logCount > visible ? g_logCount - visible : 0;
        int count = g_logCount - first;
        if (count == 0) {
            put(dc, L"No activity recorded", wr.left + 12, wy, wr.right - wr.left - 24, wh,
                g_fMono, C_FAINT, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        for (int i = 0; i < count; i++) {
            LogRow& lr = g_log[first + i];
            int ry = wy + 9 + i * rowH;
            put(dc, lr.time, wr.left + 12, ry, 62, rowH, g_fMono, C_FAINT,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            int tagW = lr.tag[0] ? 86 : 0;
            bool lastRow = (first + i == g_logCount - 1);
            put(dc, lr.msg, wr.left + 78, ry, wr.right - wr.left - 78 - 12 - tagW, rowH,
                g_fMono, lastRow ? C_TEXT : C_DIM,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            if (lr.tag[0])
                put(dc, lr.tag, wr.right - 12 - 84, ry, 84, rowH, g_fMono, lr.tagCol,
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }
    }

    // ---- footer ----
    {
        int fy = H - FOOT_H;
        hline(dc, 0, W, fy, C_BORDER);
        dot(dc, L + 3, fy + FOOT_H / 2, 3, g_busy ? C_CYAN : C_GREEN);
        put(dc, g_status, L + 14, fy, R - L - 160, FOOT_H, g_fSmall, C_DIM,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        put(dc, L"WorkingSet  \x00B7  StandbyList", R - 180, fy, 180, FOOT_H, g_fHint, C_FAINT,
            DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }

    // outer 1px frame
    HBRUSH fb = CreateSolidBrush(C_BORDER);
    FrameRect(dc, &cr, fb);
    DeleteObject(fb);

    BitBlt(dc0, 0, 0, W, H, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob);
    DeleteObject(bm);
    DeleteDC(dc);
    EndPaint(h, &ps);
}

// ---------- worker threads ----------
static DWORD WINAPI optimize_thread(LPVOID) {
    tick();
    double before = g_usedGb;

    enable_priv(L"SeProfileSingleProcessPrivilege");
    enable_priv(L"SeIncreaseQuotaPrivilege");

    DWORD pids[2048], needed = 0;
    int total = 0, trimmed = 0;
    if (EnumProcesses(pids, sizeof(pids), &needed)) {
        total = (int)(needed / sizeof(DWORD));
        for (int i = 0; i < total; i++) {
            if (!pids[i]) continue;
            HANDLE hp = OpenProcess(PROCESS_SET_QUOTA | PROCESS_QUERY_LIMITED_INFORMATION,
                                    FALSE, pids[i]);
            if (!hp) continue;
            if (EmptyWorkingSet(hp)) trimmed++;
            CloseHandle(hp);
        }
    }

    flush_file_cache();
    purge_standby();
    Sleep(350);
    tick();

    double freed = before - g_usedGb;
    if (freed < 0) freed = 0;

    g_procCount = total;
    g_trimmed   = trimmed;
    g_freed     = freed;
    g_ranOnce   = true;
    PostMessageW(g_hwnd, WM_OPT_DONE, 0, 0);
    return 0;
}

// ---------- window ----------
static HFONT mkfont(const wchar_t* face, int px, int weight, bool mono = false) {
    return CreateFontW(-px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       mono ? FIXED_PITCH : DEFAULT_PITCH, face);
}

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_hwnd = h;
        const wchar_t* UI = L"Segoe UI Variable Text";
        const wchar_t* DP = L"Segoe UI Variable Display";
        g_fTitle   = mkfont(UI, 13, FW_SEMIBOLD);
        g_fH1      = mkfont(DP, 18, FW_SEMIBOLD);
        g_fHero    = mkfont(DP, 40, FW_SEMIBOLD);
        g_fUnit    = mkfont(UI, 15, FW_SEMIBOLD);
        g_fLabel   = mkfont(UI, 10, FW_SEMIBOLD);
        g_fSmall   = mkfont(UI, 12, FW_NORMAL);
        g_fStat    = mkfont(DP, 18, FW_SEMIBOLD);
        g_fHint    = mkfont(UI, 11, FW_NORMAL);
        g_fSection = mkfont(UI, 13, FW_SEMIBOLD);
        g_fBtn     = mkfont(UI, 12, FW_SEMIBOLD);
        g_fChip    = mkfont(UI, 10, FW_SEMIBOLD);
        g_fTiny    = mkfont(UI, 10, FW_NORMAL);
        g_fMono    = mkfont(L"Cascadia Mono", 12, FW_NORMAL, true);

        tick();
        push_log(L"Memory telemetry online", L"INIT", C_FAINT);
        SetTimer(h, 1, 1000, NULL);
        return 0;
    }

    case WM_PAINT:
        paint(h);
        return 0;

    case WM_TIMER:
        if (!g_busy) tick();
        InvalidateRect(h, NULL, FALSE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        InvalidateRect(h, NULL, FALSE);
        return 0;

    case WM_GETMINMAXINFO: {
        auto* mmi = (MINMAXINFO*)lp;
        mmi->ptMinTrackSize.x = 464;
        mmi->ptMinTrackSize.y = 560;
        return 0;
    }

    case WM_NCCALCSIZE:
        if (wp) {
            if (IsZoomed(h)) {
                MONITORINFO mi{ sizeof(mi) };
                if (GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi)) {
                    auto* p = (NCCALCSIZE_PARAMS*)lp;
                    p->rgrc[0] = mi.rcWork;
                }
            }
            return 0;
        }
        break;

    case WM_NCHITTEST: {
        POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        RECT c; GetClientRect(h, &c);
        int W = c.right, H = c.bottom;
        POINT q = p;
        ScreenToClient(h, &q);
        const int BS = 6;
        if (!IsZoomed(h)) {
            bool l = q.x < BS, r = q.x >= W - BS, t = q.y < BS, b = q.y >= H - BS;
            if (t && l) return HTTOPLEFT;
            if (t && r) return HTTOPRIGHT;
            if (b && l) return HTBOTTOMLEFT;
            if (b && r) return HTBOTTOMRIGHT;
            if (l) return HTLEFT;
            if (r) return HTRIGHT;
            if (t) return HTTOP;
            if (b) return HTBOTTOM;
        }
        if (q.y < TITLE_H && hit_ui(h, q) == HIT_NONE) return HTCAPTION;
        return HTCLIENT;
    }

    case WM_MOUSEMOVE: {
        if (!g_tracking) {
            TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE, h, 0 };
            TrackMouseEvent(&t);
            g_tracking = true;
        }
        POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int id = hit_ui(h, p);
        if (id != g_hover) {
            g_hover = id;
            InvalidateRect(h, NULL, FALSE);
        }
        SetCursor(LoadCursor(NULL, (id == HIT_OPT || id == HIT_CLEAR) ? IDC_HAND : IDC_ARROW));
        return 0;
    }

    case WM_MOUSELEAVE:
        g_tracking = false;
        if (g_hover) { g_hover = HIT_NONE; InvalidateRect(h, NULL, FALSE); }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int id = hit_ui(h, p);
        if (id == HIT_OPT && !g_busy) {
            g_press = HIT_OPT;
            SetCapture(h);
            InvalidateRect(h, NULL, FALSE);
        } else if (id == HIT_CLEAR) {
            g_press = HIT_CLEAR;
            SetCapture(h);
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int id = hit_ui(h, p);
        int was = g_press;
        g_press = HIT_NONE;
        if (GetCapture() == h) ReleaseCapture();
        if (was == HIT_OPT && id == HIT_OPT && !g_busy) {
            g_busy = true;
            wcscpy(g_status, L"Optimizing memory\x2026");
            push_log(L"Scanning process memory", L"", C_DIM);
            CreateThread(NULL, 0, optimize_thread, NULL, 0, NULL);
        } else if (was == HIT_CLEAR && id == HIT_CLEAR) {
            g_logCount = 0;
        } else if (was == HIT_NONE && id >= HIT_MIN) {
            if (id == HIT_MIN) ShowWindow(h, SW_MINIMIZE);
            else if (id == HIT_MAX) ShowWindow(h, IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE);
            else if (id == HIT_CLOSE) PostMessageW(h, WM_CLOSE, 0, 0);
        }
        InvalidateRect(h, NULL, FALSE);
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (g_press != HIT_NONE) {
            g_press = HIT_NONE;
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;

    case WM_OPT_DONE: {
        g_busy = false;
        g_hover = HIT_NONE;
        wchar_t line[96], tag[24];
        swprintf(line, 96, L"Trimmed %d of %d processes", g_trimmed, g_procCount);
        swprintf(tag, 24, L"-%.2f GB", g_freed);
        push_log(line, tag, g_freed > 0.001 ? C_CYAN : C_FAINT);
        swprintf(g_status, 96, L"Reclaimed %.2f GB", g_freed);
        InvalidateRect(h, NULL, FALSE);
        return 0;
    }

    case WM_CLOSE:
        DestroyWindow(h);
        return 0;

    case WM_DESTROY:
        KillTimer(h, 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int) {
    int show = SW_SHOWNORMAL;
    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = inst;
    wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon         = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm       = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    std::wstring cls = OBFW(L"MemDuctWnd").str();
    wc.lpszClassName = cls.c_str();
    RegisterClassExW(&wc);

    const int CW = 464, CH = 570;
    DWORD style = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU;
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int sx = (sw - CW) / 2, sy = (sh - CH) / 2;

    g_hwnd = CreateWindowExW(WS_EX_APPWINDOW, cls.c_str(), L"MemDuct 2.1", style,
                sx, sy, CW, CH, NULL, NULL, inst, NULL);

    ShowWindow(g_hwnd, show);
    UpdateWindow(g_hwnd);

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
