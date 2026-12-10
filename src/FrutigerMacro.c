#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <winsock2.h>
#include <commctrl.h>
#include <commdlg.h>
#include <mmsystem.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <richedit.h>
#include <uxtheme.h>
#include <wininet.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>

#define WM_STATUS (WM_APP + 1)
#define WM_DONE   (WM_APP + 2)
#define WM_GOBREAK (WM_APP + 12)
#define WM_TRAY    (WM_APP + 13)
#define WM_CLKSTOP (WM_APP + 14)
#define WM_HL     (WM_APP + 3)
#define HL(i) PostMessageW(hMain, WM_HL, (WPARAM)(INT_PTR)(i), 0)
#define HLJ(j, i) do { if (!(j)->clip) HL(i); } while (0)

enum { EV_KD, EV_KU, EV_MV, EV_LD, EV_LU, EV_RD, EV_RU, EV_MD, EV_MU,
       EV_X1D, EV_X1U, EV_X2D, EV_X2U, EV_WH, EV_HW, EV_TYPE, EV_COUNT };
static const char *EVN[] = { "KD","KU","MV","LD","LU","RD","RU","MD","MU",
                             "X1D","X1U","X2D","X2U","WH","HW","TYPE" };

typedef struct { DWORD delay; int type, a, b, c; wchar_t *text; } Ev;

enum { ID_REC = 101, ID_STOP, ID_PLAY, ID_SAVE, ID_LOAD, ID_CLEAR, ID_REPEAT, ID_SPEED, ID_MOVES,
       ID_TEXT = 201, ID_FIXWPM, ID_FIXMS, ID_HUMAN, ID_WPM, ID_MS, ID_DELAY, ID_TYPOS, ID_TYPE, ID_TSTOP,
       ID_TYPOP, ID_BURSTP, ID_PAUSEP, ID_MISSP, ID_TYPOSEV, ID_MMISS, ID_CHUNK, ID_CHUNKMAX, ID_BRKMIN, ID_BRKMAX, ID_GO, ID_LOADTXT, ID_DIFFFIX, ID_NAVMS, ID_DEDITS,
       ID_LIST = 601, ID_EDELAY, ID_EEVENT, ID_EARGS, ID_EUPD, ID_EINS, ID_EDEL, ID_EUP, ID_EDOWN,
       ID_ESCALE, ID_ESCALEGO, ID_ESTRIP, ID_ESAVE, ID_PRESET, ID_PSAVE, ID_PDEL,
       ID_UACTION = 701, ID_KBLOCK, ID_MAGIC, ID_UNOTES,
       ID_CPS = 801, ID_CBTN, ID_CX, ID_CY, ID_CPICK, ID_CCOUNT, ID_CSTART, ID_CSTOP,
       ID_TEST = 501, ID_TRESTART, ID_TCLEAR, ID_TNEW, ID_TFIN, ID_TAPPLY, ID_TCLOSE, ID_TEDIT,
       ID_HK0 = 301, ID_HK1, ID_HK2, ID_HK3, ID_HKAPPLY, ID_STATUS = 400 };

#define DEF_TYPO  2.5
#define DEF_BURST 50.0
#define DEF_PAUSE 12.0
#define DEF_MISS  8.0
#define DEF_SEV   40.0

enum { HK_REC, HK_PLAY, HK_TYPE, HK_STOP, HK_CLIP, HK_N };
static const wchar_t *HKKEY[HK_N] = { L"Record", L"Play", L"AutoType", L"StopAll", L"TypeClipboard" };
static WORD hkVal[HK_N] = { VK_F9, VK_F10, VK_F11, VK_F8, (WORD)('V' | ((HOTKEYF_CONTROL | HOTKEYF_ALT) << 8)) };

static HWND hMain, hFrame, hBtn[HK_N], hHk[HK_N];
static HHOOK hkKb, hkMs;
static Ev *ev; static int nev, cap;
static int night;   /* night (dark) theme — driven by brk[BRK_NIGHT] */
/* ---- fixed cosmetic defaults (formerly the Breakers panel) ---- */
enum { BRK_NIGHT, BRK_TRAY, BRK_SPLASH, BRK_BUBBLES, BRK_CONFIRM, BRK_N };
static int brk[BRK_N] = { 0, 0, 1, 1, 0 };   /* night off, tray off, splash/bubbles on, confirm off */
static volatile LONG recording, playing, typing, stopFlag;
static volatile LONG goSkip, inBreak, paused, clicking;
static double pausedTotal, pauseT0;
static DWORD lastT, lastMoveT;
static int recMoves = 1, playReps = 1, playHumanize = 0;
static double playSpeed = 1.0;
static wchar_t iniPath[MAX_PATH];
static double qpf;
static BYTE keyDown[256];
static int btnDown[5];
static float dpi = 1.0f, uiScale = 1.0f;

static int S(int v) { return (int)(v * dpi * uiScale + 0.5f); }

static double nowMs(void) { LARGE_INTEGER c; QueryPerformanceCounter(&c); return c.QuadPart * 1000.0 / qpf; }

static int waitUntil(double target) {
    for (;;) {
        if (stopFlag) return 0;
        if (paused) { if (pauseT0 == 0) pauseT0 = nowMs(); Sleep(30); continue; }
        if (pauseT0 != 0) { pausedTotal += nowMs() - pauseT0; pauseT0 = 0; }   /* don't rush to catch up after a pause */
        double r = (target + pausedTotal) - nowMs();
        if (r <= 0) return 1;
        Sleep(r > 16 ? 10 : (r > 2 ? 1 : 0));
    }
}
static int waitMs(double ms) { return waitUntil(nowMs() + ms); }

static void status(const wchar_t *fmt, ...) {
    wchar_t *b = malloc(512 * sizeof(wchar_t));
    va_list ap; va_start(ap, fmt); _vsnwprintf(b, 511, fmt, ap); va_end(ap); b[511] = 0;
    PostMessageW(hMain, WM_STATUS, 0, (LPARAM)b);
}

static void push(Ev e) {
    if (nev == cap) { cap = cap ? cap * 2 : 4096; ev = realloc(ev, cap * sizeof(Ev)); }
    ev[nev++] = e;
}
static void clearEv(void) { for (int i = 0; i < nev; i++) free(ev[i].text); nev = 0; }

static void rec(DWORD t, int type, int a, int b, int c) {
    Ev e = {0};
    e.delay = nev ? t - lastT : 0; lastT = t;
    e.type = type; e.a = a; e.b = b; e.c = c;
    push(e);
}

static int isHotkeyVk(DWORD vk) {
    for (int i = 0; i < HK_N; i++) if (hkVal[i] && LOBYTE(hkVal[i]) == vk) return 1;
    return 0;
}

static LRESULT CALLBACK KbProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && recording) {
        KBDLLHOOKSTRUCT *k = (KBDLLHOOKSTRUCT *)lp;
        if (!(k->flags & LLKHF_INJECTED) && !isHotkeyVk(k->vkCode)) {
            int up = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
            rec(k->time, up ? EV_KU : EV_KD, k->vkCode, k->scanCode, (k->flags & LLKHF_EXTENDED) ? 1 : 0);
        }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

static int overOwnWindow(POINT p) {
    HWND w = WindowFromPoint(p);
    return w && GetAncestor(w, GA_ROOT) == hFrame;
}

static LRESULT CALLBACK MsProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && recording) {
        MSLLHOOKSTRUCT *m = (MSLLHOOKSTRUCT *)lp;
        if (!(m->flags & LLMHF_INJECTED)) {
            int t = -1, d = 0, x1 = HIWORD(m->mouseData) == XBUTTON1;
            switch (wp) {
            case WM_MOUSEMOVE:
                if (recMoves && m->time - lastMoveT >= 8) { t = EV_MV; lastMoveT = m->time; }
                break;
            case WM_LBUTTONDOWN: t = EV_LD; break;
            case WM_LBUTTONUP:   t = EV_LU; break;
            case WM_RBUTTONDOWN: t = EV_RD; break;
            case WM_RBUTTONUP:   t = EV_RU; break;
            case WM_MBUTTONDOWN: t = EV_MD; break;
            case WM_MBUTTONUP:   t = EV_MU; break;
            case WM_XBUTTONDOWN: t = x1 ? EV_X1D : EV_X2D; break;
            case WM_XBUTTONUP:   t = x1 ? EV_X1U : EV_X2U; break;
            case WM_MOUSEWHEEL:  t = EV_WH; d = (short)HIWORD(m->mouseData); break;
            case WM_MOUSEHWHEEL: t = EV_HW; d = (short)HIWORD(m->mouseData); break;
            }
            if (t >= 0 && (t == EV_MV || !overOwnWindow(m->pt)))
                rec(m->time, t, m->pt.x, m->pt.y, d);
        }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

/* ---------- input injection ---------- */

static void sendKey(int vk, int scan, int ext, int up) {
    INPUT in = {0};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = scan ? 0 : (WORD)vk;
    in.ki.wScan = (WORD)scan;
    in.ki.dwFlags = (scan ? KEYEVENTF_SCANCODE : 0) | (up ? KEYEVENTF_KEYUP : 0) | (ext ? KEYEVENTF_EXTENDEDKEY : 0);
    SendInput(1, &in, sizeof in);
}

static void sendVk(WORD vk, int up) {
    INPUT in = {0};
    in.type = INPUT_KEYBOARD; in.ki.wVk = vk; in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    SendInput(1, &in, sizeof in);
}

static void sendChar(wchar_t ch) {
    if (ch == L'\n') { sendVk(VK_RETURN, 0); sendVk(VK_RETURN, 1); return; }
    if (ch == L'\t') { sendVk(VK_TAB, 0); sendVk(VK_TAB, 1); return; }
    if (ch == 8)     { sendVk(VK_BACK, 0); sendVk(VK_BACK, 1); return; }
    INPUT in[2] = {0};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wScan = in[1].ki.wScan = ch;
    in[0].ki.dwFlags = KEYEVENTF_UNICODE;
    in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

/* Button press at the current cursor, with no move — avoids absolute-coordinate
   jitter that nudges the cursor on every at-cursor auto-click. */
static void mouseBtn(DWORD flag, int data) {
    INPUT in = {0};
    in.type = INPUT_MOUSE;
    in.mi.mouseData = data;
    in.mi.dwFlags = flag;
    SendInput(1, &in, sizeof in);
}

static void sendMouse(int x, int y, DWORD flags, int data) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    INPUT in = {0};
    in.type = INPUT_MOUSE;
    in.mi.dx = MulDiv(x - vx, 65535, vw - 1);
    in.mi.dy = MulDiv(y - vy, 65535, vh - 1);
    in.mi.mouseData = data;
    in.mi.dwFlags = flags | MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    SendInput(1, &in, sizeof in);
}

static const DWORD MFLAG[] = { 0, 0, 0, MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTDOWN,
    MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP,
    MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP };

static void doEv(Ev *e) {
    switch (e->type) {
    case EV_KD: case EV_KU: {
        int up = e->type == EV_KU;
        sendKey(e->a, e->b, e->c, up);
        keyDown[e->a & 255] = !up;
    } break;
    case EV_MV: sendMouse(e->a, e->b, 0, 0); break;
    case EV_WH: sendMouse(e->a, e->b, MOUSEEVENTF_WHEEL, e->c); break;
    case EV_HW: sendMouse(e->a, e->b, MOUSEEVENTF_HWHEEL, e->c); break;
    case EV_TYPE:
        for (wchar_t *p = e->text; p && *p && !stopFlag; p++) { sendChar(*p); Sleep(4); }
        break;
    default: {
        int data = (e->type >= EV_X1D && e->type <= EV_X1U) ? XBUTTON1 : (e->type >= EV_X2D ? XBUTTON2 : 0);
        sendMouse(e->a, e->b, MFLAG[e->type], data);
        int btn = (e->type - EV_LD) / 2, down = !((e->type - EV_LD) & 1);
        if (btn >= 0 && btn < 5) btnDown[btn] = down;
    }
    }
}

static void releaseAll(void) {
    for (int i = 0; i < 256; i++) if (keyDown[i]) { sendVk((WORD)i, 1); keyDown[i] = 0; }
    static const DWORD up[5] = { MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_XUP, MOUSEEVENTF_XUP };
    POINT p; GetCursorPos(&p);
    for (int i = 0; i < 5; i++) if (btnDown[i]) { sendMouse(p.x, p.y, up[i], i == 3 ? XBUTTON1 : (i == 4 ? XBUTTON2 : 0)); btnDown[i] = 0; }
}

static int modsDown(void) {
    static const int K[] = { VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN };
    for (int i = 0; i < 5; i++) if (GetAsyncKeyState(K[i]) & 0x8000) return 1;
    return 0;
}
static void waitModsUp(void) {
    double t0 = nowMs();
    while (modsDown() && !stopFlag && nowMs() - t0 < 3000) Sleep(10);
}

static double rnd(void); static double gauss(void); static double rrange(double, double);
static DWORD WINAPI PlayThread(LPVOID unused) {
    (void)unused;
    int playHuman = playHumanize;
    waitModsUp();
    for (int r = 0; (playReps == 0 || r < playReps) && !stopFlag; r++) {
        if (playReps == 0) status(L"Playing — loop %d (infinite)%s", r + 1, playHuman ? L" · humanized" : L"");
        else status(L"Playing — loop %d of %d%s", r + 1, playReps, playHuman ? L" · humanized" : L"");
        double t0 = nowMs(), tgt = 0;
        for (int i = 0; i < nev; i++) {
            double d = ev[i].delay / playSpeed;
            if (playHuman && ev[i].delay > 0) {
                double f = 1.0 + 0.22 * gauss(); if (f < 0.6) f = 0.6; if (f > 1.6) f = 1.6;
                d *= f;
                if (rnd() < 0.04) d += rrange(120, 500);   /* occasional human hesitation */
            }
            tgt += d;
            if (!waitUntil(t0 + tgt)) break;
            doEv(&ev[i]);
        }
    }
    releaseAll();
    InterlockedExchange(&playing, 0);
    PostMessageW(hMain, WM_DONE, 0, 0);
    return 0;
}

/* ---------- Instruct / Humanizer ---------- */

typedef struct {
    wchar_t *text; int mode, wpm, ms, delay, typos, typoSev;
    double typoP, burstP, pauseP, missRate;
    int docsSafe, start, pending, stopAt, stopExtra, clip;
    int autoGo, chunkMin, chunkMax, chunk; double brkMin, brkMax;
} TypeJob;

static volatile int resumeIdx, resumePending;
static wchar_t *resumeText;

static unsigned long long rs = 88172645463325252ULL;
static double rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (rs >> 11) * (1.0 / 9007199254740992.0); }
static double gauss(void) { double u = rnd() + 1e-12, v = rnd(); return sqrt(-2 * log(u)) * cos(6.283185307 * v); }
static double rrange(double a, double b) { return a + (b - a) * rnd(); }

static const char *ROWS[] = { "qwertyuiop", "asdfghjkl", "zxcvbnm" };
static wchar_t neighbor(wchar_t ch) {
    int upper = iswupper(ch); char c = (char)towlower(ch);
    for (int r = 0; r < 3; r++) {
        const char *p = strchr(ROWS[r], c);
        if (!p) continue;
        int i = (int)(p - ROWS[r]), n = (int)strlen(ROWS[r]);
        int j = (i == 0) ? 1 : (i == n - 1) ? i - 1 : (rnd() < 0.5 ? i - 1 : i + 1);
        wchar_t o = ROWS[r][j];
        return upper ? towupper(o) : o;
    }
    return 0;
}

static int needsShift(wchar_t c) { return iswupper(c) || (c && wcschr(L"~!@#$%^&*()_+{}|:\"<>?", c)); }

typedef struct { double base, mul, burstP, pauseP, owe; int burst; } HState;

static double hDelay(HState *s, wchar_t c, wchar_t prev) {
    if (s->burst <= 0) {
        s->burst = 3 + (int)(rnd() * 9);
        s->mul = rnd() < s->burstP ? rrange(0.45, 0.75) : rrange(0.85, 1.15);
    }
    s->burst--;
    double d = s->base * s->mul * (1 + 0.3 * gauss());
    if (c == prev) d *= 0.7;
    if (needsShift(c)) d += s->base * 0.4;
    d += 3.5 * gauss() + rrange(-1.5, 1.5);   /* fine per-key twitch: a few literal ms of jitter */
    if (d < 18) d = 18;
    /* keep the dips and peaks, but bleed the running drift back so the keystroke
       rate converges on the target WPM instead of running fast forever */
    double dd = d - s->owe * 0.25;
    if (dd < 12) dd = 12;
    s->owe += dd - s->base;
    if (s->owe >  s->base * 8) s->owe =  s->base * 8;
    if (s->owe < -s->base * 8) s->owe = -s->base * 8;
    return dd;
}

static double hPause(HState *s, wchar_t c) {
    double p = 0;
    if (c == L' ') { if (rnd() < s->pauseP) p = rrange(250, 700); if (rnd() < 0.3) s->burst = 0; }
    else if (c && wcschr(L".!?", c)) { p = rrange(350, 1100); s->burst = 0; }
    else if (c && wcschr(L",;:", c)) p = rrange(150, 450);
    else if (c == L'\n') { p = rrange(400, 1400); s->burst = 0; }
    if (rnd() < s->pauseP * 0.05) p += rrange(900, 2600);
    return p;
}

static int lagLength(void) {
    double r = rnd();
    if (r < 0.25) return 0;
    if (r < 0.60) return 1 + (int)(rnd() * 3);
    if (r < 0.90) return 4 + (int)(rnd() * 5);
    return 9 + (int)(rnd() * 8);
}

/* Run the caret n steps with a pace that varies every time: a random top speed for
   this run, ramping down from a deliberate first press like a held/spammed key. */
static void caretRun(int vk, int n) {
    double iv = rrange(52, 115), floor = rrange(13, 36);
    for (int k = 0; k < n && !stopFlag; k++) {
        sendVk(vk, 0); sendVk(vk, 1);
        waitMs(iv * (0.78 + 0.44 * rnd()));
        iv *= 0.82; if (iv < floor) iv = floor;
    }
}

static int wordSpan(const wchar_t *t, int i, int len) { int n = 0; while (i + n < len && iswalpha(t[i + n])) n++; return n; }
static int wordHard(const wchar_t *t, int i, int wl) {
    int run = 0, mx = 0, rare = 0;
    for (int k = 0; k < wl; k++) {
        wchar_t c = towlower(t[i + k]);
        int vowel = (c == L'a' || c == L'e' || c == L'i' || c == L'o' || c == L'u' || c == L'y');
        if (!vowel) { if (++run > mx) mx = run; } else run = 0;
        if (wcschr(L"qxzjkwvf", c)) rare++;
    }
    return wl + (mx >= 3 ? mx * 2 : 0) + rare * 2;
}
static void misspell(const wchar_t *w, int wl, wchar_t *out) {
    for (int k = 0; k <= wl; k++) out[k] = w[k];
    if (wl < 3) { out[wl] = w[wl - 1]; out[wl + 1] = 0; return; }
    int kind = (int)(rnd() * 4), p = 1 + (int)(rnd() * (wl - 2));
    if (kind == 0 && p < wl - 1) { wchar_t t = out[p]; out[p] = out[p + 1]; out[p + 1] = t; }
    else if (kind == 1) out[p] = neighbor(out[p]);
    else if (kind == 2) { for (int k = wl; k > p; k--) out[k] = out[k - 1]; out[wl + 1] = 0; }
    else { for (int k = p; k < wl; k++) out[k] = out[k + 1]; }
    if (!wcscmp(out, w)) { out[p] = neighbor(w[p]); out[wl] = 0; }
}
/* Fumble a hard word: type a wrong spelling or two, delete back, then get it right. */
static int struggleWord(TypeJob *j, HState *s, const wchar_t *word, int wl, int at) {
    double sev = j->typoSev / 100.0; if (sev < 0) sev = 0; if (sev > 1) sev = 1;
    int tries = 1 + (rnd() < 0.25 + 0.4 * sev ? 1 : 0);
    wchar_t prev = L' ';
    for (int a = 0; a < tries && !stopFlag; a++) {
        wchar_t att[80]; misspell(word, wl, att); int al = (int)wcslen(att), ex = 0;
        for (int k = 0; k < al && !stopFlag; k++) { if (!waitMs(hDelay(s, att[k], prev))) return 0; sendChar(att[k]); prev = att[k]; j->stopExtra = ++ex; }
        if (stopFlag) return 0;
        if (!waitMs(rrange(220, 600) + 300 * sev)) return 0;
        for (int k = 0; k < al && !stopFlag; k++) { sendChar(8); j->stopExtra = --ex; double b = rrange(40, 90); if (rnd() < 0.1) b += rrange(120, 260); if (!waitMs(b)) return 0; }
        if (stopFlag) return 0;
        j->stopExtra = 0;
        if (!waitMs(rrange(150, 450))) return 0;
        prev = L' ';
    }
    for (int k = 0; k < wl && !stopFlag; k++) { if (!waitMs(hDelay(s, word[k], prev))) return 0; HLJ(j, at + k); sendChar(word[k]); prev = word[k]; j->stopAt = at + k + 1; j->stopExtra = 0; }
    return 1;
}

static void humanType(TypeJob *j) {
    HState s = { 60000.0 / (j->wpm * 5.0), 1.0, j->burstP / 100.0, j->pauseP / 100.0, 0 };
    double base0 = s.base;
    double typoP = j->typos ? j->typoP / 100.0 : 0;
    int len = (int)wcslen(j->text), safeUntil = -1, extra = 0, sinceBreak = 0;
    rs ^= GetTickCount64() * 2654435761ULL;
    j->stopAt = j->start; j->stopExtra = 0;

    for (int i = j->start; i < len && !stopFlag; i++) {
        if (i > 400 && s.base < base0 * 1.3) s.base *= 1.00004;   /* gentle fatigue: typing drifts slower over a long passage */
        wchar_t c = j->text[i], prev = i ? j->text[i - 1] : 0;
        if (c == L'\r') continue;

        /* word-level: hesitate on hard words, and sometimes fumble the spelling first */
        if (iswalpha(c) && i > safeUntil && (i == 0 || !iswalpha(j->text[i - 1]))) {
            int wl = wordSpan(j->text, i, len);
            if (wl >= 8 || (wl >= 4 && wordHard(j->text, i, wl) >= 11)) {
                double sev = j->typoSev / 100.0; if (sev < 0) sev = 0; if (sev > 1) sev = 1;
                if (j->typos && wl <= 60 && rnd() < 0.06 + 0.12 * sev) {
                    if (!struggleWord(j, &s, j->text + i, wl, i)) break;
                    safeUntil = i + wl; sinceBreak += wl; i += wl - 1;
                    double p = hPause(&s, j->text[i]); if (p > 0 && !waitMs(p)) break;
                    continue;
                }
                if (rnd() < 0.20 + 0.15 * sev && !waitMs(rrange(300, 900) * (0.5 + sev))) break;
            }
        }

        if (!waitMs(hDelay(&s, c, prev))) break;

        wchar_t wrong = (i > safeUntil && iswalpha(c) && rnd() < typoP) ? neighbor(c) : 0;
        if (wrong) {
            double sev = j->typoSev / 100.0; if (sev < 0) sev = 0; if (sev > 1) sev = 1;
            HLJ(j, i);
            sendChar(wrong); extra = 1; j->stopExtra = extra;

            if (rnd() < j->missRate) {                       /* miss it — the wrong letter just stays in */
                extra = 0; j->stopExtra = 0; j->stopAt = i + 1; safeUntil = i + 1;
                double pm = hPause(&s, c); if (pm > 0 && !waitMs(pm)) break;
                continue;                                    /* don't type c; the slip stands in for it */
            }

            int want = (int)(lagLength() * (0.35 + 1.8 * sev) + 0.5), sent = 0, crossed = 0;
            wchar_t pc = wrong;
            for (int k = i + 1; k < len && sent < want && !stopFlag; k++) {
                wchar_t nc = j->text[k];
                if (nc == L'\r') continue;
                if (nc == L'\n') break;
                if (j->docsSafe && !(iswalnum(nc) || nc == L'\'' || nc == 0x2019)) break;
                if (nc == L' ') crossed = 1;
                if (!waitMs(hDelay(&s, nc, pc))) break;
                HLJ(j, k); sendChar(nc); sent++; pc = nc; extra++; j->stopExtra = extra;
            }
            if (stopFlag) break;
            if (!waitMs(rrange(200, 500) + 500 * sev + sent * 25)) break;   /* worse typo = longer to spot */

            if (crossed && sent > 0) {
                /* spotted it a word or more back: run the caret over to it, fix in place, run back */
                extra = 0; j->stopExtra = 0;
                caretRun(VK_LEFT, sent);                      /* travel over to the slip (pace varies each run) */
                if (stopFlag) break;
                waitMs(rrange(60, 150));
                sendChar(8);                                 /* delete the wrong letter (left of caret) */
                waitMs(rrange(70, 150));
                HLJ(j, i); sendChar(c);                      /* type the right one where it belongs */
                waitMs(rrange(60, 150));
                caretRun(VK_RIGHT, sent);                     /* and back to where we were */
                if (stopFlag) break;
                if (!waitMs(rrange(120, 300))) break;
                safeUntil = i + sent + 1; j->stopAt = i + sent + 1;
                i += sent;                                   /* those letters are already correct — skip them */
                double pr = hPause(&s, c); if (pr > 0 && !waitMs(pr)) break;
                continue;
            }

            /* caught within a word: backspace it all out and retype from the slip */
            for (int k = 0; k <= sent && !stopFlag; k++) {
                HLJ(j, i + sent - k);
                sendChar(8); extra--; j->stopExtra = extra;
                double bd = rrange(45, 95);
                if (rnd() < 0.08) bd += rrange(120, 300);
                if (!waitMs(bd)) break;
            }
            if (stopFlag || !waitMs(rrange(100, 260))) break;
            safeUntil = i + sent + 2;
        }
        HLJ(j, i);
        sendChar(c);
        j->stopAt = i + 1;
        if (j->autoGo && i + 1 < len && ++sinceBreak >= j->chunk && (c == L' ' || c == L'\n')) {
            sinceBreak = 0;
            j->chunk = (int)rrange(j->chunkMin, j->chunkMax);   /* fresh target so breaks aren't evenly spaced */
            double endT = nowMs() + rrange(j->brkMin, j->brkMax);
            InterlockedExchange(&goSkip, 0);
            PostMessageW(hMain, WM_GOBREAK, 1, 0);
            while (!stopFlag && !goSkip) {
                double rem = endT - nowMs(); if (rem <= 0) break;
                int secs = (int)(rem / 1000.0 + 0.5);
                status(L"Reading break — %d:%02d left · press GO to resume now", secs / 60, secs % 60);
                waitMs(500);
            }
            PostMessageW(hMain, WM_GOBREAK, 0, 0);
            if (stopFlag) break;
            InterlockedExchange(&goSkip, 0);
            status(L"Resuming…");
        }
        double p = hPause(&s, c);
        if (p > 0 && !waitMs(p)) break;
    }
}

static DWORD WINAPI TypeThread(LPVOID arg) {
    TypeJob *j = arg;
    int len = (int)wcslen(j->text);
    j->stopAt = j->start; j->stopExtra = j->pending;
    for (int s = j->delay; s > 0 && !stopFlag; s--) {
        status(j->start ? L"Resuming in %d… click into the target window" : L"Auto-type starts in %d… click into the target window", s);
        waitMs(1000);
    }
    if (!stopFlag) {
        waitModsUp();
        if (j->clip) status(L"Typing clipboard (%d characters)…", len);
        else status(j->start ? L"Resuming…" : L"Typing…");
        while (j->stopExtra > 0 && !stopFlag) { sendChar(8); j->stopExtra--; waitMs(rrange(60, 110)); }
        if (!stopFlag) {
            if (j->mode == ID_HUMAN) humanType(j);
            else {
                double per = j->mode == ID_FIXMS ? j->ms : 60000.0 / (j->wpm * 5.0);
                double t0 = nowMs(); int n = 0;
                for (int i = j->start; i < len && !stopFlag; i++) {
                    if (n && !waitUntil(t0 + per * n)) break;
                    HLJ(j, i);
                    sendChar(j->text[i]); n++;
                    j->stopAt = i + 1;
                }
            }
        }
    }
    if (!j->clip) {
        if (j->stopAt >= len && j->stopExtra == 0) { resumeIdx = 0; resumePending = 0; HL(-1); }
        else { resumeIdx = j->stopAt; resumePending = j->stopExtra; HL(j->stopAt); }
    }
    free(j->text); free(j);
    InterlockedExchange(&typing, 0);
    PostMessageW(hMain, WM_DONE, 0, 0);
    return 0;
}

/* ---------- file I/O ---------- */

static void putUtf8Escaped(FILE *f, const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = malloc(n); WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    for (char *p = s; *p; p++) {
        if (*p == '\n') fputs("\\n", f);
        else if (*p == '\t') fputs("\\t", f);
        else if (*p == '\\') fputs("\\\\", f);
        else if (*p != '\r') fputc(*p, f);
    }
    free(s);
}

static int saveMacro(const wchar_t *path) {
    FILE *f = _wfopen(path, L"wb");
    if (!f) return 0;
    fputs("FRUTIGERMACRO 1\n# <delay ms since previous> <event> <args>\n"
          "# KD/KU vk scan ext | MV/LD/LU/RD/RU/MD/MU/X1D/X1U/X2D/X2U x y | WH/HW x y delta | TYPE text\n", f);
    for (int i = 0; i < nev; i++) {
        Ev *e = &ev[i];
        fprintf(f, "%lu %s ", (unsigned long)e->delay, EVN[e->type]);
        if (e->type == EV_KD || e->type == EV_KU) {
            wchar_t nm[64] = L""; char u8[128] = "";
            GetKeyNameTextW((e->b << 16) | (e->c << 24), nm, 64);
            WideCharToMultiByte(CP_UTF8, 0, nm, -1, u8, sizeof u8, NULL, NULL);
            fprintf(f, "%d %d %d  # %s\n", e->a, e->b, e->c, u8);
        } else if (e->type == EV_WH || e->type == EV_HW) fprintf(f, "%d %d %d\n", e->a, e->b, e->c);
        else if (e->type == EV_TYPE) { putUtf8Escaped(f, e->text ? e->text : L""); fputc('\n', f); }
        else fprintf(f, "%d %d\n", e->a, e->b);
    }
    fclose(f);
    return 1;
}

static int loadMacro(const wchar_t *path) {
    FILE *f = _wfopen(path, L"rb");
    if (!f) return 0;
    clearEv();
    static char line[65536];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *p = line; while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#' || !strncmp(p, "DOOGMACRO", 9) || !strncmp(p, "FRUTIGERMACRO", 13)) continue;
        unsigned long d; char name[16]; int off = 0;
        if (sscanf(p, "%lu %15s%n", &d, name, &off) < 2) continue;
        int t = -1;
        for (int i = 0; i < EV_COUNT; i++) if (!_stricmp(name, EVN[i])) t = i;
        if (t < 0) continue;
        Ev e = {0}; e.delay = d; e.type = t;
        char *rest = p + off;
        if (t == EV_TYPE) {
            if (*rest == ' ') rest++;
            char *o = rest;
            for (char *q = rest; *q; q++) {
                if (*q == '\\' && q[1]) { q++; *o++ = *q == 'n' ? '\n' : *q == 't' ? '\t' : *q; }
                else *o++ = *q;
            }
            *o = 0;
            int n = MultiByteToWideChar(CP_UTF8, 0, rest, -1, NULL, 0);
            e.text = malloc(n * sizeof(wchar_t));
            MultiByteToWideChar(CP_UTF8, 0, rest, -1, e.text, n);
        } else {
            char *h = strchr(rest, '#'); if (h) *h = 0;
            sscanf(rest, "%d %d %d", &e.a, &e.b, &e.c);
        }
        push(e);
    }
    fclose(f);
    return 1;
}

static int fileDlg(wchar_t *buf, int save) {
    OPENFILENAMEW o = {0};
    buf[0] = 0;
    o.lStructSize = sizeof o; o.hwndOwner = hMain;
    o.lpstrFilter = L"FrutigerMacro macros (*.fmac;*.dmac)\0*.fmac;*.dmac\0All files\0*.*\0";
    o.lpstrFile = buf; o.nMaxFile = MAX_PATH; o.lpstrDefExt = L"fmac";
    o.Flags = save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST;
    return save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o);
}

/* ---------- hotkeys ---------- */

static void hkName(WORD hk, wchar_t *out, int n) {
    out[0] = 0;
    if (!hk) { wcscpy(out, L"none"); return; }
    BYTE vk = LOBYTE(hk), m = HIBYTE(hk);
    if (m & HOTKEYF_CONTROL) wcscat(out, L"Ctrl+");
    if (m & HOTKEYF_SHIFT) wcscat(out, L"Shift+");
    if (m & HOTKEYF_ALT) wcscat(out, L"Alt+");
    wchar_t k[32] = L"?";
    UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    LONG lp = sc << 16;
    if ((vk >= VK_PRIOR && vk <= VK_HELP) || vk == VK_DIVIDE || vk == VK_NUMLOCK) lp |= 1 << 24;
    if (vk >= VK_F1 && vk <= VK_F24) swprintf(k, 32, L"F%d", vk - VK_F1 + 1);
    else GetKeyNameTextW(lp, k, 32);
    wcsncat(out, k, n - wcslen(out) - 1);
}

static const wchar_t *BTNBASE[HK_N] = { L"Record", L"Play", L"Type", L"Stop", L"Clip" };
static void setTypeLabel(void);

static UINT hkMods(WORD v) {
    BYTE m = HIBYTE(v);
    return MOD_NOREPEAT | ((m & HOTKEYF_CONTROL) ? MOD_CONTROL : 0) |
           ((m & HOTKEYF_SHIFT) ? MOD_SHIFT : 0) | ((m & HOTKEYF_ALT) ? MOD_ALT : 0);
}
static void unregisterAll(void) { for (int i = 0; i < HK_N; i++) UnregisterHotKey(hFrame, i + 1); UnregisterHotKey(hFrame, HK_N + 1); UnregisterHotKey(hFrame, HK_N + 2); UnregisterHotKey(hFrame, HK_N + 3); }
static void registerAll(void) {
    for (int i = 0; i < HK_N; i++) if (hkVal[i]) RegisterHotKey(hFrame, i + 1, hkMods(hkVal[i]), LOBYTE(hkVal[i]));
    RegisterHotKey(hFrame, HK_N + 1, MOD_NOREPEAT, VK_F7);   /* fixed Pause/Resume */
    RegisterHotKey(hFrame, HK_N + 2, MOD_NOREPEAT, VK_F6);   /* fixed auto-clicker toggle */
    RegisterHotKey(hFrame, HK_N + 3, MOD_NOREPEAT, VK_F12);  /* fixed Magic type toggle */
}

static void applyHotkeys(int fromControls) {
    wchar_t nm[64], lbl[96], bad[256] = L"";
    for (int i = 0; i < HK_N; i++) {
        UnregisterHotKey(hFrame, i + 1);
        if (fromControls) hkVal[i] = (WORD)SendMessageW(hHk[i], HKM_GETHOTKEY, 0, 0);
        BYTE m = HIBYTE(hkVal[i]);
        UINT mods = MOD_NOREPEAT | ((m & HOTKEYF_CONTROL) ? MOD_CONTROL : 0) |
                    ((m & HOTKEYF_SHIFT) ? MOD_SHIFT : 0) | ((m & HOTKEYF_ALT) ? MOD_ALT : 0);
        hkName(hkVal[i], nm, 64);
        if (hkVal[i] && !RegisterHotKey(hFrame, i + 1, mods, LOBYTE(hkVal[i]))) {
            wcscat(bad, nm); wcscat(bad, L" ");
        }
        swprintf(lbl, 96, L"%s (%s)", (i == HK_TYPE && resumeIdx > 0) ? L"Resume" : BTNBASE[i], nm);
        if (hBtn[i]) SetWindowTextW(hBtn[i], lbl);
        if (!fromControls) SendMessageW(hHk[i], HKM_SETHOTKEY, hkVal[i], 0);
        wchar_t v[16]; swprintf(v, 16, L"%u", hkVal[i]);
        WritePrivateProfileStringW(L"Hotkeys", HKKEY[i], v, iniPath);
    }
    UnregisterHotKey(hFrame, HK_N + 1); RegisterHotKey(hFrame, HK_N + 1, MOD_NOREPEAT, VK_F7);   /* fixed Pause/Resume */
    UnregisterHotKey(hFrame, HK_N + 2); RegisterHotKey(hFrame, HK_N + 2, MOD_NOREPEAT, VK_F6);   /* fixed auto-clicker toggle */
    UnregisterHotKey(hFrame, HK_N + 3); RegisterHotKey(hFrame, HK_N + 3, MOD_NOREPEAT, VK_F12);  /* fixed Magic type toggle */
    if (bad[0]) status(L"Couldn't register %s— another app is using it. Pick a different combo.", bad);
    else if (fromControls) status(L"Hotkeys applied and saved.");
}

/* ---------- actions ---------- */

/* ---------- Frutiger Aero renderer ---------- */

typedef struct { int w, h; DWORD *px; HDC dc; HBITMAP bm, old; } Canvas;

static Canvas mkCanvas(int w, int h) {
    Canvas c = { w, h, NULL, NULL, NULL, NULL };
    BITMAPINFO bi = {0};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    c.dc = CreateCompatibleDC(NULL);
    c.bm = CreateDIBSection(c.dc, &bi, DIB_RGB_COLORS, (void **)&c.px, NULL, 0);
    c.old = SelectObject(c.dc, c.bm);
    return c;
}
static void freeCanvas(Canvas *c) { SelectObject(c->dc, c->old); DeleteObject(c->bm); DeleteDC(c->dc); }

static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static int lerpCol(int a, int b, double t) {
    int r = ((a >> 16) & 255) + (int)((((b >> 16) & 255) - ((a >> 16) & 255)) * t);
    int g = ((a >> 8) & 255) + (int)((((b >> 8) & 255) - ((a >> 8) & 255)) * t);
    int l = (a & 255) + (int)(((b & 255) - (a & 255)) * t);
    return (r << 16) | (g << 8) | l;
}
static void blend(Canvas *c, int x, int y, int col, double a) {
    if (x < 0 || y < 0 || x >= c->w || y >= c->h || a <= 0) return;
    if (a > 1) a = 1;
    DWORD *p = c->px + y * c->w + x;
    *p = (DWORD)lerpCol((int)(*p & 0xffffff), col, a);
}

static double sdRR(double px, double py, double x, double y, double w, double h, double r) {
    double qx = fabs(px - (x + w / 2)) - (w / 2 - r), qy = fabs(py - (y + h / 2)) - (h / 2 - r);
    return hypot(fmax(qx, 0), fmax(qy, 0)) + fmin(fmax(qx, qy), 0) - r;
}

#define BBOX(BX, BY, BW, BH, BP) \
    int x0 = (int)floor((BX) - (BP)), y0 = (int)floor((BY) - (BP)), x1 = (int)ceil((BX) + (BW) + (BP)), y1 = (int)ceil((BY) + (BH) + (BP)); \
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > c->w) x1 = c->w; if (y1 > c->h) y1 = c->h;

static void rrFill(Canvas *c, double x, double y, double w, double h, double r, int c1, int c2, double a1, double a2) {
    BBOX(x, y, w, h, 1)
    for (int py = y0; py < y1; py++) for (int px = x0; px < x1; px++) {
        double cov = clamp01(0.5 - sdRR(px + .5, py + .5, x, y, w, h, r));
        if (cov <= 0) continue;
        double t = clamp01((py + .5 - y) / h);
        blend(c, px, py, lerpCol(c1, c2, t), (a1 + (a2 - a1) * t) * cov);
    }
}

static void rrStroke(Canvas *c, double x, double y, double w, double h, double r, int col, double a, double width, int outside) {
    BBOX(x, y, w, h, width + 1)
    for (int py = y0; py < y1; py++) for (int px = x0; px < x1; px++) {
        double d = sdRR(px + .5, py + .5, x, y, w, h, r);
        double cov = outside ? clamp01(d + .5) * clamp01(width + .5 - d) : clamp01(.5 - d) * clamp01(d + width + .5);
        if (cov > 0) blend(c, px, py, col, a * cov);
    }
}

static void rrGloss(Canvas *c, double x, double y, double w, double h, double r, double frac, double aTop, double aBot) {
    double gh = h * frac;
    BBOX(x, y, w, gh, 1)
    for (int py = y0; py < y1; py++) for (int px = x0; px < x1; px++) {
        double cov = clamp01(0.5 - sdRR(px + .5, py + .5, x + 1, y + 1, w - 2, h - 2, r - 1));
        cov *= clamp01(y + gh - (py + .5) + .5);
        if (cov <= 0) continue;
        double t = clamp01((py + .5 - y) / gh);
        blend(c, px, py, 0xffffff, (aTop + (aBot - aTop) * t) * cov);
    }
}

static void rrGlow(Canvas *c, double x, double y, double w, double h, double r, double gx, double gy, double rad, int col, double a) {
    BBOX(x, y, w, h, 1)
    for (int py = y0; py < y1; py++) for (int px = x0; px < x1; px++) {
        double cov = clamp01(0.5 - sdRR(px + .5, py + .5, x, y, w, h, r));
        if (cov <= 0) continue;
        double f = clamp01(1 - hypot((px + .5 - gx) / rad, (py + .5 - gy) / (rad * 0.55)));
        if (f > 0) blend(c, px, py, col, a * cov * f * f);
    }
}

static void rrShadow(Canvas *c, double x, double y, double w, double h, double r, double blur, double a) {
    BBOX(x, y, w, h, blur)
    for (int py = y0; py < y1; py++) for (int px = x0; px < x1; px++) {
        double d = sdRR(px + .5, py + .5, x, y, w, h, r);
        if (d <= 0) continue;
        double f = clamp01(1 - d / blur);
        blend(c, px, py, 0x0a2a4a, a * f * f);
    }
}

static void disc(Canvas *c, double cx, double cy, double rad, int col, double a, double soft) {
    BBOX(cx - rad, cy - rad, rad * 2, rad * 2, soft + 1)
    for (int py = y0; py < y1; py++) for (int px = x0; px < x1; px++) {
        double d = hypot(px + .5 - cx, py + .5 - cy) - rad;
        double cov = clamp01(.5 - d / soft);
        if (cov > 0) blend(c, px, py, col, a * cov);
    }
}

static void ring(Canvas *c, double cx, double cy, double rad, int col, double a, double width) {
    BBOX(cx - rad, cy - rad, rad * 2, rad * 2, 2)
    for (int py = y0; py < y1; py++) for (int px = x0; px < x1; px++) {
        double d = hypot(px + .5 - cx, py + .5 - cy) - rad;
        double cov = clamp01(.5 - d) * clamp01(d + width + .5);
        if (cov > 0) blend(c, px, py, col, a * cov);
    }
}

static void segment(Canvas *c, double ax, double ay, double bx, double by, double th, int col, double a) {
    double mnx = fmin(ax, bx), mny = fmin(ay, by);
    BBOX(mnx, mny, fabs(bx - ax), fabs(by - ay), th + 1)
    double dx = bx - ax, dy = by - ay, L2 = dx * dx + dy * dy;
    for (int py = y0; py < y1; py++) for (int px = x0; px < x1; px++) {
        double qx = px + .5 - ax, qy = py + .5 - ay;
        double t = clamp01((qx * dx + qy * dy) / L2);
        double d = hypot(qx - dx * t, qy - dy * t);
        double cov = clamp01(th / 2 + .5 - d);
        if (cov > 0) blend(c, px, py, col, a * cov);
    }
}

static void bubble(Canvas *c, double cx, double cy, double r) {
    disc(c, cx, cy, r, 0xffffff, 0.10, 1);
    disc(c, cx + r * 0.25, cy + r * 0.3, r * 0.65, 0xbff4ff, 0.10, r * 0.5);
    ring(c, cx, cy, r, 0xffffff, 0.55, fmax(1.2, r * 0.05));
    disc(c, cx - r * 0.38, cy - r * 0.42, r * 0.26, 0xffffff, 0.75, r * 0.18);
    disc(c, cx + r * 0.42, cy + r * 0.48, r * 0.1, 0xffffff, 0.45, r * 0.08);
}



/* ---------- updater ---------- */

#define APP_VERSION   "2.0.8"
#define APP_VERSION_W L"2.0.8"
#ifdef ASTRO_BETA
#define APP_NAME_W L"Astro Beta"
#define UPD_JSON   L"beta.json"
#else
#define APP_NAME_W L"Frutiger Astro"
#define UPD_JSON   L"latest.json"
#define APP_CODE_HASH L"6093c0f3f026afdae8fdaa5bd55b308eda94acbb9450971dd03824ee3a372106"
/* Every copy reports here by default (install id + version + heartbeat only).
   To collect from copies on other machines, set this to your server's public
   address and have Frutiger Servers listen on a public interface. The ini
   [Servers] Url= still overrides this at runtime. */
#define DEFAULT_SERVERS_URL L"http://127.0.0.1:8787/beat"
#endif
#define WM_UPDCHECKED  (WM_APP + 5)
#define WM_UPDFAIL     (WM_APP + 6)
#define WM_UPDRESTART  (WM_APP + 7)
#define WM_UPDPROGRESS (WM_APP + 10)
#define WM_ANNOUNCE (WM_APP + 11)
#define ID_RCFIX 750
#define ID_ANNDISMISS 751

enum { US_CHECKING, US_CURRENT, US_AVAILABLE, US_DOWNLOADING, US_INSTALLING, US_OFFLINE, US_ERROR, US_FAILED, US_IDLE };
static volatile LONG updState, updPct, updBusy;
static int updAvail, justUpdated;
static wchar_t updRepo[128] = L"binjin-maker/FAUP";
static wchar_t updLatest[32], updUrl[1024], updDigest[80], updDetail[200];
static wchar_t updNotice[600], rcMsg[400], rcEta[80], rcFixed[32];
static int rcState; static HWND hShade;
static void applyRecall(void);
static wchar_t *updNotes;

static int updLight(void) {
    static const int L[] = { 0x2b9be6, 0x34c23a, 0xf5b31a, 0x2b9be6, 0x2b9be6, 0xe0483a, 0xe0483a, 0xe0483a, 0x9aa8b8 };
    return L[(int)updState];
}
static wchar_t exePath[MAX_PATH];
static void saveSettings(void);
static int busy(void);
static volatile LONG kbBlocked, magicOn;

static int httpGet(const wchar_t *url, const wchar_t *hdrs, char **out, size_t *outLen, DWORD *httpSt, int progress) {
    *out = NULL; *outLen = 0; *httpSt = 0;
    HINTERNET in = InternetOpenW(L"FrutigerMacro-Updater/" APP_VERSION_W, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!in) return (int)GetLastError();
    DWORD to = 15000;
    InternetSetOptionW(in, INTERNET_OPTION_CONNECT_TIMEOUT, &to, sizeof to);
    InternetSetOptionW(in, INTERNET_OPTION_RECEIVE_TIMEOUT, &to, sizeof to);
    HINTERNET h = InternetOpenUrlW(in, url, hdrs, hdrs ? (DWORD)-1 : 0,
        INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI, 0);
    if (!h) { int e = (int)GetLastError(); InternetCloseHandle(in); return e ? e : -1; }
    DWORD st = 0, sl = sizeof st, total = 0, tl = sizeof total;
    HttpQueryInfoW(h, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &st, &sl, NULL);
    HttpQueryInfoW(h, HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER, &total, &tl, NULL);
    *httpSt = st;
    size_t cap = 1 << 16, len = 0; char *b = malloc(cap + 1); DWORD got = 0; int err = 0, lastPct = -1;
    for (;;) {
        if (len + 65536 > cap) { cap *= 2; b = realloc(b, cap + 1); }
        if (!InternetReadFile(h, b + len, 65536, &got)) { err = (int)GetLastError(); if (!err) err = -1; break; }
        if (!got) break;
        len += got;
        if (progress && total) {
            int pct = (int)(len * 100 / total);
            if (pct != lastPct) { lastPct = pct; updPct = pct; PostMessageW(hMain, WM_UPDPROGRESS, 0, 0); status(L"Downloading update… %d%%", pct); }
        }
        if (len > (64u << 20)) { err = -2; break; }
    }
    InternetCloseHandle(h); InternetCloseHandle(in);
    if (err) { free(b); return err; }
    b[len] = 0; *out = b; *outLen = len;
    return 0;
}

static char *jsonStr(const char *json, const char *key, const char *from, const char *until) {
    char pat[64]; snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(from ? from : json, pat);
    if (!p || (until && p >= until)) return NULL;
    p += strlen(pat);
    while (*p == ' ' || *p == ':' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != '"') return NULL;
    p++;
    size_t cap = 256, n = 0; char *o = malloc(cap);
    while (*p && *p != '"') {
        if (n + 8 > cap) { cap *= 2; o = realloc(o, cap); }
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
            case 'n': o[n++] = '\n'; break; case 'r': break; case 't': o[n++] = '\t'; break;
            case 'u': {
                unsigned u = 0; sscanf(p + 1, "%4x", &u); p += 4;
                if (u < 0x80) o[n++] = (char)u;
                else if (u < 0x800) { o[n++] = (char)(0xC0 | (u >> 6)); o[n++] = (char)(0x80 | (u & 63)); }
                else { o[n++] = (char)(0xE0 | (u >> 12)); o[n++] = (char)(0x80 | ((u >> 6) & 63)); o[n++] = (char)(0x80 | (u & 63)); }
            } break;
            default: o[n++] = *p;
            }
            p++;
        } else o[n++] = *p++;
    }
    o[n] = 0;
    return o;
}

static void u8w(const char *s, wchar_t *out, int n) { MultiByteToWideChar(CP_UTF8, 0, s ? s : "", -1, out, n); out[n - 1] = 0; }

static void verParse(const wchar_t *s, int v[3]) {
    v[0] = v[1] = v[2] = 0;
    while (*s && !iswdigit(*s)) s++;
    swscanf(s, L"%d.%d.%d", &v[0], &v[1], &v[2]);
}
static int verNewer(const wchar_t *a, const wchar_t *b) {
    int x[3], y[3]; verParse(a, x); verParse(b, y);
    for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] > y[i];
    return 0;
}

static wchar_t *cleanNotes(const char *md) {
    int n = MultiByteToWideChar(CP_UTF8, 0, md, -1, NULL, 0);
    wchar_t *w = malloc(n * sizeof(wchar_t)), *o = malloc((n + 16) * sizeof(wchar_t)), *q = o;
    MultiByteToWideChar(CP_UTF8, 0, md, -1, w, n);
    int bol = 1;
    for (wchar_t *p = w; *p; p++) {
        if (bol) {
            while (*p == L'#' || *p == L'>') p++;
            while (*p == L' ') p++;
            if ((*p == L'-' || *p == L'*') && p[1] == L' ') { *q++ = L'•'; *q++ = L' '; p += 2; }
            if (!*p) break;
        }
        if (*p == L'*' || *p == L'`' || (*p == L'_' && p[1] == L'_')) { bol = 0; continue; }
        *q++ = *p;
        bol = *p == L'\n';
    }
    *q = 0; free(w);
    return o;
}

static DWORD WINAPI CheckThread(LPVOID unused) {
    (void)unused;
    wchar_t url[300];
    swprintf(url, 300, L"https://raw.githubusercontent.com/%s/main/update/%s?t=%llu", updRepo, UPD_JSON, (unsigned long long)GetTickCount64());
    char *b; size_t len; DWORD st;
    int e = httpGet(url, L"Cache-Control: no-cache\r\n", &b, &len, &st, 0);
    int state = US_CURRENT, avail = 0;
    wchar_t latest[32] = L"", dl[1024] = L"", dig[80] = L"";
    const wchar_t *detail = L"";
    wchar_t *notes = NULL;
    if (e) {
        int off = e == ERROR_INTERNET_NAME_NOT_RESOLVED || e == ERROR_INTERNET_CANNOT_CONNECT ||
                  e == ERROR_INTERNET_TIMEOUT || e == ERROR_INTERNET_DISCONNECTED;
        state = off ? US_OFFLINE : US_ERROR;
        detail = off ? L"Connect to the internet, then check again." : L"The update server didn't answer. Try again in a bit.";
    } else if (st == 200) {
        char *ver = jsonStr(b, "version", NULL, NULL), *u8 = jsonStr(b, "url", NULL, NULL), *sha = jsonStr(b, "sha256", NULL, NULL);
        u8w(ver, latest, 32); u8w(u8, dl, 1024); u8w(sha, dig, 80);
        avail = latest[0] && dl[0] && verNewer(latest, APP_VERSION_W);
        if (avail) state = US_AVAILABLE;
        char *nt = jsonStr(b, "notes", NULL, NULL);
        notes = cleanNotes(nt ? nt : "");
        free(ver); free(u8); free(sha); free(nt);
        char *noti = jsonStr(b, "notice", NULL, NULL); u8w(noti, updNotice, 600); free(noti);
        char *rmax = jsonStr(b, "recallMax", NULL, NULL), *rmode = jsonStr(b, "recallMode", NULL, NULL),
             *rmsg = jsonStr(b, "recallMsg", NULL, NULL), *reta = jsonStr(b, "recallEta", NULL, NULL),
             *rfix = jsonStr(b, "recallFixed", NULL, NULL);
        wchar_t wmax[32] = L""; u8w(rmax, wmax, 32);
        rcState = (wmax[0] && !verNewer(APP_VERSION_W, wmax)) ? (rmode && !strcmp(rmode, "soft") ? 1 : 2) : 0;
        u8w(rmsg, rcMsg, 400); u8w(reta, rcEta, 80); u8w(rfix, rcFixed, 32);
        free(rmax); free(rmode); free(rmsg); free(reta); free(rfix);
    } else if (st != 404) {
        state = US_ERROR;
        detail = L"The update server is busy. Try again in a bit.";
    }
    free(b);
    wcscpy(updLatest, latest); wcscpy(updUrl, dl); wcscpy(updDigest, dig); wcscpy(updDetail, detail);
    updAvail = avail; updState = state;
    InterlockedExchange(&updBusy, 0);
    PostMessageW(hMain, WM_UPDCHECKED, 0, (LPARAM)notes);
    return 0;
}

static void fillNotes(void) {
    int st = (int)updState;
    const wchar_t *s = updNotes && updNotes[0] ? updNotes :
        st == US_CHECKING ? L"Checking for updates…" : st == US_IDLE ? L"Press Check for updates to see what's new." :
        st == US_OFFLINE || st == US_ERROR ? L"The changelog shows up once the app can check for updates." : L"No changelog yet.";
    const wchar_t *pre1 = updNotice[0] ? updNotice : L"", *pre2 = updNotice[0] ? L"\n\n" : L"";
    size_t n = wcslen(pre1) + wcslen(pre2) + wcslen(s);
    wchar_t *src2 = malloc((n + 1) * sizeof(wchar_t));
    swprintf(src2, n + 1, L"%s%s%s", pre1, pre2, s);
    wchar_t *o = malloc((n * 2 + 1) * sizeof(wchar_t)), *q = o;
    for (const wchar_t *p = src2; *p; p++) { if (*p == L'\n') *q++ = L'\r'; *q++ = *p; }
    *q = 0;
    SetDlgItemTextW(hMain, ID_UNOTES, o);
    free(o); free(src2);
}

static void updSync(void) {
    fillNotes();
    HWND b = GetDlgItem(hMain, ID_UACTION);
    int st = (int)updState;
    SetWindowTextW(b, st == US_CHECKING ? L"Checking…" : st == US_DOWNLOADING || st == US_INSTALLING ? L"Updating…" :
                      updAvail ? L"Install update" : L"Check for updates");
    InvalidateRect(b, NULL, FALSE);
    InvalidateRect(hMain, NULL, FALSE);
}

static void startCheck(void) {
    if (InterlockedCompareExchange(&updBusy, 1, 0)) return;
    updState = US_CHECKING; updDetail[0] = 0;
    updSync();
    CloseHandle(CreateThread(NULL, 0, CheckThread, NULL, 0, NULL));
}

static int sha256Hex(const char *data, size_t len, wchar_t *out) {
    BCRYPT_ALG_HANDLE alg; UCHAR h[32];
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)) return 0;
    BCRYPT_HASH_HANDLE hh;
    int ok = !BCryptCreateHash(alg, &hh, NULL, 0, NULL, 0, 0) &&
             !BCryptHashData(hh, (PUCHAR)data, (ULONG)len, 0) && !BCryptFinishHash(hh, h, 32, 0);
    BCryptDestroyHash(hh); BCryptCloseAlgorithmProvider(alg, 0);
    for (int i = 0; ok && i < 32; i++) swprintf(out + i * 2, 3, L"%02x", h[i]);
    return ok;
}

static void updFail(const wchar_t *m) {
    wchar_t *c = _wcsdup(m);
    InterlockedExchange(&updBusy, 0);
    PostMessageW(hMain, WM_UPDFAIL, 0, (LPARAM)c);
}

static DWORD WINAPI InstallThread(LPVOID unused) {
    (void)unused;
    status(L"Downloading update %s…", updLatest);
    char *b; size_t len; DWORD st;
    int e = httpGet(updUrl, NULL, &b, &len, &st, 1);
    if (e || st != 200) { free(b); updFail(L"The download didn't finish. Check your internet and try again."); return 0; }
    if (len < 20000 || b[0] != 'M' || b[1] != 'Z') { free(b); updFail(L"The download came through damaged, so nothing was changed. Try again."); return 0; }
    if (updDigest[0]) {
        wchar_t hex[80] = L"";
        if (!sha256Hex(b, len, hex) || _wcsicmp(hex, updDigest)) { free(b); updFail(L"The download didn't pass its safety check, so nothing was changed."); return 0; }
    }
    updState = US_INSTALLING;
    PostMessageW(hMain, WM_UPDPROGRESS, 0, 0);
    wchar_t newPath[MAX_PATH + 16], oldPath[MAX_PATH + 16];
    swprintf(newPath, MAX_PATH + 16, L"%s.new", exePath);
    HANDLE f = CreateFileW(newPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD wr = 0;
    int ok = f != INVALID_HANDLE_VALUE && WriteFile(f, b, (DWORD)len, &wr, NULL) && wr == len;
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    free(b);
    if (!ok) { DeleteFileW(newPath); updFail(L"Couldn't save the update. Move the app to a folder you can write to, like Documents."); return 0; }
    /* pick a backup name that is free (or a stale one we can delete) */
    int chosen = 0;
    for (int slot = 0; slot < 64 && !chosen; slot++) {
        if (slot == 0) swprintf(oldPath, MAX_PATH + 16, L"%s.old", exePath);
        else swprintf(oldPath, MAX_PATH + 16, L"%s.old%d", exePath, slot);
        DWORD at = GetFileAttributesW(oldPath);
        if (at == INVALID_FILE_ATTRIBUTES) chosen = 1;
        else if (DeleteFileW(oldPath)) chosen = 1;
    }
    if (!chosen) { DeleteFileW(newPath); updFail(L"Couldn't make room for the update. Try again."); return 0; }
    int moved = 0;
    for (int i = 0; i < 12 && !moved; i++) { if (MoveFileExW(exePath, oldPath, MOVEFILE_REPLACE_EXISTING)) moved = 1; else Sleep(120); }
    if (!moved) { DeleteFileW(newPath); updFail(L"Couldn't swap in the update. Close any other copies of the app and try again."); return 0; }
    int placed = 0;
    for (int i = 0; i < 12 && !placed; i++) { if (MoveFileExW(newPath, exePath, MOVEFILE_REPLACE_EXISTING)) placed = 1; else Sleep(120); }
    if (!placed) { MoveFileExW(oldPath, exePath, MOVEFILE_REPLACE_EXISTING); DeleteFileW(newPath); updFail(L"Couldn't swap in the update, so your current version was kept."); return 0; }
    MoveFileExW(oldPath, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
    DeleteFileW(oldPath);
    PostMessageW(hMain, WM_UPDRESTART, 0, 0);
    return 0;
}

static void startInstall(void) {
    if (!updAvail) { status(L"No update to install right now."); return; }
    if (busy()) { status(L"Stop recording, playing or typing before updating."); return; }
    if (InterlockedCompareExchange(&updBusy, 1, 0)) return;
    updState = US_DOWNLOADING; updPct = 0; updDetail[0] = 0;
    updSync();
    CloseHandle(CreateThread(NULL, 0, InstallThread, NULL, 0, NULL));
}

static void restartUpdated(void) {
    saveSettings();
    wchar_t cmd[MAX_PATH * 2];
    swprintf(cmd, MAX_PATH * 2, L"\"%s\" --updated", exePath);
    STARTUPINFOW si = { sizeof si }; PROCESS_INFORMATION pi;
    unregisterAll();
    if (CreateProcessW(exePath, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        DestroyWindow(hFrame);
    } else {
        registerAll();
        status(L"Update installed — close and reopen FrutigerMacro to finish.");
    }
}

/* ---------- pages, layout, painting ---------- */

enum { PG_MACRO, PG_CLICK, PG_INSTR, PG_WINLAN, PG_EDIT, PG_TEST, PG_UPDATE, PG_N, PG_GLOBAL = -1, PG_TYPING = -2 };
static const wchar_t *TABNAME[PG_N] = { L"Macro", L"Clicker", L"Instruct", L"Winlan", L"Editor", L"Test", L"Update" };
static int curPage = PG_MACRO, tabHover = -1;

static Canvas pageC[PG_N], backC;
static HFONT hFont, hBold, hTitle, hSmall, hPrompt, hHead;
static HWND hoverBtn;
static wchar_t statusText[512] = L"";
static wchar_t curFile[MAX_PATH] = L"";

#define NAVY (night ? RGB(214, 231, 249) : RGB(14, 52, 92))
#define HINT (night ? RGB(150, 182, 214) : RGB(70, 110, 150))

static RECT RS(int x, int y, int w, int h) { RECT r = { S(x), S(y), S(x + w), S(y + h) }; return r; }

static void glassPanel(Canvas *c, int lx, int ly, int lw, int lh) {
    double x = S(lx), y = S(ly), w = S(lw), h = S(lh), r = S(12);
    rrShadow(c, x, y + S(3), w, h, r, S(10), night ? 0.35 : 0.22);
    rrFill(c, x, y, w, h, r, night ? 0x3a4f73 : 0xffffff, night ? 0x1b2a46 : 0xe6f7ff, night ? 0.80 : 0.66, night ? 0.62 : 0.42);
    rrGloss(c, x, y, w, h, r, 0.32, night ? 0.30 : 0.55, 0.08);
    rrStroke(c, x, y, w, h, r, night ? 0x0c1526 : 0x1f5f94, night ? 0.6 : 0.38, 1, 1);
    rrStroke(c, x, y, w, h, r, night ? 0x6782a8 : 0xffffff, night ? 0.55 : 0.95, 1.3, 0);
}

static void inset(Canvas *c, int lx, int ly, int lw, int lh) {
    rrFill(c, S(lx), S(ly), S(lw), S(lh), S(8), night ? 0x243850 : 0xffffff, night ? 0x18273e : 0xf2faff, night ? 0.85 : 0.7, night ? 0.7 : 0.5);
    rrStroke(c, S(lx), S(ly), S(lw), S(lh), S(8), night ? 0x40608a : 0x2b7fc4, 0.35, 1, 0);
}

static void textAt(HDC dc, HFONT f, const wchar_t *t, int lx, int ly, int lw, int lh, COLORREF col, UINT fmt) {
    RECT r = RS(lx, ly, lw, lh);
    SelectObject(dc, f);
    SetTextColor(dc, col);
    DrawTextW(dc, t, -1, &r, fmt);
}

enum { TG_MOVES, TG_FIXWPM, TG_FIXMS, TG_HUMAN, TG_TYPOS, TG_DOCS, TG_UCHECK, TG_UAUTO, TG_AUTOGO, TG_PLAYHUMAN, TG_CLKCUR, TG_CLKHUMAN, TG_MAGHUMAN, TG_N };
typedef struct { const wchar_t *t; int page, x, y, w, radio, on; } Tog;
static Tog tog[TG_N] = {
    { L"Record mouse moves",    PG_MACRO, 272, 112, 148, 0, 1 },
    { L"Fixed WPM",             PG_INSTR,  20, 218, 100, 1, 0 },
    { L"Fixed ms/char",         PG_INSTR, 150, 218, 112, 1, 0 },
    { L"Humanizer",             PG_WINLAN, 20, 218, 110, 1, 1 },
    { L"Typos",                 PG_WINLAN,160, 218,  78, 0, 1 },
    { L"Docs-safe",             PG_INSTR,  20, 283,  88, 0, 1 },
    { L"Auto-check for updates", PG_UPDATE,  20, 280, 196, 0, 1 },
    { L"Auto-install updates",   PG_UPDATE, 222, 280, 198, 0, 1 },
    { L"Auto-go",               PG_WINLAN,  20, 283,  84, 0, 0 },
    { L"Humanize play",         PG_MACRO,  272, 127, 148, 0, 0 },
    { L"Magic typos",           PG_INSTR, 272, 218, 110, 0, 0 },
    { L"At cursor",             PG_CLICK,  20, 155, 100, 0, 1 },
    { L"Humanize interval",     PG_CLICK, 150, 155, 160, 0, 0 },
};

typedef struct { const wchar_t *t; int page, x, y, w; } Lbl;
static const Lbl LBLS[] = {
    { L"Repeat (0 = ∞):", PG_MACRO, 20, 115, 92 }, { L"Speed ×", PG_MACRO, 166, 115, 46 },
    { L"WPM:", PG_INSTR, 20, 251, 40 }, { L"ms/char:", PG_INSTR, 112, 251, 60 }, { L"Start delay (s):", PG_INSTR, 226, 251, 102 },
    { L"Miss %:", PG_INSTR, 384, 221, 44 },
    { L"Nav:", PG_INSTR, 112, 286, 30 }, { L"Edits/brk:", PG_INSTR, 176, 286, 56 },
    { L"Typo %:", PG_WINLAN, 20, 253, 52 }, { L"Burst %:", PG_WINLAN, 116, 253, 58 }, { L"Pause %:", PG_WINLAN, 220, 253, 60 },
    { L"Miss %:", PG_WINLAN, 246, 222, 46 }, { L"Severity:", PG_WINLAN, 344, 222, 54 },
    { L"Record:", PG_GLOBAL, 20, 403, 62 }, { L"Play:", PG_GLOBAL, 222, 403, 62 },
    { L"Auto-type:", PG_GLOBAL, 20, 431, 62 }, { L"Stop all:", PG_GLOBAL, 222, 431, 62 },
    { L"Clipboard:", PG_GLOBAL, 20, 459, 62 },
    { L"Preset:", PG_WINLAN, 20, 191, 44 },
    { L"Chunk:", PG_WINLAN, 108, 286, 42 }, { L"to", PG_WINLAN, 192, 286, 14 },
    { L"Break:", PG_WINLAN, 256, 286, 40 }, { L"to", PG_WINLAN, 330, 286, 14 }, { L"min", PG_WINLAN, 380, 286, 28 },
    { L"Delay:", PG_EDIT, 20, 251, 40 }, { L"Event:", PG_EDIT, 124, 251, 40 }, { L"Args:", PG_EDIT, 266, 251, 32 },
    { L"Scale delays ×", PG_EDIT, 20, 319, 88 },
    { L"Clicks/sec:", PG_CLICK, 20, 94, 74 }, { L"Button:", PG_CLICK, 162, 94, 50 },
    { L"Point:", PG_CLICK, 20, 126, 42 }, { L"Clicks (0 = ∞):", PG_CLICK, 256, 126, 98 },
};

static int onPage(int tag, int p) { return tag == p || (tag == PG_GLOBAL && p != PG_TEST) || (tag == PG_TYPING && (p == PG_INSTR || p == PG_WINLAN)); }

static void renderSky(Canvas *c) {
    int W = c->w, H = c->h;
    double sx = W * 0.88, sy = -H * 0.04;
    for (int y = 0; y < H; y++) {
        double t = (double)y / H;
        int col = night ? (t < 0.45 ? lerpCol(0x0a1430, 0x22325a, t / 0.45) : lerpCol(0x22325a, 0x3a4a72, (t - 0.45) / 0.55))
                        : (t < 0.45 ? lerpCol(0x1688d6, 0x8ad4f7, t / 0.45) : lerpCol(0x8ad4f7, 0xeefbff, (t - 0.45) / 0.55));
        for (int x = 0; x < W; x++) {
            double dx = x - sx, dy = y - sy, d = hypot(dx, dy) / (W * 0.9);
            double glow = clamp01(1 - d); glow *= glow;
            double ray = sin(atan2(dy, dx) * 16) * 0.5 + 0.5;
            ray = ray > 0.72 ? (ray - 0.72) / 0.28 : 0;
            c->px[y * W + x] = (DWORD)lerpCol(col, night ? 0xb0c2e8 : 0xffffff, clamp01((glow * 0.6 + ray * 0.10 * clamp01(1.2 - d)) * (night ? 0.45 : 1)));
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        double base = pass ? H * 0.90 : H * 0.83, amp = pass ? S(14) : S(22);
        int top = night ? (pass ? 0x1d4a16 : 0x285c20) : (pass ? 0x7fdc46 : 0xa8e86a), bot = night ? (pass ? 0x0c280c : 0x163a12) : (pass ? 0x2f8f23 : 0x4fae34);
        for (int x = 0; x < W; x++) {
            double cy = base + amp * sin(x / (double)W * (pass ? 4.2 : 2.6) + (pass ? 1.9 : 0.4));
            for (int y = (int)cy - 1; y < H; y++) {
                if (y < 0) continue;
                double cov = clamp01(y + .5 - cy + .5);
                blend(c, x, y, lerpCol(top, bot, clamp01((y - cy) / (H - cy + 1))), cov);
                double crest = (y - cy) / S(4);
                if (crest >= 0 && crest < 1) blend(c, x, y, night ? 0x9fb0d0 : 0xffffff, (night ? 0.2 : 0.45) * (1 - crest));
            }
        }
    }
    static const float BUB[][3] = {
        { 0.06f, 0.10f, 26 }, { 0.93f, 0.17f, 18 }, { 0.80f, 0.06f, 10 }, { 0.04f, 0.42f, 14 }, { 0.97f, 0.45f, 32 },
        { 0.12f, 0.70f, 22 }, { 0.88f, 0.72f, 12 }, { 0.50f, 0.03f, 8 },  { 0.30f, 0.20f, 6 },  { 0.70f, 0.38f, 9 },
        { 0.02f, 0.92f, 30 }, { 0.62f, 0.95f, 16 }, { 0.38f, 0.60f, 7 },  { 0.97f, 0.97f, 20 }, { 0.22f, 0.98f, 10 },
    };
    if (brk[BRK_BUBBLES])
        for (unsigned i = 0; i < sizeof BUB / sizeof BUB[0]; i++) bubble(c, BUB[i][0] * W, BUB[i][1] * H, S((int)BUB[i][2]));
}

static void renderPages(void) {
    renderSky(&pageC[0]);
    for (int p = 1; p < PG_N; p++) memcpy(pageC[p].px, pageC[0].px, (size_t)pageC[0].w * pageC[0].h * 4);
    for (int p = 0; p < PG_N; p++) {
        Canvas *c = &pageC[p];
        HDC dc = c->dc;
        glassPanel(c, 10, 8, 480, 32);
        if (p == PG_MACRO) { glassPanel(c, 10, 48, 480, 320); inset(c, 20, 146, 460, 212); }
        if (p == PG_INSTR || p == PG_WINLAN || p == PG_EDIT) glassPanel(c, 10, 48, 480, 320);
        if (p == PG_CLICK) { glassPanel(c, 10, 48, 480, 320); inset(c, 20, 192, 460, 110); }
        if (p == PG_UPDATE) { glassPanel(c, 10, 48, 480, 320); inset(c, 20, 74, 460, 92); inset(c, 20, 194, 460, 80); }
        if (p == PG_TEST) { glassPanel(c, 10, 48, 480, 490); inset(c, 20, 90, 460, 104); inset(c, 20, 320, 460, 160); }
        if (p != PG_TEST) { glassPanel(c, 10, 378, 480, 112); glassPanel(c, 10, 498, 480, 40); }
        SetBkMode(dc, TRANSPARENT);
        if (p == PG_MACRO) textAt(dc, hTitle, L"Macro Recorder", 20, 50, 300, 18, NAVY, DT_LEFT | DT_SINGLELINE);
        if (p == PG_INSTR)
            textAt(dc, hTitle, L"Instruct (auto-type)", 20, 50, 300, 18, NAVY, DT_LEFT | DT_SINGLELINE);
        if (p == PG_WINLAN) {
            textAt(dc, hTitle, L"Winlan (humanizer)", 20, 50, 300, 18, NAVY, DT_LEFT | DT_SINGLELINE);
            textAt(dc, hSmall, L"blank = default", 360, 53, 110, 16, HINT, DT_RIGHT | DT_SINGLELINE);
        }
        if (p == PG_UPDATE) textAt(dc, hTitle, L"Updates", 20, 50, 300, 18, NAVY, DT_LEFT | DT_SINGLELINE);
        if (p == PG_CLICK) {
            textAt(dc, hTitle, L"Auto-clicker", 20, 50, 300, 18, NAVY, DT_LEFT | DT_SINGLELINE);
            textAt(dc, hSmall, L"clicks per second", 310, 53, 160, 16, HINT, DT_RIGHT | DT_SINGLELINE);
            textAt(dc, hSmall,
                   L"Clicks at the cursor by default — untick \"At cursor\" and set a Point (or Pick one) to click a fixed spot.\r\n"
                   L"Humanize interval jitters the timing so it's less robotic. Clicks (0 = ∞) stops after that many.\r\n\r\n"
                   L"Start/Stop below, F10 while on this tab, or F6 anywhere. F8 (Stop all) also stops it.",
                   30, 200, 380, 94, NAVY, DT_LEFT | DT_WORDBREAK);
        }
        if (p == PG_EDIT) {
            textAt(dc, hTitle, L"Macro Editor", 20, 50, 300, 18, NAVY, DT_LEFT | DT_SINGLELINE);
            textAt(dc, hSmall, L"select a row to load it into the fields", 260, 53, 220, 16, HINT, DT_RIGHT | DT_SINGLELINE);
            textAt(dc, hSmall, L"Args → keys: Enter, A, F5 or vk scan ext · mouse: x y (blank = cursor) · wheel: x y delta · TYPE: text, \\n = newline",
                   20, 348, 404, 16, HINT, DT_LEFT | DT_SINGLELINE);
        }
        if (p == PG_TEST) {
            textAt(dc, hTitle, L"Typing Test", 20, 50, 300, 18, NAVY, DT_LEFT | DT_SINGLELINE);
            textAt(dc, hSmall, L"Type the prompt exactly like you normally would — mistakes and fixes are part of the test.",
                   20, 70, 400, 16, HINT, DT_LEFT | DT_SINGLELINE);
            textAt(dc, hSmall, L"Apply fills the Winlan humanizer (Typo %, Burst %, Pause %) and switches to it. Paste is off here.",
                   20, 520, 400, 16, HINT, DT_LEFT | DT_SINGLELINE);
        }
        if (p != PG_TEST) {
            textAt(dc, hTitle, L"Hotkeys", 20, 380, 300, 18, NAVY, DT_LEFT | DT_SINGLELINE);
            textAt(dc, hSmall, L"click a box, press the combo, then Apply", 260, 383, 220, 16, HINT, DT_RIGHT | DT_SINGLELINE);
        }
        for (unsigned i = 0; i < sizeof LBLS / sizeof LBLS[0]; i++)
            if (onPage(LBLS[i].page, p)) textAt(dc, hFont, LBLS[i].t, LBLS[i].x, LBLS[i].y, LBLS[i].w, 18, NAVY, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        for (int i = 0; i < TG_N; i++)
            if (tog[i].page == p) textAt(dc, hFont, tog[i].t, tog[i].x + 22, tog[i].y + 3, tog[i].w - 22, 18, NAVY, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
}

typedef struct { int top, bot, glow, border; } BtnPal;
static const BtnPal PAL_BLUE  = { 0x9ad8fb, 0x2b96e2, 0x86e8ff, 0x16578f };
static const BtnPal PAL_GREEN = { 0xa6ec7c, 0x2f9f26, 0xb4ff7a, 0x1a6514 };
static const BtnPal PAL_RED   = { 0xffa48e, 0xcf2d22, 0xffb08a, 0x821812 };
static const BtnPal PAL_PURPLE = { 0xdcb8ff, 0x7a3ed6, 0xe6b8ff, 0x46198a };

static void gel(Canvas *c, double x, double y, double bw, double bh, double r, const BtnPal *p, int hov, int pressed) {
    int top = p->top, bot = p->bot;
    if (hov && !pressed) { top = lerpCol(top, 0xffffff, 0.18); bot = lerpCol(bot, 0xffffff, 0.12); }
    if (pressed) { top = lerpCol(top, 0x000000, 0.18); bot = lerpCol(bot, 0x000000, 0.12); }
    rrShadow(c, x, y + 1.5, bw, bh, r, S(3), 0.30);
    rrFill(c, x, y, bw, bh, r, top, bot, 1, 1);
    rrGlow(c, x, y, bw, bh, r, x + bw / 2.0, y + bh * 1.05, bw * 0.55, p->glow, pressed ? 0.35 : 0.75);
    rrGloss(c, x, y, bw, bh, r, 0.5, pressed ? 0.35 : 0.75, pressed ? 0.12 : 0.28);
    rrStroke(c, x + 1, y + 1, bw - 2, bh - 2, r - 1, 0xffffff, 0.35, 1, 0);
    rrStroke(c, x, y, bw, bh, r, p->border, 0.9, 1.1, 0);
}

static HFONT hBtnSmall;
static void gelText(HDC dc, const wchar_t *t, RECT tr, const BtnPal *p, int pressed) {
    SetBkMode(dc, TRANSPARENT);
    SIZE sz; int room = tr.right - tr.left - S(10);
    SelectObject(dc, hBold);
    GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
    if (sz.cx > room) SelectObject(dc, hBtnSmall);
    OffsetRect(&tr, 0, pressed ? 2 : 1);
    SetTextColor(dc, RGB((p->border >> 16) & 255, (p->border >> 8) & 255, p->border & 255));
    InflateRect(&tr, -S(4), 0);
    DrawTextW(dc, t, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    OffsetRect(&tr, 0, -1);
    SetTextColor(dc, RGB(255, 255, 255));
    DrawTextW(dc, t, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

static RECT tabRect(int i) { return RS(11 + i * 68, 12, 65, 24); }

static void drawTabs(Canvas *c) {
    for (int i = 0; i < PG_N; i++) {
        RECT r = tabRect(i), tr = r;
        if (i == PG_UPDATE) tr.right -= S(12);
        double x = r.left, y = r.top, w = r.right - r.left, h = r.bottom - r.top, rad = S(8);
        if (i == curPage) {
            gel(c, x, y, w, h, rad, &PAL_BLUE, 0, 0);
            gelText(c->dc, TABNAME[i], tr, &PAL_BLUE, 0);
        } else {
            rrFill(c, x, y, w, h, rad, night ? 0x3c5277 : 0xffffff, night ? 0x1f2f4c : 0xd6eefc, i == tabHover ? 0.85 : 0.5, i == tabHover ? 0.7 : 0.35);
            if (i == tabHover) rrGlow(c, x, y, w, h, rad, x + w / 2, y + h * 1.1, w * 0.5, 0x86e8ff, 0.6);
            rrGloss(c, x, y, w, h, rad, 0.5, 0.5, 0.1);
            rrStroke(c, x, y, w, h, rad, 0x2b7fc4, 0.45, 1, 0);
            SetBkMode(c->dc, TRANSPARENT);
            SelectObject(c->dc, hBold);
            SetTextColor(c->dc, NAVY);
            DrawTextW(c->dc, TABNAME[i], -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        if (i == PG_UPDATE) {
            double lx = r.right - S(12), ly = (r.top + r.bottom) / 2.0, lr = S(4);
            disc(c, lx, ly, lr * 2.2, updLight(), 0.22, lr * 1.2);
            disc(c, lx, ly + S(1), lr + 1, 0x0a2a4a, 0.28, 1.5);
            disc(c, lx, ly, lr, updLight(), 1, 1);
            disc(c, lx - lr * 0.3, ly - lr * 0.38, lr * 0.45, 0xffffff, 0.85, lr * 0.35);
        }
    }
}

static void drawToggles(Canvas *c) {
    for (int i = 0; i < TG_N; i++) {
        if (tog[i].page != curPage) continue;
        double x = S(tog[i].x), y = S(tog[i].y + 3), s = S(16);
        if (tog[i].radio) {
            double cx = x + s / 2, cy = y + s / 2, r = s / 2;
            disc(c, cx, cy, r, 0xffffff, 0.95, 1);
            disc(c, cx, cy + r * 0.3, r * 0.8, 0xcfeaff, 0.6, r * 0.5);
            ring(c, cx, cy, r, 0x2b7fc4, 0.95, 1.2);
            if (tog[i].on) {
                disc(c, cx, cy, r * 0.55, 0x1f8fe6, 1, 1);
                disc(c, cx, cy + r * 0.15, r * 0.4, 0x6fe0ff, 0.8, r * 0.3);
                disc(c, cx - r * 0.15, cy - r * 0.22, r * 0.2, 0xffffff, 0.85, r * 0.12);
            }
        } else {
            double r = S(4);
            if (tog[i].on) {
                rrFill(c, x, y, s, s, r, 0x7fd0fb, 0x1f8fe6, 1, 1);
                rrGloss(c, x, y, s, s, r, 0.5, 0.7, 0.2);
                rrStroke(c, x, y, s, s, r, 0x1b5f9e, 0.95, 1.1, 0);
                segment(c, x + s * 0.24, y + s * 0.52, x + s * 0.43, y + s * 0.72, S(2), 0xffffff, 1);
                segment(c, x + s * 0.43, y + s * 0.72, x + s * 0.78, y + s * 0.28, S(2), 0xffffff, 1);
            } else {
                rrFill(c, x, y, s, s, r, 0xffffff, 0xdcefff, 0.95, 0.95);
                rrStroke(c, x, y, s, s, r, 0x2b7fc4, 0.95, 1.1, 0);
            }
        }
    }
}

static void macroInfo(wchar_t *out, int n) {
    int keys = 0, clicks = 0, moves = 0, wheels = 0, types = 0;
    double total = 0;
    for (int i = 0; i < nev; i++) {
        total += ev[i].delay;
        int t = ev[i].type;
        if (t == EV_KD) keys++;
        else if (t == EV_MV) moves++;
        else if (t == EV_LD || t == EV_RD || t == EV_MD || t == EV_X1D || t == EV_X2D) clicks++;
        else if (t == EV_WH || t == EV_HW) wheels++;
        else if (t == EV_TYPE) types++;
    }
    const wchar_t *fn = curFile[0] ? (wcsrchr(curFile, L'\\') ? wcsrchr(curFile, L'\\') + 1 : curFile) : L"(not saved)";
    swprintf(out, n,
        L"Loaded macro\n"
        L"%d events  ·  %.1f s long  ·  file: %s\n"
        L"%d key presses  ·  %d clicks  ·  %d mouse moves  ·  %d scrolls  ·  %d TYPE lines\n\n"
        L"Tips\n"
        L"• Clicks on this window and the hotkey keys are never recorded.\n"
        L"• Speed 2.0 plays twice as fast; Repeat 0 loops until you hit Stop.\n"
        L"• .fmac macro files are plain text: open one in Notepad to tweak delays or add lines like  500 TYPE hello world",
        nev, total / 1000.0, fn, keys, clicks, moves, wheels, types);
}

/* typing test state, used by paint */
static int promptIdx, testDone, haveRes;
static wchar_t testResult[1024];
static const wchar_t *PROMPTS[] = {
    L"The old lighthouse keeper climbed the spiral stairs every evening, counting each step out loud. "
    L"Nobody knew why he did it, but the townspeople said the light never once failed in forty years.",
    L"Building a go-kart from scratch takes patience. You measure the tubing, cut it, grind the edges, "
    L"and weld everything square. Then you realize the steering is backwards, and you start again.",
    L"Honestly, the best pizza in town comes from a tiny shop near the harbor. It's cash only, the "
    L"line is always long, and the owner yells at everyone, but somehow that's part of the charm.",
    L"Scientists finally announced their discovery on Tuesday: after years of careful research, they "
    L"confirmed that coffee tastes better when someone else makes it. The results were not surprising.",
};
#define NPROMPTS (int)(sizeof PROMPTS / sizeof PROMPTS[0])

static void drawUpdatePage(Canvas *c) {
    static const wchar_t *UHEAD[] = { L"Checking for updates…", L"You're up to date", L"Update available", L"Downloading update…",
                                      L"Installing update…", L"You're offline", L"Couldn't check for updates", L"Update didn't install", L"Not checked yet" };
    int st = (int)updState;
    double cx = S(52), cy = S(110), r = S(15);
    disc(c, cx, cy, r * 2.0, updLight(), 0.14, r * 1.2);
    disc(c, cx, cy + S(2), r + S(1), 0x0a2a4a, 0.22, S(3));
    disc(c, cx, cy, r, updLight(), 1, 1);
    disc(c, cx, cy + r * 0.38, r * 0.72, 0xffffff, 0.22, r * 0.55);
    disc(c, cx - r * 0.28, cy - r * 0.4, r * 0.42, 0xffffff, 0.8, r * 0.32);
    ring(c, cx, cy, r, 0xffffff, 0.75, 1.2);
    HDC dc = c->dc;
    textAt(dc, hHead, UHEAD[st], 82, 82, 330, 28, NAVY, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    wchar_t v[96];
    if (updAvail && st != US_CURRENT) swprintf(v, 96, L"Version %s  →  %s", APP_VERSION_W, updLatest);
    else swprintf(v, 96, L"Version %s", APP_VERSION_W);
    textAt(dc, hFont, v, 82, 110, 330, 18, HINT, DT_LEFT | DT_SINGLELINE);
    if (rcState == 1) { textAt(dc, hBold, L"Updates are paused", 82, 132, 330, 18, RGB(180, 40, 30), DT_LEFT | DT_SINGLELINE);
        textAt(dc, hFont, rcMsg, 82, 152, 330, 44, NAVY, DT_LEFT | DT_WORDBREAK); }
    if (st == US_DOWNLOADING || st == US_INSTALLING) {
        int pct = st == US_INSTALLING ? 100 : (int)updPct;
        double x = S(82), y = S(138), w = S(282), h = S(12);
        rrFill(c, x, y, w, h, h / 2, 0xd9e6f2, 0xf7fbff, 1, 1);
        rrStroke(c, x, y, w, h, h / 2, 0x2b7fc4, 0.4, 1, 0);
        if (pct > 0) {
            double fw = fmax(h, w * pct / 100.0);
            rrFill(c, x, y, fw, h, h / 2, 0x86d6ff, 0x1c7fd4, 1, 1);
            rrGloss(c, x, y, fw, h, h / 2, 0.5, 0.65, 0.12);
        }
        wchar_t p[16]; swprintf(p, 16, L"%d%%", pct);
        textAt(dc, hFont, p, 372, 135, 44, 18, HINT, DT_LEFT | DT_SINGLELINE);
    } else {
        const wchar_t *d = updDetail[0] ? updDetail : st == US_AVAILABLE ? L"Takes a few seconds. Your settings and macros stay put." : L"";
        if (d[0]) textAt(dc, hSmall, d, 82, 132, 330, 32, HINT, DT_LEFT | DT_WORDBREAK);
    }
    wchar_t hd[64];
    if (updLatest[0]) swprintf(hd, 64, L"What's new in %s", updLatest); else wcscpy(hd, L"What's new");
    textAt(dc, hBold, hd, 24, 172, 392, 18, NAVY, DT_LEFT | DT_SINGLELINE);
}

static void paintMain(HDC hdc) {
    Canvas *src = &pageC[curPage];
    memcpy(backC.px, src->px, (size_t)src->w * src->h * 4);
    drawTabs(&backC);
    drawToggles(&backC);
    HDC dc = backC.dc;
    SetBkMode(dc, TRANSPARENT);
    if (curPage == PG_MACRO) {
        wchar_t info[1024]; macroInfo(info, 1024);
        textAt(dc, hFont, info, 32, 154, 378, 200, NAVY, DT_LEFT | DT_WORDBREAK);
    }
    if (curPage == PG_UPDATE) drawUpdatePage(&backC);
    if (curPage == PG_TEST) {
        textAt(dc, hPrompt, PROMPTS[promptIdx], 30, 97, 380, 92, NAVY, DT_LEFT | DT_WORDBREAK);
        textAt(dc, hFont, testResult, 32, 330, 376, 144, NAVY, DT_LEFT | DT_WORDBREAK);
    } else {
        textAt(dc, hFont, statusText, 22, 502, 350, 34, NAVY, DT_LEFT | DT_WORDBREAK | DT_VCENTER | DT_END_ELLIPSIS);
    }
    BitBlt(hdc, 0, 0, src->w, src->h, dc, 0, 0, SRCCOPY);
}

static void drawButton(DRAWITEMSTRUCT *d) {
    Canvas *src = &pageC[curPage];
    RECT wr; GetWindowRect(d->hwndItem, &wr);
    MapWindowPoints(NULL, hMain, (POINT *)&wr, 2);
    int w = d->rcItem.right, h = d->rcItem.bottom;
    Canvas cv = mkCanvas(w, h), *c = &cv;
    for (int y = 0; y < h; y++) {
        int sy = wr.top + y;
        if (sy < 0 || sy >= src->h) continue;
        for (int x = 0; x < w; x++) {
            int sx = wr.left + x;
            c->px[y * w + x] = (sx >= 0 && sx < src->w) ? src->px[sy * src->w + sx] : 0;
        }
    }
    UINT id = d->CtlID;
    const BtnPal *p = (id == ID_REC || id == ID_EDEL || id == ID_PDEL || id == ID_CSTOP || (id == ID_KBLOCK && kbBlocked) || (id == ID_MAGIC && magicOn)) ? &PAL_RED :
                      id == ID_MAGIC ? &PAL_PURPLE :
                      (id == ID_PLAY || id == ID_TYPE || id == ID_TAPPLY || id == ID_EINS || id == ID_PSAVE || id == ID_GO || id == ID_CSTART || (id == ID_UACTION && updAvail)) ? &PAL_GREEN : &PAL_BLUE;
    int pressed = (d->itemState & ODS_SELECTED) != 0;
    gel(c, 1, 1, w - 2, h - 3, fmin((h - 3) / 2.0, S(9)), p, d->hwndItem == hoverBtn, pressed);
    wchar_t t[96]; GetWindowTextW(d->hwndItem, t, 96);
    RECT tr = { 0, 0, w, h - 2 };
    gelText(c->dc, t, tr, p, pressed);
    BitBlt(d->hDC, 0, 0, w, h, c->dc, 0, 0, SRCCOPY);
    freeCanvas(c);
}

static LRESULT CALLBACK BtnSub(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR rd) {
    (void)id; (void)rd;
    if (m == WM_MOUSEMOVE && hoverBtn != h) {
        HWND old = hoverBtn; hoverBtn = h;
        TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 };
        TrackMouseEvent(&t);
        if (old) InvalidateRect(old, NULL, FALSE);
        InvalidateRect(h, NULL, FALSE);
    } else if (m == WM_MOUSELEAVE && hoverBtn == h) {
        hoverBtn = NULL; InvalidateRect(h, NULL, FALSE);
    } else if (m == WM_ERASEBKGND) return 1;
    else if (m == WM_LBUTTONDBLCLK) m = WM_LBUTTONDOWN;
    return DefSubclassProc(h, m, wp, lp);
}

/* ---------- actions ---------- */

static int busy(void) { return recording || playing || typing || magicOn || clicking; }

static void idleStatus(void) {
    wchar_t a[64], b[64], c[64], d[64];
    hkName(hkVal[HK_REC], a, 64); hkName(hkVal[HK_PLAY], b, 64);
    hkName(hkVal[HK_TYPE], c, 64); hkName(hkVal[HK_STOP], d, 64);
    wchar_t e[64]; hkName(hkVal[HK_CLIP], e, 64);
    status(L"Idle — %d events.  %s rec · %s play · %s type · %s clipboard · %s stop · F7 pause", nev, a, b, c, e, d);
}

static int isMod(int vk) {
    return vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_CONTROL || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_SHIFT || vk == VK_LMENU || vk == VK_RMENU || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN;
}

static void trimModifiers(void) {
    while (nev && (ev[nev - 1].type == EV_KD) && isMod(ev[nev - 1].a)) nev--;
    int lead = 0;
    while (lead < nev && ev[lead].type == EV_KU && isMod(ev[lead].a)) lead++;
    if (lead) { memmove(ev, ev + lead, (nev - lead) * sizeof(Ev)); nev -= lead; if (nev) ev[0].delay = 0; }
}

static void startRec(void) {
    if (busy()) return;
    clearEv();
    recMoves = tog[TG_MOVES].on;
    lastMoveT = 0;
    hkKb = SetWindowsHookExW(WH_KEYBOARD_LL, KbProc, GetModuleHandleW(NULL), 0);
    hkMs = SetWindowsHookExW(WH_MOUSE_LL, MsProc, GetModuleHandleW(NULL), 0);
    recording = 1;
    status(L"● Recording… (clicks on this window are ignored)");
}

static void stopRec(void) {
    if (!recording) return;
    recording = 0;
    if (hkKb) UnhookWindowsHookEx(hkKb);
    if (hkMs) UnhookWindowsHookEx(hkMs);
    hkKb = hkMs = NULL;
    trimModifiers();
    idleStatus();
}

static double getDbl(int id, double def) {
    wchar_t b[32]; GetDlgItemTextW(hMain, id, b, 32);
    wchar_t *e; double v = wcstod(b, &e);
    return e == b ? def : v;
}

static double getPct(int id, double def) {
    double v = getDbl(id, def);
    return v < 0 ? 0 : v > 100 ? 100 : v;
}

static void startPlay(void) {
    if (busy()) return;
    if (!nev) { status(L"Nothing to play — record or load a macro first."); return; }
    playReps = (int)getDbl(ID_REPEAT, 1); if (playReps < 0) playReps = 0;
    playSpeed = getDbl(ID_SPEED, 1.0); if (playSpeed < 0.05) playSpeed = 0.05;
    playHumanize = tog[TG_PLAYHUMAN].on;
    pausedTotal = 0; pauseT0 = 0; InterlockedExchange(&paused, 0);
    stopFlag = 0; playing = 1;
    CloseHandle(CreateThread(NULL, 0, PlayThread, NULL, 0, NULL));
}

static void resetTextFormat(HWND re) {
    CHARRANGE keep; SendMessageW(re, EM_EXGETSEL, 0, (LPARAM)&keep);
    CHARFORMAT2W cf; memset(&cf, 0, sizeof cf); cf.cbSize = sizeof cf;
    cf.dwMask = CFM_BACKCOLOR | CFM_COLOR | CFM_BOLD | CFM_ITALIC | CFM_UNDERLINE | CFM_STRIKEOUT;
    cf.dwEffects = CFE_AUTOBACKCOLOR; cf.crTextColor = NAVY;
    SendMessageW(re, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
    SendMessageW(re, EM_EXSETSEL, 0, (LPARAM)&keep);
}

static void applyTextTheme(void) {
    HWND te = GetDlgItem(hMain, ID_TEXT);
    if (te) { SendMessageW(te, EM_SETBKGNDCOLOR, 0, night ? RGB(26, 40, 60) : RGB(255, 255, 255)); resetTextFormat(te); }
}

static int hlPrev = -1;
static void setBack(HWND re, int pos, int on) {
    CHARRANGE cr = { pos, pos + 1 };
    SendMessageW(re, EM_EXSETSEL, 0, (LPARAM)&cr);
    CHARFORMAT2W cf; memset(&cf, 0, sizeof cf); cf.cbSize = sizeof cf;
    cf.dwMask = CFM_BACKCOLOR;
    if (on) cf.crBackColor = RGB(255, 228, 40); else cf.dwEffects = CFE_AUTOBACKCOLOR;
    SendMessageW(re, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
}
static void highlight(int pos) {
    HWND re = GetDlgItem(hMain, ID_TEXT);
    if (hlPrev >= 0) setBack(re, hlPrev, 0);
    if (pos >= 0) {
        setBack(re, pos, 1);
        CHARRANGE cr = { pos, pos };
        SendMessageW(re, EM_EXSETSEL, 0, (LPARAM)&cr);
        SendMessageW(re, EM_SCROLLCARET, 0, 0);
    }
    hlPrev = pos;
}

static LRESULT CALLBACK RichSub(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR rd) {
    (void)id; (void)rd;
    int paste = m == WM_PASTE ||
        (m == WM_KEYDOWN && ((wp == 'V' && GetKeyState(VK_CONTROL) < 0) || (wp == VK_INSERT && GetKeyState(VK_SHIFT) < 0)));
    if (m == WM_CHAR && wp == 0x16) return 0;
    if (paste) {
        if (SendMessageW(h, EM_GETOPTIONS, 0, 0) & ECO_READONLY) return 0;
        if (OpenClipboard(h)) {
            HANDLE d = GetClipboardData(CF_UNICODETEXT);
            wchar_t *t = d ? GlobalLock(d) : NULL;
            if (t) { SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)t); GlobalUnlock(d); }
            CloseClipboard();
        }
        return 0;
    }
    return DefSubclassProc(h, m, wp, lp);
}

static wchar_t *getRichText(HWND te) {
    GETTEXTLENGTHEX gl = { GTL_DEFAULT | GTL_NUMCHARS, 1200 };
    int n = (int)SendMessageW(te, EM_GETTEXTLENGTHEX, (WPARAM)&gl, 0);
    if (n < 0) n = 0;
    wchar_t *t = calloc(n + 2, sizeof(wchar_t));
    GETTEXTEX gt = { (DWORD)((n + 1) * sizeof(wchar_t)), GT_DEFAULT, 1200, NULL, NULL };
    if (n) SendMessageW(te, EM_GETTEXTEX, (WPARAM)&gt, (LPARAM)t);
    for (wchar_t *q = t; *q; q++) if (*q == L'\r') *q = L'\n';
    return t;
}

static void setTypeLabel(void) {
    wchar_t nm[64], lbl[96];
    hkName(hkVal[HK_TYPE], nm, 64);
    swprintf(lbl, 96, L"%s (%s)", resumeIdx > 0 ? L"Resume" : L"Type", nm);
    SetWindowTextW(hBtn[HK_TYPE], lbl);
}

static void resetResume(void) {
    resumeIdx = 0; resumePending = 0;
    if (hlPrev >= 0) highlight(-1);
    setTypeLabel();
}

static int resumeValid(const wchar_t *text) {
    return resumeIdx > 0 && resumeText && (int)wcslen(text) > resumeIdx - 1 &&
           (int)wcslen(resumeText) >= resumeIdx && !wcsncmp(text, resumeText, resumeIdx);
}

/* Load a .txt/.md file into the Instruct/Winlan text box (UTF-8 or UTF-16 LE). */
static void loadTextFile(void) {
    if (busy()) { status(L"Stop typing before loading a file."); return; }
    wchar_t path[MAX_PATH]; path[0] = 0;
    OPENFILENAMEW o = {0};
    o.lStructSize = sizeof o; o.hwndOwner = hMain;
    o.lpstrFilter = L"Text (*.txt;*.md)\0*.txt;*.md\0All files\0*.*\0";
    o.lpstrFile = path; o.nMaxFile = MAX_PATH; o.Flags = OFN_FILEMUSTEXIST;
    if (!GetOpenFileNameW(&o)) return;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { status(L"Couldn't open that file."); return; }
    DWORD sz = GetFileSize(h, NULL), rd = 0;
    if (sz == INVALID_FILE_SIZE || sz > 64u * 1024 * 1024) { CloseHandle(h); status(L"File too large."); return; }
    char *buf = malloc(sz + 2); if (!buf) { CloseHandle(h); return; }
    ReadFile(h, buf, sz, &rd, NULL); CloseHandle(h); buf[rd] = 0; buf[rd + 1] = 0;
    wchar_t *w = NULL;
    if (rd >= 2 && (unsigned char)buf[0] == 0xFF && (unsigned char)buf[1] == 0xFE) {
        int n = (int)((rd - 2) / 2); w = malloc((n + 1) * sizeof(wchar_t));
        memcpy(w, buf + 2, (size_t)n * 2); w[n] = 0;
    } else {
        int skip = (rd >= 3 && (unsigned char)buf[0] == 0xEF && (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) ? 3 : 0;
        int wn = MultiByteToWideChar(CP_UTF8, 0, buf + skip, (int)(rd - skip), NULL, 0);
        w = malloc(((size_t)wn + 1) * sizeof(wchar_t));
        MultiByteToWideChar(CP_UTF8, 0, buf + skip, (int)(rd - skip), w, wn); w[wn] = 0;
    }
    free(buf);
    resetResume();
    HWND te = GetDlgItem(hMain, ID_TEXT);
    resetTextFormat(te);
    SetWindowTextW(te, w ? w : L"");
    free(w);
    const wchar_t *name = wcsrchr(path, L'\\'); name = name ? name + 1 : path;
    status(L"Loaded %s", name);
}

static void startType(void) {
    if (busy()) return;
    HWND te = GetDlgItem(hMain, ID_TEXT);
    wchar_t *text = getRichText(te);
    int n = (int)wcslen(text);
    if (!n) { free(text); status(L"Auto-type: the text box is empty."); return; }
    if (!resumeValid(text) || resumeIdx >= n) { resumeIdx = 0; resumePending = 0; }
    TypeJob *j = calloc(1, sizeof *j);
    j->text = text;
    j->start = resumeIdx; j->pending = resumePending;
    free(resumeText); resumeText = _wcsdup(text);
    j->mode = tog[TG_HUMAN].on ? ID_HUMAN : tog[TG_FIXMS].on ? ID_FIXMS : ID_FIXWPM;
    j->wpm = (int)getDbl(ID_WPM, 60); if (j->wpm < 1) j->wpm = 1;
    j->ms = (int)getDbl(ID_MS, 50); if (j->ms < 0) j->ms = 0;
    j->delay = (int)getDbl(ID_DELAY, 3); if (j->delay < 0) j->delay = 0;
    j->typos = tog[TG_TYPOS].on;
    j->docsSafe = tog[TG_DOCS].on;
    j->typoP = getPct(ID_TYPOP, DEF_TYPO);
    j->missRate = getPct(ID_MISSP, DEF_MISS) / 100.0;
    j->typoSev = (int)getDbl(ID_TYPOSEV, DEF_SEV);
    j->burstP = getPct(ID_BURSTP, DEF_BURST);
    j->pauseP = getPct(ID_PAUSEP, DEF_PAUSE);
    j->autoGo = tog[TG_AUTOGO].on && j->mode == ID_HUMAN;
    j->chunkMin = (int)getDbl(ID_CHUNK, 1000); if (j->chunkMin < 50) j->chunkMin = 50;
    j->chunkMax = (int)getDbl(ID_CHUNKMAX, 2000); if (j->chunkMax < j->chunkMin) j->chunkMax = j->chunkMin;
    j->chunk = (int)rrange(j->chunkMin, j->chunkMax);
    { double a = getDbl(ID_BRKMIN, 5), b = getDbl(ID_BRKMAX, 35);
      if (a < 0) a = 0; if (b < a) b = a;
      j->brkMin = a * 60000.0; j->brkMax = b * 60000.0; }
    resetTextFormat(te);
    hlPrev = -1;
    if (j->start) highlight(j->start);
    SendMessageW(te, EM_SETREADONLY, TRUE, 0);
    InterlockedExchange(&goSkip, 0); InterlockedExchange(&inBreak, 0);
    pausedTotal = 0; pauseT0 = 0; InterlockedExchange(&paused, 0);
    stopFlag = 0; typing = 1;
    CloseHandle(CreateThread(NULL, 0, TypeThread, j, 0, NULL));
}

/* Type one char with humanizer timing and optional slips — but every slip is
   corrected on the spot, never left in (the diff-fixer must land exactly right). */
static int typeHumanChar(HState *hs, wchar_t ch, wchar_t *prevp, double typoP) {
    if (!waitMs(hDelay(hs, ch, *prevp))) return 0;
    if (typoP > 0 && iswalpha(ch) && rnd() < typoP) {
        sendChar(neighbor(ch));
        if (!waitMs(rrange(90, 240))) return 0;
        sendChar(8);
        if (!waitMs(rrange(60, 140))) return 0;
    }
    sendChar(ch); *prevp = ch;
    double pp = hPause(hs, ch);
    if (pp > 0 && !waitMs(pp)) return 0;
    return 1;
}

/* ---------- diff-fixer: reconcile the target app's text to the box, humanly ---------- */
typedef struct { wchar_t *want; int delay, navms, wpm, dedits, typos; double burstP, pauseP, typoP, brkMin, brkMax; } DiffJob;

/* a review break: freeze, show GO + countdown, resume on GO or timeout */
static void reviewBreak(double brkMin, double brkMax) {
    double endT = nowMs() + rrange(brkMin, brkMax);
    InterlockedExchange(&goSkip, 0);
    PostMessageW(hMain, WM_GOBREAK, 1, 0);
    while (!stopFlag && !goSkip) {
        double rem = endT - nowMs(); if (rem <= 0) break;
        int secs = (int)(rem / 1000.0 + 0.5);
        status(L"Review break — %d:%02d left · press GO to continue", secs / 60, secs % 60);
        waitMs(500);
    }
    PostMessageW(hMain, WM_GOBREAK, 0, 0);
    InterlockedExchange(&goSkip, 0);
}

static wchar_t *clipGet(int stripCR) {
    wchar_t *out = NULL;
    if (OpenClipboard(hMain)) {
        HANDLE d = GetClipboardData(CF_UNICODETEXT);
        wchar_t *t = d ? GlobalLock(d) : NULL;
        if (t) {
            out = calloc(wcslen(t) + 1, sizeof(wchar_t));
            wchar_t *o = out;
            for (wchar_t *q = t; *q; q++) if (!(stripCR && *q == L'\r')) *o++ = *q;
            GlobalUnlock(d);
        }
        CloseClipboard();
    }
    return out;
}
static void clipSet(const wchar_t *s) {
    if (!s || !OpenClipboard(hMain)) return;
    EmptyClipboard();
    size_t n = (wcslen(s) + 1) * sizeof(wchar_t);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n);
    if (g) { memcpy(GlobalLock(g), s, n); GlobalUnlock(g); SetClipboardData(CF_UNICODETEXT, g); }
    CloseClipboard();
}
static void sendCombo(int mod, int key) { sendVk(mod, 0); sendVk(key, 0); sendVk(key, 1); sendVk(mod, 1); }

static DWORD WINAPI DiffThread(LPVOID arg) {
    DiffJob *j = arg;
    for (int s = j->delay; s > 0 && !stopFlag; s--) { status(L"Fix starts in %d… click into the target window", s); waitMs(1000); }
    if (!stopFlag) {
        waitModsUp();
        status(L"Reading the target…");
        wchar_t *save = clipGet(0);
        sendCombo(VK_CONTROL, 'A'); waitMs(70);
        sendCombo(VK_CONTROL, 'C'); waitMs(140);
        wchar_t *have = clipGet(1);
        clipSet(save); free(save);
        if (have) {
            sendVk(VK_CONTROL, 0); sendVk(VK_HOME, 0); sendVk(VK_HOME, 1); sendVk(VK_CONTROL, 1);   /* cursor to start */
            waitMs(90);
            status(L"Fixing differences…");
            HState hs = { 60000.0 / (j->wpm * 5.0), 1.0, j->burstP / 100.0, j->pauseP / 100.0, 0 };
            double tp = j->typos ? j->typoP / 100.0 : 0;   /* slips, always self-corrected; never missed */
            const wchar_t *T = have, *D = j->want;
            int lt = (int)wcslen(T), ld = (int)wcslen(D);
            int p = 0; while (p < lt && p < ld && T[p] == D[p]) p++;
            int sfx = 0; while (sfx < lt - p && sfx < ld - p && T[lt - 1 - sfx] == D[ld - 1 - sfx]) sfx++;
            int tn = lt - sfx - p, dn = ld - sfx - p;
            const wchar_t *Tm = T + p, *Dm = D + p;
            wchar_t prev = 0;
            for (int k = 0; k < p && !stopFlag; k++) { sendVk(VK_RIGHT, 0); sendVk(VK_RIGHT, 1); if (!waitMs(j->navms)) break; }
            if (!stopFlag && (tn > 2000 || dn > 2000)) {
                int edits = 0;
                for (int k = 0; k < tn && !stopFlag; k++) { sendVk(VK_DELETE, 0); sendVk(VK_DELETE, 1); if (!waitMs(rrange(35, 80))) break; if (j->dedits > 0 && ++edits >= j->dedits) { reviewBreak(j->brkMin, j->brkMax); edits = 0; if (stopFlag) break; } }
                for (int k = 0; k < dn && !stopFlag; k++) { if (!typeHumanChar(&hs, Dm[k], &prev, tp)) break; if (j->dedits > 0 && ++edits >= j->dedits && (Dm[k] == L' ' || Dm[k] == L'\n')) { reviewBreak(j->brkMin, j->brkMax); edits = 0; if (stopFlag) break; } }
            } else if (!stopFlag) {
                int W = dn + 1;
                int *dp = calloc((size_t)(tn + 1) * W, sizeof(int));
                char *ot = malloc((size_t)(tn + dn) + 1);
                wchar_t *oc = malloc(((size_t)(tn + dn) + 1) * sizeof(wchar_t));
                if (dp && ot && oc) {
                    for (int i = 1; i <= tn; i++) for (int k = 1; k <= dn; k++)
                        dp[i * W + k] = (Tm[i - 1] == Dm[k - 1]) ? dp[(i - 1) * W + (k - 1)] + 1
                                      : (dp[(i - 1) * W + k] >= dp[i * W + (k - 1)] ? dp[(i - 1) * W + k] : dp[i * W + (k - 1)]);
                    int oi = 0, i = tn, k = dn;
                    while (i > 0 || k > 0) {
                        if (i > 0 && k > 0 && Tm[i - 1] == Dm[k - 1]) { ot[oi] = 'M'; oc[oi] = Tm[i - 1]; oi++; i--; k--; }
                        else if (k > 0 && (i == 0 || dp[i * W + (k - 1)] >= dp[(i - 1) * W + k])) { ot[oi] = 'I'; oc[oi] = Dm[k - 1]; oi++; k--; }
                        else { ot[oi] = 'D'; oc[oi] = 0; oi++; i--; }
                    }
                    int edits = 0, wantBreak = 0;
                    for (int q = oi - 1; q >= 0 && !stopFlag; q--) {
                        if (ot[q] == 'M') {
                            if (wantBreak) { reviewBreak(j->brkMin, j->brkMax); edits = 0; wantBreak = 0; if (stopFlag) break; }
                            sendVk(VK_RIGHT, 0); sendVk(VK_RIGHT, 1); prev = oc[q]; if (!waitMs(j->navms)) break;
                        } else if (ot[q] == 'D') {
                            sendVk(VK_DELETE, 0); sendVk(VK_DELETE, 1); if (!waitMs(rrange(35, 80))) break;
                            if (j->dedits > 0 && ++edits >= j->dedits) wantBreak = 1;
                        } else {
                            if (!typeHumanChar(&hs, oc[q], &prev, tp)) break;
                            if (j->dedits > 0 && ++edits >= j->dedits) wantBreak = 1;
                        }
                    }
                }
                free(dp); free(ot); free(oc);
            }
            free(have);
            if (!stopFlag) status(L"Fix complete — the target now matches your text.");
        } else status(L"Fix: couldn't read the target (is it a text field?).");
    }
    free(j->want); free(j);
    InterlockedExchange(&typing, 0);
    PostMessageW(hMain, WM_DONE, 0, 0);
    return 0;
}

static void startDiffFix(void) {
    if (busy()) return;
    wchar_t *want = getRichText(GetDlgItem(hMain, ID_TEXT));
    if (!want || !want[0]) { free(want); status(L"Fix: put the correct text in the box first."); return; }
    DiffJob *j = calloc(1, sizeof *j);
    j->want = want;
    j->delay = (int)getDbl(ID_DELAY, 3); if (j->delay < 0) j->delay = 0;
    j->navms = (int)getDbl(ID_NAVMS, 12); if (j->navms < 0) j->navms = 0; if (j->navms > 500) j->navms = 500;
    j->wpm = (int)getDbl(ID_WPM, 60); if (j->wpm < 1) j->wpm = 1;
    j->burstP = getPct(ID_BURSTP, DEF_BURST);
    j->pauseP = getPct(ID_PAUSEP, DEF_PAUSE);
    j->typos = tog[TG_TYPOS].on;
    j->typoP = getPct(ID_TYPOP, DEF_TYPO);
    j->dedits = (int)getDbl(ID_DEDITS, 40); if (j->dedits < 0) j->dedits = 0;
    j->brkMin = 60000.0; j->brkMax = 300000.0;   /* review break: 1-5 min */
    pausedTotal = 0; pauseT0 = 0; InterlockedExchange(&paused, 0);
    stopFlag = 0; typing = 1;
    status(L"Fix: switch to the target window…");
    CloseHandle(CreateThread(NULL, 0, DiffThread, j, 0, NULL));
}

static void magicStop(int finished);
static void clickStopSync(void);

static void stopAll(void) {
    stopFlag = 1;
    clickStopSync();
    magicStop(0);
    if (recording) stopRec();
}

/* ---------- auto-clicker ---------- */
static int clkBtn, clkCount, clkAtCur, clkHuman, clkX, clkY;
static double clkInterval;
static HANDLE hClick;
static HHOOK hClkHook;

/* Stop the clicker, wait for its thread to finish the in-flight click, and
   force every mouse button up so a killed-mid-click button can't stick down. */
static void clickStopSync(void) {
    if (hClkHook) { UnhookWindowsHookEx(hClkHook); hClkHook = NULL; }
    if (!hClick && !clicking) return;
    clicking = 0;
    if (hClick) { WaitForSingleObject(hClick, 400); CloseHandle(hClick); hClick = NULL; }
    const DWORD up[3] = { MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP };
    for (int i = 0; i < 3; i++) mouseBtn(up[i], 0);
}

/* Global emergency stop: a low-level keyboard hook that catches F8/F6 even when
   the app isn't focused or a game swallows the registered hotkey. */
static LRESULT CALLBACK ClkKbProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN)) {
        DWORD vk = ((KBDLLHOOKSTRUCT *)lp)->vkCode;
        if (vk == VK_F8 || vk == VK_F6) { clicking = 0; PostMessageW(hMain, WM_CLKSTOP, 0, 0); }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}
static DWORD WINAPI ClickThread(LPVOID arg) {
    (void)arg;
    const DWORD dn[3] = { MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN };
    const DWORD up[3] = { MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP };
    int b = clkBtn < 0 || clkBtn > 2 ? 0 : clkBtn;
    long n = 0;
    while (clicking && !stopFlag) {
        if (clkAtCur) {   /* click where the cursor already is, without moving it */
            mouseBtn(dn[b], 0);
            mouseBtn(up[b], 0);
        } else {
            sendMouse(clkX, clkY, dn[b], 0);
            sendMouse(clkX, clkY, up[b], 0);
        }
        if (clkCount > 0 && ++n >= clkCount) break;
        double iv = clkInterval;
        if (clkHuman) iv *= 1.0 + 0.25 * gauss();
        if (iv < 1) iv = 1;
        double endT = nowMs() + iv;
        while (clicking && !stopFlag) { double r = endT - nowMs(); if (r <= 0) break; Sleep(r > 20 ? 12 : 1); }
    }
    clicking = 0;
    PostMessageW(hMain, WM_CLKSTOP, 0, 0);
    return 0;
}
static void startClick(void) {
    if (clicking) return;
    if (busy()) { status(L"Stop the current task before auto-clicking."); return; }
    double cps = getDbl(ID_CPS, 10); if (cps <= 0) cps = 10; if (cps > 1000) cps = 1000;
    clkInterval = 1000.0 / cps;
    clkBtn = (int)SendMessageW(GetDlgItem(hMain, ID_CBTN), CB_GETCURSEL, 0, 0); if (clkBtn < 0) clkBtn = 0;
    clkAtCur = tog[TG_CLKCUR].on; clkHuman = tog[TG_CLKHUMAN].on;
    clkCount = (int)getDbl(ID_CCOUNT, 0); if (clkCount < 0) clkCount = 0;
    clkX = (int)getDbl(ID_CX, 0); clkY = (int)getDbl(ID_CY, 0);
    if (hClick) { CloseHandle(hClick); hClick = NULL; }
    stopFlag = 0; clicking = 1;
    hClick = CreateThread(NULL, 0, ClickThread, NULL, 0, NULL);
    if (hClkHook) UnhookWindowsHookEx(hClkHook);
    hClkHook = SetWindowsHookExW(WH_KEYBOARD_LL, ClkKbProc, GetModuleHandleW(NULL), 0);
    status(L"● Auto-clicking — %.0f/s · %s%s · F6 or F8 to stop",
           cps, clkBtn == 1 ? L"right" : clkBtn == 2 ? L"middle" : L"left",
           clkAtCur ? L" at cursor" : L" at point");
}
static DWORD WINAPI PickThread(LPVOID arg) {
    (void)arg;
    for (int s = 3; s > 0; s--) { status(L"Move the mouse to the target — capturing in %d…", s); Sleep(1000); }
    POINT p; GetCursorPos(&p);
    wchar_t b[16];
    swprintf(b, 16, L"%ld", p.x); SetDlgItemTextW(hMain, ID_CX, b);
    swprintf(b, 16, L"%ld", p.y); SetDlgItemTextW(hMain, ID_CY, b);
    tog[TG_CLKCUR].on = 0; InvalidateRect(hMain, NULL, FALSE);
    status(L"Point set to %ld, %ld — \"At cursor\" turned off.", p.x, p.y);
    return 0;
}

static int rewindPending;
static void rewindType(void) {
    HWND te = GetDlgItem(hMain, ID_TEXT);
    resetResume();
    CHARRANGE cr = { 0, 0 };
    SendMessageW(te, EM_EXSETSEL, 0, (LPARAM)&cr);
    SendMessageW(te, WM_VSCROLL, SB_TOP, 0);
    SetFocus(te);
    status(L"Back at the start — Type begins from the top.");
}
static void restartType(void) {
    if (magicOn) magicStop(0);
    if (typing) { rewindPending = 1; stopFlag = 1; }
    else rewindType();
}

#ifndef ASTRO_BETA
/* ---------- activation + telemetry (production only) ---------- */

static wchar_t installId[24], teleUrl[300];
static void beat(const wchar_t *ev);
static HWND hAct, hActEdit;
static Canvas actBg;
static int actResult, actTries, actNet;
static int activateKey(const wchar_t *entry);   /* server-validated one-time key; 1 ok, 0 denied, -1 unreachable */

static void selfDestruct(void) {
    /* removes ONLY this exe (and its own temp helper), nothing else */
    wchar_t shortExe[MAX_PATH], tmp[MAX_PATH], bat[MAX_PATH];
    if (!GetShortPathNameW(exePath, shortExe, MAX_PATH)) wcscpy(shortExe, exePath);
    if (!GetTempPathW(MAX_PATH, tmp)) return;
    swprintf(bat, MAX_PATH, L"%sfa_uninstall_%lu.bat", tmp, (unsigned long)GetCurrentProcessId());
    char exeA[MAX_PATH];
    WideCharToMultiByte(CP_ACP, 0, shortExe, -1, exeA, MAX_PATH, NULL, NULL);
    char buf[MAX_PATH * 2 + 256];
    int n = snprintf(buf, sizeof buf,
        "@echo off\r\n:loop\r\ndel /f /q \"%s\"\r\n"
        "if exist \"%s\" ping -n 2 127.0.0.1 >nul\r\n"
        "if exist \"%s\" goto loop\r\ndel /f /q \"%%~f0\"\r\n", exeA, exeA, exeA);
    HANDLE hf = CreateFileW(bat, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return;
    DWORD wr; WriteFile(hf, buf, (DWORD)n, &wr, NULL); CloseHandle(hf);
    wchar_t cmd[MAX_PATH + 32];
    swprintf(cmd, MAX_PATH + 32, L"cmd /c \"%s\"", bat);
    STARTUPINFOW si = { sizeof si }; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi;
    if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
}

static int codeOk(const wchar_t *entry) {
    char u8[64]; int n = WideCharToMultiByte(CP_UTF8, 0, entry, -1, u8, sizeof u8, NULL, NULL);
    if (n <= 1) return 0;
    wchar_t hex[80] = L"";
    if (!sha256Hex(u8, (size_t)(n - 1), hex)) return 0;
    return _wcsicmp(hex, APP_CODE_HASH) == 0;
}

static void makeInstallId(void) {
    unsigned long long a = ((unsigned long long)GetTickCount64() << 20) ^ ((unsigned long long)GetCurrentProcessId() << 4);
    LARGE_INTEGER q; QueryPerformanceCounter(&q); a ^= (unsigned long long)q.QuadPart;
    swprintf(installId, 24, L"%016llx", a);
}

static LRESULT CALLBACK ActProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        BitBlt(dc, 0, 0, actBg.w, actBg.h, actBg.dc, 0, 0, SRCCOPY);
        if (actNet) {
            SetBkMode(dc, TRANSPARENT); SelectObject(dc, hFont); SetTextColor(dc, RGB(196, 120, 0));
            RECT r = { S(20), S(164), actBg.w - S(20), S(196) };
            DrawTextW(dc, L"Can't reach the activation server — check your connection and try again.", -1, &r, DT_CENTER | DT_WORDBREAK);
        } else if (actTries < 3) {
            wchar_t t[64]; swprintf(t, 64, L"Incorrect key — %d attempt%s left", actTries, actTries == 1 ? L"" : L"s");
            SetBkMode(dc, TRANSPARENT); SelectObject(dc, hFont); SetTextColor(dc, RGB(200, 40, 30));
            RECT r = { 0, S(170), actBg.w, S(190) }; DrawTextW(dc, t, -1, &r, DT_CENTER | DT_SINGLELINE);
        }
        EndPaint(h, &ps);
    } return 0;
    case WM_CTLCOLOREDIT:
        SetBkColor((HDC)wp, RGB(255, 255, 255)); SetTextColor((HDC)wp, RGB(14, 52, 92));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    case WM_COMMAND:
        if (LOWORD(wp) == 1) {
            wchar_t e[64]; GetWindowTextW(hActEdit, e, 64);
            int res = codeOk(e) ? 1 : activateKey(e);   /* owner master code works offline; keys go to the server */
            if (res == 1) {
                if (!installId[0]) makeInstallId();
                WritePrivateProfileStringW(L"Activation", L"Id", installId, iniPath);
                WritePrivateProfileStringW(L"Activation", L"Key", e, iniPath);
                WritePrivateProfileStringW(L"Activation", L"Done", L"1", iniPath);
                beat(L"activate");
                actResult = 1; DestroyWindow(h);
            } else if (res == -1) {
                actNet = 1; SetWindowTextW(hActEdit, L"");
                InvalidateRect(h, NULL, FALSE); SetFocus(hActEdit);
            } else {
                actNet = 0; actTries--;
                SetWindowTextW(hActEdit, L"");
                if (actTries <= 0) { selfDestruct(); actResult = -1; DestroyWindow(h); }
                else { InvalidateRect(h, NULL, FALSE); SetFocus(hActEdit); }
            }
            return 0;
        }
        break;
    case WM_CLOSE: actResult = -2; DestroyWindow(h); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static int runActivation(HINSTANCE hi) {
    int cw = S(380), ch = S(250);
    actBg = mkCanvas(cw, ch);
    renderSky(&actBg);
    glassPanel(&actBg, 10, 10, 360, 230);
    HDC dc = actBg.dc; SetBkMode(dc, TRANSPARENT);
    textAt(dc, hHead, APP_NAME_W, 0, 28, 380, 30, RGB(255, 255, 255), DT_CENTER | DT_SINGLELINE);
    textAt(dc, hFont, L"Enter your activation key.", 0, 66, 380, 20, NAVY, DT_CENTER | DT_SINGLELINE);
    textAt(dc, hSmall, L"Each key works once. Three wrong keys removes this copy. It only ever reports its version — never your files or anything you type.",
           30, 192, 320, 44, HINT, DT_CENTER | DT_WORDBREAK);
    WNDCLASSW ac = {0};
    ac.lpfnWndProc = ActProc; ac.hInstance = hi; ac.lpszClassName = L"DoogActivate";
    ac.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(2));
    ac.hCursor = LoadCursor(NULL, IDC_ARROW); ac.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&ac);
    RECT rc = { 0, 0, cw, ch }; AdjustWindowRect(&rc, WS_CAPTION | WS_SYSMENU, FALSE);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    hAct = CreateWindowExW(WS_EX_TOPMOST, L"DoogActivate", APP_NAME_W, WS_POPUP | WS_CAPTION | WS_SYSMENU,
                           wa.left + (wa.right - wa.left - ww) / 2, wa.top + (wa.bottom - wa.top - wh) / 2, ww, wh, NULL, NULL, hi, NULL);
    hActEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_CENTER | ES_PASSWORD,
                              S(100), S(98), S(180), S(26), hAct, (HMENU)2, hi, NULL);
    SendMessageW(hActEdit, WM_SETFONT, (WPARAM)hFont, TRUE);
    HWND b = CreateWindowExW(0, L"BUTTON", L"Activate", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                             S(150), S(134), S(80), S(30), hAct, (HMENU)1, hi, NULL);
    SendMessageW(b, WM_SETFONT, (WPARAM)hFont, TRUE);
    actTries = 3; actResult = 0;
    ShowWindow(hAct, SW_SHOW); SetForegroundWindow(hAct); SetFocus(hActEdit);
    MSG msg;
    while (actResult == 0 && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hAct, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    freeCanvas(&actBg);
    return actResult;
}

static wchar_t annText[600], annIdW[16];

/* ---- find the Frutiger Server on the local network (zero-config) ---- */
static wchar_t gDiscoUrl[200]; static DWORD gDiscoAt;
static int discoverServer(wchar_t *out, int n) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) return 0;
    int yes = 1; setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char *)&yes, sizeof yes);
    DWORD to = 350; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&to, sizeof to);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(8788); a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    const char *msg = "FRUTIGER-DISCOVER";
    sendto(s, msg, (int)strlen(msg), 0, (struct sockaddr *)&a, sizeof a);
    char buf[64]; struct sockaddr_in from; int fl = sizeof from, ok = 0;
    int r = recvfrom(s, buf, sizeof buf - 1, 0, (struct sockaddr *)&from, &fl);
    if (r > 0) {
        buf[r] = 0;
        if (!strncmp(buf, "FRUTIGER-SERVER", 15)) {
            int port = 8787; sscanf(buf + 15, "%d", &port);
            unsigned char *p = (unsigned char *)&from.sin_addr;
            swprintf(out, n, L"http://%u.%u.%u.%u:%d/beat", p[0], p[1], p[2], p[3], port);
            ok = 1;
        }
    }
    closesocket(s);
    return ok;
}
/* ini [Servers] Url wins (for internet/manual); else LAN discovery; else localhost */
static void resolveServerUrl(wchar_t *out, int n) {
    wchar_t ini[200]; GetPrivateProfileStringW(L"Servers", L"Url", L"", ini, 200, iniPath);
    if (ini[0]) { wcsncpy(out, ini, n); out[n - 1] = 0; return; }
    if (!gDiscoUrl[0] || GetTickCount() - gDiscoAt > 60000) {
        wchar_t found[200];
        if (discoverServer(found, 200)) wcscpy(gDiscoUrl, found);
        else if (!gDiscoUrl[0]) wcscpy(gDiscoUrl, DEFAULT_SERVERS_URL);
        gDiscoAt = GetTickCount();
    }
    wcsncpy(out, gDiscoUrl, n); out[n - 1] = 0;
}

/* Redeem a one-time key against the server. 1 = accepted, 0 = denied (used/bad), -1 = couldn't reach server. */
static int activateKey(const wchar_t *entry) {
    if (!installId[0]) makeInstallId();
    wchar_t base[300]; resolveServerUrl(base, 300);
    if (!base[0]) return -1;
    wchar_t url[400]; wcsncpy(url, base, 400); url[399] = 0;
    wchar_t *qm = wcschr(url, L'?'); if (qm) *qm = 0;              /* drop /beat's query if any */
    wchar_t *sl = wcsrchr(url, L'/');
    if (sl && sl > url + 7) wcscpy(sl, L"/activate"); else wcscat(url, L"/activate");
    wchar_t key[48]; int ki = 0;                                  /* trim spaces, uppercase */
    for (const wchar_t *p = entry; *p && ki < 46; p++) if (*p != L' ') key[ki++] = towupper(*p);
    key[ki] = 0;
    wchar_t full[520]; swprintf(full, 520, L"%s?key=%s&id=%s", url, key, installId);
    HINTERNET in = InternetOpenW(L"FrutigerAstro/" APP_VERSION_W, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!in) return -1;
    DWORD tmo = 6000;   /* fail fast instead of freezing the dialog on a bad network */
    InternetSetOptionW(in, INTERNET_OPTION_CONNECT_TIMEOUT, &tmo, sizeof tmo);
    InternetSetOptionW(in, INTERNET_OPTION_RECEIVE_TIMEOUT, &tmo, sizeof tmo);
    InternetSetOptionW(in, INTERNET_OPTION_SEND_TIMEOUT, &tmo, sizeof tmo);
    int res = -1;
    HINTERNET h = InternetOpenUrlW(in, full, NULL, 0, INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_RELOAD, 0);
    if (h) {
        char body[64]; DWORD len = 0, got;
        while (len < sizeof body - 1 && InternetReadFile(h, body + len, (DWORD)(sizeof body - 1 - len), &got) && got) len += got;
        body[len] = 0;
        if (len >= 2 && !strncmp(body, "OK", 2)) res = 1;
        else if (len > 0) res = 0;        /* USED / BAD */
        InternetCloseHandle(h);
    }
    InternetCloseHandle(in);
    return res;
}

static DWORD WINAPI BeatThread(LPVOID arg) {
    wchar_t *u = arg;
    HINTERNET in = InternetOpenW(L"FrutigerAstro/" APP_VERSION_W, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    char buf[2048]; DWORD len = 0, got;
    if (in) {
        HINTERNET h = InternetOpenUrlW(in, u, NULL, 0, INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_RELOAD, 0);
        if (h) { while (len < sizeof buf - 1 && InternetReadFile(h, buf + len, (DWORD)(sizeof buf - 1 - len), &got) && got) len += got; InternetCloseHandle(h); }
        InternetCloseHandle(in);
    }
    free(u); buf[len] = 0;
    if (len) {
        char *a = jsonStr(buf, "ann", NULL, NULL), *t = jsonStr(buf, "text", NULL, NULL);
        if (a && a[0] && t) {
            wchar_t aw[16], key[20]; u8w(a, aw, 16); swprintf(key, 20, L"d%s", aw);
            if (GetPrivateProfileIntW(L"Announce", key, 0, iniPath) == 0) {
                wcscpy(annIdW, aw); u8w(t, annText, 600);
                PostMessageW(hMain, WM_ANNOUNCE, 0, 0);
            }
        }
        free(a); free(t);
    }
    return 0;
}

static void beat(const wchar_t *ev) {
    if (rcState == 2) return;
    resolveServerUrl(teleUrl, 300);
    if (!teleUrl[0]) return;
    wchar_t *u = malloc(440 * sizeof(wchar_t));
    swprintf(u, 440, L"%s%cid=%s&app=astro&ver=%s&event=%s",
             teleUrl, wcschr(teleUrl, L'?') ? L'&' : L'?', installId, APP_VERSION_W, ev);
    CloseHandle(CreateThread(NULL, 0, BeatThread, u, 0, NULL));
}

/* Synchronous goodbye on exit so the copy flips to Offline immediately. */
static void beatClose(void) {
    wchar_t url[300]; resolveServerUrl(url, 300);
    if (!url[0] || !installId[0]) return;
    wchar_t u[440];
    swprintf(u, 440, L"%s%cid=%s&app=astro&ver=%s&event=offline",
             url, wcschr(url, L'?') ? L'&' : L'?', installId, APP_VERSION_W);
    HINTERNET in = InternetOpenW(L"FrutigerAstro/" APP_VERSION_W, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (in) {
        DWORD to = 1500;
        InternetSetOptionW(in, INTERNET_OPTION_CONNECT_TIMEOUT, &to, sizeof to);
        InternetSetOptionW(in, INTERNET_OPTION_RECEIVE_TIMEOUT, &to, sizeof to);
        HINTERNET hh = InternetOpenUrlW(in, u, NULL, 0, INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_RELOAD, 0);
        if (hh) InternetCloseHandle(hh);
        InternetCloseHandle(in);
    }
}

static void serverSub(const wchar_t *tail, wchar_t *out, int n) {
    wchar_t base[320]; resolveServerUrl(base, 320);
    wchar_t *sl = wcsrchr(base, L'/'); if (sl) sl[1] = 0; swprintf(out, n, L"%s%s", base, tail);
}
static DWORD WINAPI DismissThread(LPVOID arg) {
    wchar_t *u = arg;
    HINTERNET in = InternetOpenW(L"FrutigerAstro/" APP_VERSION_W, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (in) { HINTERNET h = InternetOpenUrlW(in, u, NULL, 0, INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_RELOAD, 0); if (h) InternetCloseHandle(h); InternetCloseHandle(in); }
    free(u); return 0;
}
static HWND hAnn, hAnnText;
static void annDismiss(HWND h) {
    wchar_t key[20]; swprintf(key, 20, L"d%s", annIdW);
    WritePrivateProfileStringW(L"Announce", key, L"1", iniPath);
    wchar_t *u = malloc(500 * sizeof(wchar_t)); wchar_t sub[360]; serverSub(L"dismiss", sub, 360);
    if (sub[0]) { swprintf(u, 500, L"%s?id=%s&ann=%s", sub, installId, annIdW); CloseHandle(CreateThread(NULL, 0, DismissThread, u, 0, NULL)); } else free(u);
    DestroyWindow(h); hAnn = NULL;
}
static LRESULT CALLBACK AnnProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(wp) == ID_ANNDISMISS) { annDismiss(h); return 0; }
        break;
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT *d = (DRAWITEMSTRUCT *)lp;
        if (d->CtlID == ID_ANNDISMISS) {
            RECT r = d->rcItem; int pr = (d->itemState & ODS_SELECTED) ? 1 : 0, bh = r.bottom - r.top;
            for (int y = 0; y < bh; y++) { double t = (double)y / bh;
                int cr = (int)(40 + 20 * t), cg = (int)((pr ? 118 : 150) + 38 * t), cb = (int)((pr ? 178 : 205) + 34 * t);
                HBRUSH br = CreateSolidBrush(RGB(cr, cg, cb)); RECT ln = { r.left, r.top + y, r.right, r.top + y + 1 }; FillRect(d->hDC, &ln, br); DeleteObject(br); }
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(26, 111, 174)); HGDIOBJ op = SelectObject(d->hDC, pen), ob = SelectObject(d->hDC, GetStockObject(NULL_BRUSH));
            RoundRect(d->hDC, r.left, r.top, r.right, r.bottom, 10, 10); SelectObject(d->hDC, op); SelectObject(d->hDC, ob); DeleteObject(pen);
            SetBkMode(d->hDC, TRANSPARENT); SelectObject(d->hDC, hBold); SetTextColor(d->hDC, RGB(255, 255, 255));
            DrawTextW(d->hDC, L"Dismiss", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            return TRUE;
        }
        break;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT rc; GetClientRect(h, &rc);
        int W = rc.right, H = rc.bottom, HD = 44;
        for (int y = 0; y < H; y++) { double t = (double)y / H; int cr = (int)(205 + 33 * t), cg = (int)(230 + 18 * t), cb = (int)(248 + 7 * t);
            HBRUSH br = CreateSolidBrush(RGB(cr, cg, cb)); RECT ln = { 0, y, W, y + 1 }; FillRect(dc, &ln, br); DeleteObject(br); }
        for (int y = 0; y < HD; y++) { double t = (double)y / HD; int cr = (int)(22 + 120 * t), cg = (int)(136 + 90 * t), cb = (int)(214 + 36 * t);
            HBRUSH br = CreateSolidBrush(RGB(cr, cg, cb)); RECT ln = { 0, y, W, y + 1 }; FillRect(dc, &ln, br); DeleteObject(br); }
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, hBold); SetTextColor(dc, RGB(24, 70, 112)); RECT s1 = { 19, 13, W - 16, HD }; DrawTextW(dc, APP_NAME_W, -1, &s1, DT_LEFT | DT_SINGLELINE);
        SetTextColor(dc, RGB(255, 255, 255)); RECT s2 = { 18, 12, W - 16, HD }; DrawTextW(dc, APP_NAME_W, -1, &s2, DT_LEFT | DT_SINGLELINE);
        SelectObject(dc, hFont); SetTextColor(dc, NAVY); RECT tm = { 18, HD + 14, W - 18, H - 58 }; DrawTextW(dc, annText, -1, &tm, DT_LEFT | DT_WORDBREAK);
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(120, 170, 210)); HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, 0, 0, W, H, 18, 18); SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(pen);
        EndPaint(h, &ps);
    } return 0;
    case WM_DESTROY: hAnn = NULL; return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}
static void showAnnounce(void) {
    if (hAnn) { InvalidateRect(hAnn, NULL, TRUE); SetWindowPos(hAnn, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE); SetForegroundWindow(hAnn); return; }
    static int reg = 0;
    if (!reg) { WNDCLASSW c = {0}; c.lpfnWndProc = AnnProc; c.hInstance = GetModuleHandleW(NULL); c.lpszClassName = L"DoogAnn"; c.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(2)); c.hCursor = LoadCursor(NULL, IDC_ARROW); c.hbrBackground = NULL; RegisterClassW(&c); reg = 1; }
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int W = 380, H = 200;
    hAnn = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"DoogAnn", APP_NAME_W, WS_POPUP,
        wa.right - W - 24, wa.bottom - H - 24, W, H, NULL, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowRgn(hAnn, CreateRoundRectRgn(0, 0, W + 1, H + 1, 18, 18), TRUE);
    HWND d = CreateWindowExW(0, L"BUTTON", L"Dismiss", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, W / 2 - 56, H - 50, 112, 32, hAnn, (HMENU)ID_ANNDISMISS, GetModuleHandleW(NULL), NULL);
    SendMessageW(d, WM_SETFONT, (WPARAM)hBold, TRUE);
    ShowWindow(hAnn, SW_SHOW);
    SetWindowPos(hAnn, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetForegroundWindow(hAnn);
}
#endif

/* ---------- Vista glass frame ---------- */

#define FR 7
#define TT 30
static Canvas frameC, frameBack, snapC;
static int sizing, rescaling;
static void rescaleAll(void);
static int capHover = -1, capDown = -1;

static RECT capRect(int i) {
    int right = frameC.w - S(7), cw = S(43), mw = S(26);
    RECT r = { i ? right - cw : right - cw - mw, 1, i ? right : right - cw, 1 + S(19) };
    return r;
}

static void renderFrame(void) {
    Canvas *c = &frameC;
    int W = c->w, H = c->h, th = S(TT);
    double sx = W * 0.22, sy = -S(14);
    for (int y = 0; y < H; y++) {
        int base = y < th ? lerpCol(0xa9cdea, 0x76a5cf, (double)y / th) : lerpCol(0x76a5cf, 0x5b8cbc, (double)(y - th) / (H - th));
        for (int x = 0; x < W; x++) {
            double s1 = sin((x + y * 1.7) / (double)S(38)) * 0.5 + 0.5;
            double s2 = sin((x * 0.8 + y * 1.7) / (double)S(11) + 1.3) * 0.5 + 0.5;
            double d = hypot((x - sx) / (W * 0.7), (y - sy) / (H * 0.25));
            double sheen = clamp01(1 - d); sheen *= sheen;
            double a = 0.13 * s1 * s1 * s1 + 0.05 * s2 + 0.30 * sheen;
            c->px[y * W + x] = (DWORD)lerpCol(base, 0xffffff, clamp01(a));
        }
    }
    for (int y = 0; y < th / 2; y++) for (int x = 0; x < W; x++)
        blend(c, x, y, 0xffffff, 0.22 * (1 - (double)y / (th / 2)));
    int cx = S(FR), cy = th, cw = W - 2 * S(FR), ch = H - th - S(FR);
    rrStroke(c, cx - 2, cy - 2, cw + 4, ch + 4, 2, 0xffffff, 0.45, 1, 0);
    rrStroke(c, cx - 1, cy - 1, cw + 2, ch + 2, 1, 0x163a5e, 0.75, 1, 0);
}

static void capButton(Canvas *c, int i) {
    RECT r = capRect(i);
    int close = i == 1, hov = capHover == i, prs = capDown == i && hov;
    double rad = S(4), x = r.left, w = r.right - r.left, h = r.bottom - r.top;
    double y = r.top - rad, hh = h + rad;
    if (close) {
        int top = hov ? 0xffb9a3 : 0xe6a08c, bot = hov ? 0xe8452a : 0xc23a1f;
        if (prs) { top = lerpCol(top, 0, 0.2); bot = lerpCol(bot, 0, 0.2); }
        rrFill(c, x, y, w, hh, rad, top, bot, 1, 1);
        rrGlow(c, x, y, w, hh, rad, x + w / 2, y + hh * 1.08, w * 0.6, hov ? 0xffd27a : 0xff8a5a, hov ? 0.95 : 0.55);
    } else if (hov) {
        int top = prs ? 0x5fb4ea : 0xa6e2ff, bot = prs ? 0x0d5fae : 0x1f86dc;
        rrFill(c, x, y, w, hh, rad, top, bot, 1, 1);
        rrGlow(c, x, y, w, hh, rad, x + w / 2, y + hh * 1.08, w * 0.75, 0x7ff6ff, prs ? 0.6 : 1.0);
    } else {
        rrFill(c, x, y, w, hh, rad, 0xd3e6f5, 0x8db1d4, 0.6, 0.6);
    }
    rrGloss(c, x, r.top, w, h, rad, 0.5, prs ? 0.3 : 0.6, 0.12);
    rrStroke(c, x, y, w, hh, rad, 0x0b2440, 0.8, 1, 0);
    rrStroke(c, x + 1, y + 1, w - 2, hh - 2, rad - 1, 0xffffff, 0.45, 1, 0);
    double gx = x + w / 2, gy = r.top + h / 2;
    if (close) {
        double s = S(4);
        for (int pass = 0; pass < 2; pass++) {
            double t = pass ? S(2) : S(2) + 2.2; int col = pass ? 0xffffff : 0x5a1208; double a = pass ? 1 : 0.7;
            segment(c, gx - s, gy - s * 0.8, gx + s, gy + s * 0.8, t, col, a);
            segment(c, gx - s, gy + s * 0.8, gx + s, gy - s * 0.8, t, col, a);
        }
    } else {
        double s = S(4), yy = gy + S(3);
        segment(c, gx - s, yy, gx + s, yy, S(2) + 2.2, 0x0b2440, 0.7);
        segment(c, gx - s, yy, gx + s, yy, S(2), 0xffffff, 1);
    }
}

static void paintFrame(HDC hdc) {
    if (sizing && snapC.dc) {
        RECT r; GetClientRect(hFrame, &r);
        SetStretchBltMode(hdc, HALFTONE); SetBrushOrgEx(hdc, 0, 0, NULL);
        StretchBlt(hdc, 0, 0, r.right, r.bottom, snapC.dc, 0, 0, snapC.w, snapC.h, SRCCOPY);
        return;
    }
    Canvas *c = &frameBack;
    memcpy(c->px, frameC.px, (size_t)c->w * c->h * 4);
    capButton(c, 0); capButton(c, 1);
    rrStroke(c, 0, 0, c->w, c->h, S(8), 0x0b2440, 0.85, 1, 0);
    rrStroke(c, 1, 1, c->w - 2, c->h - 2, S(7), 0xffffff, 0.45, 1, 0);
    for (int i = 0; i < c->w * S(2); i++) c->px[i] |= 0xFF000000;
    BitBlt(hdc, 0, 0, c->w, c->h, c->dc, 0, 0, SRCCOPY);
}

static int capAt(int x, int y) {
    POINT p = { x, y };
    for (int i = 0; i < 2; i++) { RECT r = capRect(i); if (PtInRect(&r, p)) return i; }
    return -1;
}

static void capInvalidate(void) {
    RECT r = { capRect(0).left - 2, 0, frameC.w, capRect(0).bottom + 2 };
    InvalidateRect(hFrame, &r, FALSE);
}

static int wasMin;
static void showPage(int p);

/* ---------- minimize to tray ---------- */
static NOTIFYICONDATAW g_nid;
static int g_tray;
static int trayAdd(void) {
    if (g_tray) return 1;
    memset(&g_nid, 0, sizeof g_nid);
    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = hFrame;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(2));
    wcscpy(g_nid.szTip, APP_NAME_W);
    if (!Shell_NotifyIconW(NIM_ADD, &g_nid)) return 0;   /* no tray -> caller keeps the normal taskbar button */
    g_tray = 1;
    return 1;
}
static void trayRemove(void) { if (g_tray) { Shell_NotifyIconW(NIM_DELETE, &g_nid); g_tray = 0; } }
static void trayRestore(void) { trayRemove(); ShowWindow(hFrame, SW_SHOW); ShowWindow(hFrame, SW_RESTORE); SetForegroundWindow(hFrame); }

static LRESULT CALLBACK FrameProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_HOTKEY: return SendMessageW(hMain, WM_HOTKEY, wp, lp);   /* hotkeys live on the top-level window so they fire while hidden */
    case WM_NCHITTEST: {
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(h, &p);
        if (capAt(p.x, p.y) >= 0) return HTCLIENT;
        RECT r; GetClientRect(h, &r);
        int b = S(6), L = p.x < b, Rt = p.x >= r.right - b, T = p.y < S(3), B = p.y >= r.bottom - b;
        if (T && L) return HTTOPLEFT;
        if (T && Rt) return HTTOPRIGHT;
        if (B && L) return HTBOTTOMLEFT;
        if (B && Rt) return HTBOTTOMRIGHT;
        if (L) return HTLEFT;
        if (Rt) return HTRIGHT;
        if (B) return HTBOTTOM;
        if (T) return HTTOP;
        return HTCAPTION;
    }
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION && fabs(uiScale - 1.0f) > 0.01f) { uiScale = 1.0f; rescaleAll(); }
        return 0;
    case WM_SIZING: {
        RECT *r = (RECT *)lp;
        if (!sizing) {
            sizing = 1;
            snapC = mkCanvas(frameC.w, frameC.h);
            PrintWindow(h, snapC.dc, 2);
            ShowWindow(hMain, SW_HIDE);
        }
        double bw = (500 + 2 * FR) * dpi, bh = (546 + TT + FR) * dpi;
        int w = r->right - r->left, hg = r->bottom - r->top;
        double sc = (wp == WMSZ_TOP || wp == WMSZ_BOTTOM) ? hg / bh : w / bw;
        if (sc < 0.7) sc = 0.7;
        if (sc > 2.2) sc = 2.2;
        int nw = (int)(bw * sc + .5), nh = (int)(bh * sc + .5);
        if (wp == WMSZ_LEFT || wp == WMSZ_TOPLEFT || wp == WMSZ_BOTTOMLEFT) r->left = r->right - nw; else r->right = r->left + nw;
        if (wp == WMSZ_TOP || wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT) r->top = r->bottom - nh; else r->bottom = r->top + nh;
    } return TRUE;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) { wasMin = 1; if (brk[BRK_TRAY] && trayAdd()) ShowWindow(h, SW_HIDE); }
        else if (wasMin) { wasMin = 0; showPage(PG_MACRO); }
        if (sizing) InvalidateRect(h, NULL, FALSE);
        break;
    case WM_EXITSIZEMOVE:
        if (sizing) {
            RECT wr; GetWindowRect(h, &wr);
            uiScale = (float)((wr.right - wr.left) / ((500 + 2 * FR) * dpi));
            sizing = 0;
            freeCanvas(&snapC); memset(&snapC, 0, sizeof snapC);
            rescaleAll();
        }
        break;
#ifndef ASTRO_BETA
    case WM_TIMER:
        if (wp == 9) { beat(busy() ? L"working" : L"ping"); return 0; }
        if (wp == 10) { static LONG wasBusy = -1; LONG b = busy() ? 1 : 0; if (b != wasBusy) { wasBusy = b; beat(b ? L"working" : L"ping"); } return 0; }
        return 0;
#endif
    case WM_NCCALCSIZE: if (wp) return 0; break;
    case WM_NCACTIVATE: return DefWindowProcW(h, m, wp, -1);
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_MAXIMIZE) return 0;
        break;
    case WM_WINDOWPOSCHANGING: {
        WINDOWPOS *wpos = (WINDOWPOS *)lp;
        if (!IsIconic(h) && !sizing && !rescaling && !(wpos->flags & SWP_NOSIZE)) { wpos->cx = frameC.w; wpos->cy = frameC.h; }
    } break;
    case WM_MOUSEMOVE: {
        int i = capAt(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (i != capHover) {
            capHover = i; capInvalidate();
            TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 };
            TrackMouseEvent(&t);
        }
    } return 0;
    case WM_MOUSELEAVE: if (capDown < 0) { capHover = -1; capInvalidate(); } return 0;
    case WM_LBUTTONDOWN: capDown = capAt(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); SetCapture(h); capInvalidate(); return 0;
    case WM_LBUTTONUP: {
        int i = capAt(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)), was = capDown;
        capDown = -1; ReleaseCapture();
        capHover = i; capInvalidate();
        if (i >= 0 && i == was) {
            if (i == 1) PostMessageW(h, WM_CLOSE, 0, 0);
            else { capHover = -1; ShowWindow(h, SW_MINIMIZE); }
        }
    } return 0;
    case WM_SETFOCUS: SetFocus(GetDlgItem(hMain, curPage == PG_TEST ? ID_TEDIT : (curPage == PG_INSTR || curPage == PG_WINLAN) ? ID_TEXT : ID_REC)); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        paintFrame(dc);
        EndPaint(h, &ps);
    } return 0;
    case WM_TRAY:
        if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) trayRestore();
        else if (lp == WM_RBUTTONUP) {
            HMENU mn = CreatePopupMenu();
            AppendMenuW(mn, MF_STRING, 1, L"Open " APP_NAME_W);
            AppendMenuW(mn, MF_STRING, 2, L"Exit");
            POINT pt; GetCursorPos(&pt); SetForegroundWindow(h);
            int cmd = TrackPopupMenu(mn, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, h, NULL);
            DestroyMenu(mn);
            if (cmd == 1) trayRestore();
            else if (cmd == 2) { trayRemove(); DestroyWindow(h); }
        }
        return 0;
    case WM_CLOSE:
        if (brk[BRK_CONFIRM] &&
            MessageBoxW(h, L"Close Frutiger Astro?", L"Frutiger Astro", MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
            return 0;
        DestroyWindow(h); return 0;
    case WM_DESTROY:
        trayRemove();
#ifndef ASTRO_BETA
        beatClose();
#endif
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}


/* ---------- typing test ---------- */

typedef struct { double t; wchar_t c; } KeyRec;
static KeyRec *kr; static int nkr, kcap;
static double resWpm, resTypo, resBurst, resPause;

static int cmpd(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static int isBreak(wchar_t c) { return c == L' ' || c == L'\n' || (c && wcschr(L".,!?;:", c)); }

static void analyzeTest(void) {
    HWND ed = GetDlgItem(hMain, ID_TEDIT);
    int n = GetWindowTextLengthW(ed);
    wchar_t *fin = calloc(n + 1, sizeof(wchar_t));
    GetWindowTextW(ed, fin, n + 1);
    haveRes = 0;
    if (nkr < 30) {
        swprintf(testResult, 1024, L"Not enough typing to analyze yet — type more of the prompt, then hit Finish.");
        free(fin); return;
    }
    double T = kr[nkr - 1].t - kr[0].t;
    int net = 0; for (wchar_t *q = fin; *q; q++) if (*q != L'\r') net++;
    double wpm = T > 0 ? net / 5.0 / (T / 60000.0) : 0;

    const wchar_t *pr = PROMPTS[promptIdx];
    int pl = (int)wcslen(pr), errs = 0, k = 0;
    for (wchar_t *q = fin; *q; q++) { if (*q == L'\r') continue; if (k >= pl || *q != pr[k]) errs++; k++; }
    if (k < pl) errs += pl - k;
    double acc = 100.0 * (1 - (double)errs / (pl > 0 ? pl : 1)); if (acc < 0) acc = 0;

    int episodes = 0, letters = 0, spaces = 0, pauses = 0, nf = 0;
    double *flow = malloc(nkr * sizeof(double)), *sorted = malloc(nkr * sizeof(double));
    for (int i = 0; i < nkr; i++) {
        wchar_t c = kr[i].c, pc = i ? kr[i - 1].c : 0;
        if (c == 8) { if (pc != 8) episodes++; continue; }
        if (iswalpha(c)) letters++;
        if (i == 0) continue;
        double d = kr[i].t - kr[i - 1].t;
        if (pc != 8 && !isBreak(pc) && d < 1500) flow[nf++] = d;
    }
    memcpy(sorted, flow, nf * sizeof(double));
    qsort(sorted, nf, sizeof(double), cmpd);
    double med = nf ? sorted[nf / 2] : 150;

    double sum = 0; int cnt = 0;
    for (int i = 0; i < nf; i++) if (flow[i] < med * 2.5) { sum += flow[i]; cnt++; }
    double I = cnt ? sum / cnt : med;

    for (int i = 1; i < nkr; i++) {
        if (kr[i - 1].c != L' ' || kr[i].c == 8) continue;
        spaces++;
        if (kr[i].t - kr[i - 1].t > fmax(250, med * 2.5)) pauses++;
    }

    int nch = 0; double chunks[512];
    for (int i = 0; i + 6 <= nf && nch < 512; i += 6) {
        double s = 0; int c2 = 0;
        for (int j = i; j < i + 6; j++) if (flow[j] < med * 2.5) { s += flow[j]; c2++; }
        if (c2 >= 4) chunks[nch++] = s / c2;
    }
    double G = 0; for (int i = 0; i < nch; i++) G += chunks[i];
    G = nch ? G / nch : I;
    double p = 0.5;
    for (int it = 0; it < 8 && nch; it++) {
        double b = G / (0.6 * p + 1.0 * (1 - p)), fast = 0;
        for (int i = 0; i < nch; i++) if (chunks[i] < 0.8 * b) fast++;
        p = fast / nch;
    }

    resTypo = letters ? fmin(30, 100.0 * episodes / letters * 0.5) : 0;
    resBurst = 100 * p;
    resPause = spaces ? 100.0 * pauses / spaces : 0;
    double base = I / (0.6 * p + 1.0 * (1 - p));
    resWpm = base > 0 ? 60000.0 / (base * 5) : wpm;
    if (resWpm > 250) resWpm = 250;
    haveRes = 1;

    swprintf(testResult, 1024,
        L"Measured speed:  %.0f WPM   ·   Accuracy %.0f%%\n"
        L"Typo rate:  %.1f%% of letters  (%d fixes)\n"
        L"Burst rate:  %.0f%% of key chunks are fast spurts\n"
        L"Pause rate:  %.0f%% of words followed by a hesitation\n\n"
        L"Humanizer settings to match you:\n"
        L"WPM %.0f   ·   Typo %.1f%%   ·   Burst %.0f%%   ·   Pause %.0f%%",
        wpm, acc, resTypo, episodes, resBurst, resPause, resWpm, resTypo, resBurst, resPause);
    free(flow); free(sorted); free(fin);
}

static void finishTest(void) {
    if (testDone) return;
    analyzeTest();
    if (haveRes) { testDone = 1; SendDlgItemMessageW(hMain, ID_TEDIT, EM_SETREADONLY, TRUE, 0); }
    InvalidateRect(hMain, NULL, FALSE);
}

static void newPrompt(int advance) {
    if (advance) promptIdx = (promptIdx + 1) % NPROMPTS;
    nkr = 0; testDone = 0; haveRes = 0;
    HWND ed = GetDlgItem(hMain, ID_TEDIT);
    SendMessageW(ed, EM_SETREADONLY, FALSE, 0);
    SetWindowTextW(ed, L"");
    wcscpy(testResult, L"Start typing in the box above whenever you're ready — the clock starts on your first key. "
                       L"It finishes automatically when you reach the end of the prompt.");
    InvalidateRect(hMain, NULL, FALSE);
    if (curPage == PG_TEST) SetFocus(ed);
}

static LRESULT CALLBACK TestEditSub(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR rd) {
    (void)id; (void)rd;
    if (m == WM_PASTE) return 0;
    if (m == WM_KEYDOWN && ((wp == 'V' && GetKeyState(VK_CONTROL) < 0) || (wp == VK_INSERT && GetKeyState(VK_SHIFT) < 0))) return 0;
    if (m == WM_CHAR) {
        if (wp == 0x16 || wp == 0x7F) return 0;
        if (!testDone && (wp == 8 || wp >= 32)) {
            if (nkr == kcap) { kcap = kcap ? kcap * 2 : 1024; kr = realloc(kr, kcap * sizeof(KeyRec)); }
            kr[nkr].t = nowMs(); kr[nkr].c = (wchar_t)wp; nkr++;
        }
        LRESULT r = DefSubclassProc(h, m, wp, lp);
        if (!testDone && wp != 8 && GetWindowTextLengthW(h) >= (int)wcslen(PROMPTS[promptIdx])) finishTest();
        return r;
    }
    return DefSubclassProc(h, m, wp, lp);
}

/* ---------- macro editor ---------- */

static const wchar_t *EVDESC[EV_COUNT] = {
    L"KD – key down", L"KU – key up", L"MV – mouse move", L"LD – left down", L"LU – left up",
    L"RD – right down", L"RU – right up", L"MD – middle down", L"MU – middle up",
    L"X1D – side 1 down", L"X1U – side 1 up", L"X2D – side 2 down", L"X2U – side 2 up",
    L"WH – wheel", L"HW – h-wheel", L"TYPE – type text",
};

static int isKeyEv(int t) { return t == EV_KD || t == EV_KU; }
static int isWheelEv(int t) { return t == EV_WH || t == EV_HW; }

static int isExtVk(int vk) {
    return (vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE || vk == VK_RCONTROL ||
           vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS || vk == VK_NUMLOCK || vk == VK_DIVIDE;
}

static void keyLabel(int vk, int scan, int ext, wchar_t *out, int n) {
    out[0] = 0;
    if (vk >= VK_F1 && vk <= VK_F24) { swprintf(out, n, L"F%d", vk - VK_F1 + 1); return; }
    if (!scan) scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if (!GetKeyNameTextW((scan << 16) | (ext << 24), out, n) || !out[0]) swprintf(out, n, L"vk %d", vk);
}

static const struct { const wchar_t *n; int vk; } KEYNAMES[] = {
    { L"enter", VK_RETURN }, { L"return", VK_RETURN }, { L"space", VK_SPACE }, { L"tab", VK_TAB },
    { L"esc", VK_ESCAPE }, { L"escape", VK_ESCAPE }, { L"backspace", VK_BACK }, { L"bksp", VK_BACK },
    { L"delete", VK_DELETE }, { L"del", VK_DELETE }, { L"insert", VK_INSERT }, { L"ins", VK_INSERT },
    { L"home", VK_HOME }, { L"end", VK_END }, { L"pageup", VK_PRIOR }, { L"pgup", VK_PRIOR },
    { L"pagedown", VK_NEXT }, { L"pgdn", VK_NEXT }, { L"up", VK_UP }, { L"down", VK_DOWN },
    { L"left", VK_LEFT }, { L"right", VK_RIGHT }, { L"shift", VK_LSHIFT }, { L"lshift", VK_LSHIFT },
    { L"rshift", VK_RSHIFT }, { L"ctrl", VK_LCONTROL }, { L"control", VK_LCONTROL }, { L"lctrl", VK_LCONTROL },
    { L"rctrl", VK_RCONTROL }, { L"alt", VK_LMENU }, { L"lalt", VK_LMENU }, { L"ralt", VK_RMENU },
    { L"win", VK_LWIN }, { L"capslock", VK_CAPITAL }, { L"caps", VK_CAPITAL }, { L"menu", VK_APPS },
    { L"printscreen", VK_SNAPSHOT }, { L"prtsc", VK_SNAPSHOT }, { L"pause", VK_PAUSE },
};

static int nameToVk(const wchar_t *s) {
    for (unsigned i = 0; i < sizeof KEYNAMES / sizeof KEYNAMES[0]; i++) if (!_wcsicmp(s, KEYNAMES[i].n)) return KEYNAMES[i].vk;
    if ((s[0] == L'f' || s[0] == L'F') && iswdigit(s[1])) { int f = _wtoi(s + 1); if (f >= 1 && f <= 24) return VK_F1 + f - 1; }
    if (s[0] && !s[1]) { SHORT v = VkKeyScanW(s[0]); if (v != -1) return LOBYTE(v); }
    return 0;
}

static void evDetails(Ev *e, wchar_t *out, int n) {
    if (isKeyEv(e->type)) {
        wchar_t k[64]; keyLabel(e->a, e->b, e->c, k, 64);
        swprintf(out, n, L"%s   (vk %d, scan %d%s)", k, e->a, e->b, e->c ? L", ext" : L"");
    } else if (isWheelEv(e->type)) swprintf(out, n, L"at %d, %d   Δ %d", e->a, e->b, e->c);
    else if (e->type == EV_TYPE) {
        int k = 0;
        for (const wchar_t *p = e->text ? e->text : L""; *p && k < n - 2; p++) out[k++] = *p == L'\n' ? L'⏎' : *p;
        out[k] = 0;
    } else swprintf(out, n, L"at %d, %d", e->a, e->b);
}

static void evArgs(Ev *e, wchar_t *out, int n) {
    if (isKeyEv(e->type)) swprintf(out, n, L"%d %d %d", e->a, e->b, e->c);
    else if (isWheelEv(e->type)) swprintf(out, n, L"%d %d %d", e->a, e->b, e->c);
    else if (e->type == EV_TYPE) {
        int k = 0;
        for (const wchar_t *p = e->text ? e->text : L""; *p && k < n - 3; p++) {
            if (*p == L'\n') { out[k++] = L'\\'; out[k++] = L'n'; }
            else out[k++] = *p;
        }
        out[k] = 0;
    } else swprintf(out, n, L"%d %d", e->a, e->b);
}

static HWND lv(void) { return GetDlgItem(hMain, ID_LIST); }
static int lvSel(void) { return (int)SendMessageW(lv(), LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED); }

static void lvSelect(int i) {
    LVITEMW it = {0};
    it.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW(lv(), LVM_SETITEMSTATE, (WPARAM)-1, (LPARAM)&it);
    if (i < 0 || i >= nev) return;
    it.state = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW(lv(), LVM_SETITEMSTATE, i, (LPARAM)&it);
    SendMessageW(lv(), LVM_ENSUREVISIBLE, i, FALSE);
}

static void refreshList(void) {
    HWND l = lv();
    if (!l) return;
    SendMessageW(l, LVM_SETITEMCOUNT, nev, LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    InvalidateRect(l, NULL, FALSE);
}

static void fillFields(int i) {
    if (i < 0 || i >= nev) return;
    wchar_t b[1024];
    swprintf(b, 32, L"%lu", (unsigned long)ev[i].delay);
    SetDlgItemTextW(hMain, ID_EDELAY, b);
    SendDlgItemMessageW(hMain, ID_EEVENT, CB_SETCURSEL, ev[i].type, 0);
    evArgs(&ev[i], b, 1024);
    SetDlgItemTextW(hMain, ID_EARGS, b);
}

static int parseFields(Ev *e) {
    wchar_t b[1024];
    memset(e, 0, sizeof *e);
    GetDlgItemTextW(hMain, ID_EDELAY, b, 32);
    e->delay = (DWORD)wcstoul(b, NULL, 10);
    e->type = (int)SendDlgItemMessageW(hMain, ID_EEVENT, CB_GETCURSEL, 0, 0);
    if (e->type < 0) { status(L"Editor: pick an event type."); return 0; }
    GetDlgItemTextW(hMain, ID_EARGS, b, 1024);
    if (e->type == EV_TYPE) {
        wchar_t *o = b;
        for (wchar_t *q = b; *q; q++) {
            if (*q == L'\\' && q[1]) { q++; *o++ = *q == L'n' ? L'\n' : *q == L't' ? L'\t' : *q; }
            else *o++ = *q;
        }
        *o = 0;
        e->text = _wcsdup(b);
        return 1;
    }
    wchar_t *ctx = NULL, *t1 = wcstok(b, L" ,", &ctx), *t2 = wcstok(NULL, L" ,", &ctx), *t3 = wcstok(NULL, L" ,", &ctx);
    if (isKeyEv(e->type)) {
        if (!t1) { status(L"Editor: key events need a key — e.g. Enter, A, F5, or vk scan ext numbers."); return 0; }
        if (iswdigit(t1[0]) && t1[1]) {
            e->a = _wtoi(t1);
            e->b = t2 ? _wtoi(t2) : (int)MapVirtualKeyW(e->a, MAPVK_VK_TO_VSC);
            e->c = t3 ? _wtoi(t3) : isExtVk(e->a);
        } else {
            e->a = nameToVk(t1);
            if (!e->a) { status(L"Editor: don't know the key \"%s\". Try a single character, Enter, Space, F1-F24, Ctrl…", t1); return 0; }
            e->b = (int)MapVirtualKeyW(e->a, MAPVK_VK_TO_VSC);
            e->c = isExtVk(e->a);
        }
        return 1;
    }
    POINT cp; GetCursorPos(&cp);
    e->a = t1 ? _wtoi(t1) : cp.x;
    e->b = t2 ? _wtoi(t2) : cp.y;
    e->c = isWheelEv(e->type) ? (t3 ? _wtoi(t3) : 120) : 0;
    return 1;
}

static void evInsert(int at, Ev e) {
    push(e);
    memmove(ev + at + 1, ev + at, (nev - 1 - at) * sizeof(Ev));
    ev[at] = e;
}

static void evRemove(int i) {
    free(ev[i].text);
    memmove(ev + i, ev + i + 1, (nev - 1 - i) * sizeof(Ev));
    nev--;
}

static void editorCmd(int id) {
    if (busy()) { status(L"Editor: stop recording/playback first."); return; }
    int sel = lvSel();
    Ev e;
    switch (id) {
    case ID_EUPD:
        if (sel < 0) { status(L"Editor: select a row to update."); return; }
        if (!parseFields(&e)) return;
        free(ev[sel].text); ev[sel] = e;
        status(L"Updated event %d.", sel + 1);
        break;
    case ID_EINS: {
        if (!parseFields(&e)) return;
        int at = sel < 0 ? nev : sel + 1;
        evInsert(at, e); sel = at;
        status(L"Inserted event %d.", at + 1);
    } break;
    case ID_EDEL: {
        if (sel < 0) { status(L"Editor: select rows to delete."); return; }
        int cnt = 0;
        for (int i = nev - 1; i >= 0; i--)
            if (SendMessageW(lv(), LVM_GETITEMSTATE, i, LVIS_SELECTED) & LVIS_SELECTED) { evRemove(i); cnt++; }
        if (nev && sel >= nev) sel = nev - 1;
        status(L"Deleted %d event%s.", cnt, cnt == 1 ? L"" : L"s");
    } break;
    case ID_EUP: case ID_EDOWN: {
        int to = sel + (id == ID_EUP ? -1 : 1);
        if (sel < 0 || to < 0 || to >= nev) return;
        Ev t = ev[sel]; ev[sel] = ev[to]; ev[to] = t;
        sel = to;
    } break;
    case ID_ESCALEGO: {
        wchar_t b[32]; GetDlgItemTextW(hMain, ID_ESCALE, b, 32);
        double f = wcstod(b, NULL);
        if (f <= 0) { status(L"Editor: scale must be above 0 (0.5 = twice as fast, 2 = half speed)."); return; }
        for (int i = 0; i < nev; i++) ev[i].delay = (DWORD)(ev[i].delay * f + 0.5);
        status(L"Scaled every delay by ×%g.", f);
    } break;
    case ID_ESTRIP: {
        int k = 0, removed = 0; DWORD carry = 0;
        for (int i = 0; i < nev; i++) {
            if (ev[i].type == EV_MV) { carry += ev[i].delay; removed++; continue; }
            ev[i].delay += carry; carry = 0;
            ev[k++] = ev[i];
        }
        nev = k; sel = -1;
        status(L"Removed %d mouse moves (their timing was kept).", removed);
    } break;
    }
    refreshList();
    lvSelect(sel);
    if (sel >= 0) fillFields(sel);
    InvalidateRect(hMain, NULL, FALSE);
}

static LRESULT listNotify(NMHDR *nh) {
    if (nh->code == LVN_GETDISPINFOW) {
        NMLVDISPINFOW *di = (NMLVDISPINFOW *)nh;
        int i = di->item.iItem;
        if (!(di->item.mask & LVIF_TEXT) || i < 0 || i >= nev) return 0;
        wchar_t *o = di->item.pszText; int n = di->item.cchTextMax;
        switch (di->item.iSubItem) {
        case 0: swprintf(o, n, L"%d", i + 1); break;
        case 1: swprintf(o, n, L"%lu", (unsigned long)ev[i].delay); break;
        case 2: swprintf(o, n, L"%hs", EVN[ev[i].type]); break;
        default: evDetails(&ev[i], o, n);
        }
    } else if (nh->code == LVN_ITEMCHANGED) {
        NMLISTVIEW *nm = (NMLISTVIEW *)nh;
        if (nm->iItem >= 0 && (nm->uNewState & LVIS_SELECTED) && !(nm->uOldState & LVIS_SELECTED)) fillFields(nm->iItem);
    }
    return 0;
}

/* ---------- presets ---------- */

static void presetsReload(const wchar_t *select) {
    HWND cb = GetDlgItem(hMain, ID_PRESET);
    SendMessageW(cb, CB_RESETCONTENT, 0, 0);
    static wchar_t names[8192];
    DWORD n = GetPrivateProfileStringW(L"Presets", NULL, L"", names, 8192, iniPath);
    for (wchar_t *p = names; n && *p; p += wcslen(p) + 1) SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)p);
    if (select) {
        LRESULT i = SendMessageW(cb, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)select);
        if (i >= 0) SendMessageW(cb, CB_SETCURSEL, i, 0); else SetWindowTextW(cb, select);
    }
}

static void presetsSeed(void) {
    wchar_t names[64];
    if (GetPrivateProfileStringW(L"Presets", NULL, L"", names, 64, iniPath)) return;
    WritePrivateProfileStringW(L"Presets", L"Me", L"100,1.4,34,14,1,1", iniPath);
    WritePrivateProfileStringW(L"Presets", L"Tired me", L"55,3.5,15,30,1,1", iniPath);
    WritePrivateProfileStringW(L"Presets", L"Focused me", L"115,0.8,50,6,1,1", iniPath);
}

static void presetApply(const wchar_t *name) {
    wchar_t v[128];
    if (!GetPrivateProfileStringW(L"Presets", name, L"", v, 128, iniPath) || !v[0]) return;
    double w = 60, ty = DEF_TYPO, bu = DEF_BURST, pa = DEF_PAUSE; int typos = 1, docs = 1;
    swscanf(v, L"%lf,%lf,%lf,%lf,%d,%d", &w, &ty, &bu, &pa, &typos, &docs);
    wchar_t b[32];
    swprintf(b, 32, L"%g", w);  SetDlgItemTextW(hMain, ID_WPM, b);
    swprintf(b, 32, L"%g", ty); SetDlgItemTextW(hMain, ID_TYPOP, b);
    swprintf(b, 32, L"%g", bu); SetDlgItemTextW(hMain, ID_BURSTP, b);
    swprintf(b, 32, L"%g", pa); SetDlgItemTextW(hMain, ID_PAUSEP, b);
    tog[TG_FIXWPM].on = tog[TG_FIXMS].on = 0; tog[TG_HUMAN].on = 1;
    tog[TG_TYPOS].on = typos != 0; tog[TG_DOCS].on = docs != 0;
    InvalidateRect(hMain, NULL, FALSE);
    status(L"Loaded preset \"%s\": %g WPM · typo %g%% · burst %g%% · pause %g%%", name, w, ty, bu, pa);
}

static void presetCmd(int id) {
    wchar_t name[128];
    GetDlgItemTextW(hMain, ID_PRESET, name, 128);
    for (wchar_t *p = name; *p; p++) if (*p == L'=' || *p == L'[' || *p == L']') *p = L'-';
    if (!name[0]) { status(L"Presets: type a name in the preset box first."); return; }
    if (id == ID_PSAVE) {
        wchar_t v[128];
        swprintf(v, 128, L"%g,%g,%g,%g,%d,%d", getDbl(ID_WPM, 60), getPct(ID_TYPOP, DEF_TYPO), getPct(ID_BURSTP, DEF_BURST),
                 getPct(ID_PAUSEP, DEF_PAUSE), tog[TG_TYPOS].on, tog[TG_DOCS].on);
        WritePrivateProfileStringW(L"Presets", name, v, iniPath);
        presetsReload(name);
        status(L"Saved preset \"%s\".", name);
    } else {
        WritePrivateProfileStringW(L"Presets", name, NULL, iniPath);
        presetsReload(NULL);
        SetDlgItemTextW(hMain, ID_PRESET, L"");
        status(L"Deleted preset \"%s\".", name);
    }
}

/* ---------- clipboard typing ---------- */

static void startClipType(void) {
    if (busy()) return;
    wchar_t *text = NULL;
    if (OpenClipboard(hMain)) {
        HANDLE d = GetClipboardData(CF_UNICODETEXT);
        wchar_t *t = d ? GlobalLock(d) : NULL;
        if (t) {
            text = calloc(wcslen(t) + 1, sizeof(wchar_t));
            wchar_t *o = text;
            for (wchar_t *q = t; *q; q++) if (*q != L'\r') *o++ = *q;
            GlobalUnlock(d);
        }
        CloseClipboard();
    }
    if (!text || !text[0]) { free(text); status(L"Clipboard has no text to type."); return; }
    TypeJob *j = calloc(1, sizeof *j);
    j->text = text; j->clip = 1;
    j->mode = tog[TG_HUMAN].on ? ID_HUMAN : tog[TG_FIXMS].on ? ID_FIXMS : ID_FIXWPM;
    j->wpm = (int)getDbl(ID_WPM, 60); if (j->wpm < 1) j->wpm = 1;
    j->ms = (int)getDbl(ID_MS, 50); if (j->ms < 0) j->ms = 0;
    j->typos = tog[TG_TYPOS].on;
    j->docsSafe = tog[TG_DOCS].on;
    j->typoP = getPct(ID_TYPOP, DEF_TYPO);
    j->missRate = getPct(ID_MISSP, DEF_MISS) / 100.0;
    j->typoSev = (int)getDbl(ID_TYPOSEV, DEF_SEV);
    j->burstP = getPct(ID_BURSTP, DEF_BURST);
    j->pauseP = getPct(ID_PAUSEP, DEF_PAUSE);
    pausedTotal = 0; pauseT0 = 0; InterlockedExchange(&paused, 0);
    stopFlag = 0; typing = 1;
    CloseHandle(CreateThread(NULL, 0, TypeThread, j, 0, NULL));
}


/* ---------- disable keyboard ---------- */

#define WM_KBTOGGLE (WM_APP + 8)
#define WM_MAGIC (WM_APP + 9)
static HHOOK hkGuard;

static int blockableVk(DWORD vk) {
    return (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) ||
           vk == VK_SPACE || (vk >= VK_OEM_1 && vk <= VK_OEM_3) || (vk >= VK_OEM_4 && vk <= VK_OEM_8) || vk == VK_OEM_102;
}

static LRESULT CALLBACK GuardProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        KBDLLHOOKSTRUCT *k = (KBDLLHOOKSTRUCT *)lp;
        if (!(k->flags & LLKHF_INJECTED)) {
            int down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
            if (k->vkCode == VK_OEM_3 && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000)) {
                if (down) PostMessageW(hMain, WM_KBTOGGLE, 0, 0);
                return 1;
            }
            if (magicOn) {
                DWORD vk = k->vkCode;
                int mod = (GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000;
                if (!mod && (blockableVk(vk) || vk == VK_RETURN || vk == VK_BACK || vk == VK_TAB)) {
                    if (down) PostMessageW(hMain, WM_MAGIC, vk == VK_BACK, 0);
                    return 1;
                }
            }
            if (kbBlocked && blockableVk(k->vkCode)) return 1;
        }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

static wchar_t *magicText; static int magicIdx, magicLen;
static int magicHuman, magicFixLeft; static double magicMiss, magicTypoP;

static void setMagicLabel(void) {
    HWND b = GetDlgItem(hMain, ID_MAGIC);
    SetWindowTextW(b, magicOn ? L"Magic ON" : L"Magic (F12)");
    InvalidateRect(b, NULL, FALSE);
}

static void magicStop(int finished) {
    if (!magicOn) return;
    magicOn = 0;
    HWND te = GetDlgItem(hMain, ID_TEXT);
    if (finished || magicIdx >= magicLen) { resumeIdx = 0; resumePending = 0; highlight(-1); }
    else {
        resumeIdx = magicIdx; resumePending = 0;
        free(resumeText); resumeText = _wcsdup(magicText);
        highlight(magicIdx);
    }
    free(magicText); magicText = NULL;
    SendMessageW(te, EM_SETREADONLY, FALSE, 0);
    setMagicLabel(); setTypeLabel();
    if (finished) status(L"Magic Type finished the whole text ✨");
    else status(L"Magic Type off — stopped at character %d of %d (Type/Resume or Magic picks up there).", resumeIdx, magicLen);
}

static void magicStart(void) {
    if (busy()) return;
    HWND te = GetDlgItem(hMain, ID_TEXT);
    wchar_t *text = getRichText(te);
    int n = (int)wcslen(text);
    if (!n) { free(text); status(L"Magic Type: the Instruct text box is empty."); return; }
    magicIdx = (resumeValid(text) && resumeIdx < n) ? resumeIdx : 0;
    magicText = text; magicLen = n;
    magicHuman = tog[TG_MAGHUMAN].on;
    magicTypoP = magicHuman ? getPct(ID_TYPOP, DEF_TYPO) / 100.0 : 0;
    magicMiss = magicHuman ? getPct(ID_MMISS, DEF_MISS) / 100.0 : 0;
    magicFixLeft = 0;
    resetTextFormat(te);
    hlPrev = -1;
    highlight(magicIdx);
    SendMessageW(te, EM_SETREADONLY, TRUE, 0);
    magicOn = 1;
    setMagicLabel();
    status(magicHuman
        ? L"Magic Type on (humanized) — mash keys to type. It'll slip in typos you must backspace out before it types on."
        : L"Magic Type on — click into your doc and mash any keys. Each one types the next character. Click Magic again to stop.");
}

static void magicKey(int back) {
    if (!magicOn) return;
    if (back) {
        if (magicFixLeft > 0) {                 /* clearing a slip we locked on */
            sendChar(8); magicFixLeft--;
            if (magicFixLeft > 0) status(L"✶ Keep backspacing — %d to clear", magicFixLeft);
            else status(L"✶ Cleared — keep typing");
            return;
        }
        if (magicIdx > 0) { sendChar(8); magicIdx--; highlight(magicIdx); }
        return;
    }
    if (magicFixLeft > 0) return;               /* locked: only backspace does anything */
    if (magicIdx >= magicLen) { magicStop(1); return; }
    wchar_t c = magicText[magicIdx];
    if (magicTypoP > 0 && iswalpha(c) && rnd() < magicTypoP) {
        sendChar(neighbor(c));
        if (rnd() < magicMiss) {                /* missed slip: wrong letter stands in for the char */
            magicIdx++;
            if (magicIdx >= magicLen) { magicStop(1); return; }
            highlight(magicIdx);
            status(L"✨ Magic Type — %d of %d (missed a typo)", magicIdx, magicLen);
        } else {
            magicFixLeft = 1;                   /* lock forward typing until it's backspaced out */
            status(L"✶ Typo — backspace to clear it, then keep going");
        }
        return;
    }
    sendChar(c); magicIdx++;
    if (magicIdx >= magicLen) magicStop(1);
    else {
        highlight(magicIdx);
        status(L"✨ Magic Type — %d of %d characters", magicIdx, magicLen);
    }
}

static void setKbLabel(void) {
    HWND b = GetDlgItem(hMain, ID_KBLOCK);
    SetWindowTextW(b, kbBlocked ? L"Keys OFF" : L"Disable keys");
    InvalidateRect(b, NULL, FALSE);
}

static void toggleKb(void) {
    kbBlocked = !kbBlocked;
    setKbLabel();
    status(kbBlocked ? L"Keyboard disabled — letters, numbers & symbols are blocked (FrutigerMacro can still type). Ctrl+Shift+~ turns it back on."
                     : L"Keyboard enabled again.");
}

/* ---------- controls & pages ---------- */

typedef struct { HWND h; int page, x, y, w, hh; } Ctl;
static Ctl ctls[96]; static int nctl;
static int buildPage = PG_GLOBAL;

static HWND mk(DWORD ex, const wchar_t *cls, const wchar_t *txt, DWORD st, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(ex, cls, txt, WS_CHILD | st, S(x), S(y), S(w), S(h),
                             hMain, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)hFont, TRUE);
    if (nctl < 96) { Ctl k = { c, buildPage, x, y, w, h }; ctls[nctl++] = k; }
    return c;
}
static HWND BTN(const wchar_t *t, int x, int y, int w, int h, int id) {
    HWND b = mk(0, L"BUTTON", t, WS_TABSTOP | BS_OWNERDRAW, x, y, w, h, id);
    SetWindowSubclass(b, BtnSub, 1, 0);
    return b;
}
#define NUM(t, x, y, w, id) mk(WS_EX_CLIENTEDGE, L"EDIT", t, WS_TABSTOP | ES_AUTOHSCROLL, x, y, w, 22, id)

static LRESULT CALLBACK HkSub(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR rd) {
    (void)id; (void)rd;
    if (m == WM_SETFOCUS) unregisterAll();
    else if (m == WM_KILLFOCUS) {
        int other = 0;
        for (int i = 0; i < HK_N; i++) if ((HWND)wp == hHk[i]) other = 1;
        if (!other) registerAll();
    }
    return DefSubclassProc(h, m, wp, lp);
}

static void showPage(int p) {
    curPage = p;
    hoverBtn = NULL;
    for (int i = 0; i < nctl; i++) ShowWindow(ctls[i].h, onPage(ctls[i].page, p) ? SW_SHOWNA : SW_HIDE);
    ShowWindow(GetDlgItem(hMain, ID_GO), (inBreak && (p == PG_WINLAN || p == PG_INSTR)) ? SW_SHOW : SW_HIDE);
    if (p == PG_INSTR && inBreak) ShowWindow(GetDlgItem(hMain, ID_MAGIC), SW_HIDE);   /* GO takes the Magic slot during a review break */
    InvalidateRect(hMain, NULL, FALSE);
    if (p == PG_TEST) SetFocus(GetDlgItem(hMain, ID_TEDIT));
    else if (p == PG_INSTR || p == PG_WINLAN) SetFocus(GetDlgItem(hMain, ID_TEXT));
    else if (p == PG_EDIT) { refreshList(); SetFocus(lv()); }
    else SetFocus(GetDlgItem(hMain, ID_REC));
}

static const struct { const wchar_t *t; int w; } COLS[] = { { L"#", 46 }, { L"Delay ms", 64 }, { L"Event", 52 }, { L"Details", 214 } };

static void buildUI(void) {
    buildPage = PG_MACRO;
    hBtn[HK_REC] = BTN(L"Record", 20, 72, 92, 28, ID_REC);
    BTN(L"Stop rec", 116, 72, 62, 28, ID_STOP);
    hBtn[HK_PLAY] = BTN(L"Play", 182, 72, 92, 28, ID_PLAY);
    BTN(L"Save", 278, 72, 46, 28, ID_SAVE);
    BTN(L"Load", 328, 72, 46, 28, ID_LOAD);
    BTN(L"Clear", 378, 72, 44, 28, ID_CLEAR);
    NUM(L"1", 112, 112, 42, ID_REPEAT);
    NUM(L"1.0", 212, 112, 42, ID_SPEED);

    /* shared by Instruct + Winlan: the text box and the Type/Stop/Restart/Clear row */
    buildPage = PG_TYPING;
    HWND te = mk(WS_EX_CLIENTEDGE, MSFTEDIT_CLASS, L"", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                 20, 70, 460, 110, ID_TEXT);
    SendMessageW(te, EM_EXLIMITTEXT, 0, 0x7FFFFFFF);
    SendMessageW(te, EM_SETBKGNDCOLOR, 0, night ? RGB(26, 40, 60) : RGB(255, 255, 255));
    SendMessageW(te, EM_SETTARGETDEVICE, 0, 0);
    resetTextFormat(te);
    SetWindowSubclass(te, RichSub, 2, 0);

    /* Instruct: fixed-rate typing + Magic */
    buildPage = PG_INSTR;
    NUM(L"100", 62, 248, 44, ID_WPM);
    NUM(L"50", 174, 248, 44, ID_MS);
    NUM(L"3", 330, 248, 40, ID_DELAY);
    NUM(L"8", 430, 218, 34, ID_MMISS);
    NUM(L"12", 142, 283, 28, ID_NAVMS);
    NUM(L"40", 232, 283, 28, ID_DEDITS);
    BTN(L"Fix target", 266, 282, 152, 28, ID_DIFFFIX);

    /* Winlan: the humanizer — presets + typo/burst/pause */
    buildPage = PG_WINLAN;
    mk(0, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWN | CBS_AUTOHSCROLL | CBS_SORT, 66, 188, 170, 200, ID_PRESET);
    BTN(L"Save preset", 240, 186, 88, 26, ID_PSAVE);
    BTN(L"Delete", 332, 186, 88, 26, ID_PDEL);
    NUM(L"1.4", 74, 250, 38, ID_TYPOP);
    NUM(L"34", 176, 250, 38, ID_BURSTP);
    NUM(L"14", 282, 250, 38, ID_PAUSEP);
    NUM(L"8", 294, 219, 40, ID_MISSP);
    NUM(L"40", 400, 219, 44, ID_TYPOSEV);
    NUM(L"1000", 150, 283, 40, ID_CHUNK);
    NUM(L"2000", 208, 283, 40, ID_CHUNKMAX);
    NUM(L"5", 298, 283, 28, ID_BRKMIN);
    NUM(L"35", 348, 283, 28, ID_BRKMAX);
    BTN(L"GO", 342, 314, 78, 30, ID_GO);

    buildPage = PG_TYPING;
    hBtn[HK_TYPE] = BTN(L"Type", 20, 314, 88, 30, ID_TYPE);
    hBtn[HK_STOP] = BTN(L"Stop", 112, 314, 62, 30, ID_TSTOP);
    BTN(L"Restart", 178, 314, 58, 30, ID_TRESTART);
    BTN(L"Clear", 240, 314, 46, 30, ID_TCLEAR);
    BTN(L"File", 290, 314, 48, 30, ID_LOADTXT);

    buildPage = PG_INSTR;
    BTN(L"Magic (F12)", 342, 314, 78, 30, ID_MAGIC);
    SendMessageW(te, EM_SETEVENTMASK, 0, ENM_CHANGE);

    /* Clicker: the auto-clicker */
    buildPage = PG_CLICK;
    NUM(L"10", 98, 90, 48, ID_CPS);
    HWND cb = mk(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, 214, 90, 96, 220, ID_CBTN);
    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"Left");
    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"Right");
    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"Middle");
    SendMessageW(cb, CB_SETCURSEL, 0, 0);
    NUM(L"", 64, 122, 54, ID_CX);
    NUM(L"", 122, 122, 54, ID_CY);
    BTN(L"Pick", 182, 121, 62, 24, ID_CPICK);
    NUM(L"0", 360, 122, 46, ID_CCOUNT);
    BTN(L"Start (F10)", 20, 314, 120, 30, ID_CSTART);
    BTN(L"Stop", 146, 314, 90, 30, ID_CSTOP);

    buildPage = PG_EDIT;
    HWND l = mk(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS, 20, 70, 460, 170, ID_LIST);
    SendMessageW(l, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SetWindowTheme(l, L"Explorer", NULL);
    SendMessageW(l, LVM_SETTEXTCOLOR, 0, NAVY);
    for (int i = 0; i < 4; i++) {
        LVCOLUMNW col = {0};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.cx = S(COLS[i].w); col.pszText = (wchar_t *)COLS[i].t; col.iSubItem = i;
        SendMessageW(l, LVM_INSERTCOLUMNW, i, (LPARAM)&col);
    }
    NUM(L"", 60, 248, 58, ID_EDELAY);
    HWND evc = mk(0, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 164, 248, 96, 300, ID_EEVENT);
    SendMessageW(evc, CB_SETDROPPEDWIDTH, S(150), 0);
    for (int i = 0; i < EV_COUNT; i++) SendMessageW(evc, CB_ADDSTRING, 0, (LPARAM)EVDESC[i]);
    SendMessageW(evc, CB_SETCURSEL, EV_TYPE, 0);
    NUM(L"", 300, 248, 120, ID_EARGS);
    BTN(L"Update", 20, 280, 74, 28, ID_EUPD);
    BTN(L"Insert", 98, 280, 74, 28, ID_EINS);
    BTN(L"Delete", 176, 280, 74, 28, ID_EDEL);
    BTN(L"Move up", 254, 280, 80, 28, ID_EUP);
    BTN(L"Move down", 338, 280, 82, 28, ID_EDOWN);
    NUM(L"1.0", 110, 316, 46, ID_ESCALE);
    BTN(L"Apply", 160, 314, 64, 28, ID_ESCALEGO);
    BTN(L"Strip mouse moves", 228, 314, 132, 28, ID_ESTRIP);
    BTN(L"Save…", 364, 314, 56, 28, ID_ESAVE);

    buildPage = PG_UPDATE;
    mk(0, L"EDIT", L"", WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 26, 199, 448, 70, ID_UNOTES);
    BTN(L"Check for updates", 160, 316, 180, 30, ID_UACTION);

    buildPage = PG_TEST;
    HWND ed = mk(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL, 20, 202, 460, 110, ID_TEDIT);
    SendMessageW(ed, WM_SETFONT, (WPARAM)hPrompt, TRUE);
    SetWindowSubclass(ed, TestEditSub, 3, 0);
    BTN(L"New prompt", 20, 488, 110, 30, ID_TNEW);
    BTN(L"Finish", 136, 488, 90, 30, ID_TFIN);
    BTN(L"Apply to Humanizer", 232, 488, 188, 30, ID_TAPPLY);

    buildPage = PG_GLOBAL;
    for (int i = 0; i < HK_N; i++) {
        int x = (i & 1) ? 222 : 20, y = 400 + (i / 2) * 28;
        hHk[i] = mk(0, HOTKEY_CLASSW, L"", WS_TABSTOP | WS_BORDER, x + 64, y, (i & 1) ? 190 : 128, 22, ID_HK0 + i);
        SetWindowSubclass(hHk[i], HkSub, 4, 0);
    }
    BTN(L"Apply hotkeys", 282, 455, 198, 26, ID_HKAPPLY);
    BTN(L"Disable keys", 376, 504, 104, 28, ID_KBLOCK);
}

static void makeFonts(void) {
    HFONT old[7] = { hFont, hBold, hTitle, hSmall, hPrompt, hBtnSmall, hHead };
    hFont   = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL,   0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    hBold   = CreateFontW(-S(13), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    hTitle  = CreateFontW(-S(14), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    hSmall  = CreateFontW(-S(11), 0, 0, 0, FW_NORMAL,   1, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    hPrompt = CreateFontW(-S(15), 0, 0, 0, FW_NORMAL,   0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    hBtnSmall = CreateFontW(-S(11), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    hHead   = CreateFontW(-S(20), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    for (int i = 0; i < 7; i++) if (old[i]) DeleteObject(old[i]);
}

static void makeCanvases(void) {
    int cw = S(500), ch = S(546), fw = cw + 2 * S(FR), fh = ch + S(TT) + S(FR);
    for (int p = 0; p < PG_N; p++) { if (pageC[p].dc) freeCanvas(&pageC[p]); pageC[p] = mkCanvas(cw, ch); }
    if (backC.dc) freeCanvas(&backC);
    if (frameC.dc) freeCanvas(&frameC);
    if (frameBack.dc) freeCanvas(&frameBack);
    backC = mkCanvas(cw, ch);
    frameC = mkCanvas(fw, fh);
    frameBack = mkCanvas(fw, fh);
    renderPages();
    renderFrame();
}

static void rescaleAll(void) {
    makeFonts();
    makeCanvases();
    rescaling = 1;
    RECT wr; GetWindowRect(hFrame, &wr);
    SetWindowPos(hFrame, NULL, wr.left, wr.top, frameC.w, frameC.h, SWP_NOZORDER | SWP_NOACTIVATE);
    rescaling = 0;
    SetWindowPos(hMain, NULL, S(FR), S(TT), backC.w, backC.h, SWP_NOZORDER | SWP_NOACTIVATE);
    for (int i = 0; i < nctl; i++) {
        SetWindowPos(ctls[i].h, NULL, S(ctls[i].x), S(ctls[i].y), S(ctls[i].w), S(ctls[i].hh), SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(ctls[i].h, WM_SETFONT, (WPARAM)(GetDlgCtrlID(ctls[i].h) == ID_TEDIT ? hPrompt : hFont), TRUE);
    }
    for (int i = 0; i < 4; i++) SendMessageW(lv(), LVM_SETCOLUMNWIDTH, i, S(COLS[i].w));
    resetTextFormat(GetDlgItem(hMain, ID_TEXT));
    ShowWindow(hMain, SW_SHOW);
    showPage(curPage);
    RedrawWindow(hFrame, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    wchar_t b[32]; swprintf(b, 32, L"%.3f", uiScale);
    WritePrivateProfileStringW(L"Settings", L"Scale", b, iniPath);
}

static const struct { int id; const wchar_t *key; } SAVED[] = {
    { ID_REPEAT, L"Repeat" }, { ID_SPEED, L"Speed" }, { ID_WPM, L"WPM" }, { ID_MS, L"MsPerChar" },
    { ID_DELAY, L"StartDelay" }, { ID_TYPOP, L"TypoPct" }, { ID_BURSTP, L"BurstPct" }, { ID_PAUSEP, L"PausePct" },
    { ID_MISSP, L"MissPct" }, { ID_TYPOSEV, L"TypoSeverity" }, { ID_MMISS, L"MagicMissPct" },
    { ID_CHUNK, L"ChunkChars" }, { ID_CHUNKMAX, L"ChunkCharsMax" }, { ID_BRKMIN, L"BreakMin" }, { ID_BRKMAX, L"BreakMax" }, { ID_NAVMS, L"FixNavMs" }, { ID_DEDITS, L"FixEdits" },
    { ID_CPS, L"ClickCps" }, { ID_CX, L"ClickX" }, { ID_CY, L"ClickY" }, { ID_CCOUNT, L"ClickCount" },
};
static const wchar_t *TOGKEY[TG_N] = { L"RecordMoves", L"ModeFixedWPM", L"ModeFixedMs", L"ModeHumanizer", L"Typos", L"DocsSafe", L"AutoCheck", L"AutoInstall", L"AutoGo", L"HumanPlay", L"ClickAtCursor", L"ClickHumanize", L"MagicHumanize" };

static void loadSettings(void) {
    wchar_t b[64];
    for (unsigned i = 0; i < sizeof SAVED / sizeof SAVED[0]; i++)
        if (GetPrivateProfileStringW(L"Settings", SAVED[i].key, L"\x01", b, 64, iniPath) && b[0] != 1)
            SetDlgItemTextW(hMain, SAVED[i].id, b);
    for (int i = 0; i < TG_N; i++) tog[i].on = GetPrivateProfileIntW(L"Settings", TOGKEY[i], tog[i].on, iniPath) != 0;
}

static void saveSettings(void) {
    wchar_t b[64];
    for (unsigned i = 0; i < sizeof SAVED / sizeof SAVED[0]; i++) {
        GetDlgItemTextW(hMain, SAVED[i].id, b, 64);
        WritePrivateProfileStringW(L"Settings", SAVED[i].key, b, iniPath);
    }
    for (int i = 0; i < TG_N; i++) WritePrivateProfileStringW(L"Settings", TOGKEY[i], tog[i].on ? L"1" : L"0", iniPath);
}

static void applyTest(void) {
    if (!haveRes) { finishTest(); if (!haveRes) return; }
    wchar_t b[32];
    swprintf(b, 32, L"%.0f", resWpm);   SetDlgItemTextW(hMain, ID_WPM, b);
    swprintf(b, 32, L"%.1f", resTypo);  SetDlgItemTextW(hMain, ID_TYPOP, b);
    swprintf(b, 32, L"%.0f", resBurst); SetDlgItemTextW(hMain, ID_BURSTP, b);
    swprintf(b, 32, L"%.0f", resPause); SetDlgItemTextW(hMain, ID_PAUSEP, b);
    tog[TG_FIXWPM].on = tog[TG_FIXMS].on = 0; tog[TG_HUMAN].on = 1; tog[TG_TYPOS].on = 1;
    showPage(PG_WINLAN);
    status(L"Applied your typing profile to the Humanizer: %.0f WPM · typo %.1f%% · burst %.0f%% · pause %.0f%%",
           resWpm, resTypo, resBurst, resPause);
}

static int tabAt(int mx, int my) {
    POINT p = { mx, my };
    for (int i = 0; i < PG_N; i++) { RECT r = tabRect(i); if (PtInRect(&r, p)) return i; }
    return -1;
}

static void clickToggle(int mx, int my) {
    for (int i = 0; i < TG_N; i++) {
        if (tog[i].page != curPage) continue;
        RECT r = RS(tog[i].x, tog[i].y, tog[i].w, 22);
        if (mx < r.left || mx >= r.right || my < r.top || my >= r.bottom) continue;
        if (tog[i].radio) { for (int k = 0; k < TG_N; k++) if (tog[k].radio) tog[k].on = 0; tog[i].on = 1; }
        else tog[i].on = !tog[i].on;
        InvalidateRect(hMain, NULL, FALSE);
        return;
    }
}

/* ---------- recall shade ---------- */
static LRESULT CALLBACK ShadeProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT rc; GetClientRect(h, &rc);
        for (int y = 0; y < rc.bottom; y++) { double t = (double)y / rc.bottom; int cr = (int)(8 + 20 * t), cg = (int)(22 + 40 * t), cb = (int)(44 + 70 * t);
            HBRUSH br = CreateSolidBrush(RGB(cr, cg, cb)); RECT ln = {0, y, rc.right, y + 1}; FillRect(dc, &ln, br); DeleteObject(br); }
        RECT pan = { rc.right / 2 - S(170), rc.bottom / 2 - S(95), rc.right / 2 + S(170), rc.bottom / 2 + S(95) };
        HBRUSH pb = CreateSolidBrush(RGB(234, 244, 255)); FillRect(dc, &pan, pb); DeleteObject(pb);
        FrameRect(dc, &pan, (HBRUSH)GetStockObject(WHITE_BRUSH));
        SetBkMode(dc, TRANSPARENT);
        wchar_t body[700];
        swprintf(body, 700, L"A critical lockdown has been issued due to an issue that may endanger your personal data.\r\n\r\nFrutiger Astro will resume normal operation in %s.\r\n\r\nMessage: %s",
                 rcEta[0] ? rcEta : L"a short while", rcMsg[0] ? rcMsg : L"(none)");
        RECT tr = { pan.left + S(18), pan.top + S(16), pan.right - S(18), pan.bottom - S(50) };
        SelectObject(dc, hFont); SetTextColor(dc, RGB(14, 52, 92));
        DrawTextW(dc, body, -1, &tr, DT_LEFT | DT_WORDBREAK);
        EndPaint(h, &ps); return 0;
    }
    if (m == WM_COMMAND && LOWORD(wp) == ID_RCFIX) { if (updAvail) startInstall(); else startCheck(); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}
static void applyRecall(void) {
    static int shaded = 0;
    if (rcState == 2) {
        RECT rc; GetClientRect(hMain, &rc);
        if (!hShade) {
            static int reg = 0;
            if (!reg) { WNDCLASSW c = {0}; c.lpfnWndProc = ShadeProc; c.hInstance = GetModuleHandleW(NULL); c.lpszClassName = L"DoogShade"; c.hCursor = LoadCursor(NULL, IDC_ARROW); RegisterClassW(&c); reg = 1; }
            hShade = CreateWindowExW(0, L"DoogShade", L"", WS_CHILD, 0, 0, rc.right, rc.bottom, hMain, NULL, GetModuleHandleW(NULL), NULL);
            HWND fx = CreateWindowExW(0, L"BUTTON", L"Install the fix", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                rc.right / 2 - S(70), rc.bottom / 2 + S(52), S(140), S(30), hShade, (HMENU)ID_RCFIX, GetModuleHandleW(NULL), NULL);
            SendMessageW(fx, WM_SETFONT, (WPARAM)hFont, TRUE);
        }
        for (int i = 0; i < nctl; i++) ShowWindow(ctls[i].h, SW_HIDE);
        SetWindowPos(hShade, HWND_TOP, 0, 0, rc.right, rc.bottom, SWP_SHOWWINDOW);
        InvalidateRect(hShade, NULL, TRUE);
        shaded = 1;
    } else if (shaded) {
        shaded = 0;
        if (hShade) ShowWindow(hShade, SW_HIDE);
        showPage(curPage);
    }
}


static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_REC: startRec(); break;
        case ID_STOP: stopRec(); break;
        case ID_PLAY: startPlay(); break;
        case ID_TYPE: startType(); break;
        case ID_LOADTXT: loadTextFile(); break;
        case ID_DIFFFIX: startDiffFix(); break;
        case ID_GO: InterlockedExchange(&goSkip, 1); break;
        case ID_TSTOP: stopAll(); break;
        case ID_CLEAR: if (!busy()) { clearEv(); curFile[0] = 0; idleStatus(); } break;
        case ID_HKAPPLY: applyHotkeys(1); break;
        case ID_TNEW: newPrompt(1); break;
        case ID_UACTION: if (!updBusy && !rcState) { if (updAvail) startInstall(); else startCheck(); } break;
        case ID_CSTART: startClick(); break;
        case ID_CSTOP: clickStopSync(); break;
        case ID_CPICK: CloseHandle(CreateThread(NULL, 0, PickThread, NULL, 0, NULL)); break;
        case ID_KBLOCK: toggleKb(); break;
        case ID_MAGIC: if (magicOn) magicStop(0); else magicStart(); break;
        case ID_EUPD: case ID_EINS: case ID_EDEL: case ID_EUP: case ID_EDOWN: case ID_ESCALEGO: case ID_ESTRIP:
            editorCmd(LOWORD(wp)); break;
        case ID_ESAVE: SendMessageW(h, WM_COMMAND, ID_SAVE, 0); break;
        case ID_PSAVE: case ID_PDEL: presetCmd(LOWORD(wp)); break;
        case ID_PRESET:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                wchar_t nm[128]; LRESULT i = SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0);
                if (i >= 0 && SendMessageW((HWND)lp, CB_GETLBTEXTLEN, i, 0) < 127) {
                    SendMessageW((HWND)lp, CB_GETLBTEXT, i, (LPARAM)nm);
                    presetApply(nm);
                }
            }
            break;
        case ID_TRESTART: restartType(); break;
        case ID_TCLEAR:
            if (!busy()) { SetWindowTextW(GetDlgItem(h, ID_TEXT), L""); hlPrev = -1; resetResume(); idleStatus(); }
            break;
        case ID_TEXT:
            if (HIWORD(wp) == EN_CHANGE && !typing && resumeIdx > 0) {
                wchar_t *t = getRichText((HWND)lp);
                if (!resumeValid(t)) { hlPrev = -1; resetTextFormat((HWND)lp); resetResume(); }
                free(t);
            }
            break;
        case ID_TFIN: finishTest(); break;
        case ID_TAPPLY: applyTest(); break;
        case ID_SAVE: {
            wchar_t p[MAX_PATH];
            if (busy()) break;
            if (!nev) { status(L"Nothing to save yet."); break; }
            if (fileDlg(p, 1)) {
                if (saveMacro(p)) { wcscpy(curFile, p); status(L"Saved %d events → %s", nev, p); }
                else status(L"Couldn't save to %s", p);
            }
        } break;
        case ID_LOAD: {
            wchar_t p[MAX_PATH];
            if (busy()) break;
            if (fileDlg(p, 0)) {
                if (loadMacro(p)) { wcscpy(curFile, p); status(L"Loaded %d events from %s", nev, p); }
                else status(L"Couldn't open %s", p);
            }
        } break;
        }
        return 0;
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp), t = tabAt(x, y);
        if (t >= 0) { if (t != curPage) showPage(t); }
        else clickToggle(x, y);
    } return 0;
    case WM_MOUSEMOVE: {
        int t = tabAt(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (t != tabHover) {
            tabHover = t;
            TRACKMOUSEEVENT tm = { sizeof tm, TME_LEAVE, h, 0 };
            TrackMouseEvent(&tm);
            RECT r = RS(10, 8, 420, 32); InvalidateRect(h, &r, FALSE);
        }
    } return 0;
    case WM_MOUSELEAVE: if (tabHover >= 0) { tabHover = -1; RECT r = RS(10, 8, 420, 32); InvalidateRect(h, &r, FALSE); } return 0;
    case WM_DRAWITEM: drawButton((DRAWITEMSTRUCT *)lp); return TRUE;
    case WM_NOTIFY: if (((NMHDR *)lp)->idFrom == ID_LIST) return listNotify((NMHDR *)lp); break;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        static HBRUSH darkBr;
        SetTextColor((HDC)wp, NAVY);
        SetBkColor((HDC)wp, night ? RGB(26, 40, 60) : RGB(255, 255, 255));
        if (night) { if (!darkBr) darkBr = CreateSolidBrush(RGB(26, 40, 60)); return (LRESULT)darkBr; }
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        paintMain(dc);
        EndPaint(h, &ps);
    } return 0;
    case WM_HOTKEY: {
        wchar_t cls[32] = L"";
        GetClassNameW(GetFocus(), cls, 32);
        if (GetForegroundWindow() == hFrame && (curPage == PG_TEST || !_wcsicmp(cls, HOTKEY_CLASSW))) return 0;
        if ((int)wp == HK_N + 1) {
            if (typing || playing || magicOn) { paused = !paused; status(paused ? L"Paused — F7 to resume" : L"Resumed"); }
            return 0;
        }
        if ((int)wp == HK_N + 2) { if (clicking) clickStopSync(); else startClick(); return 0; }
        if ((int)wp == HK_N + 3) { if (magicOn) magicStop(0); else magicStart(); return 0; }
        switch ((int)wp - 1) {
        case HK_REC: recording ? stopRec() : startRec(); break;
        case HK_PLAY:
            if (curPage == PG_CLICK) { if (clicking) clickStopSync(); else startClick(); }   /* on (or minimized from) the Clicker tab, F10 runs the auto-clicker */
            else playing ? (void)(stopFlag = 1) : startPlay();
            break;
        case HK_TYPE: typing ? (void)(stopFlag = 1) : startType(); break;
        case HK_STOP: stopAll(); break;
        case HK_CLIP: typing ? (void)(stopFlag = 1) : startClipType(); break;
        }
    } return 0;
    case WM_STATUS:
        wcsncpy(statusText, (wchar_t *)lp, 511); free((void *)lp);
        if (!recording && curPage == PG_EDIT) refreshList();
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_GOBREAK:
        InterlockedExchange(&inBreak, (LONG)wp);
        ShowWindow(GetDlgItem(h, ID_GO), (wp && (curPage == PG_WINLAN || curPage == PG_INSTR)) ? SW_SHOW : SW_HIDE);
        if (curPage == PG_INSTR) ShowWindow(GetDlgItem(h, ID_MAGIC), wp ? SW_HIDE : SW_SHOWNA);
        return 0;
    case WM_DONE:
        if (!typing) SendMessageW(GetDlgItem(h, ID_TEXT), EM_SETREADONLY, FALSE, 0);
        if (rewindPending && !typing) { rewindPending = 0; rewindType(); return 0; }
        setTypeLabel();
        if (!busy()) {
            if (resumeIdx > 0 && resumeText)
                status(L"Paused at character %d of %d — Resume picks up right there, Restart goes back to the start.",
                       resumeIdx, (int)wcslen(resumeText));
            else idleStatus();
        }
        return 0;
    case WM_CLKSTOP: clickStopSync(); if (!busy()) idleStatus(); return 0;
    case WM_HL: highlight((int)(INT_PTR)wp); return 0;
    case WM_KBTOGGLE: toggleKb(); return 0;
    case WM_MAGIC: magicKey((int)wp); return 0;
    case WM_UPDCHECKED:
        if (lp) { free(updNotes); updNotes = (wchar_t *)lp; }
        updSync();
        applyRecall();
        if (updAvail) {
            if (tog[TG_UAUTO].on && !busy()) startInstall();
            else status(L"Update %s is ready — open the Update tab to install it.", updLatest);
        }
        return 0;
    case WM_UPDPROGRESS: InvalidateRect(h, NULL, FALSE); return 0;
#ifndef ASTRO_BETA
    case WM_ANNOUNCE: showAnnounce(); return 0;
#endif
    case WM_UPDFAIL: {
        wchar_t *m = (wchar_t *)lp;
        updState = US_FAILED;
        wcsncpy(updDetail, m, 199); updDetail[199] = 0;
        status(L"%s", m); free(m); updSync();
    } return 0;
    case WM_UPDRESTART: restartUpdated(); return 0;
    case WM_DESTROY:
        saveSettings();
        stopAll();
        for (int i = 0; i < HK_N; i++) UnregisterHotKey(hFrame, i + 1);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

/* ---------- splash ---------- */

#define SPL_W 420
#define SPL_H 270
#define SPL_M 24
static Canvas splC, splBase, splOut;
static unsigned char *splCov, *splSh;
static double splT0, splEnd;
static HWND hSplash;

static void splashOrb(Canvas *c, double cx, double cy, double r, double t) {
    disc(c, cx, cy, r * 1.55, 0xbff8ff, 0.22, r * 0.7);
    disc(c, cx, cy, r, 0x0b7fd0, 1, 1.2);
    disc(c, cx, cy + r * 0.2, r * 0.86, 0x22b5ee, 0.85, r * 0.55);
    disc(c, cx, cy + r * 0.5, r * 0.55, 0x7ff0c6, 0.55, r * 0.45);
    double band = -1.4 + 2.8 * clamp01((t - 300) / 800.0);
    int x0 = (int)(cx - r), x1 = (int)(cx + r) + 1, y0 = (int)(cy - r), y1 = (int)(cy + r) + 1;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        double dx = (x + .5 - cx) / r, dy = (y + .5 - cy) / r;
        if (dx * dx + dy * dy >= 0.94) continue;
        double k = dx + dy * 0.45 - band, a = exp(-k * k / 0.018) * 0.55;
        if (a > 0.01) blend(c, x, y, 0xffffff, a);
    }
    disc(c, cx - r * 0.12, cy - r * 0.42, r * 0.62, 0xffffff, 0.42, r * 0.45);
    disc(c, cx - r * 0.32, cy - r * 0.52, r * 0.2, 0xffffff, 0.9, r * 0.12);
    ring(c, cx, cy, r, 0xffffff, 0.65, 1.4);
}

static void splashBase(void) {
    int W = splBase.w, m = S(SPL_M), cw = S(SPL_W), ch = S(SPL_H);
    Canvas sky = mkCanvas(cw, ch);
    renderSky(&sky);
    for (int y = 0; y < ch; y++) memcpy(splBase.px + (size_t)(y + m) * W + m, sky.px + (size_t)y * cw, (size_t)cw * 4);
    freeCanvas(&sky);
    rrGloss(&splBase, m, m, cw, ch, S(18), 0.42, 0.42, 0.04);
    rrStroke(&splBase, m, m, cw, ch, S(18), 0xffffff, 0.85, 1.3, 0);
    HDC dc = splBase.dc;
    SetBkMode(dc, TRANSPARENT);
    HFONT big = CreateFontW(-S(30), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HFONT sml = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    textAt(dc, big, APP_NAME_W, SPL_M, SPL_M + 150, SPL_W, 40, RGB(20, 92, 150), DT_CENTER | DT_SINGLELINE);
    textAt(dc, big, APP_NAME_W, SPL_M, SPL_M + 148, SPL_W, 40, RGB(255, 255, 255), DT_CENTER | DT_SINGLELINE);
    DeleteObject(big); DeleteObject(sml);
}

static void splashFrame(void) {
    static const float SB[][3] = { { 0.08f, 0.10f, 8 }, { 0.18f, 0.55f, 5 }, { 0.30f, 0.30f, 10 }, { 0.70f, 0.80f, 6 },
                                   { 0.80f, 0.20f, 11 }, { 0.91f, 0.62f, 7 }, { 0.24f, 0.90f, 6 }, { 0.62f, 0.45f, 5 } };
    double t = nowMs() - splT0;
    int W = splC.w, H = splC.h, m = S(SPL_M), cw = S(SPL_W), ch = S(SPL_H);
    Canvas *c = &splC;
    memcpy(c->px, splBase.px, (size_t)W * H * 4);
    for (unsigned i = 0; i < sizeof SB / sizeof SB[0]; i++) {
        double ph = fmod(SB[i][1] + t / (3200.0 + i * 260), 1.0);
        bubble(c, m + SB[i][0] * cw + sin(t / 520.0 + i * 1.7) * S(5), m + ch + S(14) - ph * (ch + S(28)), S((int)SB[i][2]));
    }
    splashOrb(c, m + cw / 2.0, m + S(84) + sin(t / 420.0) * S(2), S(46), t);
    double bw = S(200), bh = S(9), bx = m + (cw - bw) / 2, by = m + S(234), p = clamp01((t - 150) / 950.0);
    rrFill(c, bx, by, bw, bh, bh / 2, 0xffffff, 0xd8f2ff, 0.6, 0.5);
    rrStroke(c, bx, by, bw, bh, bh / 2, 0x1f6aa8, 0.35, 1, 0);
    if (p > 0) {
        double fw = fmax(bh, bw * p);
        rrFill(c, bx, by, fw, bh, bh / 2, 0x9df0ff, 0x1f9be0, 1, 1);
        rrGloss(c, bx, by, fw, bh, bh / 2, 0.5, 0.7, 0.15);
    }
    for (int i = 0; i < W * H; i++) {
        int cv = splCov[i], sh = splSh[i] * (255 - cv) / 255;
        DWORD px = c->px[i];
        int r = ((px >> 16) & 255) * cv / 255 + 10 * sh / 255;
        int g = ((px >> 8) & 255) * cv / 255 + 42 * sh / 255;
        int b = (px & 255) * cv / 255 + 74 * sh / 255;
        splOut.px[i] = ((DWORD)(cv + sh) << 24) | ((DWORD)r << 16) | ((DWORD)g << 8) | (DWORD)b;
    }
    double fade = clamp01(t / 220.0) * clamp01((splEnd - t) / 260.0);
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, (BYTE)(fade * 255), AC_SRC_ALPHA };
    POINT at = { 0, 0 }; SIZE sz = { W, H };
    UpdateLayeredWindow(hSplash, NULL, NULL, &sz, splOut.dc, &at, 0, &bf, ULW_ALPHA);
}

static LRESULT CALLBACK SplashProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_TIMER) { splashFrame(); return 0; }
    if (m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN) {
        double t = nowMs() - splT0;
        if (t + 200 < splEnd) splEnd = fmax(t + 200, 240);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void runSplash(HINSTANCE hi) {
    int m = S(SPL_M), cw = S(SPL_W), ch = S(SPL_H), W = cw + 2 * m, H = ch + 2 * m;
    splC = mkCanvas(W, H); splBase = mkCanvas(W, H); splOut = mkCanvas(W, H);
    memset(splBase.px, 0, (size_t)W * H * 4);
    splCov = malloc((size_t)W * H); splSh = malloc((size_t)W * H);
    double rad = S(18), blur = S(SPL_M - 4);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        double d = sdRR(x + .5, y + .5, m, m, cw, ch, rad), ds = sdRR(x + .5, y + .5, m, m + S(5), cw, ch, rad);
        double f = ds <= 0 ? 1 : clamp01(1 - ds / blur);
        splCov[y * W + x] = (unsigned char)(clamp01(0.5 - d) * 255 + .5);
        splSh[y * W + x] = (unsigned char)(0.38 * f * f * 255 + .5);
    }
    splashBase();
    WNDCLASSW sc = {0};
    sc.lpfnWndProc = SplashProc; sc.hInstance = hi; sc.lpszClassName = L"DoogSplash";
    sc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&sc);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    hSplash = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"DoogSplash", APP_NAME_W, WS_POPUP,
                              wa.left + (wa.right - wa.left - W) / 2, wa.top + (wa.bottom - wa.top - H) / 2, W, H, NULL, NULL, hi, NULL);
    splT0 = nowMs(); splEnd = 1700;
    splashFrame();
    ShowWindow(hSplash, SW_SHOWNOACTIVATE);
    SetTimer(hSplash, 1, 15, NULL);
    MSG msg;
    while (nowMs() - splT0 < splEnd) {
        BOOL r = GetMessageW(&msg, NULL, 0, 0);
        if (r <= 0) { PostQuitMessage(r < 0 ? 1 : (int)msg.wParam); break; }
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    KillTimer(hSplash, 1); DestroyWindow(hSplash); hSplash = NULL;
    free(splCov); free(splSh);
    freeCanvas(&splC); freeCanvas(&splBase); freeCanvas(&splOut);
}

#define IDI_MAIL 2

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmd, int show) {
    (void)hp; (void)cmd;
#ifndef ASTRO_BETA
    { WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa); }
#endif
    SetProcessDPIAware();
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_HOTKEY_CLASS | ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&icc);
    LoadLibraryW(L"Msftedit.dll");
    timeBeginPeriod(1);
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); qpf = (double)f.QuadPart;

    HDC dc = GetDC(NULL); dpi = GetDeviceCaps(dc, LOGPIXELSY) / 96.0f; ReleaseDC(NULL, dc);
    GetModuleFileNameW(NULL, exePath, MAX_PATH);
    wcscpy(iniPath, exePath);
    wchar_t *sl = wcsrchr(iniPath, L'\\'); if (sl) sl[1] = 0;
    wcscat(iniPath, L"FrutigerMacro.ini");
    {
        wchar_t oldIni[MAX_PATH]; wcscpy(oldIni, iniPath);
        wchar_t *s2 = wcsrchr(oldIni, L'\\'); if (s2) s2[1] = 0;
        wcscat(oldIni, L"DoogMacro.ini");
        if (GetFileAttributesW(iniPath) == INVALID_FILE_ATTRIBUTES && GetFileAttributesW(oldIni) != INVALID_FILE_ATTRIBUTES)
            MoveFileW(oldIni, iniPath);
    }
    {
        wchar_t old[MAX_PATH + 8]; swprintf(old, MAX_PATH + 8, L"%s.old", exePath);
        for (int i = 0; i < 20 && GetFileAttributesW(old) != INVALID_FILE_ATTRIBUTES && !DeleteFileW(old); i++) Sleep(150);
        justUpdated = wcsstr(GetCommandLineW(), L"--updated") != NULL;
        wchar_t b[64];
        GetPrivateProfileStringW(L"Settings", L"Scale", L"1", b, 64, iniPath);
        uiScale = (float)_wtof(b);
        if (uiScale < 0.7f || uiScale > 2.2f) uiScale = 1.0f;
        GetPrivateProfileStringW(L"Update", L"Repo", updRepo, updRepo, 128, iniPath);
    }
    makeFonts();
    for (int i = 0; i < HK_N; i++) hkVal[i] = (WORD)GetPrivateProfileIntW(L"Hotkeys", HKKEY[i], hkVal[i], iniPath);
#ifndef ASTRO_BETA
    if (!(GetPrivateProfileIntW(L"Activation", L"Done", 0, iniPath) == 1)) {
        if (runActivation(hi) != 1) return 0;
    }
    GetPrivateProfileStringW(L"Activation", L"Id", L"", installId, 24, iniPath);
#endif

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = L"DoogMacro";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    WNDCLASSW fc = {0};
    fc.style = CS_HREDRAW | CS_VREDRAW;
    fc.lpfnWndProc = FrameProc; fc.hInstance = hi; fc.lpszClassName = L"DoogFrame";
    fc.hCursor = LoadCursor(NULL, IDC_ARROW);
    fc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(IDI_MAIL));
    RegisterClassW(&fc);

    makeCanvases();
    int cw = backC.w, ch = backC.h, fw = frameC.w, fh = frameC.h;

    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    hFrame = CreateWindowExW(WS_EX_TOPMOST | WS_EX_APPWINDOW, L"DoogFrame", L"FrutigerMacro",
                             WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN,
                             wa.left + (wa.right - wa.left - fw) / 2, wa.top + (wa.bottom - wa.top - fh) / 2, fw, fh,
                             NULL, NULL, hi, NULL);
    SendMessageW(hFrame, WM_SETICON, ICON_BIG, (LPARAM)LoadImageW(hi, MAKEINTRESOURCEW(IDI_MAIL), IMAGE_ICON,
                 GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
    SendMessageW(hFrame, WM_SETICON, ICON_SMALL, (LPARAM)LoadImageW(hi, MAKEINTRESOURCEW(IDI_MAIL), IMAGE_ICON,
                 GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    DWORD pref = 2;
    DwmSetWindowAttribute(hFrame, 33, &pref, sizeof pref);
    MARGINS mg = { 0, 0, 1, 0 };
    DwmExtendFrameIntoClientArea(hFrame, &mg);
    SetWindowPos(hFrame, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    hMain = CreateWindowExW(WS_EX_CONTROLPARENT, L"DoogMacro", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                            S(FR), S(TT), cw, ch, hFrame, NULL, hi, NULL);
    buildUI();
    presetsSeed();
    presetsReload(L"Me");
    loadSettings();
    applyTextTheme(); renderPages();   /* re-theme once night is known */
    applyHotkeys(0);
    newPrompt(0);
    showPage(PG_MACRO);
    idleStatus();
    setKbLabel();
    hkGuard = SetWindowsHookExW(WH_KEYBOARD_LL, GuardProc, GetModuleHandleW(NULL), 0);
    if (justUpdated) status(L"Updated to v%s — enjoy!", APP_VERSION_W);
    if (tog[TG_UCHECK].on) startCheck(); else { updState = US_IDLE; updSync(); }
#ifndef ASTRO_BETA
    beat(L"launch");
    SetTimer(hFrame, 9, 10000, NULL);   /* heartbeat: online/working every 10s */
    SetTimer(hFrame, 10, 1000, NULL);   /* watch busy-state; beat the instant it flips */
#endif
    if (brk[BRK_SPLASH]) runSplash(hi);
    ShowWindow(hFrame, show);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hMain, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    timeEndPeriod(1);
    return 0;
}
