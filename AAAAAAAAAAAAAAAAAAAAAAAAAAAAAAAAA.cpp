#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#ifdef _MSC_VER
#pragma comment(linker, "/SUBSYSTEM:windows /ENTRY:wWinMainCRTStartup")
#pragma warning(disable : 28251 6031)
#endif
#include <windows.h>
#include <richedit.h>
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include <random>
#include <chrono>
#include <fstream>
#include <cstdlib>

// ============================================================
// УТИЛИТЫ
// ============================================================
static std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static std::string readFileBytes(const wchar_t* path) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "";
    DWORD size = GetFileSize(h, nullptr);
    if (size == INVALID_FILE_SIZE || size == 0) { CloseHandle(h); return ""; }
    std::string data(size, 0);
    DWORD got = 0;
    if (!ReadFile(h, &data[0], size, &got, nullptr)) {
        CloseHandle(h);
        return "";
    }
    CloseHandle(h);
    data.resize(got);
    return data;
}

static std::wstring getExeDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf);
    size_t slash = p.find_last_of(L'\\');
    return slash == std::wstring::npos ? L"." : p.substr(0, slash);
}

static std::wstring readHtml() {
    HRSRC hRes = FindResourceW(nullptr, L"HTML_DATA", RT_RCDATA);
    if (hRes) {
        HGLOBAL hMem = LoadResource(nullptr, hRes);
        DWORD size = SizeofResource(nullptr, hRes);
        if (hMem && size > 0) {
            const char* ptr = (const char*)LockResource(hMem);
            if (ptr) return utf8ToWide(std::string(ptr, size));
        }
    }
    std::string bytes = readFileBytes((getExeDir() + L"\\index.html").c_str());
    if (bytes.empty())
        bytes = readFileBytes(L"index.html");
    return utf8ToWide(bytes);
}

static bool isWs(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x0B || c == 0x0C;
}

static bool isDigitW(wchar_t c) {
    return c >= L'0' && c <= L'9';
}

static bool isAlnumW(wchar_t c) {
    return (c >= L'0' && c <= L'9') ||
        (c >= L'A' && c <= L'Z') ||
        (c >= L'a' && c <= L'z') ||
        c == L'_' || c == L'$' || c > 127;
}

static wchar_t toLowerW(wchar_t c) {
    if (c >= L'A' && c <= L'Z') return c + (L'a' - L'A');
    return c;
}

// ============================================================
// МИНИ-ПАРСЕР JS (TOPICS)
// ============================================================
struct RawQuestion {
    std::wstring q;
    std::vector<std::wstring> options;
    int correct = 0;
    std::wstring explanation;
};
struct RawTopic {
    std::wstring id, title, text;
    std::vector<RawQuestion> questions;
};

class JsParser {
    std::wstring s;
    size_t p = 0;

    void ws() { while (p < s.size() && isWs(s[p])) p++; }
    bool eat(wchar_t c) { ws(); if (p < s.size() && s[p] == c) { p++; return true; } return false; }
    void expect(wchar_t c) { ws(); if (p < s.size() && s[p] == c) p++; }

    std::wstring quoted() {
        wchar_t q = s[p++];
        std::wstring r;
        while (p < s.size() && s[p] != q) {
            if (s[p] == L'\\') {
                p++;
                wchar_t c = p < s.size() ? s[p++] : L'?';
                switch (c) {
                case L'n': r += L'\n'; break;
                case L't': r += L'\t'; break;
                case L'r': r += L'\r'; break;
                case L'\\': r += L'\\'; break;
                case L'"': r += L'"'; break;
                case L'\'': r += L'\''; break;
                case L'`': r += L'`'; break;
                case L'u': {
                    if (p + 4 <= s.size()) {
                        std::wstring hex = s.substr(p, 4);
                        p += 4;
                        wchar_t code = (wchar_t)wcstoul(hex.c_str(), nullptr, 16);
                        r += code;
                    }
                    break;
                }
                default: r += c; break;
                }
            }
            else r += s[p++];
        }
        if (p < s.size()) p++;
        return r;
    }

    std::wstring stringOrIdent() {
        ws();
        if (p >= s.size()) return L"";
        if (s[p] == L'"' || s[p] == L'\'' || s[p] == L'`') return quoted();
        size_t start = p;
        while (p < s.size() && isAlnumW(s[p])) p++;
        return s.substr(start, p - start);
    }

    int num() {
        ws();
        int r = 0;
        while (p < s.size() && isDigitW(s[p])) { r = r * 10 + (s[p] - L'0'); p++; }
        return r;
    }

    void skipValue() {
        ws();
        if (p >= s.size()) return;
        wchar_t c = s[p];
        if (c == L'"' || c == L'\'' || c == L'`') { quoted(); return; }
        if (c == L'[') {
            p++; ws();
            while (p < s.size() && s[p] != L']') {
                skipValue(); ws();
                if (p < s.size() && s[p] == L',') p++;
                ws();
            }
            if (p < s.size()) p++;
            return;
        }
        if (c == L'{') {
            p++; ws();
            while (p < s.size() && s[p] != L'}') {
                stringOrIdent(); ws();
                if (p < s.size() && s[p] == L':') p++;
                skipValue(); ws();
                if (p < s.size() && s[p] == L',') p++;
                ws();
            }
            if (p < s.size()) p++;
            return;
        }
        while (p < s.size() && !isWs(s[p]) && s[p] != L',' && s[p] != L'}' && s[p] != L']') p++;
    }

    RawQuestion parseQuestion() {
        RawQuestion q;
        expect(L'{');
        while (true) {
            ws();
            if (p >= s.size() || s[p] == L'}') break;
            std::wstring key = stringOrIdent();
            expect(L':');
            if (key == L"q") q.q = stringOrIdent();
            else if (key == L"options") {
                expect(L'[');
                while (true) {
                    ws();
                    if (p >= s.size() || s[p] == L']') break;
                    q.options.push_back(stringOrIdent());
                    ws();
                    if (p < s.size() && s[p] == L',') p++;
                }
                expect(L']');
            }
            else if (key == L"correct") q.correct = num();
            else if (key == L"explanation") q.explanation = stringOrIdent();
            else skipValue();
            ws();
            if (p < s.size() && s[p] == L',') p++;
        }
        expect(L'}');
        return q;
    }

    RawTopic parseTopic() {
        RawTopic t;
        expect(L'{');
        while (true) {
            ws();
            if (p >= s.size() || s[p] == L'}') break;
            std::wstring key = stringOrIdent();
            expect(L':');
            if (key == L"id") t.id = stringOrIdent();
            else if (key == L"title") t.title = stringOrIdent();
            else if (key == L"text") t.text = stringOrIdent();
            else if (key == L"questions") {
                expect(L'[');
                while (true) {
                    ws();
                    if (p >= s.size() || s[p] == L']') break;
                    t.questions.push_back(parseQuestion());
                    ws();
                    if (p < s.size() && s[p] == L',') p++;
                }
                expect(L']');
            }
            else skipValue();
            ws();
            if (p < s.size() && s[p] == L',') p++;
        }
        expect(L'}');
        return t;
    }

public:
    JsParser(const std::wstring& html) : s(html) {}

    std::vector<RawTopic> parseAll() {
        std::vector<RawTopic> result;
        size_t idx = s.find(L"const TOPICS");
        if (idx == std::wstring::npos) return result;
        p = s.find(L'[', idx);
        if (p == std::wstring::npos) return result;
        p++;
        while (true) {
            ws();
            if (p >= s.size() || s[p] == L']') break;
            result.push_back(parseTopic());
            ws();
            if (p < s.size() && s[p] == L',') p++;
        }
        return result;
    }
};

// ============================================================
// УДАЛЕНИЕ HTML-ТЕГОВ И ПРЕОБРАЗОВАНИЕ В RTF
// ============================================================
static std::wstring stripHtml(const std::wstring& html) {
    std::wstring out;
    size_t i = 0;
    while (i < html.size()) {
        if (html[i] == L'<') {
            size_t end = html.find(L'>', i);
            if (end == std::wstring::npos) break;
            std::wstring tag = html.substr(i + 1, end - i - 1);
            if (tag == L"p" || tag == L"/p") out += L"\n\n";
            else if (tag == L"br" || tag == L"br/") out += L"\n";
            else if (tag == L"li") out += L"\n  • ";
            else if (tag == L"ul" || tag == L"/ul") out += L"\n";
            else if (tag == L"code" || tag == L"/code") out += L"`";
            i = end + 1;
        }
        else {
            out += html[i++];
        }
    }
    std::wstring res;
    int nl = 0;
    for (wchar_t c : out) {
        if (c == L'\n') { nl++; if (nl <= 2) res += c; }
        else { nl = 0; res += c; }
    }
    size_t a = res.find_first_not_of(L" \t\n");
    if (a == std::wstring::npos) return L"";
    size_t b = res.find_last_not_of(L" \t\n");
    return res.substr(a, b - a + 1);
}

static std::wstring rtfEscape(const std::wstring& s) {
    std::wstring out;
    for (wchar_t c : s) {
        if (c == L'\\' || c == L'{' || c == L'}') {
            out += L'\\';
            out += c;
        }
        else if (c == L'\n') {
            out += L"\\par ";
        }
        else if (c == L'\r') {
        }
        else if (c < 128) {
            out += c;
        }
        else {
            short sc = (short)c;
            out += L"\\u" + std::to_wstring((int)sc) + L"?";
        }
    }
    return out;
}

static std::wstring htmlToRtf(const std::wstring& html) {
    std::wstring out = L"{\\rtf1\\ansi\\deff0{\\fonttbl{\\f0\\fnil Segoe UI;}{\\f1\\fmodern Consolas;}}{\\colortbl;\\red208\\green208\\blue224;\\red255\\green209\\blue102;\\red58\\green58\\blue82;}\\viewkind4\\uc1\\pard\\cf1\\f0\\fs21 ";
    bool inBold = false, inCode = false;
    size_t i = 0;
    auto closeBold = [&]() { if (inBold) { out += L"}"; inBold = false; } };
    auto closeCode = [&]() { if (inCode) { out += L"}"; inCode = false; } };

    while (i < html.size()) {
        if (html[i] == L'<') {
            size_t end = html.find(L'>', i);
            if (end == std::wstring::npos) break;
            std::wstring rawTag = html.substr(i + 1, end - i - 1);
            std::wstring tag;
            for (wchar_t c : rawTag) {
                if (isWs(c) || c == L'/') break;
                tag += toLowerW(c);
            }
            bool closing = !rawTag.empty() && rawTag[0] == L'/';

            if (tag == L"p") {
                closeBold(); closeCode();
                out += L"\\par ";
            }
            else if (tag == L"br") {
                out += L"\\line ";
            }
            else if (tag == L"li") {
                closeBold(); closeCode();
                out += L"\\par \\bullet  ";
            }
            else if (tag == L"ul") {
                out += L"\\par ";
            }
            else if (tag == L"b" || tag == L"strong") {
                if (!closing && !inBold) { out += L"{\\b "; inBold = true; }
                else if (closing && inBold) { out += L"}"; inBold = false; }
            }
            else if (tag == L"code") {
                if (!closing && !inCode) { out += L"{\\f1\\cf3 "; inCode = true; }
                else if (closing && inCode) { out += L"}"; inCode = false; }
            }
            else if (tag == L"h1" || tag == L"h2" || tag == L"h3") {
                if (!closing) {
                    closeBold(); closeCode();
                    out += L"\\par {\\b\\fs26 ";
                    inBold = true;
                }
                else if (inBold) {
                    out += L"}\\par ";
                    inBold = false;
                }
            }
            i = end + 1;
        }
        else {
            std::wstring chunk;
            while (i < html.size() && html[i] != L'<') chunk += html[i++];
            out += rtfEscape(chunk);
        }
    }
    closeBold();
    closeCode();
    out += L"}";
    return out;
}

// ============================================================
// СОСТОЯНИЕ ИГРЫ
// ============================================================
struct Question {
    std::wstring q;
    std::vector<std::wstring> options;
    int correct = 0;
    std::wstring explanation;
};
struct Topic {
    std::wstring id, title, textPlain, textHtml;
    std::vector<Question> questions;
};
struct PreparedQ {
    std::wstring q;
    std::vector<std::wstring> opts;
    int correct = 0;
    std::wstring expl;
};
struct AnswerLog {
    std::wstring q, chosen, correct, expl;
    bool ok = false;
};
struct Progress { int best = 0; int total = 0; bool has = false; };

enum Screen { SC_MENU, SC_READ, SC_TEST, SC_RESULT };

std::vector<Topic> gTopics;
std::map<std::wstring, Progress> gProgress;

Screen gScreen = SC_MENU;
int gTopicIdx = -1;
std::wstring gModeLabel, gStorageKey;
std::vector<PreparedQ> gQs;
int gCur = 0;
bool gAnswered = false;
int gScore = 0;
std::vector<AnswerLog> gLogs;

std::mt19937 gRng((unsigned)std::chrono::system_clock::now().time_since_epoch().count());

// ============================================================
// ПРОГРЕСС
// ============================================================
static std::wstring progPath() {
    wchar_t ad[MAX_PATH];
    if (GetEnvironmentVariableW(L"APPDATA", ad, MAX_PATH) == 0) return L"progress.txt";
    std::wstring dir = std::wstring(ad) + L"\\ExamGame";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\progress.txt";
}

static void loadProgress() {
    gProgress.clear();
    std::ifstream in(progPath());
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        std::wstring w = utf8ToWide(line);
        size_t eq = w.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring key = w.substr(0, eq);
        std::wstring val = w.substr(eq + 1);
        size_t sp = val.find(L' ');
        if (sp == std::wstring::npos) continue;
        Progress p;
        p.has = true;
        p.best = _wtoi(val.substr(0, sp).c_str());
        p.total = _wtoi(val.substr(sp + 1).c_str());
        gProgress[key] = p;
    }
}

static void saveProgress() {
    std::wstring path = progPath();
    std::string out;
    for (auto& kv : gProgress) {
        if (!kv.second.has) continue;
        std::wstring line = kv.first + L"=" + std::to_wstring(kv.second.best)
            + L" " + std::to_wstring(kv.second.total) + L"\n";
        int n = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(),
            nullptr, 0, nullptr, nullptr);
        std::string u(n, 0);
        WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(),
            &u[0], n, nullptr, nullptr);
        out += u;
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(out.data(), (std::streamsize)out.size());
}

// ============================================================
// ЛОГИКА ИГРЫ
// ============================================================
static PreparedQ prepareOne(const Question& q) {
    PreparedQ p;
    p.q = q.q;
    p.expl = q.explanation;
    std::vector<int> idx(q.options.size());
    for (size_t i = 0; i < idx.size(); i++) idx[i] = (int)i;
    std::shuffle(idx.begin(), idx.end(), gRng);
    for (int i : idx) {
        if (i == q.correct) p.correct = (int)p.opts.size();
        p.opts.push_back(q.options[i]);
    }
    return p;
}

static void prepareQuestions(const std::vector<Question>& src, bool shuffleQ) {
    gQs.clear();
    std::vector<int> order(src.size());
    for (size_t i = 0; i < order.size(); i++) order[i] = (int)i;
    if (shuffleQ) std::shuffle(order.begin(), order.end(), gRng);
    for (int i : order) gQs.push_back(prepareOne(src[i]));
}

static void beginTest() {
    gCur = 0; gScore = 0; gAnswered = false; gLogs.clear();
    gScreen = SC_TEST;
}

static void openTopic(int i) {
    gTopicIdx = i;
    gModeLabel = gTopics[i].title;
    gStorageKey = gTopics[i].id;
    gScreen = SC_READ;
}

static void startTopicTest() {
    prepareQuestions(gTopics[gTopicIdx].questions, true);
    beginTest();
}

static void startMixed(int limit) {
    gTopicIdx = -1;
    std::vector<Question> all;
    for (auto& t : gTopics) for (auto& q : t.questions) all.push_back(q);
    if (limit > 0 && limit < (int)all.size()) {
        std::shuffle(all.begin(), all.end(), gRng);
        all.resize(limit);
        gModeLabel = L"Блиц: " + std::to_wstring(limit) + L" случайных";
        gStorageKey.clear();
    }
    else {
        gModeLabel = L"Полный экзамен (" + std::to_wstring(all.size()) + L" вопросов)";
        gStorageKey = L"mixed_all";
    }
    prepareQuestions(all, true);
    beginTest();
}

static void finishTest() {
    int total = (int)gQs.size();
    if (!gStorageKey.empty()) {
        auto& p = gProgress[gStorageKey];
        p.has = true;
        p.total = total;
        if (gScore > p.best) p.best = gScore;
        saveProgress();
    }
    gScreen = SC_RESULT;
}

// ============================================================
// GUI
// ============================================================
HWND gHwnd = nullptr;
HWND gRich = nullptr;
HFONT gFont = nullptr;

const COLORREF C_BG = RGB(0x1e, 0x1e, 0x2f);
const COLORREF C_CARD = RGB(0x2f, 0x2f, 0x45);
const COLORREF C_TEXT = RGB(0xe8, 0xe8, 0xf0);
const COLORREF C_DIM = RGB(0xb0, 0xb0, 0xc8);
const COLORREF C_BODY = RGB(0xd0, 0xd0, 0xe0);
const COLORREF C_ACCENT = RGB(0xff, 0xd1, 0x66);
const COLORREF C_OPT = RGB(0x3a, 0x3a, 0x52);
const COLORREF C_OPT_H = RGB(0x45, 0x45, 0x60);
const COLORREF C_OK = RGB(0x2e, 0xcc, 0x71);
const COLORREF C_OK_BG = RGB(0x23, 0x4d, 0x2e);
const COLORREF C_NO = RGB(0xe7, 0x4c, 0x3c);
const COLORREF C_NO_BG = RGB(0x4d, 0x23, 0x23);

struct ClickRegion { RECT r; int action; int param; };
std::vector<ClickRegion> gClicks;
int gHover = -1;
int gResultScroll = 0;

int gRichMode = -1;
int gRichTopic = -1;
size_t gRichLogsCount = 0;

enum {
    ACT_NONE = 0,
    ACT_TOPIC,
    ACT_READ_START,
    ACT_BACK_MENU,
    ACT_MIXED,
    ACT_RESET,
    ACT_OPTION,
    ACT_NEXT,
    ACT_EXIT_TEST,
    ACT_RESTART,
    ACT_BACK_READ,
};

struct RtfStreamData {
    const char* data;
    size_t size;
    size_t pos;
};

static DWORD CALLBACK rtfStreamIn(DWORD_PTR dwCookie, LPBYTE pbBuff, LONG cb, LONG* pcb) {
    RtfStreamData* d = (RtfStreamData*)dwCookie;
    size_t rem = d->size - d->pos;
    if (rem > (size_t)cb) rem = (size_t)cb;
    if (rem > 0) {
        memcpy(pbBuff, d->data + d->pos, rem);
        d->pos += rem;
    }
    *pcb = (LONG)rem;
    return 0;
}

static void addClick(int x, int y, int w, int h, int act, int param = 0) {
    ClickRegion cr;
    cr.r = { x, y, x + w, y + h };
    cr.action = act; cr.param = param;
    gClicks.push_back(cr);
}

static void fillRect(HDC dc, int x, int y, int w, int h, COLORREF col) {
    RECT r{ x,y,x + w,y + h };
    HBRUSH b = CreateSolidBrush(col);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

static void drawText(HDC dc, const std::wstring& s, int x, int y, int w, int h,
    COLORREF col, UINT flags = DT_LEFT | DT_TOP | DT_WORDBREAK) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    RECT r{ x,y,x + w,y + h };
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, flags);
}

static int measureH(HDC dc, const std::wstring& s, int w) {
    RECT r{ 0,0,w,0 };
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, DT_CALCRECT | DT_WORDBREAK);
    return r.bottom;
}

static void showRich(int x, int y, int w, int h) {
    MoveWindow(gRich, x, y, w, h, TRUE);
    ShowWindow(gRich, SW_SHOW);
}

static void hideRich() {
    ShowWindow(gRich, SW_HIDE);
}

static void setRichRtf(const std::wstring& rtf) {
    std::string bytes(rtf.begin(), rtf.end());
    RtfStreamData data{ bytes.data(), bytes.size(), 0 };
    EDITSTREAM es = {};
    es.dwCookie = (DWORD_PTR)&data;
    es.pfnCallback = rtfStreamIn;
    SendMessageW(gRich, EM_STREAMIN, SF_RTF, (LPARAM)&es);
}

static void setRichPlain(const std::wstring& text) {
    SetWindowTextW(gRich, text.c_str());
}

static void paintMenu(HDC dc, int W, int H) {
    fillRect(dc, 0, 0, W, H, C_BG);
    fillRect(dc, 30, 30, W - 60, H - 60, C_CARD);

    drawText(dc, L"Технологии разработки ПО", 60, 50, W - 260, 32, C_ACCENT,
        DT_LEFT | DT_TOP | DT_SINGLELINE);
    drawText(dc, L"Выберите тему или запустите общий режим.", 60, 82, W - 120, 24, C_DIM,
        DT_LEFT | DT_TOP | DT_SINGLELINE);

    int totalQ = 0;
    for (auto& t : gTopics) totalQ += (int)t.questions.size();
    drawText(dc, L"Тем: " + std::to_wstring(gTopics.size())
        + L" • Вопросов: " + std::to_wstring(totalQ),
        W - 320, 52, 260, 22, C_DIM,
        DT_RIGHT | DT_TOP | DT_SINGLELINE);

    int top = 118;
    int by = H - 92;
    int listSpace = (by - 14) - top;
    int count = (int)gTopics.size() > 1 ? (int)gTopics.size() : 1;
    int lh = listSpace / count;
    if (lh > 54) lh = 54;
    if (lh < 42) lh = 42;
    int itemH = lh - 6;

    int y = top;
    for (size_t i = 0; i < gTopics.size(); i++) {
        auto& t = gTopics[i];
        bool hov = (gHover >= 0 && gHover < (int)gClicks.size()
            && gClicks[gHover].action == ACT_TOPIC
            && gClicks[gHover].param == (int)i);

        fillRect(dc, 60, y, W - 120, itemH, hov ? C_OPT_H : C_OPT);

        drawText(dc, t.title, 80, y + 4, W - 280, 22, C_TEXT,
            DT_LEFT | DT_TOP | DT_END_ELLIPSIS | DT_SINGLELINE);
        drawText(dc, L"Вопросов: " + std::to_wstring(t.questions.size()),
            80, y + 24, 300, 18, C_DIM,
            DT_LEFT | DT_TOP | DT_SINGLELINE);

        std::wstring sc = L"Не пройдено";
        COLORREF col = C_DIM;
        auto it = gProgress.find(t.id);
        if (it != gProgress.end() && it->second.has && it->second.total > 0) {
            int pct = (int)((double)it->second.best / it->second.total * 100);
            sc = std::to_wstring(it->second.best) + L"/" + std::to_wstring(it->second.total)
                + L" (" + std::to_wstring(pct) + L"%)";
            col = (it->second.best == it->second.total) ? C_OK : C_ACCENT;
        }
        drawText(dc, sc, W - 240, y + (itemH - 18) / 2, 170, 18, col,
            DT_RIGHT | DT_TOP | DT_SINGLELINE);

        addClick(60, y, W - 120, itemH, ACT_TOPIC, (int)i);
        y += lh;
    }

    int bx = 60;
    auto button = [&](const std::wstring& lbl, int w, int act, int param,
        COLORREF bg, COLORREF fg) {
            fillRect(dc, bx, by, w, 42, bg);
            drawText(dc, lbl, bx, by, w, 42, fg,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            addClick(bx, by, w, 42, act, param);
            bx += w + 12;
        };

    button(L"⚡ Блиц: 20 случайных", 220, ACT_MIXED, 20, C_ACCENT, RGB(0x1e, 0x1e, 0x2f));
    button(L"🎓 Полный экзамен", 190, ACT_MIXED, 0, C_ACCENT, RGB(0x1e, 0x1e, 0x2f));
    button(L"Сбросить прогресс", 170, ACT_RESET, 0, C_OPT, C_TEXT);
}

static void paintRead(HDC dc, int W, int H) {
    fillRect(dc, 0, 0, W, H, C_BG);
    fillRect(dc, 30, 30, W - 60, H - 60, C_CARD);

    auto& t = gTopics[gTopicIdx];
    std::wstring badge = L"Ещё не проходил • Вопросов: " + std::to_wstring(t.questions.size());
    auto it = gProgress.find(t.id);
    if (it != gProgress.end() && it->second.has && it->second.total > 0) {
        int pct = (int)((double)it->second.best / it->second.total * 100);
        badge = L"Лучший результат: " + std::to_wstring(it->second.best) + L" / "
            + std::to_wstring(it->second.total) + L" (" + std::to_wstring(pct) + L"%)";
    }
    drawText(dc, badge, 60, 50, W - 120, 22, C_ACCENT, DT_LEFT | DT_TOP | DT_SINGLELINE);

    drawText(dc, t.title, 60, 78, W - 120, 40, C_ACCENT);

    int by = H - 80;
    fillRect(dc, 60, by, 300, 42, C_OK);
    drawText(dc, L"Я прочитал, начать тест →", 60, by, 300, 42, RGB(0x12, 0x26, 0x1a),
        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    addClick(60, by, 300, 42, ACT_READ_START);

    fillRect(dc, 372, by, 170, 42, C_OPT);
    drawText(dc, L"← Все темы", 372, by, 170, 42, C_TEXT, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    addClick(372, by, 170, 42, ACT_BACK_MENU);
}

static void paintTest(HDC dc, int W, int H) {
    fillRect(dc, 0, 0, W, H, C_BG);
    fillRect(dc, 30, 30, W - 60, H - 60, C_CARD);

    int total = (int)gQs.size();
    int cur = gCur;
    int pbw = W - 120;
    fillRect(dc, 60, 55, pbw, 8, C_BG);
    int fill = (int)((double)cur / total * pbw);
    fillRect(dc, 60, 55, fill, 8, C_ACCENT);

    drawText(dc, gModeLabel + L" • Вопрос " + std::to_wstring(cur + 1) + L" из " + std::to_wstring(total),
        60, 72, W - 120, 22, C_DIM, DT_LEFT | DT_TOP | DT_SINGLELINE);

    auto& q = gQs[cur];
    drawText(dc, q.q, 60, 100, W - 120, 80, C_TEXT);

    int y = 190;
    int optH = 44;
    for (size_t i = 0; i < q.opts.size(); i++) {
        COLORREF bg = C_OPT, brd = C_OPT;
        bool selected = gAnswered && i == (size_t)q.correct;
        bool wrong = false;
        if (gAnswered && !gLogs.empty()) {
            if (q.opts[i] == gLogs.back().chosen && i != (size_t)q.correct) wrong = true;
        }
        if (selected) { bg = C_OK_BG; brd = C_OK; }
        else if (wrong) { bg = C_NO_BG; brd = C_NO; }

        fillRect(dc, 60, y, W - 120, optH, bg);
        RECT rc{ 60, y, W - 60, y + optH };
        HBRUSH b = CreateSolidBrush(brd);
        FrameRect(dc, &rc, b);
        DeleteObject(b);

        drawText(dc, q.opts[i], 80, y, W - 140, optH, C_TEXT, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (!gAnswered) addClick(60, y, W - 120, optH, ACT_OPTION, (int)i);
        y += optH + 6;
    }

    if (gAnswered && !gLogs.empty()) {
        bool ok = gLogs.back().ok;
        drawText(dc, (ok ? L"✅ Верно! " : L"❌ Неверно. ") + gLogs.back().expl,
            60, y + 10, W - 120, 80, ok ? C_OK : C_NO);
        y += 90;
    }

    int by = H - 90;
    if (gAnswered) {
        fillRect(dc, 60, by, 260, 42, C_ACCENT);
        drawText(dc, cur == total - 1 ? L"Показать результат →" : L"Далее →",
            60, by, 260, 42, RGB(0x1e, 0x1e, 0x2f),
            DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        addClick(60, by, 260, 42, ACT_NEXT);
    }
    fillRect(dc, 332, by, 170, 42, C_OPT);
    drawText(dc, L"Выйти в меню", 332, by, 170, 42, C_TEXT, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    addClick(332, by, 170, 42, ACT_EXIT_TEST);
}

static void paintResult(HDC dc, int W, int H) {
    fillRect(dc, 0, 0, W, H, C_BG);
    fillRect(dc, 30, 30, W - 60, H - 60, C_CARD);

    drawText(dc, L"Результат: " + gModeLabel, 60, 50, W - 120, 30, C_ACCENT);
    int total = (int)gQs.size();
    int pct = total ? (int)((double)gScore / total * 100) : 0;

    drawText(dc, std::to_wstring(gScore) + L" / " + std::to_wstring(total)
        + L" (" + std::to_wstring(pct) + L"%)",
        60, 86, W - 120, 60, C_ACCENT, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    std::wstring msg;
    if (pct == 100) msg = L"🏆 Идеально! Ты готов к экзамену.";
    else if (pct >= 70) msg = L"👍 Хороший результат, но есть что подтянуть.";
    else msg = L"📚 Стоит перечитать теорию и попробовать снова.";
    drawText(dc, msg, 60, 150, W - 120, 30, C_DIM);

    int by = H - 90;
    fillRect(dc, 60, by, 200, 42, C_ACCENT);
    drawText(dc, L"Пройти заново", 60, by, 200, 42, RGB(0x1e, 0x1e, 0x2f),
        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    addClick(60, by, 200, 42, ACT_RESTART);

    if (gTopicIdx >= 0) {
        fillRect(dc, 272, by, 220, 42, C_OPT);
        drawText(dc, L"Вернуться к тексту", 272, by, 220, 42, C_TEXT,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        addClick(272, by, 220, 42, ACT_BACK_READ);
    }

    fillRect(dc, W - 230, by, 170, 42, C_OPT);
    drawText(dc, L"← Все темы", W - 230, by, 170, 42, C_TEXT,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    addClick(W - 230, by, 170, 42, ACT_BACK_MENU);
}

static void paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc; GetClientRect(hwnd, &rc);
    int W = rc.right, H = rc.bottom;

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
    SelectObject(mem, bmp);
    SelectObject(mem, gFont);

    gClicks.clear();

    switch (gScreen) {
    case SC_MENU:
        if (gRichMode != 0) { hideRich(); gRichMode = 0; gRichTopic = -1; gRichLogsCount = 0; }
        paintMenu(mem, W, H);
        break;
    case SC_READ: {
        paintRead(mem, W, H);
        int rx = 60, ry = 130, rw = W - 120, rh = H - 220;
        showRich(rx, ry, rw, rh);
        if (gRichMode != 1 || gRichTopic != gTopicIdx) {
            gRichMode = 1;
            gRichTopic = gTopicIdx;
            const auto& t = gTopics[gTopicIdx];
            std::wstring rtf = !t.textHtml.empty()
                ? htmlToRtf(t.textHtml)
                : htmlToRtf(t.textPlain);
            setRichRtf(rtf);
            SendMessageW(gRich, EM_SETSEL, 0, 0);
            SendMessageW(gRich, EM_SCROLLCARET, 0, 0);
        }
        break;
    }
    case SC_TEST:
        if (gRichMode != 0) { hideRich(); gRichMode = 0; gRichTopic = -1; gRichLogsCount = 0; }
        paintTest(mem, W, H);
        break;
    case SC_RESULT: {
        paintResult(mem, W, H);
        int rx = 60, ry = 200, rw = W - 120, rh = H - 300;
        showRich(rx, ry, rw, rh);
        if (gRichMode != 2 || gRichLogsCount != gLogs.size()) {
            gRichMode = 2;
            gRichLogsCount = gLogs.size();
            std::wstring text;
            for (size_t i = 0; i < gLogs.size(); i++) {
                auto& l = gLogs[i];
                text += std::to_wstring(i + 1) + L". " + l.q + L"\r\n";
                text += L"Твой ответ: " + l.chosen + L"\r\n";
                if (!l.ok) text += L"Правильный: " + l.correct + L"\r\n";
                text += l.expl + L"\r\n\r\n";
            }
            setRichPlain(text);
            SendMessageW(gRich, EM_SETSEL, 0, 0);
            SendMessageW(gRich, EM_SCROLLCARET, 0, 0);
        }
        break;
    }
    }

    BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
    SelectObject(mem, (HBITMAP)GetStockObject(NULL_BRUSH));
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

// ============================================================
// ОБРАБОТКА КЛИКОВ
// ============================================================
static void doAction(int act, int param) {
    switch (act) {
    case ACT_TOPIC:
        openTopic(param);
        break;
    case ACT_READ_START:
        startTopicTest();
        break;
    case ACT_BACK_MENU:
        gScreen = SC_MENU;
        break;
    case ACT_MIXED:
        startMixed(param);
        break;
    case ACT_RESET: {
        gProgress.clear();
        saveProgress();
        break;
    }
    case ACT_OPTION: {
        if (gAnswered) break;
        auto& q = gQs[gCur];
        gAnswered = true;
        bool ok = (param == q.correct);
        if (ok) gScore++;
        AnswerLog l;
        l.q = q.q;
        l.chosen = q.opts[param];
        l.correct = q.opts[q.correct];
        l.expl = q.expl;
        l.ok = ok;
        gLogs.push_back(l);
        break;
    }
    case ACT_NEXT: {
        if (gCur < (int)gQs.size() - 1) {
            gCur++;
            gAnswered = false;
        }
        else {
            finishTest();
        }
        break;
    }
    case ACT_EXIT_TEST:
        gScreen = SC_MENU;
        break;
    case ACT_RESTART:
        if (gTopicIdx >= 0) startTopicTest();
        else startMixed(gQs.size() == 20 ? 20 : 0);
        break;
    case ACT_BACK_READ:
        if (gTopicIdx >= 0) gScreen = SC_READ;
        else gScreen = SC_MENU;
        break;
    }
    InvalidateRect(gHwnd, nullptr, FALSE);
}

static void onClick(int x, int y) {
    for (auto& c : gClicks) {
        if (x >= c.r.left && x < c.r.right && y >= c.r.top && y < c.r.bottom) {
            doAction(c.action, c.param);
            return;
        }
    }
}

static void onHover(int x, int y) {
    int newHover = -1;
    for (size_t i = 0; i < gClicks.size(); i++) {
        auto& c = gClicks[i];
        if (x >= c.r.left && x < c.r.right && y >= c.r.top && y < c.r.bottom) {
            newHover = (int)i;
            break;
        }
    }
    if (newHover != gHover) {
        gHover = newHover;
        InvalidateRect(gHwnd, nullptr, FALSE);
    }
}

// ============================================================
// WINDOW PROC
// ============================================================
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: paint(hwnd); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_LBUTTONDOWN: onClick(LOWORD(lp), HIWORD(lp)); return 0;
    case WM_MOUSEMOVE: onHover(LOWORD(lp), HIWORD(lp)); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ============================================================
// WINMAIN
// ============================================================
int WINAPI wWinMain(
    _In_ HINSTANCE hInst,
    _In_opt_ HINSTANCE hPrevInstance,
    _In_ LPWSTR lpCmdLine,
    _In_ int nCmdShow)
{
    (void)hPrevInstance;
    (void)lpCmdLine;

    std::wstring html = readHtml();
    if (html.empty()) {
        MessageBoxW(nullptr, L"Не найден index.html рядом с exe.", L"Ошибка", MB_ICONERROR);
        return 1;
    }
    JsParser parser(html);
    auto raws = parser.parseAll();
    if (raws.empty()) {
        MessageBoxW(nullptr, L"Не удалось разобрать TOPICS.", L"Ошибка", MB_ICONERROR);
        return 1;
    }
    for (auto& r : raws) {
        Topic t;
        t.id = r.id;
        t.title = r.title;
        t.textHtml = r.text;
        t.textPlain = stripHtml(r.text);
        for (auto& rq : r.questions) {
            Question q;
            q.q = rq.q;
            q.options = rq.options;
            q.correct = rq.correct;
            q.explanation = rq.explanation;
            t.questions.push_back(q);
        }
        gTopics.push_back(t);
    }
    loadProgress();

    LoadLibraryW(L"riched20.dll");
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"ExamGameWnd";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    RegisterClassW(&wc);

    HDC sc = GetDC(nullptr);
    int ppi = GetDeviceCaps(sc, LOGPIXELSY);
    ReleaseDC(nullptr, sc);
    gFont = CreateFontW(-MulDiv(11, ppi, 72), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
        CLEARTYPE_QUALITY, 0, L"Segoe UI");

    int W = 900, H = 760;
    gHwnd = CreateWindowExW(0, L"ExamGameWnd", L"Экзамен-игра: Технологии разработки ПО",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, W, H, nullptr, nullptr, hInst, nullptr);

    gRich = CreateWindowExW(0, RICHEDIT_CLASSW, L"",
        WS_CHILD | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
        0, 0, 100, 100, gHwnd, (HMENU)1001, hInst, nullptr);
    SendMessageW(gRich, WM_SETFONT, (WPARAM)gFont, TRUE);
    SendMessageW(gRich, EM_SETBKGNDCOLOR, 0, (LPARAM)C_CARD);
    SendMessageW(gRich, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));

    typedef HRESULT(WINAPI* SetWindowThemeFn)(HWND, LPCWSTR, LPCWSTR);
    HMODULE hUx = LoadLibraryW(L"uxtheme.dll");
    if (hUx) {
        auto setTheme = (SetWindowThemeFn)GetProcAddress(hUx, "SetWindowTheme");
        if (setTheme) setTheme(gRich, L"DarkMode_Explorer", nullptr);
    }

    CHARFORMAT2W cf = {};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_COLOR;
    cf.crTextColor = C_BODY;
    SendMessageW(gRich, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
    ShowWindow(gRich, SW_HIDE);

    ShowWindow(gHwnd, nCmdShow);
    UpdateWindow(gHwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}